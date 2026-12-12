# Bluepill + DRV8871 펌웨어

STM32F103C8 (Bluepill) 레이더 왕복 제어기입니다. PlatformIO `framework = stm32cube` (STM32Cube HAL)로 빌드합니다. 이미지 `2.0.1-stm32cube`.

## 핀맵

| 기능 | 핀 | 설명 |
|------|-----|------|
| DRV8871 IN1 | PA6 | TIM3_CH1 PWM (정방향) |
| DRV8871 IN2 | PA7 | TIM3_CH2 PWM (역방향) |
| 홀 끝 A | PB0 | 액티브 로우, 내부 풀업 |
| 홀 끝 B | PB1 | 액티브 로우, 내부 풀업 |
| 가변저항 0 (속도) | PA0 | ADC1_IN0, 0–3.3 V = 0–100%. 와이퍼와 GND 사이 10 nF |
| 가변저항 1 (Mode 15 휴식) | PA1 | ADC1_IN1, 0–3.3 V = 0–10 s. 와이퍼와 GND 사이 10 nF |
| 가변저항 2 (Mode 15 페이드) | PA2 | ADC1_IN2, 0–3.3 V = 0–3 s. 와이퍼와 GND 사이 10 nF |
| 가변저항 3 | PA3 | ADC1_IN3, 예약 |
| 가변저항 4 | PA4 | ADC1_IN4, 예약 |
| 가변저항 5 | PA5 | ADC1_IN5, 예약 |
| 모드 bit0 | PB12 | DIP, 입력 풀업. ON = GND = 1 |
| 모드 bit1 | PB13 | DIP, 입력 풀업. ON = GND = 1 |
| 모드 bit2 | PB14 | DIP, 입력 풀업. ON = GND = 1 |
| 모드 bit3 | PB15 | DIP, 입력 풀업. ON = GND = 1 |
| UART TX | PA9 | USART1 115200 |
| UART RX | PA10 | USART1 |
| LED | PC13 | 동작 중 점멸. 정지 후 상시 켜짐 (액티브 로우) |

PA0–PA5는 가변저항 입력으로 예약되어 있습니다. 각 가변저항은 3.3 V와 GND 사이에 연결하고, 와이퍼를 해당 핀에 물립니다. 이 핀은 GPIO, PWM, UART로 쓰지 않습니다. PA0은 모터 속도입니다. Mode 15에서 PA1은 휴식 시간, PA2는 페이드 시간입니다. PA3–PA5는 예약 상태이며 아직 읽지 않습니다. ADC는 한 채널씩 변환합니다. 변환마다 ADC를 끄고 채널을 고른 뒤 기다렸다가, 12 MHz ADC 클럭에서 239.5사이클(약 20 µs) 동안 샘플합니다. 채널을 바꾼 직후의 샘플은 버립니다.

와이퍼(PA0, PA1, PA2)와 GND 사이에 10 nF 세라믹을 핀 가까이 답니다. 채널이 바뀔 때 이전 가변저항 전압이 다음 값으로 새는 것을 막습니다. 공통 3.3 V와 GND에만 다는 커패시터로는 이 현상이 줄지 않습니다. 1 nF–100 nF면 충분하고, 그보다 훨씬 크면 가변저항 반응이 느려집니다. 이 샘플 창에는 10 kΩ 가변저항이 맞습니다.

PB12–PB15는 4비트 모드이며, 동작 시작 때 한 번 읽습니다. PB12가 bit0입니다. 모드 = PB15·8 + PB14·4 + PB13·2 + PB12·1, 범위는 0–15입니다. 스위치가 닫히면 핀이 GND에 붙습니다. 시작 로그에 모드 번호, 비트 패턴, 동작이 찍힙니다.

부팅 때 이미 LOW인 핀은 떠나고 있는 끝이므로 첫 감지에 넣지 않습니다. Mode 0은 움직임이 시작될 때 PA0을 읽고 그 듀티를 바로 적용합니다. Mode 15는 마지막으로 받아들인 끝이 아닌 홀만 반전을 시작합니다. 같은 홀은 놓았다가 다시 LOW가 되어도 무시합니다. 반전이 시작되면 PA2, PA0, PA1 순서로 읽습니다. 페이드는 이미 돌고 있는 듀티에서 시작합니다. 새 PA0 듀티는 휴식이 끝난 뒤, 반대 방향이 시작될 때 적용됩니다. Mode 1–14는 예약이며 지금은 Mode 0과 같습니다. 킥과 순항을 나누지 않습니다.

## 모드

| 모드 | PB15..PB12 | 동작 |
|------|------------|------|
| 0 | 0000 | 첫 홀 LOW에서 반전. 다른 홀 LOW에서 브레이크 후 정지 유지. |
| 1–14 | — | 예약. Mode 0과 같음. |
| 15 | 1111 | 다른 홀 LOW에서 PA2, PA0, PA1 순서로 샘플. 같은 홀은 무시. 현재 속도에서 PA2 시간(0–3 s) 동안 0까지 페이드하고, PA1 시간(0–10 s) 동안 쉰 뒤 PA0 듀티로 반전. 정지하지 않음. |

DRV8871 표 1: 정방향 `IN1=PWM, IN2=0` / 역방향 `IN1=0, IN2=PWM` / 브레이크 `1,1` / 코스트 `0,0`. 코스트는 쓰지 않습니다.

## 남은 핀

아래 핀은 이 펌웨어가 쓰지 않으며, 디지털 입력이나 출력으로 쓸 수 있습니다. 로직은 3.3 V입니다. 5 V를 받아도 되는 핀만 비고에 적습니다.

| 핀 | 입력 | 출력 | PWM | 비고 |
|----|------|------|-----|------|
| PB6 | 가능 | 가능 | TIM4_CH1 | 5 V 허용. 추가 PWM으로 가장 무난 |
| PB7 | 가능 | 가능 | TIM4_CH2 | 5 V 허용 |
| PB8 | 가능 | 가능 | TIM4_CH3 | 5 V 허용 |
| PB9 | 가능 | 가능 | TIM4_CH4 | 5 V 허용 |
| PA8 | 가능 | 가능 | TIM1_CH1 | 5 V 허용. TIM1은 `BDTR`의 MOE를 켜야 파형이 나옴 |
| PA11 | 가능 | 가능 | TIM1_CH4 | 5 V 허용. USB D−. USB 케이블을 꽂으면 충돌 |
| PB5 | 가능 | 가능 | 없음 | TIM3를 리맵하면 모터 PA6/PA7이 옮겨짐 |
| PB10 | 가능 | 가능 | 없음 | 5 V 허용. USART3_TX로도 사용 가능 |
| PB11 | 가능 | 가능 | 없음 | 5 V 허용. USART3_RX로도 사용 가능 |
| PA12 | 가능 | 가능 | 없음 | 5 V 허용. USB D+. 보드의 1.5 kΩ 풀업이 달려 있음 |
| PB2 | 가능 | 가능 | 없음 | BOOT1. 보드 풀다운이 있고, 부팅이 끝난 뒤에만 사용 |

JTAG를 끄고 SWD만 남기면(`AFIO_MAPR`의 `SWJ_CFG = 010`) 세 핀이 더 열립니다. ST-Link 디버그는 유지됩니다.

| 핀 | 입력 | 출력 | PWM | 비고 |
|----|------|------|-----|------|
| PA15 | 가능 | 가능 | TIM2_CH1 | 5 V 허용. TIM2 부분 리맵 후. CH1/CH2만 켤 것 |
| PB3 | 가능 | 가능 | TIM2_CH2 | 5 V 허용. 위와 같은 리맵 |
| PB4 | 가능 | 가능 | 없음 | 5 V 허용. GPIO만 |

아래 핀은 비어 보여도 다른 용도로 묶여 있습니다.

| 핀 | 이유 |
|----|------|
| PA13, PA14 | SWDIO, SWCLK. 디버거와 ST-Link 업로드 |
| PC14, PC15 | 32.768 kHz 오실레이터 자리. 약 3 mA, 5 V 불가 |
| PD0, PD1 | 8 MHz HSE 크리스탈 |

## 빌드와 플래시

```bat
cd bluepill
python -m platformio run
python -m platformio run -t upload
```

ST-Link 최소 배선:

| ST-Link | Bluepill |
|---------|----------|
| SWDIO | SWDIO (PA13) |
| SWCLK | SWCLK (PA14) |
| GND | GND |
| 3.3V | 3.3V (보드를 따로 전원을 넣어도 GND는 공통) |

`BOOT0`은 LOW입니다. 일반 실행과 플래시 모두 이 상태입니다. NRST는 선택입니다.

## 시리얼 모니터 (WeAct Mini Debugger 1.0)

이 보드는 ST-Link V2.1이며 가상 COM 포트가 있습니다. Windows에서는 `STMicroelectronics STLink Virtual COM Port`, 예: `COM25`.

SWD만 연결하면 로그가 나오지 않습니다. UART도 교차로 잇습니다.

| Mini Debugger | Bluepill | 설명 |
|---------------|----------|------|
| RXD | PA9 (TX) | MCU → PC |
| TXD | PA10 (RX) | PC → MCU |
| GND | GND | SWD GND와 공통 |
| 3V3 | 3V3 | SWD로 이미 전원을 넣었으면 생략 |

TX끼리, RX끼리는 잇지 않습니다. 디버거 5 V 핀은 Bluepill UART 전원으로 쓰지 않습니다.

```bat
cd bluepill
python -m platformio device monitor
```

`platformio.ini`의 `monitor_port`는 `COM25`입니다. 장치 관리자에 다른 COM이 보이면 그 값으로 바꿉니다. 부팅 배너와 모드 블록이 나와야 합니다. 주기적인 하트비트는 없습니다. Mode 15 반전은 `app: adc PA2`, `PA0`, `PA1` 원시 값 뒤에 페이드, 휴식, `app: run`이 이어집니다. 같은 홀이 다시 들어오면 `app: ... LOW again → ignore`가 남습니다.

VCP가 없는 일반 ST-Link V2는 PA9, PA10, GND에 USB-TTL 어댑터를 따로 답니다.
