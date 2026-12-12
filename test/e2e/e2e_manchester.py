#!/usr/bin/env python3
"""End-to-end Manchester test: SCPI frequency in -> DATA waveform captured by a
second Pico -> decoded and compared. `--selftest` checks the decoder offline.

  python test/e2e/e2e_manchester.py --dut /dev/ttyUSB0 --cap /dev/ttyACM0
"""
import argparse
import sys
import time

SPS = 8  # samples per 0.5 us cell at 16 MHz
CAP_BYTES = 256


def encode(freq10k):
    """Reference encoder, written from the spec comment, not from main.cpp."""
    bits = [(freq10k >> (15 - i)) & 1 for i in range(16)]
    bits.append(1 if sum(bits) % 2 == 0 else 0)  # even parity -> bit set
    cells = [1, 1, 1, 0, 0, 0]
    for b in bits:
        cells += [1, 0] if b else [0, 1]
    return cells


def samples_from_cells(cells, lead=20, tail=200):
    return [0] * lead + [c for c in cells for _ in range(SPS)] + [0] * tail


def runs_to_cells(samples):
    """Run-length encode, then express each run in cells (T from sync high run)."""
    runs, last = [], samples[0]
    n = 0
    for s in samples:
        if s == last:
            n += 1
        else:
            runs.append((last, n))
            last, n = s, 1
    runs.append((last, n))
    t = None
    cells = []
    for lvl, n in runs:
        if t is None:
            if lvl != 1:
                continue
            t = n / 3  # sync is 3 cells high
        cells += [lvl] * max(1, round(n / t))
    return cells


def decode(samples):
    """Return list of (freq10k, error) per frame found; error is None if valid."""
    cells = runs_to_cells(samples)
    frames, i = [], 0
    while i + 40 <= len(cells):
        if cells[i:i + 6] != [1, 1, 1, 0, 0, 0]:
            i += 1
            continue
        pairs = [tuple(cells[i + 6 + 2 * k:i + 8 + 2 * k]) for k in range(17)]
        i += 40
        if any(p not in ((1, 0), (0, 1)) for p in pairs):
            frames.append((None, "bad Manchester pair"))
            continue
        bits = [1 if p == (1, 0) else 0 for p in pairs]
        f = int("".join(map(str, bits[:16])), 2)
        if bits[16] != (1 if sum(bits[:16]) % 2 == 0 else 0):
            frames.append((f, "parity"))
        else:
            frames.append((f, None))
    return frames


def selftest():
    for f in (3000, 3001, 12345, 32768, 51200, 65535):
        got = decode(samples_from_cells(encode(f) + [0] * 9 + encode(f)))
        assert got == [(f, None), (f, None)], (f, got)
    assert decode(samples_from_cells(encode(3000))[:60]) == []  # truncated frame
    print("selftest ok")


def capture(cap, dut, cmd):
    cap.reset_input_buffer()
    cap.write(b"A")
    assert cap.readline() == b"R\n", "capture Pico did not arm"
    dut.write(cmd.encode() + b"\n")
    raw = cap.read(CAP_BYTES)
    if len(raw) < CAP_BYTES:
        return None
    return [(raw[i // 8] >> (i % 8)) & 1 for i in range(CAP_BYTES * 8)]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dut")
    ap.add_argument("--cap")
    ap.add_argument("--invert", action="store_true", help="signal idles high / sync is low")
    ap.add_argument("--selftest", action="store_true")
    ap.add_argument("--step", type=int, default=997, help="sweep step in 10 kHz units")
    a = ap.parse_args()
    if a.selftest:
        return selftest()

    import serial
    dut = serial.Serial(a.dut, 115200, timeout=1)
    cap = serial.Serial(a.cap, 115200, timeout=1)
    cap.write(b"I" if a.invert else b"N")
    dut.write(b"INIT\n")
    time.sleep(0.2)
    # Range ends, every bit boundary, then a coarse sweep.
    freqs = {3000, 3001, 51200, 51199}
    freqs |= {1 << k for k in range(12, 16) if 3000 <= 1 << k <= 51200}
    freqs |= {(1 << k) - 1 for k in range(12, 16)}
    freqs |= set(range(3000, 51201, a.step))
    fails = 0
    for f in sorted(freqs):
        s = capture(cap, dut, f"SOUR:FREQ:CW {f / 100:.2f}MHz")
        got = decode(s) if s else []
        ok = len(got) == 2 and got[0] == got[1] == (f, None)
        if not ok:
            fails += 1
            print(f"FAIL {f / 100:.2f} MHz (want {f}): {got or 'no capture'}")
    print(f"{len(freqs) - fails}/{len(freqs)} passed")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
