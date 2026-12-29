#!/usr/bin/env python3
"""Recover additional function entries in gaps of a DM5 Ghidra listing."""
import argparse
from bisect import bisect_right
import csv
import gzip
from pathlib import Path
from struct import iter_unpack, unpack_from

from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_THUMB
from capstone.arm import ARM_GRP_JUMP, ARM_OP_IMM

from find_entries import BASE, LIMIT, MAIN


def load_listing(path):
    occupied = []
    known = set()
    with gzip.open(path, 'rt') as source:
        for row in csv.DictReader(source, delimiter='\t'):
            start = int(row['file_offset'], 16)
            if row['function'] and MAIN <= start < LIMIT:
                occupied.append((start, start + int(row['length'])))
                known.add((int(row['function'], 16) - BASE, row['mode'] == 'T'))
    return occupied, known


def prologue(image, pos, thumb):
    if thumb:
        a, b = unpack_from('<HH', image, pos)
        return a & 0xff00 == 0xb500 or (a == 0xe92d and b & 0xc000 == 0x4000)
    word, = unpack_from('<I', image, pos)
    return word & 0xffffc000 == 0xe92d4000 or word == 0xe52de004


def local_flow(image, start, end, engine, known, check_frame):
    def registers(instruction):
        return set(instruction.op_str.split('{', 1)[-1].rstrip('}').split(', '))

    first = next(engine.disasm(image[start:start + 4], start, count=1), None)
    if not first:
        return False
    saved = registers(first) - {'lr'}

    pending = [start]
    visited = set()
    returned = False
    while pending and len(visited) < 512:
        pos = pending.pop()
        if pos in visited:
            continue
        if pos < start or pos >= end:
            return False
        inst = next(engine.disasm(image[pos:pos + 4], pos, count=1), None)
        if not inst or pos + inst.size > end:
            return False
        name = inst.mnemonic
        operands = inst.op_str
        if name in ('udf', 'bkpt') or name.startswith(('svc', 'hvc', 'smc', 'it')):
            return False
        visited.add(pos)
        if (name == 'bx' and operands == 'lr') or (
                ('pop' in name or name.startswith('ldm')) and 'pc' in operands):
            if not check_frame or ('pc' in operands and saved == registers(inst) - {'pc'}):
                returned = True
            continue
        if name.startswith('bx') or (operands.startswith('pc,') and not name.startswith('cmp')):
            return False
        if name not in ('bl', 'blx') and inst.group(ARM_GRP_JUMP):
            if not inst.operands or inst.operands[-1].type != ARM_OP_IMM:
                return False
            target = inst.operands[-1].imm
            if target in known and target != start and name in ('b', 'b.w'):
                if not check_frame:
                    returned = True
                continue
            pending.append(target)
            if name in ('b', 'b.w'):
                continue
        pending.append(pos + inst.size)
    return not pending and returned


def recover(image, occupied, known):
    starts = [x for x, _ in occupied]
    known_offsets = {p for p, _ in known}
    arm = Cs(CS_ARCH_ARM, CS_MODE_ARM)
    thumb = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
    for engine in (arm, thumb):
        engine.detail = True

    def gap_end(pos):
        i = bisect_right(starts, pos)
        if i and pos < occupied[i - 1][1]:
            return pos
        return starts[i] if i < len(starts) else LIMIT

    # A pointer run must contain two already recovered entries with the right
    # mode. A remaining target still has to pass the bounded flow check.
    candidates = {}
    run = []

    def add_run():
        if len(set(run) & known) < 2:
            return
        for target, mode in run:
            if gap_end(target) > target:
                candidates[(target, mode)] = 'verified-pointer-run'

    for (word,) in iter_unpack('<I', image[MAIN:len(image) & ~3]):
        offset = (word & ~1) - BASE
        if MAIN <= offset < LIMIT and (word & 1 or offset % 4 == 0):
            run.append((offset, bool(word & 1)))
        else:
            add_run()
            run.clear()
    add_run()

    # Match a normal stack frame entirely inside the gap. Accept only routines
    # with a reachable return or a tail branch to a known function.
    for i, (_, previous_end) in enumerate(occupied[:-1]):
        end = occupied[i + 1][0]
        if end - previous_end < 6:
            continue
        for pos in range(previous_end, end - 4, 2):
            if pos % 4 == 0 and prologue(image, pos, False):
                candidates.setdefault((pos, False), 'gap-arm-stack-frame')
            if prologue(image, pos, True):
                candidates.setdefault((pos, True), 'gap-thumb-stack-frame')

    recovered = {}
    for (pos, is_thumb), reason in sorted(candidates.items()):
        end = min(gap_end(pos), pos + 4096)
        if end <= pos:
            continue
        if local_flow(image, pos, end, thumb if is_thumb else arm, known_offsets,
                      check_frame=reason != 'verified-pointer-run'):
            recovered[pos] = (is_thumb, reason)
    return recovered


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('firmware', type=Path)
    parser.add_argument('ranges', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    occupied, known = load_listing(args.ranges)
    entries = recover(args.firmware.read_bytes(), occupied, known)
    with args.output.open('w') as output:
        print('address\tmode\tevidence', file=output)
        for address, (thumb, evidence) in entries.items():
            print(f'{BASE + address:08x}\t{"T" if thumb else "A"}\t{evidence}', file=output)
    print(f'{len(entries)} gap and pointer candidates')


if __name__ == '__main__':
    main()
