#!/usr/bin/env python3
"""prof_to_sample.py ELF OUT.prof LOG [LOG ...]: convert CS_PROF=1 logs into a Clang Sample PGO profile.

Reads the "S <hex_offset> <count>" PC samples from one or more CS_PROF=1 logs, maps each offset
through llvm-symbolizer against the matching crimsonskies.elf, and writes an extbinary sample
profile usable with:
    SAMPLE_PROF=OUT.prof ./switch/build.sh
"""
import collections
import json
import os
import subprocess
import sys
import tempfile


def parse_logs(paths):
    samples = collections.Counter()
    total = 0
    for path in paths:
        with open(path, errors='replace') as f:
            for line in f:
                if 'profdata: ' not in line:
                    continue
                parts = line.split('profdata: ', 1)[1].split()
                if not parts or parts[0] == 'C':
                    continue
                for i in range(0, len(parts) - 2, 3):
                    k, a, b = parts[i:i + 3]
                    if k == 'T':
                        total += int(b)
                    elif k == 'S':
                        off = int(a, 16)
                        if off != 0xFFFFFFFF:
                            samples[off] += int(b)
    return samples, total


def symbolize(elf, offsets):
    cmd = ['llvm-symbolizer', '--output-style=JSON', '--no-demangle', '--inlining=false', '-e', elf]
    stdin_data = '\n'.join(f'0x{off:x}' for off in offsets) + '\n'
    res = subprocess.run(cmd, input=stdin_data, capture_output=True, text=True, check=True)
    result = {}
    for line in res.stdout.splitlines():
        line = line.strip()
        if not line:
            continue
        entry = json.loads(line)
        if isinstance(entry, list):
            items = entry
        else:
            items = [entry]
        for item in items:
            addr = int(item['Address'], 16)
            syms = item.get('Symbol') or []
            if syms:
                result[addr] = syms[0]
    return result


def main():
    if len(sys.argv) < 4:
        sys.exit('usage: prof_to_sample.py ELF OUT.prof LOG [LOG ...]')
    elf, out_path, logs = sys.argv[1], sys.argv[2], sys.argv[3:]
    samples, total = parse_logs(logs)
    if not samples:
        sys.exit('no PC samples ("S ...") found in ' + ', '.join(logs))

    offsets = sorted(samples.keys())
    sym_map = symbolize(elf, offsets)

    # Group samples by mangled function name -> (line_offset, discriminator) -> count
    funcs = collections.defaultdict(collections.Counter)
    mapped = 0
    for off, count in samples.items():
        sym = sym_map.get(off)
        if not sym:
            continue
        fn = sym.get('FunctionName') or ''
        line = int(sym.get('Line') or 0)
        start = int(sym.get('StartLine') or 0)
        disc = int(sym.get('Discriminator') or 0)
        if not fn or fn == '??' or line <= 0 or start <= 0:
            continue
        rel = max(0, line - start)
        funcs[fn][(rel, disc)] += count
        mapped += count

    if not funcs:
        sys.exit('no samples could be mapped to DWARF functions in ' + elf)

    lines = []
    for fn, loc_counts in sorted(funcs.items(), key=lambda kv: -sum(kv[1].values())):
        fn_total = sum(loc_counts.values())
        # Head sample count: samples on the entry line, or at least 1 so LLVM treats the function as hot
        head = loc_counts.get((0, 0), 0) or max(1, fn_total // max(1, len(loc_counts)))
        lines.append(f'{fn}:{fn_total}:{head}')
        for (rel, disc), count in sorted(loc_counts.items()):
            loc = f'{rel}.{disc}' if disc else f'{rel}'
            lines.append(f' {loc}: {count}')
    text = '\n'.join(lines) + '\n'

    if out_path.endswith('.txt') or out_path.endswith('.afdo'):
        with open(out_path, 'w') as f:
            f.write(text)
    else:
        with tempfile.NamedTemporaryFile('w', suffix='.afdo', delete=False) as tmp:
            tmp.write(text)
            tmp_path = tmp.name
        try:
            subprocess.run(
                ['llvm-profdata', 'merge', '--sample', '--extbinary', '-o', out_path, tmp_path],
                check=True,
            )
        finally:
            os.unlink(tmp_path)

    print(f'wrote {out_path}: {len(funcs)} functions, {mapped}/{total or mapped} samples mapped')


if __name__ == '__main__':
    main()
