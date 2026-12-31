#!/usr/bin/env python3
"""msb.py IN OUT: the game's lightly scrambled text files (.MSB, .CFG) as plain text, or back again.

One byte in 16 is XORed with a key that depends on its place only, so the same step does both ways.
Block n (the byte at 16 * n): high half n mod 16; low half (n + 2) mod 14, plus one from 7 on.
"""
import sys


def key(n):
    v = (n + 2) % 14
    return (n & 15) << 4 | (v if v < 7 else v + 1)


def swap(b):
    b = bytearray(b)
    for i in range(0, len(b), 16):
        b[i] ^= key(i // 16)
    return bytes(b)


if __name__ == '__main__':
    open(sys.argv[2], 'wb').write(swap(open(sys.argv[1], 'rb').read()))
