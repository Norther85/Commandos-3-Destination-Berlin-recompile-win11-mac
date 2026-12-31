#!/usr/bin/env python3
"""List or read the game's archives (DATA.PCK, Data2.PCK, Data3.pck).

A folder is a run of 48-byte entries: name (36), type (0 file, 1 folder, 255 the end),
size, offset. The same as in Commandos 2.

    py -3 tools/pck.py list [TEXT]          # every file, or those with TEXT in the path
    py -3 tools/pck.py get PATH OUT         # one file (keep it out of git: work/)
"""
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
GAME = os.environ.get('COMM3_GAME') or os.path.join(os.path.dirname(HERE), 'game')


def walk(f, at, path, depth=0):
    """Every file from the entry at `at` on. Gives back where the folder's list ended: a subfolder's
    entries stand right behind its own, and the folder goes on after their end mark."""
    while depth < 16:
        f.seek(at)
        e = f.read(48)
        if len(e) < 48:
            return at
        name, kind, size, off = struct.unpack('<36sIII', e)
        kind &= 0xFF
        at += 48
        if kind == 0xFF:
            return at
        name = name.split(b'\0')[0].decode('latin-1')
        if kind == 1:
            end = yield from walk(f, off, path + name + '\\', depth + 1)
            at = max(at, end) if off == at else at
        elif kind == 0:
            yield path + name, off, size
        elif depth == 0:                                  # the top has no end mark of its own
            return at
        else:
            raise SystemExit('entry of type %d at 0x%X' % (kind, at - 48))
    return at


def main():
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    for pck in ('DATA.PCK', 'Data2.PCK', 'Data3.pck'):
        with open(os.path.join(GAME, pck), 'rb') as f:
            for name, off, size in list(walk(f, 0, '')):
                if sys.argv[1] == 'list':
                    if len(sys.argv) < 3 or sys.argv[2].lower() in name.lower():
                        print('%-10s %10d  %s' % (pck, size, name))
                elif name.lower() == sys.argv[2].lower():
                    f.seek(off)
                    open(sys.argv[3], 'wb').write(f.read(size))
                    print(pck, name, size)


if __name__ == '__main__':
    main()
