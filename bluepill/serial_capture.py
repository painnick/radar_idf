"""Capture serial log after optional DTR/RTS toggle."""
import sys
import time

import serial

PORT = sys.argv[1] if len(sys.argv) > 1 else "COM25"
DURATION_S = float(sys.argv[2]) if len(sys.argv) > 2 else 15.0
BAUD = int(sys.argv[3]) if len(sys.argv) > 3 else 115200


def main():
    s = serial.Serial(PORT, BAUD, timeout=0.2)
    # Pulse NRST-ish if wired through ST-Link VCP control lines
    try:
        s.setDTR(False)
        s.setRTS(True)
        time.sleep(0.05)
        s.setRTS(False)
    except Exception:
        pass
    time.sleep(0.1)
    end = time.time() + DURATION_S
    chunks = []
    while time.time() < end:
        data = s.read(4096)
        if data:
            chunks.append(data.decode("utf-8", errors="replace"))
    s.close()
    text = "".join(chunks)
    sys.stdout.write(text if text else "(no serial data received)\n")


if __name__ == "__main__":
    main()