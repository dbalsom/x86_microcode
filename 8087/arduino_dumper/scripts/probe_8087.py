"""
Dump the 8087 microcode.

Requires ArduinoX86 808x v1.1 shield with the CPU socket EMPTY and an 8087 v1.1
shield stacked on top 

Build giga_r1_m7_8087_probe, then:
    python scripts/probe_8087.py --port COM18 --output capture --sweep

Each RUN8087 command runs locally under continuous clock. RESET is active
high, QS0 is D9, QS1 is D8 and the data pins only have weak bias resistors.
"""
import argparse
import csv
import hashlib
from pathlib import Path
import struct

import serial

KEY = 0b100101
PREDICTION = 0b011010
PERIOD = 2048
ROM_WORDS = 1648
PASSES = 3

def capture(port, pattern, start, release, count, bias, phase=0, tail=1, bhe=0):
    # QS1 low, no simulated fetches. Repeat the final QS level in the
    # firmware's programmable 16-clock suffix and for all later clocks.
    suffix = tail * 0x55555555
    request = f"RUN8087 {pattern} 0 {start} {count} {bias} {bhe} {tail} 0 {suffix} {phase} {release}\n"

    # The original 8087 specifies 200..500 ns per clock. Retry a whole burst
    for attempt in range(5):
        port.write(request.encode("ascii"))
        header = port.readline().split()
    
        if header != [b"DATA", str(count).encode(), b"480000000"]:
            raise RuntimeError(f"Unexpected reply {header!r}")
    
        packet = port.read(count * 8)
    
        if len(packet) != count * 8 or port.readline().strip() != b"END":
            raise RuntimeError("Incomplete capture")
    
        ticks, pins = zip(*struct.iter_unpack("<II", packet))
        periods = [b - a for a, b in zip(ticks, ticks[1:])]
    
        if min(periods) >= 96 and max(periods) <= 240:
            break
    else:
        raise RuntimeError("Clock period outside 200..500 ns on five captures")
    
    for clock, value in enumerate(pins):
        if clock < start:
            qs = 0
        elif clock < start + 6:
            qs = (pattern >> (start + 5 - clock)) & 1
        else:
            qs = tail
        if (value >> 24) & 3 != qs or (value >> 28) & 1 != (clock < release):
            raise RuntimeError(f"QS or RESET readback mismatch on clock {clock}")
    
    return ticks, pins, [value & 0xFFFF for value in pins], min(periods), max(periods), attempt

def dump(port):
    """Require bit-identical passes, both sampling phases and opposite pull directions."""
    image = None
    checks = []
    for i, start in enumerate((4, 8, 12, 16, 24, 32, 48, 64)):
        for phase in (0, 1):
            bias = (0, 0xFFFF, 0xAAAA, 0x5555)[i % 4]
            bhe = i // 4
            # Sample AD either after CLK fell or in the next high phase.
            first = start + 8 + phase
            release = first + PASSES * PERIOD + 8
            ticks, pins, data, shortest, longest, retries = capture(
                port, KEY, start, release, release + 40, bias, phase, bhe=bhe
            )

            if image is None:
                image = data[first:first + PERIOD]
                if len(set(image)) < 2 or image[ROM_WORDS:] != [0xFFFF] * (PERIOD - ROM_WORDS):
                    raise RuntimeError("Missing stream or unexpected ROM boundary")
                trace = list(zip(ticks, pins))
            
            for index in range(PASSES):
                offset = first + PERIOD * index
                if data[offset:offset + PERIOD] != image:
                    raise RuntimeError(f"Stream changed at start {start}, phase {phase}, pass {index}")
            
            checks.append((start, release, phase, f"{bias:04X}", bhe, first, PASSES,
                           shortest, longest, retries, f"{image[708]:04X}"))
    
    return image, trace, checks

def sweep(port, image):
    """Compare identical electrical patterns on either side of RESET release."""
    release = 64
    
    # All six-bit patterns, with both trailing levels and both reset states.
    trials = {(q, start, tail) for q in range(64) for start in (8, 128) for tail in (0, 1)}
    starts = list(range(129)) + [release + n for n in (128, 256, 512, 1024, 2048, 4096)]
    trials.update((q, start, 1) for q in (KEY, PREDICTION) for start in starts)
    rows = []
    
    for pattern, start, tail in sorted(trials):
        count = max(start, release) + 96
    
        for bias in (0, 0xFFFF):
            _, _, data, shortest, longest, retries = capture(port, pattern, start, release, count, bias, tail=tail)
            # Ignore the initial stale bus value, which can precede address zero.
            first = next((i for i in range(start, count - 7) if data[i:i+8] == image[:8]), None)
            active = sum(word != bias for word in data[start + 5:])
            rows.append((f"{pattern:06b}", tail, start, start - release, f"{bias:04X}",
                         first, active, shortest, longest, retries))
    
    return rows

def write_csv(path, fields, rows):
    with path.open("w", newline="", encoding="ascii") as stream:
        writer = csv.writer(stream)
        writer.writerow(fields.split())
        writer.writerows(rows)

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("--output", type=Path, required=True, help="New capture directory")
    parser.add_argument("--sweep", action="store_true", help="Also compare patterns and reset offsets")
    args = parser.parse_args()
    
    if args.output.exists():
        parser.error("Choose a new directory to preserve previous captures")
    
    with serial.Serial(args.port, 115200, timeout=4, write_timeout=2) as port:
        port.write(b"ID\n")
        if port.readline().strip() != b"GIGA-8087-QS 3":
            raise RuntimeError("Expected the Giga standalone 8087 probe")
        image, trace, checks = dump(port)
        sweep_rows = sweep(port, image) if args.sweep else []

    args.output.mkdir(parents=True)
    binary = struct.pack(f"<{PERIOD}H", *image)
    (args.output / "bus-period.bin").write_bytes(binary)
    rom = binary[:2 * ROM_WORDS]
    (args.output / "8087.bin").write_bytes(rom)
    (args.output / "8087.txt").write_text(
        "".join(f"{address:04X}  {word:04X}\n" for address, word in enumerate(image[:ROM_WORDS])),
        encoding="ascii",
    )

    write_csv(args.output / "verification.csv",
              "start release sample_high bias_hex bhe first_word_clock passes min_ticks max_ticks retries word_02C4",
              checks)
    
    write_csv(args.output / "capture.csv", "clock ticks reset qs0 qs1 busy rqgt_n bhe status ad_hex pins_hex",
              ((i, tick, p >> 28 & 1, p >> 24 & 1, p >> 25 & 1, p >> 26 & 1, p >> 27 & 1,
                p >> 23 & 1, p >> 20 & 7, f"{p & 0xffff:04X}", f"{p:08X}")
               for i, (tick, p) in enumerate(trace)))
    
    if sweep_rows:
        write_csv(args.output / "sweep.csv",
                  "qs0 tail start offset_from_release bias_hex first_8_word_match nonbias_samples min_ticks max_ticks retries",
                  sweep_rows)
    
    print(f"Verified {PASSES * len(checks)} passes. ROM SHA-256 {hashlib.sha256(rom).hexdigest()}")
    print(f"Output {args.output.resolve()}")

if __name__ == "__main__":
    main()
