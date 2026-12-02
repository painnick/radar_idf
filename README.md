# Radar motor controller

STM32F103C8 (Bluepill) firmware for a DRV8871 radar motor with two Hall end sensors and potentiometer speed, fade, and rest.

The application lives in [`bluepill`](bluepill/README.md). It builds with PlatformIO and the STM32Cube HAL.

```bat
cd bluepill
python -m platformio run -t upload
python -m platformio device monitor
```

Board photos and the schematic are in [`pcb`](pcb).
