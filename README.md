# radar_idf

ESP32-C3 + ESP-IDF v5.5.2 기반 펌웨어입니다.  
**DRV8871** H-bridge 1채널로 DC 모터를 정·역 구동하고, 양 끝 **Hall 센서 2개**를 끝단(end-stop)으로 사용해 **한 번 왕복한 뒤 정지**합니다.  
(기존 **TB6612FNG** 배선에서 드라이버만 교체하는 경우를 위해 아래에 핀맵 비교표를 둡니다.)

## 개요

| 항목 | 내용 |
|------|------|
| MCU | ESP32-C3 |
| Framework | ESP-IDF v5.5.2 |
| 모터 드라이버 | DRV8871 (H-bridge 1채널: **IN1·IN2** 2입력, Table 1 제어) |
| 센서 | 디지털 Hall 스위치 2개 (끝단 A / 끝단 B) |
| 동작 | 출발·반전 시 **85% / 400 ms** 킥 → 순항, 반대 끝단에서 **제동 후 정지** |
| 기본 속도 | PWM 듀티 **80%** (20 kHz), 킥은 **85%** |
| 기동 킥 | 출발과 방향 반전마다 **85% / 400 ms** (`MOTOR_KICK_DUTY_PERCENT`) |

## 기능

- DRV8871 **PWM 속도 제어** (IN1·IN2에 PWM 조합, 기본 20 kHz / 순항 80% 듀티 — TB6612의 별도 PWMA와 방식이 다름)
- 출발·방향 반전 시 **85% 듀티 킥** (기본 400 ms) 후 순항 듀티
- 첫 끝단에서 **한 번 반전**, 반대 끝단에서 **단락 제동 후 유지**
- **정방향 / 역방향 / 정지(coast) / 브레이크**
- TB6612 `STBY` 핀은 DRV8871 **8핀 패키지에 없음** (슬립은 **IN1=IN2=0** 약 1 ms 유지로 진입)
- Hall 센서 **Active-Low / Active-High** 설정
- Hall **디바운스** (기본 20 ms)
- GPIO 인터럽트 + 전용 태스크로 안정 감지
- 부팅 시 끝단 위치에 따른 **초기 방향 자동 선택**
- 양끝 동시 감지 시 **기동 거부(안전 정지)**
- 핀·동작 옵션은 `menuconfig`로 변경 가능

## 동작 설명

```
[부팅]
  └─ 끝단 상태 확인
       ├─ End A 위  → FORWARD (B 쪽으로)
       ├─ End B 위  → REVERSE (A 쪽으로)
       ├─ 중간     → menuconfig 기본 방향 (기본: FORWARD)
       └─ A·B 동시 → BRAKE 후 정지 (배선/자석 점검)

[한 번 왕복]
  출발
       → PWM 85% 를 400 ms
       → 이후 PWM 80% 순항

  진행 방향의 끝단 Hall 감지 (첫 번째)
       → 즉시 방향 반전
       → PWM 85% 를 400 ms
       → 이후 PWM 80% 순항

  반대 끝단 Hall 감지 (두 번째)
       → 단락 제동(BRAKE) 후 그 자리에서 정지

  (떠나는 중인 끝 센서는 무시. 킥 도중 끝단에 닿으면 킥을 끊고 반전 또는 정지)
```

### 모터 구동 (DRV8871 — 데이터시트 Table 1)

DRV8871은 **IN1·IN2 두 로직 입력만**으로 H-bridge를 제어합니다(TI 용어의 PH/EN 핀은 **없음**).  
속도는 별도 PWM 핀이 없고, IN1·IN2를 **구동 상태와 제동(brake)·코스트(coast) 상태 사이에서 PWM** 하는 방식이 데이터시트 권장입니다.

#### Table 1. H-Bridge Control (정지 상태, TI SLVS787)

| IN1 | IN2 | OUT1 | OUT2 | 동작 |
|-----|-----|------|------|------|
| 0 | 0 | Hi-Z | Hi-Z | 코스트; **약 1 ms 유지 시 슬립** (저전류) |
| 0 | 1 | L | H | 역회전 (OUT2 → OUT1) |
| 1 | 0 | H | L | 정회전 (OUT1 → OUT2) |
| 1 | 1 | L | L | **저측 단락 제동** (slow decay) |

#### PWM 속도 제어 (데이터시트 예: 정방향 50 %)

정방향 속도 제어 시 **IN1=1 고정**, **IN2를 PWM** 하며 **(1,0) 구동 ↔ (1,1) 제동**을 번갈아 씁니다.  
오프 구간에 **(0,0) 코스트(fast decay)** 를 쓰는 방법도 있습니다.

| PWM 구간 IN2 | (IN1, IN2) | H-bridge 동작 |
|--------------|------------|---------------|
| LOW | (1, 0) | 정방향 구동 |
| HIGH | (1, 1) | slow decay 제동 |

역방향도 동일하게 **IN1=0 고정** 후 IN2를 PWM 하면 **(0,1) 구동 ↔ (0,0) 코스트** 또는 **(0,1) ↔ (0,1) brake 패턴**을 쓸 수 있습니다(설계 선택).

> **주의:** 위 방식은 **PWM 듀티가 커질수록 제동·코스트 비율이 늘어 속도가 느려지는** 등 TB6612 `PWMA` 단독 PWM과 **듀티 의미가 다릅니다**. DRV8871 전용 드라이버로 맞추거나, LEDC **출력 반전**·듀티 보정이 필요할 수 있습니다.

#### TB6612 방식 펌웨어 + 제안 배선(PWMA→IN2, AIN1→IN1)일 때 실제 해석

현재 `motor_tb6612fng`는 **PWMA + AIN1 + AIN2** 3선 제어입니다. GPIO7(AIN2)을 DRV8871에 **연결하지 않으면** 칩에 실려 있는 (IN1, IN2)는 아래와 같습니다.

| 펌웨어 모드 | TB6612 신호 | DRV8871에 가는 (IN1, IN2) | 실제 H-bridge (PWM LOW/HIGH) |
|-------------|-------------|---------------------------|------------------------------|
| FORWARD | AIN1=1, AIN2=0, PWMA=PWM | IN1=1, IN2=PWM | LOW→(1,0) 구동 / HIGH→(1,1) **제동** |
| REVERSE | AIN1=0, AIN2=1, PWMA=PWM | IN1=0, IN2=PWM | LOW→(0,0) **코스트** / HIGH→(0,1) 구동 |
| STOP | 모두 0 | (0, 0) | 코스트 → **1 ms 후 슬립** |
| BRAKE | AIN1=1, AIN2=1, PWMA=100% | IN1=1, IN2≈HIGH | **(1,1) 제동** (TB6612 BRAKE와 동일 목적) |

정·역 **PWM 오프 상태가 제동 vs 코스트로 비대칭**이고, STOP 시 **슬립**이 걸릴 수 있어 **TB6612 대비 “표에 적어 둔 단순 PH/EN 표”는 데이터시트와 일치하지 않았습니다**.

#### 펌웨어가 목표로 하는 동작 ↔ DRV8871 Table 1 (권장 매핑)

| 목표 | TB6612 (STBY=HIGH) | DRV8871 (권장 정지 상태) |
|------|--------------------|-------------------------|
| End B 정방향 | AIN1=1, AIN2=0 + PWMA PWM | IN1=1, IN2 PWM (**구동↔제동** PWM) |
| End A 역방향 | AIN1=0, AIN2=1 + PWMA PWM | IN1=0, IN2 PWM (**구동↔(0,0) 또는 제동**) |
| STOP (coast) | AIN1=0, AIN2=0 | **(0,0)** — 정지 유지 시 슬립 주의; 재기동 전 IN1/IN2를 다시 구동 패턴으로 |
| BRAKE | AIN1=1, AIN2=1 + PWMA 100% | **(1,1)** |

| PWM 항목 | 기본값 | 설명 |
|----------|--------|------|
| 주파수 | **20 kHz** | 가청 대역 이상, menuconfig에서 1–40 kHz |
| 듀티 | **80%** | 킥 이후 순항 속도, menuconfig에서 1–100% |
| 기동 킥 | **85% / 400 ms** | 출발과 방향 반전 시에만 (`MOTOR_KICK_DUTY_PERCENT`). 끝나면 순항 듀티 |
| 해상도 | 10-bit | 듀티 0–1023 단계 |

> 순항 듀티와 킥 시간은 `idf.py menuconfig` → **Motor PWM duty cycle (%)**, **Start/reverse kick time (ms)** 로 변경할 수 있습니다.

## 핀맵 (기본값)

Hall 핀은 그대로이며, 모터 드라이버 관련 menuconfig 키 이름은 아직 TB6612 용어(`PWMA`, `AIN1` 등)를 쓰지만 **DRV8871 보드에는 아래 표의 DRV8871 열 신호에 연결**하면 됩니다.

### TB6612FNG ↔ DRV8871 비교

| 구분 | TB6612FNG (기존) | DRV8871 (변경 후) | ESP32 기본 GPIO | 비고 |
|------|------------------|-------------------|-----------------|------|
| 속도 PWM | **PWMA** (또는 PWMB) | **IN1 또는 IN2** (둘 중 하나에 PWM) | **GPIO5** → **IN2** 권장 | TB6612와 달리 **IN1+IN2 조합 PWM** |
| 방향 1 | **AIN1** (또는 BIN1) | **IN1** (정지·역·제동 시 레벨) | **GPIO6** | 정방향 구동 기준 **IN1=1** (Table 1) |
| 방향 2 | **AIN2** (또는 BIN2) | **IN2** (PWM 또는 역구동 시 1) | ~~GPIO7~~ | 기존 펌웨어 유지 시 **미연결** |
| 동작 허용 | **STBY** (HIGH=동작) | *(별도 핀 없음)* | ~~GPIO4~~ | 슬립/해제는 **IN1·IN2** 로만 제어 |
| 전류 설정 | — | **ILIM** (저항으로 전류 한도) | — | GND에 R_ILIM |
| 모터 출력 | AO1, AO2 | **OUT1**, **OUT2** | — | 모터 두 선 |
| 모터·IC 전원 | **VMOT**, **VCC** (로직) | **VM** (단일) | — | **6.5–45 V**; 로직은 VM 기준 내부 동작 |
| 접지 | GND | GND | **공통 GND** | ESP32·드라이버·Hall **필수 공통** |

#### menuconfig 이름 ↔ DRV8871 실제 핀 (마이그레이션, TB6612 펌웨어 유지 시)

| menuconfig (현재 이름) | 기본 GPIO | DRV8871 모듈 핀 |
|------------------------|-----------|-----------------|
| TB6612FNG PWMA GPIO | 5 | **IN2** |
| TB6612FNG AIN1 GPIO | 6 | **IN1** |
| TB6612FNG AIN2 GPIO | 7 | *(연결 안 함)* |
| TB6612FNG STBY GPIO | 4 | *(DRV8871 8핀에 해당 핀 없음 — 미연결)* |

### ESP32-C3 ↔ DRV8871 (8핀 HSOP, 변경 후)

| 신호 | 기본 GPIO | 방향 | 기능 |
|------|-----------|------|------|
| IN2 | **GPIO5** | 출력 (PWM) | TB6612 PWMA 배선 유지 시 PWM 입력 |
| IN1 | **GPIO6** | 출력 | TB6612 AIN1 배선 유지 시 방향 레벨 |
| ILIM | — | — | 모듈·부품값에 따름 (전류 chop) |
| GND / PGND | GND | — | ESP32와 **공통 GND 필수** |
| VM | 모터 전원 | — | 6.5–45 V (모듈 **VM** 핀) |
| OUT1, OUT2 | 모터 | — | DC 모터 두 단자 |

### ESP32-C3 ↔ Hall 센서

| 신호 | 기본 GPIO | 방향 | 기능 |
|------|-----------|------|------|
| Hall End A | **GPIO1** | 입력 | 이동 구간 한쪽 끝단 |
| Hall End B | **GPIO0** | 입력 | 이동 구간 반대쪽 끝단 |

| 설정 | 기본값 | 설명 |
|------|--------|------|
| Active-Low | **예** | 자석 감지 시 출력 LOW (오픈드레인 + 풀업에 흔함) |
| 내부 풀업 | Active-Low 시 사용 | Active-High면 내부 풀다운 사용 |
| 디바운스 | **20 ms** | 이보다 짧은 글리치 무시 |

### 권장 배선 메모

1. ESP32, DRV8871, Hall 모듈의 **GND를 한 점으로 연결**합니다.
2. 모터 전원(**VM**)과 ESP32 USB/3.3V 전원을 섞지 말고, **공통 GND만 공유**합니다. ESP32 GPIO는 **3.3 V 로직**입니다.
3. Hall이 오픈드레인(Active-Low)이면 출력–GPIO 연결만으로 동작합니다(내부 풀업 사용). 모듈에 풀업이 있으면 그대로 사용해도 됩니다.
4. **GPIO4(구 STBY)는 DRV8871 칩 핀에 매핑되지 않습니다.** Breakout 보드에 슬립/Enable 점퍼가 있으면 보드 매뉴얼을 따르고, 순수 DRV8871만 쓸 때는 미연결해도 됩니다.
5. **GPIO7(구 AIN2)은 DRV8871에 연결하지 않습니다.** (펌웨어를 DRV8871 Table 1에 맞게 바꿀 때 IN2 방향 제어에 재사용 가능)
6. **정지(coast)를 (0,0)으로 오래 유지하면 약 1 ms 후 슬립** — 다시 돌리려면 IN1 또는 IN2를 HIGH로 잠깐 올린 뒤 구동 패턴으로 전환합니다.
7. 브레이크/킥 시 (1,1) 제동이 길어지면 **전류·방열**이 커지므로 ILIM·VM·방열을 TB6612 대비 다시 확인합니다.
8. TB6612에서 **VMOT·VCC를 분리**해 쓰던 경우, DRV8871은 **VM 한 핀**에 모터 전원을 넣습니다.
9. PWM 주파수 **200 kHz** 근처에서는 데이터시트 기준 **유효 듀티 약 16–84 %** 제한이 있습니다(펄스폭 ≥ 약 800 ns). 기본 20 kHz는 통상 문제 없습니다.

## 펌웨어 버전

프로젝트 루트 `version.txt` 값이 이미지 버전으로 들어갑니다 (현재 `1.0.3`).  
부팅 시 시리얼 로그에 아래가 출력됩니다.

```text
I (xxx) app: image version : 1.0.3
I (xxx) app: project name  : radar_idf
I (xxx) app: compile time  : Jul 17 2026 13:00:00
I (xxx) app: IDF version   : v5.5.2-...
```

버전을 올릴 때는 `version.txt`를 수정한 뒤 다시 빌드하면 됩니다.

## 소프트웨어 구성

```
radar_idf/
├── CMakeLists.txt          # 프로젝트 루트
├── version.txt             # 펌웨어 이미지 버전 (PROJECT_VER)
├── sdkconfig.defaults      # 타겟 esp32c3 등 기본 설정
├── env.bat                 # Windows ESP-IDF 환경 진입 헬퍼
├── README.md
└── main/
    ├── CMakeLists.txt
    ├── Kconfig.projbuild   # 핀·디바운스·시작 방향 등
    ├── main.c              # 왕복 제어 상태 머신
    ├── motor_drv8871.c/h   # DRV8871 드라이버 (Table 1 + IN2 PWM)
    └── hall_sensor.c/h     # Hall ISR + 디바운스 태스크
```

| 모듈 | 역할 |
|------|------|
| `motor_drv8871` | IN1 방향 + IN2 LEDC PWM (정방: 구동↔제동, 역방: 구동↔코스트) |
| `hall_sensor` | 양끝 GPIO ANYEDGE ISR, 디바운스 후 콜백 |
| `main` | Hall 이벤트 큐 수신 → 한 번 반전 후 정지 |

## menuconfig 옵션

```text
idf.py menuconfig
  → Radar Motor / TB6612FNG + Hall
```

| 옵션 | 기본 | 설명 |
|------|------|------|
| TB6612FNG PWMA GPIO → **DRV8871 IN2** | 5 | 모터 PWM (EN) |
| TB6612FNG AIN1 GPIO → **DRV8871 IN1** | 6 | 방향 (PH) |
| TB6612FNG AIN2 GPIO | 7 | DRV8871 **미연결** (구 AIN2) |
| TB6612FNG STBY GPIO | 4 | DRV8871 **미사용** (menuconfig **-1** 권장) |
| Motor PWM frequency (Hz) | 20000 | LEDC PWM 주파수 |
| Motor PWM duty cycle (%) | 80 | 킥 이후 순항 속도 (1–100) |
| Start/reverse kick time (ms) | 400 | 출발·반전 시 킥 듀티(85%) 유지 시간 (0–5000) |
| Hall end-stop A GPIO | 1 | 끝단 A |
| Hall end-stop B GPIO | 0 | 끝단 B |
| Hall sensors are active-low | Yes | 감지 = LOW |
| Hall debounce time (ms) | 20 | 1–100 |
| Start moving toward end B (forward) on boot | Yes | 중간 위치 부팅 시 초기 방향 |
| Motor control task stack size | 3072 | FreeRTOS 스택 |
| Motor control task priority | 5 | FreeRTOS 우선순위 |

## 빌드 / 플래시 / 모니터

### 1. ESP-IDF 환경

Windows에서 프로젝트 루트의 `env.bat`을 실행하거나, ESP-IDF 설치 환경에서 해당 셸을 엽니다.

### 2. 타겟 · 빌드

```bat
idf.py set-target esp32c3
idf.py build
```

### 3. 플래시 · 시리얼 로그

```bat
idf.py -p COMx flash monitor
```

`COMx`는 장치 관리자에서 확인한 ESP32-C3 포트로 바꿉니다.  
모니터 종료: `Ctrl + ]`

### 로그 예시

```text
I (xxx) app: radar_idf: TB6612FNG + dual Hall reciprocate (ESP32-C3)
I (xxx) app: image version : 1.0.3
I (xxx) app: project name  : radar_idf
I (xxx) app: compile time  : ...
I (xxx) app: IDF version   : v5.5.2-...
I (xxx) tb6612fng: init PWM=5 AIN1=6 AIN2=7 STBY=4 PWM=20000Hz duty=80%
I (xxx) hall: init A=GPIO1 B=GPIO0 active_low debounce=20ms
I (xxx) app: boot mid-travel → start FORWARD
I (xxx) app: kick FORWARD at 85% for 400ms
I (xxx) app: reciprocation started (cruise=80%, kick=400ms @ 85%)
I (xxx) app: cruise 80%
I (xxx) hall: end B detected (GPIO 0)
I (xxx) app: end B detected (was FORWARD)
I (xxx) app: kick REVERSE at 85% for 400ms
I (xxx) app: cruise 80%
I (xxx) hall: end A detected (GPIO 1)
I (xxx) app: end A detected (was REVERSE)
I (xxx) app: reciprocation done — brake and stay stopped
```

## 문제 해결

| 증상 | 확인 사항 |
|------|-----------|
| 모터가 안 돎 | **VM** 전원, 공통 GND, 슬립 상태 여부(IN1=IN2=0 1 ms), IN2/IN1 핀 번호, PWM 듀티 의미 반전 여부 |
| 모터가 너무 느리거나 기동 안 됨 | 순항 듀티·킥 듀티(기본 85%)·킥 시간을 올리기 (순항 80% / 400 ms), 기구 마찰/부하 확인 |
| 한 방향으로만 돌다 안 멈춤 | Hall 전원/GND, 자석 극성·거리, Active-Low/High 설정 |
| 끝에서 방향이 계속 뒤집힘 | 디바운스 시간 증가, 자석이 센서에 너무 넓게 걸치지 않는지 확인 |
| 출발·반전 킥이 너무 짧/김 | `Start/reverse kick time (ms)` 조정 (기본 400) |
| 부팅 직후 정지 | 양 Hall이 동시에 감지됨 → 자석 위치 또는 센서 배선 점검 |
| 방향이 기대와 반대 | 모터 리드 교체, **IN1(PH) 반전**, 또는 End A/B 정의를 기구물 기준으로 재매핑 |

## 라이선스 / 참고

- DRV8871 절대 최대 정격·방열·전류 제한은 [TI DRV8871 데이터시트](https://www.ti.com/product/DRV8871)를 따릅니다.
- TB6612FNG에서 이전한 경우 [Toshiba TB6612FNG 데이터시트](https://toshiba.semicon-storage.com/us/semiconductor/product/motor-driver-ics/brushed-dc-motor-driver-ics/detail.TB6612FNG.html)와 위 **핀맵 비교표**를 대조하세요.
- Hall 센서 모듈마다 출력 극성(Active-Low/High)이 다를 수 있으므로, 데이터시트 또는 멀티미터로 확인 후 menuconfig를 맞추세요.
