# Bluepill + DRV8871 firmware

STM32F103C8 (Bluepill) port of the radar reciprocate controller.

## Pinmap

| Function | Pin | Notes |
|----------|-----|-------|
| DRV8871 IN1 | PA6 | TIM3_CH1 PWM (forward) |
| DRV8871 IN2 | PA7 | TIM3_CH2 PWM (reverse) |
| Hall End A | PB0 | Active-low + pull-up |
| Hall End B | PB1 | Active-low + pull-up |

The first of PB0/PB1 to go LOW reverses the motor. The other pin going LOW brakes and stays stopped. A pin already LOW at boot is the end being left, so it does not count as the first hit.
| UART TX | PA9 | USART1 115200 |
| UART RX | PA10 | USART1 |
| LED | PC13 | Heartbeat / done |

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
Expect boot banner + `hb ms=...` once per second when wiring is correct.

Classic ST-Link V2 dongles (no VCP) need a separate USB-TTL adapter on PA9/PA10/GND.