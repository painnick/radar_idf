"""Capture ESP32 serial log after RTS reset."""
import sys
import time

import serial

PORT = sys.argv[1] if len(sys.argv) > 1 else "COM24"
DURATION_S = float(sys.argv[2]) if len(sys.argv) > 2 else 18.0
BAUD = 115200


def main():
    s = serial.Serial(PORT, BAUD, timeout=0.2)
    s.setDTR(False)
    s.setRTS(True)
    time.sleep(0.05)
    s.setRTS(False)
    time.sleep(0.05)
    end = time.time() + DURATION_S
    chunks = []
    while time.time() < end:
        data = s.read(4096)
        if data:
            chunks.append(data.decode("utf-8", errors="replace"))
    s.close()
    sys.stdout.write("".join(chunks))


if __name__ == "__main__":
    main()