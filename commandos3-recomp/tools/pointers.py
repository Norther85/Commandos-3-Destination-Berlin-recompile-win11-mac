#!/usr/bin/env python3
"""Functions that only a pointer names, from the relocation table.

Borland C++ 4.5 puts texts between its functions, so a sweep of the code loses its place after
one, and a callback or a virtual method that nothing calls by address is not found. Every pointer
in these programs has a relocation, which makes the search exact:
  starts(image)   targets that begin with `push ebp; mov ebp, esp`: seeds for the catalog;
  others(image)   the remaining targets a pointer in the data names, or a single one in the code
                  (`push offset f`). A run of pointers in the code is a switch's table, whose arms
                  the lifter follows by itself. run_lift.py gives these an entry of their own.
"""
import pefile


def targets(path):
    pe = pefile.PE(path)
    base = pe.OPTIONAL_HEADER.ImageBase
    s = pe.sections[0]
    cs, ce = base + s.VirtualAddress, base + s.VirtualAddress + s.Misc_VirtualSize
    img = pe.get_memory_mapped_image()
    at = {}
    for blk in getattr(pe, 'DIRECTORY_ENTRY_BASERELOC', []):
        for e in blk.entries:
            if e.type == 3:
                v = int.from_bytes(img[e.rva:e.rva + 4], 'little')
                if cs <= v < ce:
                    at[base + e.rva] = v
    start, other = set(), set()
    for site, v in at.items():
        if img[v - base:v - base + 3] == b'\x55\x8b\xec':
            start.add(v)
        elif not cs <= site < ce or (site - 4 not in at and site + 4 not in at):
            other.add(v)
    return sorted(start), sorted(other - start)


def starts(path):
    return targets(path)[0]


def others(path):
    return targets(path)[1]


def lone(path, have):
    """Functions the catalog has not found though a pointer names them: a virtual method in a class's
    table (0x00498B80, without which the stack was lost and the game stopped at its fonts), or a
    callback handed over in the code (`push offset f`, `mov .., offset f`). Every pointer has a
    relocation, so none is missed; what is no function is left out: jump tables, constants in the code."""
    import capstone
    pe = pefile.PE(path)
    base = pe.OPTIONAL_HEADER.ImageBase
    s = pe.sections[0]
    cs, ce = base + s.VirtualAddress, base + s.VirtualAddress + s.Misc_VirtualSize
    img = pe.get_memory_mapped_image()
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
    relocs = {base + e.rva for blk in getattr(pe, 'DIRECTORY_ENTRY_BASERELOC', []) for e in blk.entries if e.type == 3}
    out = set()
    for site in relocs:
        v = int.from_bytes(img[site - base:site - base + 4], 'little')
        if not cs <= v < ce or v in have or v in out or v in relocs:      # a pointer there: a table
            continue
        o, k = v - base, site - base
        if cs <= site < ce and not (img[k - 1] == 0x68 or 0xB8 <= img[k - 1] <= 0xBF or 0xC7 in img[k - 6:k - 1]):
            continue
        if not (img[o - 1] in (0x90, 0xCC, 0xC3) or img[o - 3] == 0xC2 or img[o - 5] == 0xE9 or img[o - 2] == 0xEB):
            continue
        for i in md.disasm(bytes(img[o:o + 6000]), v):
            if any(a in relocs for a in range(i.address - 3, i.address)):  # it cuts through a pointer: no code
                break
            if i.mnemonic in ('ret', 'jmp'):
                out.add(v)
                break
    return sorted(out)


if __name__ == '__main__':
    import os
    from rebase import MODULES, ROOT
    for n in MODULES:
        a, b = targets(os.path.join(ROOT, 'work', 'rebased', n))
        print('%-12s %d functions, %d other pointed-to places' % (n, len(a), len(b)))
