# Bluepill + DRV8871 firmware

STM32F103C8 (Bluepill) radar reciprocate controller. Built with PlatformIO `framework = stm32cube` (STM32Cube HAL). Image `2.0.1-stm32cube`.

## Pinmap

| Function | Pin | Notes |
|----------|-----|-------|
| DRV8871 IN1 | PA6 | TIM3_CH1 PWM (forward) |
| DRV8871 IN2 | PA7 | TIM3_CH2 PWM (reverse) |
| Hall End A | PB0 | Active-low + pull-up |
| Hall End B | PB1 | Active-low + pull-up |
| Pot 0 (speed) | PA0 | ADC1_IN0, 0–3.3 V = 0–100%. 10 nF wiper to GND |
| Pot 1 (Mode 15 rest) | PA1 | ADC1_IN1, 0–3.3 V = 0–10 s. 10 nF wiper to GND |
| Pot 2 (Mode 15 fade) | PA2 | ADC1_IN2, 0–3.3 V = 0–3 s fade to 0. 10 nF wiper to GND |
| Pot 3 | PA3 | ADC1_IN3, reserved |
| Pot 4 | PA4 | ADC1_IN4, reserved |
| Pot 5 | PA5 | ADC1_IN5, reserved |
| Mode bit0 | PB12 | DIP, input pull-up. ON = GND = 1 |
| Mode bit1 | PB13 | DIP, input pull-up. ON = GND = 1 |
| Mode bit2 | PB14 | DIP, input pull-up. ON = GND = 1 |
| Mode bit3 | PB15 | DIP, input pull-up. ON = GND = 1 |
| UART TX | PA9 | USART1 115200 |
| UART RX | PA10 | USART1 |
| LED | PC13 | Blinks while running. Solid ON after stop |

PA0–PA5 are reserved for potentiometer inputs. Each pot is wired from 3.3 V to GND, with the wiper on that pin. Do not assign these pins to GPIO, PWM, or UART. PA0 is the motor-speed input. In Mode 15, PA1 is the rest time and PA2 is the fade-out time. PA3–PA5 are reserved and unused. The ADC samples one channel at a time. Each conversion turns the ADC off, selects the channel, waits, then converts with a 239.5-cycle sample window (about 20 µs at the 12 MHz ADC clock). The first samples after a channel change are discarded.

Put a 10 nF ceramic capacitor from each wiper (PA0, PA1, PA2) to GND, close to the pin. That holds the wiper voltage so a channel change does not carry the previous pot into the next reading. A capacitor only across the shared 3.3 V and GND does not do this. 1 nF–100 nF is fine; a much larger value makes the pot feel slow. 10 kΩ pots match this sample window.

PB12–PB15 form a 4-bit mode, read once when operation starts. PB12 is bit0. Mode = PB15·8 + PB14·4 + PB13·2 + PB12·1, from 0 to 15. A closed switch ties the pin to GND. The startup log prints the mode number, the bit pattern, and the behavior.

A pin already LOW at boot is the end being left, so it does not count as the first hit. In Mode 0, PA0 is sampled when a move starts and that duty is applied immediately. In Mode 15, only the Hall that is not the last accepted end starts a reverse. The same Hall, including a repeat after it is released, is ignored. That reverse samples PA2, then PA0, then PA1. The fade uses the duty already running. The new PA0 duty is applied only after the rest, when the opposite direction starts. Modes 1–14 are reserved and currently run as Mode 0. There is no separate kick and cruise stage.

## Modes

| Mode | PB15..PB12 | Behavior |
|------|------------|----------|
| 0 | 0000 | First Hall LOW reverses. The other Hall LOW brakes and stays stopped. |
| 1–14 | — | Reserved. Same as Mode 0. |
| 15 | 1111 | The other Hall LOW samples PA2, PA0, and PA1 in that order. The same Hall is ignored. Duty fades from the current speed to 0 over the PA2 time (0–3 s), the motor rests for the PA1 time (0–10 s), then it reverses at the PA0 duty. Does not stop. |

DRV8871 Table 1: FWD=`IN1=PWM,IN2=0` / REV=`IN1=0,IN2=PWM` / BRAKE=`1,1` / COAST=`0,0`.

## Build / flash

```bat
cd bluepill
python -m platformio run
python -m platformio run -t upload
```

ST-LINK wiring (minimum):

| ST-LINK | Bluepill |
|---------|----------|
| SWDIO | SWDIO (PA13) |
| SWCLK | SWCLK (PA14) |
| GND | GND |
| 3.3V | 3.3V (or power Bluepill separately and **share GND**) |

`BOOT0` must be **LOW** (normal run/flash). NRST optional.

## Serial monitor (WeAct Mini Debugger 1.0)

This board is **ST-Link V2.1** and already provides a Virtual COM Port
(Windows: `STMicroelectronics STLink Virtual COM Port`, e.g. `COM25`).

SWD alone is **not** enough for `Serial` logs. Also wire the UART pins
(**TX/RX are crossed**):

| Mini Debugger | Bluepill | Note |
|---------------|----------|------|
| **RXD** | **PA9 (TX)** | MCU → PC |
| **TXD** | **PA10 (RX)** | PC → MCU |
| **GND** | **GND** | must share with SWD GND |
| 3V3 | 3V3 | optional if already powered via SWD |

Do **not** connect TXD↔TX or RXD↔RX. Do **not** use the debugger **5V** pin for Bluepill UART.

Then:

```bat
cd bluepill
python -m platformio device monitor
```

`platformio.ini` pins `monitor_port = COM25` (change if Device Manager shows another COM).
Expect the boot banner and the mode block. There is no periodic heartbeat. A Mode 15 reverse logs `app: adc PA2`, `PA0`, and `PA1` with the raw counts, then the fade, rest, and `app: run` lines. A repeat of the same Hall logs `app: ... LOW again → ignore`.

Classic ST-Link V2 dongles (no VCP) need a separate USB-TTL adapter on PA9/PA10/GND.