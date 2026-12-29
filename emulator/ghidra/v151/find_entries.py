#!/usr/bin/env python3
"""Find corroborated entry points in the raw DM5 v1.51 image."""
import argparse
from collections import Counter
from functools import lru_cache
from pathlib import Path
from struct import unpack_from

from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_THUMB
from capstone.arm import ARM_OP_IMM

BASE = 0x2ffff000  # File offset 0x1000 maps to SDRAM at 0x30000000.
BOOT = 0xa0000000
LIMIT = 0x4326e0
MAIN = 0x1000


def signed(word, bits):
    top = 1 << (bits - 1)
    return (word ^ top) - top


def find_entries(image):
    u16 = lambda p: unpack_from('<H', image, p)[0]
    u32 = lambda p: unpack_from('<I', image, p)[0]

    # Dense ARM regions have a high local proportion of AL-condition words.
    # Use this only to qualify raw call sites and candidate prologues.
    stride = 256
    al = [sum(u32(p) >> 28 == 0xe for p in range(start, start + stride, 4))
          for start in range(0, LIMIT, stride)]

    @lru_cache(maxsize=None)
    def arm_region(block):
        nearby = al[max(0, block - 1):block + 2]
        return al[block] >= 32 or sum(nearby) >= 24 * len(nearby)

    def prologue(p, thumb):
        if thumb:
            return ((u16(p) & 0xff00) == 0xb500 or
                    u16(p) == 0xe92d and u16(p + 2) & 0xc000 == 0x4000)
        word = u32(p)
        return word & 0xffffc000 == 0xe92d4000 or word == 0xe52de004

    calls = Counter()
    pointers = Counter()
    thumb = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
    thumb.detail = True
    for p in range(MAIN, LIMIT, 2):
        arm = arm_region(p // stride)
        if p % 4 == 0:
            word = u32(p)
            if BASE + MAIN <= word < BASE + LIMIT and word & 3 in (0, 1, 3):
                pointers[((word - BASE) & ~1, bool(word & 1))] += 1
            if arm and word & 0x0f000000 == 0x0b000000:
                calls[(p + 8 + signed(word & 0xffffff, 24) * 4, False)] += 1
            elif arm and word & 0xfe000000 == 0xfa000000:
                calls[(p + 8 + signed(word & 0xffffff, 24) * 4 +
                       ((word >> 23) & 2), True)] += 1
        if arm or u16(p) & 0xf800 != 0xf000 or u16(p + 2) & 0xc000 != 0xc000:
            continue
        inst = next(thumb.disasm(image[p:p + 4], p, count=1), None)
        if inst and inst.mnemonic in ('bl', 'blx') and inst.operands[0].type == ARM_OP_IMM:
            calls[(inst.operands[0].imm, inst.mnemonic == 'bl')] += 1

    for p in range(LIMIT, len(image) - 3, 4):
        word = u32(p)
        if BASE + MAIN <= word < BASE + LIMIT and word & 3 != 2:
            pointers[((word - BASE) & ~1, bool(word & 1))] += 1

    seeds = {}
    for (p, is_thumb) in calls.keys() | pointers.keys():
        if p < MAIN or p >= LIMIT or p % (2 if is_thumb else 4):
            continue
        key = p, is_thumb
        if prologue(p, is_thumb) and (calls[key] or pointers[key]):
            evidence = 'call+pointer' if calls[key] and pointers[key] else (
                'call' if calls[key] else 'pointer')
            seeds[BASE + p] = (is_thumb, evidence)

    # Unreferenced prologues immediately following a return, with a matching
    # local epilogue before the next prologue in the same mode.
    for is_thumb in (True, False):
        step = 2 if is_thumb else 4
        candidates = [p for p in range(MAIN, LIMIT, step)
                      if is_thumb != arm_region(p // stride) and prologue(p, is_thumb)]
        for i, p in enumerate(candidates[:-1]):
            if BASE + p in seeds:
                continue
            prev = u16(p - 2) if is_thumb else u32(p - 4)
            if is_thumb:
                boundary = prev == 0x4770 or prev & 0xff00 == 0xbd00
            else:
                boundary = prev == 0xe12fff1e or prev & 0xffff8000 == 0xe8bd8000
            if not boundary:
                continue
            stop = min(candidates[i + 1], p + 1024)
            if is_thumb and u16(p) != 0xe92d:
                regs = u16(p) & 0xff
                matches = any(u16(q) == (0xbd00 | regs) for q in range(p + 4, stop, 2))
            elif not is_thumb and u32(p) != 0xe52de004:
                regs = u32(p) & 0x1fff
                matches = any(u32(q) & 0x0fffffff == (0x08bd8000 | regs)
                              for q in range(p + 8, stop, 4))
            else:
                matches = False
            if matches:
                seeds[BASE + p] = (is_thumb, 'adjacent-return')
    seeds[BOOT] = (False, 'boot-entry')
    seeds[BASE + 0x10e0] = (False, 'reset-vector-target')
    for offset in (0x1004, 0x1008, 0x100c, 0x1010, 0x101c):
        target = u32(offset + 0x20)
        if BASE + MAIN <= target < BASE + LIMIT:
            seeds[target] = (False, 'exception-vector-target')
    seeds[BASE + 0x1044] = (False, 'irq-vector-target')
    return seeds


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('firmware', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    image = args.firmware.read_bytes()
    seeds = find_entries(image)
    with args.output.open('w') as output:
        print('address\tmode\tevidence', file=output)
        for address, (thumb, evidence) in sorted(seeds.items()):
            print(f'{address:08x}\t{"T" if thumb else "A"}\t{evidence}', file=output)
    print(Counter(seeds.values()))


if __name__ == '__main__':
    main()
