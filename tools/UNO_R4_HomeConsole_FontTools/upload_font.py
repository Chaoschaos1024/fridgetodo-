#!/usr/bin/env python3
"""Upload font_gb2312_12x12.bin to FontBurner_24LC512 over USB serial."""
import argparse
import sys
import time
from pathlib import Path

import serial

FONT_SIZE = 87 * 94 * 24
BLOCK = 128
ACK = b"\x06"


def read_line(ser, timeout=10):
    ser.timeout = timeout
    line = ser.readline()
    return line.decode("ascii", errors="replace").strip()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("port", help="Serial port, e.g. COM8")
    ap.add_argument("font", nargs="?", default="font_gb2312_12x12.bin")
    ap.add_argument("--baud", type=int, default=115200)
    args = ap.parse_args()

    data = Path(args.font).read_bytes()
    if len(data) != FONT_SIZE:
        raise SystemExit(f"Font binary must be exactly {FONT_SIZE} bytes; got {len(data)}")

    with serial.Serial(args.port, args.baud, timeout=15, write_timeout=15) as ser:
        time.sleep(2.0)  # UNO R4 resets when the serial port opens
        ser.reset_input_buffer()
        ser.write(b"BEGIN\n")
        ser.flush()
        line = read_line(ser, 20)
        while line and line != "READY":
            print(line)
            line = read_line(ser, 10)
        if line != "READY":
            raise SystemExit("Device did not reply READY. Check burner sketch and serial port.")

        total = len(data)
        sent = 0
        while sent < total:
            block = data[sent:sent + BLOCK]
            header = bytes((len(block) & 0xFF, (len(block) >> 8) & 0xFF))
            ser.write(header + block)
            ser.flush()
            reply = ser.read(1)
            if reply != ACK:
                raise SystemExit(f"EEPROM write failed or ACK timeout at offset {sent}: {reply!r}")
            sent += len(block)
            if sent == total or sent % 8192 < BLOCK:
                print(f"{sent:6d}/{total} bytes ({sent * 100 / total:5.1f}%)")

        line = read_line(ser, 30)
        if line != "DONE":
            raise SystemExit(f"Burn did not finish cleanly: {line!r}")
        print("Font programming complete. Marker FNT12X12 written.")


if __name__ == "__main__":
    main()
