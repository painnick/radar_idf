# 레이더 모터 제어

STM32F103C8 (Bluepill)와 DRV8871로 레이더 모터를 돌립니다. 홀 센서 두 개로 끝을 보고, 가변저항으로 속도, 페이드, 휴식을 정합니다.

펌웨어는 [`bluepill`](bluepill/README.md)에 있습니다. PlatformIO와 STM32Cube HAL로 빌드합니다.

```bat
cd bluepill
python -m platformio run -t upload
python -m platformio device monitor
```

회로도와 PCB는 [`pcb/Schematic_Radar-Kit_2026-12-25.png`](pcb/Schematic_Radar-Kit_2026-12-25.png), [`pcb/PCB_PCB_Radar-Kit_2026-12-25.png`](pcb/PCB_PCB_Radar-Kit_2026-12-25.png)에 있습니다. 장치 사용 방법은 [`doc/user-manual.md`](doc/user-manual.md)에 있습니다.
