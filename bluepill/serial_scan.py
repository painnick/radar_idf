"""Try available COM ports / bauds for Bluepill UART log."""
import sys
import time

import serial
from serial.tools import list_ports

PORTS = [p.device for p in list_ports.comports()]
BAUDS = [115200, 9600, 57600, 38400]
DURATION = 4.0


def try_port(port: str, baud: int) -> str:
    try:
        s = serial.Serial(port, baud, timeout=0.2)
    except Exception as e:
        return f"{port}@{baud}: open failed: {e}"
    try:
        try:
            s.setDTR(False)
            s.setRTS(True)
            time.sleep(0.05)
            s.setRTS(False)
        except Exception:
            pass
        time.sleep(0.2)
        end = time.time() + DURATION
        chunks = []
        while time.time() < end:
            data = s.read(4096)
            if data:
                chunks.append(data)
        text = b"".join(chunks).decode("utf-8", errors="replace")
        if text.strip():
            return f"=== {port}@{baud} DATA ===\n{text}"
        return f"{port}@{baud}: no data"
    finally:
        s.close()


def main():
    print("ports:", PORTS)
    # Prefer non-COM1
    ordered = [p for p in PORTS if p.upper() != "COM1"] + [
        p for p in PORTS if p.upper() == "COM1"
    ]
    if not ordered:
        print("no COM ports found")
        return
    for port in ordered:
        for baud in BAUDS:
            result = try_port(port, baud)
            print(result)
            if "DATA" in result:
                return


if __name__ == "__main__":
    main()