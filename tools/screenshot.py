#!/usr/bin/env python3
"""Take a screenshot of the player over its USB serial console.

    tools/screenshot.py [-p /dev/ttyACM0] [-o screenshot.png]

Sends "screenshot", collects the SHOT: lines (other console output is
ignored), checks the CRC, inflates the zlib data and writes a PNG.
Needs pyserial (ESP-IDF's Python has it). The board is not reset: DTR and RTS are left as
the port opens them (both high); dropping one of them first is the USB
Serial/JTAG's reset.
"""
import argparse
import base64
import struct
import sys
import time
import zlib

import serial


def rgb565le_to_rgb(raw):
    out = bytearray(len(raw) // 2 * 3)
    o = 0
    for i in range(0, len(raw), 2):
        v = raw[i] | (raw[i + 1] << 8)
        r, g, b = (v >> 11) & 31, (v >> 5) & 63, v & 31
        out[o] = (r << 3) | (r >> 2)
        out[o + 1] = (g << 2) | (g >> 4)
        out[o + 2] = (b << 3) | (b >> 2)
        o += 3
    return bytes(out)


def write_png(path, w, h, rgb):
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    rows = b"".join(b"\0" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


class TransferError(Exception):
    pass


def fetch(port, timeout):
    """One screenshot: (width, height, RGB565LE bytes)."""
    port.reset_input_buffer()
    port.write(b"screenshot\n")
    header, chunks = None, []
    deadline = time.time() + timeout
    buf = b""
    done = False
    while time.time() < deadline and not done:
        buf += port.read(65536)
        *lines, buf = buf.split(b"\n")
        for ln in lines:
            ln = ln.strip()
            if ln.startswith(b"SHOT-BEGIN"):
                header, chunks = ln.split()[1:], []
            elif ln.startswith(b"SHOT:") and header:
                chunks.append(ln[5:])
            elif ln.startswith(b"SHOT-ERROR"):
                raise TransferError(ln.decode(errors="replace"))
            elif ln.startswith(b"SHOT-END") and header:
                done = True
    if not header:
        raise TransferError("no screenshot received (does the firmware have serial commands?)")
    if not done:
        raise TransferError("timed out")
    w, h, fmt, comp, raw_len, z_len, crc = header
    w, h, raw_len, z_len, crc = int(w), int(h), int(raw_len), int(z_len), int(crc, 16)
    try:
        data = base64.b64decode(b"".join(chunks), validate=True)
    except ValueError as e:
        raise TransferError(f"bad base64: {e}")
    if len(data) != z_len or zlib.crc32(data) != crc:
        raise TransferError(f"corrupt: {len(data)}/{z_len} bytes, crc {zlib.crc32(data):08x}/{crc:08x}")
    raw = zlib.decompress(data)
    if len(raw) != raw_len or fmt != b"rgb565le":
        raise TransferError("unexpected image data")
    return w, h, raw


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("-p", "--port", default="/dev/ttyACM0")
    ap.add_argument("-o", "--output", default="screenshot.png")
    ap.add_argument("-t", "--timeout", type=float, default=30.0)
    args = ap.parse_args()

    port = serial.Serial(args.port, 115200, timeout=0.5)
    for attempt in range(3):
        try:
            w, h, raw = fetch(port, args.timeout)
            break
        except TransferError as e:
            print(f"attempt {attempt + 1}: {e}", file=sys.stderr)
    else:
        port.close()
        sys.exit("giving up")
    port.close()
    write_png(args.output, w, h, rgb565le_to_rgb(raw))
    print(f"{args.output}: {w}x{h}")


if __name__ == "__main__":
    main()
