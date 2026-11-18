# radar_idf

ESP32-C3 + ESP-IDF v5.5.2 기반 펌웨어입니다.  
**TB6612FNG** 1채널로 DC 모터를 정·역 구동하고, 양 끝 **Hall 센서 2개**를 끝단(end-stop)으로 사용해 **한 번 왕복한 뒤 정지**합니다.

## 개요

| 항목 | 내용 |
|------|------|
| MCU | ESP32-C3 |
| Framework | ESP-IDF v5.5.2 |
| 모터 드라이버 | TB6612FNG (H-bridge 1채널: PWMA / AIN1 / AIN2, **LEDC PWM**) |
| 센서 | 디지털 Hall 스위치 2개 (끝단 A / 끝단 B) |
| 동작 | 출발·반전 시 **100% / 400 ms** 킥 → 순항, 반대 끝단에서 **제동 후 정지** |
| 기본 속도 | PWM 듀티 **80%** (20 kHz), 킥은 **100%** |
| 기동 킥 | 출발과 방향 반전마다 **400 ms** (설정 가능) |

## 기능

- TB6612FNG **PWM 속도 제어** (LEDC on PWMx, 기본 20 kHz / 순항 80% 듀티)
- 출발·방향 반전 시 **100% 듀티 킥** (기본 400 ms) 후 순항 듀티
- 첫 끝단에서 **한 번 반전**, 반대 끝단에서 **단락 제동 후 유지**
- **정방향 / 역방향 / 정지(coast) / 브레이크**
- `STBY` GPIO 제어 (또는 3.3V 고정 시 비사용)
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
       → PWM 100% 를 400 ms
       → 이후 PWM 80% 순항

  진행 방향의 끝단 Hall 감지 (첫 번째)
       → 즉시 방향 반전
       → PWM 100% 를 400 ms
       → 이후 PWM 80% 순항

  반대 끝단 Hall 감지 (두 번째)
       → 단락 제동(BRAKE) 후 그 자리에서 정지

  (떠나는 중인 끝 센서는 무시. 킥 도중 끝단에 닿으면 킥을 끊고 반전 또는 정지)
```

### 모터 구동 (TB6612FNG + PWM)

ESP32-C3 **LEDC**로 PWMA에 PWM을 출력하고, AIN1/AIN2는 GPIO로 방향을 정합니다.

| 모드 | AIN1 | AIN2 | PWMA | 의미 |
|------|------|------|------|------|
| FORWARD | 1 | 0 | PWM (순항 80%, 킥 100%) | End B 쪽으로 회전 |
| REVERSE | 0 | 1 | PWM (순항 80%, 킥 100%) | End A 쪽으로 회전 |
| STOP (coast) | 0 | 0 | 0 | 출력 해제 |
| BRAKE | 1 | 1 | 100% | 단락 제동 |

| PWM 항목 | 기본값 | 설명 |
|----------|--------|------|
| 주파수 | **20 kHz** | 가청 대역 이상, menuconfig에서 1–40 kHz |
| 듀티 | **80%** | 킥 이후 순항 속도, menuconfig에서 1–100% |
| 기동 킥 | **100% / 400 ms** | 출발과 방향 반전 시에만. 끝나면 순항 듀티 |
| 해상도 | 10-bit | 듀티 0–1023 단계 |

> 순항 듀티와 킥 시간은 `idf.py menuconfig` → **Motor PWM duty cycle (%)**, **Start/reverse kick time (ms)** 로 변경할 수 있습니다.

## 핀맵 (기본값)

아래 값은 `main/Kconfig.projbuild` 기본값이며, `idf.py menuconfig` → **Radar Motor / TB6612FNG + Hall** 에서 변경할 수 있습니다.

### ESP32-C3 ↔ TB6612FNG

| 신호 | 기본 GPIO | 방향 | 기능 |
|------|-----------|------|------|
| PWMA (또는 PWMB) | **GPIO5** | 출력 (PWM) | 속도 제어 / LEDC CH0 |
| AIN1 (또는 BIN1) | **GPIO6** | 출력 | 방향 입력 1 |
| AIN2 (또는 BIN2) | **GPIO7** | 출력 | 방향 입력 2 |
| STBY | **GPIO4** | 출력 | 드라이버 대기 해제 (HIGH=동작). 3.3V에 고정 배선 시 menuconfig에서 **-1** |
| GND | GND | — | ESP32와 **공통 GND 필수** |
| VMOT | 모터 전원 | — | TB6612FNG 데이터시트 허용 범위의 모터 공급 전압 |
| VCC (로직) | 3.3V | — | 로직 전원 (보드/모듈 사양 확인) |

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

1. ESP32, TB6612FNG, Hall 모듈의 **GND를 한 점으로 연결**합니다.
2. 모터 전원(VMOT)과 ESP32 USB/3.3V 전원을 섞지 말고, **공통 GND만 공유**합니다.
3. Hall이 오픈드레인(Active-Low)이면 출력–GPIO 연결만으로 동작합니다(내부 풀업 사용). 모듈에 풀업이 있으면 그대로 사용해도 됩니다.
4. `STBY`를 항상 HIGH로 쓸 경우 GPIO 대신 **3.3V에 연결**하고, menuconfig에서 STBY GPIO를 **-1**로 설정합니다.
5. TB6612FNG의 미사용 채널 입력(B 채널 등)은 데이터시트 권장대로 처리합니다(보통 GND 또는 로직 LOW).
6. 모듈에 별도 점퍼/핀이 있으면 **PWMA ↔ 모터 A 채널**, **STBY** 연결을 한 번 더 확인하세요.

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
    ├── motor_tb6612fng.c/h # TB6612FNG 드라이버
    └── hall_sensor.c/h     # Hall ISR + 디바운스 태스크
```

| 모듈 | 역할 |
|------|------|
| `motor_tb6612fng` | PWMA LEDC PWM, AIN1/AIN2 방향, STBY, 듀티 설정 |
| `hall_sensor` | 양끝 GPIO ANYEDGE ISR, 디바운스 후 콜백 |
| `main` | Hall 이벤트 큐 수신 → 한 번 반전 후 정지 |

## menuconfig 옵션

```text
idf.py menuconfig
  → Radar Motor / TB6612FNG + Hall
```

| 옵션 | 기본 | 설명 |
|------|------|------|
| TB6612FNG PWMA GPIO | 5 | 모터 PWM (속도) |
| TB6612FNG AIN1 GPIO | 6 | 방향 입력 1 |
| TB6612FNG AIN2 GPIO | 7 | 방향 입력 2 |
| TB6612FNG STBY GPIO | 4 | `-1` = 하드와이어 HIGH |
| Motor PWM frequency (Hz) | 20000 | LEDC PWM 주파수 |
| Motor PWM duty cycle (%) | 80 | 킥 이후 순항 속도 (1–100) |
| Start/reverse kick time (ms) | 400 | 출발·반전 시 100% 유지 시간 (0–5000) |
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
I (xxx) app: kick FORWARD at 100% for 400ms
I (xxx) app: reciprocation started (cruise=80%, kick=400ms @ 100%)
I (xxx) app: cruise 80%
I (xxx) hall: end B detected (GPIO 0)
I (xxx) app: end B detected (was FORWARD)
I (xxx) app: kick REVERSE at 100% for 400ms
I (xxx) app: cruise 80%
I (xxx) hall: end A detected (GPIO 1)
I (xxx) app: end A detected (was REVERSE)
I (xxx) app: reciprocation done — brake and stay stopped
```

## 문제 해결

| 증상 | 확인 사항 |
|------|-----------|
| 모터가 안 돎 | VMOT 전원, 공통 GND, `STBY` HIGH 여부, PWMA/AIN1/AIN2 핀 번호 |
| 모터가 너무 느리거나 기동 안 됨 | 순항 듀티 또는 킥 시간을 올리기 (기본 80% / 400 ms), 기구 마찰/부하 확인 |
| 한 방향으로만 돌다 안 멈춤 | Hall 전원/GND, 자석 극성·거리, Active-Low/High 설정 |
| 끝에서 방향이 계속 뒤집힘 | 디바운스 시간 증가, 자석이 센서에 너무 넓게 걸치지 않는지 확인 |
| 출발·반전 킥이 너무 짧/김 | `Start/reverse kick time (ms)` 조정 (기본 400) |
| 부팅 직후 정지 | 양 Hall이 동시에 감지됨 → 자석 위치 또는 센서 배선 점검 |
| 방향이 기대와 반대 | 모터 리드 교체, AIN1/AIN2 스왑, 또는 End A/B 정의를 기구물 기준으로 재매핑 |

## 라이선스 / 참고

- TB6612FNG 절대 최대 정격·방열·전류 제한은 [Toshiba TB6612FNG 데이터시트](https://toshiba.semicon-storage.com/us/semiconductor/product/motor-driver-ics/brushed-dc-motor-driver-ics/detail.TB6612FNG.html)를 따릅니다.
- Hall 센서 모듈마다 출력 극성(Active-Low/High)이 다를 수 있으므로, 데이터시트 또는 멀티미터로 확인 후 menuconfig를 맞추세요.
