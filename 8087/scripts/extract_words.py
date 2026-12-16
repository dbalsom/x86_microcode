#!/usr/bin/env python3
"""
Decode the 8087 die extraction's four-level ROM grid into 16-bit words.

Usage: python extract_words.py 8087_microcode_01.txt > rom_words.txt

Output: one "ADDR WORD" line per word, both uppercase hex. The image
contains 206 * 8 = 1648 words (0000h..066Fh).
"""

import argparse
from pathlib import Path

ROWS, COLS = 64, 206

# Raw cell level -> logical microinstruction bits, in hi:lo order.
# This includes the inversion between the ROM cell decode and the
# logical word convention used by the disassembly.
LEVEL_TO_PAIR = (0b11, 0b10, 0b00, 0b01)

def read_array(path):
    """Read the grid, preserving top-to-bottom and left-to-right order."""
    lines = [s.strip() for s in Path(path).read_text(encoding="utf-8-sig").splitlines()]
    lines = [s for s in lines if s]
    if len(lines) != ROWS:
        raise ValueError(f"expected {ROWS} rows, got {len(lines)}")
    
    for n, row in enumerate(lines, 1):
        if len(row) != COLS or any(c not in "0123" for c in row):
            raise ValueError(f"row {n}: expected {COLS} digits in the range 0..3")
    
    return [[int(c) for c in row] for row in lines]

def decode_words(grid):
    for address in range(COLS * 8):
        # Address 0 starts at the right edge. Each column holds 8 words.
        column = COLS - 1 - (address >> 3)
        mux = address & 7
        word = 0
        
        for pair in range(8):
            # Each group of eight rows supplies two bits. The mux order
            # reverses in alternating groups (serpentine layout).
            row = 8 * pair + (7 - mux if pair & 1 else mux)
            # Pair 0 supplies bits 1:0; pair 7 supplies bits 15:14.
            word |= LEVEL_TO_PAIR[grid[row][column]] << (2 * pair)
        yield word

def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("grid", type=Path, help="raw 64-by-206 four-level ROM grid")
    args = parser.parse_args()
    
    try:
        grid = read_array(args.grid)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    
    for address, word in enumerate(decode_words(grid)):
        print(f"{address:04X} {word:04X}")

if __name__ == "__main__":
    main()
