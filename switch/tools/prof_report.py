#!/usr/bin/env python3
"""prof_report.py LOG crimsonskies.elf [top]: the console profiler's samples (CS_PROF=1) by function.

The log's "profdata:" lines: "T thread samples", then "S offset count" (the sampled instruction) and "I offset count"
(a call on the stack), offsets from the module's start, and "C count addresses" (the most sampled call chains). Functions come from nm of the same build's ELF. Every table in
the log is summed."""
import bisect, collections, os, subprocess, sys

log, elf = sys.argv[1], sys.argv[2]
top = int(sys.argv[3]) if len(sys.argv) > 3 else 40
nm = os.path.join(os.environ.get('DEVKITPRO', '/opt/devkitpro'), 'devkitA64/bin/aarch64-none-elf-nm')
out = subprocess.run([nm, '-n', '-C', '--defined-only', elf], capture_output=True, text=True, check=True).stdout
starts, names = [], []
for line in out.splitlines():
    p = line.split(' ', 2)
    if len(p) == 3 and p[1] in 'TtWw':
        a = int(p[0], 16)
        if starts and starts[-1] == a:
            if len(p[2]) < len(names[-1]):
                names[-1] = p[2]
            continue
        starts.append(a)
        names.append(p[2])


def name(off):
    if off == 0xFFFFFFFF:
        return '(outside the module: svc, kernel)'
    i = bisect.bisect_right(starts, off) - 1
    return names[i] if i >= 0 else '?'


self_, incl, chains, samples = collections.Counter(), collections.Counter(), collections.Counter(), 0
waits = collections.defaultdict(collections.Counter)  # a kernel wait or lock call: by the first caller of the port's or game's code
OWN = ('gpu::', 'd3d::', 'kernel::', 'audio::', 'mem::', 'platform::', 'sub_', 'hle_', '__imp__sub_', 'x86_')
for line in open(log, errors='replace'):
    if 'profdata: ' not in line:
        continue
    parts = line.split('profdata: ', 1)[1].split()
    if parts and parts[0] == 'C':  # C count pc caller caller ...: a call chain
        names_ = [name(int(a, 16)) for a in parts[2:]]
        if names_[0].startswith('svc'):
            own = next((n for n in names_[1:] if n.replace('(anonymous namespace)::', '').startswith(OWN)), '(none found)')
            waits[names_[0]][own.replace('(anonymous namespace)::', '').split('(')[0]] += int(parts[1])
        chains[' < '.join(n.replace('(anonymous namespace)::', '').split('(')[0][:60] for n in names_ if n != '(outside the module: svc, kernel)')] += int(parts[1])
        continue
    for i in range(0, len(parts) - 2, 3):
        k, a, b = parts[i:i + 3]
        if k == 'T':
            samples += int(b)
        elif k == 'S':
            self_[name(int(a, 16))] += int(b)
        elif k == 'I':
            incl[name(int(a, 16))] += int(b)
if not samples:
    sys.exit('no profdata in ' + log)
print(f'{samples} samples')
for title, c in (('self', self_), ('inclusive', incl)):
    print(f'\n{title}:')
    for n, v in c.most_common(top):
        print(f'{100.0 * v / samples:6.1f}%  {n[:150]}')
for svc, by in sorted(waits.items(), key=lambda kv: -sum(kv[1].values())):
    print(f'\n{svc} {100.0 * sum(by.values()) / samples:.1f}%, by the first caller in the port or the game:')
    for n, v in by.most_common(8):
        print(f'{100.0 * v / samples:6.1f}%  {n[:150]}')
if chains:
    print('\ncall chains (the sampled function first, then its callers):')
    for n, v in chains.most_common(top):
        print(f'{100.0 * v / samples:6.1f}%  {n[:300]}')
