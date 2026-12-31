#!/usr/bin/env python3
"""Put the game's exe at its fixed address, in work/rebased/.

Commandos3.exe (Pyro Studios, GOG 1.42 hotfix2 (25143), linked 2003-11-24, Visual C++ 6 with a
static CRT, incremental link) is the only module, and it stays at its linked base,
0x00400000. The step is kept (and named) as in the other projects: it is where byte
patches go, and catalog.py and run_lift.py read MODULES from here. It has relocations,
which tools/pointers.py uses to find the functions only a pointer names.

    py -3 tools/rebase.py            # game/ -> work/rebased/
"""
import hashlib
import os
import struct
import sys
import pefile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)

# module -> base. Keep in step with src/runtime/host.c.
MODULES = {
    'Commandos3.exe': 0x00400000,   # linked base: unchanged
}
# Not on Windows, which loads the game's own two files as they are: Ogg Vorbis, lifted with the game. Its structures are in
# the game's memory and made for 32 bits, so a library of the Mac's cannot stand in. Both are linked at 0x10000000 and have
# relocations; here they lie below 0x10000000, where win32hle begins to hand out memory. mac/port.c names them, ogg first.
if sys.platform != 'win32':
    MODULES.update({'ogg.dll': 0x0F000000, 'vorbis.dll': 0x0F010000})
# The exe this project was made with: the GOG release 1.42 hotfix2 (25143), game id 1207662223.
KNOWN = {'Commandos3.exe': '2694272aba34c8b3aeca4d6ed6f716a975950cf04b557cd5c185502cdb686801'}
# Byte patches applied to the images, before lifting: (module, VA, the
# original bytes, the new ones). Each is checked against the original.
PATCHES = [
    # Wide pictures (--size, host.c). The map is drawn from 64-pixel tiles in Direct3D textures, two for each place of a
    # store 1.5 times the view each way, all from one pool of 2048. 1920x1080 needs about 2500: the pool gave no more, the
    # tile kept no texture and drawing it crashed in 0x0043AB50. 16384 is enough for 3840x2048 (about 9000).
    ('Commandos3.exe', 0x0041174C, b'\x68\x00\x08\x00\x00', b'\x68\x00\x40\x00\x00'),   # push 2048 -> 16384
    # The ring of tiles asked of the thread that reads them (0x009D30B0): 1000, and 0x009D3A30 puts more in without a
    # look. A whole view is asked for at a mission's start and after a load: about 1300 at 1920x1080. If the thread did
    # not keep up, some were lost, the game waited for them for ever and showed no picture any more (0x005C3629).
    ('Commandos3.exe', 0x005602D4, b'\x68\xe8\x03\x00\x00', b'\x68\x00\x40\x00\x00'),   # push 1000 -> 16384
    # The mask that says where water is (texture 0x00BD1760): one of 1024x1024 laid over the screen from its corner, so
    # that right of x = 1024 it began again, and the sea of a harbour covered the land there. 4096x4096, and everybody
    # who counts places in it (MASK_USERS) takes 1/4096 and 4096.0 from the unused end of .rdata.
    ('Commandos3.exe', 0x0043E664, b'\x68\x00\x04\x00\x00', b'\x68\x00\x10\x00\x00'),   # push 1024 -> 4096
    ('Commandos3.exe', 0x0043E674, b'\x68\x00\x04\x00\x00', b'\x68\x00\x10\x00\x00'),
    ('Commandos3.exe', 0x00BCA4C0, bytes(8), struct.pack('<ff', 1 / 4096, 4096.0)),
    # The moving train's landscape (0x004A7DB0) and the leaves before it (0x004A7F80): strips of 1024 side by side. After
    # each one the place of the next was set to 1024, right for the second only; 800 needs no more, 1920 does. The third lay
    # on the second, and the right side of the picture kept what was there before. `mov [esp+0x24], 1024` -> `add`, moved
    # in front of the `and` / `test` before it, whose flags the next jump reads (mov leaves them alone, add does not).
    ('Commandos3.exe', 0x004A7F1E, bytes.fromhex('2501000080' 'c744242400040000'), bytes.fromhex('8144242400040000' '2501000080')),
    ('Commandos3.exe', 0x004A8123, bytes.fromhex('85c0' '8b44243c' 'c744242400040000'),
     bytes.fromhex('8144242400040000' '85c0' '8b44243c')),
]
# The operands (0x00B7C758 is 1/1024, 0x00B7C760 is 1024.0). The other two uses of 1/1024 (0x0056FC8D, 0x0056FCC9) are
# kilobytes in a debug text.
MASK_USERS = {
    (0x00B7C758, 0x00BCA4C0): (0x0041FB2F, 0x0041FB55, 0x004201A1, 0x004201BD, 0x004413D0, 0x00441423, 0x00441D08,
                               0x00441D60, 0x004A1FD8, 0x004A1FE4, 0x004A1FF0, 0x004A2005, 0x004AB536, 0x004AB551,
                               0x004AC618, 0x004AC632),
    (0x00B7C760, 0x00BCA4C4): (0x0041F875, 0x0041FDD4, 0x004AB425, 0x004AC590),
}
PATCHES += [('Commandos3.exe', at, struct.pack('<I', old), struct.pack('<I', new))
            for (old, new), users in MASK_USERS.items() for at in users]


def rebase(raw, base):
    """The file's bytes with every HIGHLOW fixup applied for `base`."""
    pe = pefile.PE(data=raw)
    data = bytearray(pe.__data__)
    delta = (base - pe.OPTIONAL_HEADER.ImageBase) & 0xFFFFFFFF
    if delta:
        if not hasattr(pe, 'DIRECTORY_ENTRY_BASERELOC'):
            sys.exit('no relocations, cannot move to 0x%08X' % base)
        for blk in pe.DIRECTORY_ENTRY_BASERELOC:
            for e in blk.entries:
                if e.type == 3:                         # IMAGE_REL_BASED_HIGHLOW
                    off = pe.get_offset_from_rva(e.rva)
                    v = int.from_bytes(data[off:off + 4], 'little')
                    data[off:off + 4] = ((v + delta) & 0xFFFFFFFF).to_bytes(4, 'little')
                elif e.type != 0:
                    sys.exit('relocation type %d not handled' % e.type)
        off = pe.OPTIONAL_HEADER.get_file_offset() + 28  # ImageBase
        data[off:off + 4] = base.to_bytes(4, 'little')
    return bytes(data)


def find(game, name):
    for f in os.listdir(game):
        if f.lower() == name.lower():
            return os.path.join(game, f)
    sys.exit('%s not found in %s' % (name, game))


def main():
    game = os.environ.get('COMM3_GAME') or os.path.join(ROOT, 'game')
    out = os.path.join(ROOT, 'work', 'rebased')
    os.makedirs(out, exist_ok=True)
    for name, base in MODULES.items():
        # An installed recomp: the original exe is kept beside it (build.ps1).
        orig = os.path.join(game, os.path.splitext(name)[0] + '.original.exe')
        src = orig if os.path.exists(orig) else find(game, name)
        raw = open(src, 'rb').read()
        digest = hashlib.sha256(raw).hexdigest()
        if KNOWN.get(name) and digest != KNOWN[name]:
            print('warning: %s is not the known GOG exe (sha256 %s); addresses may differ' % (name, digest))
        img = bytearray(rebase(raw, base))
        pe = pefile.PE(data=bytes(img))
        for mod, va, old, new in PATCHES:
            if mod != name:
                continue
            off = pe.get_offset_from_rva(va - base)
            if img[off:off + len(old)] != old:
                sys.exit('%s 0x%08X: expected %s, found %s' % (mod, va, old.hex(), img[off:off + len(old)].hex()))
            img[off:off + len(new)] = new
        open(os.path.join(out, name), 'wb').write(img)
        size = pefile.PE(data=bytes(img)).OPTIONAL_HEADER.SizeOfImage
        print('%-14s 0x%08X-0x%08X' % (name, base, base + size))


if __name__ == '__main__':
    main()
