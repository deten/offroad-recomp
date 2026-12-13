"""Converts the SingleStepTests 65816 suite (https://github.com/SingleStepTests/65816, the
v1/*.json files, whole or cut short) into the flat text the test program reads:

    python tools/w65816-tests.py <folder of .json> <output folder>
    offroad_tests --w65816-tests <output folder>

A file cut short (for instance a partial download) keeps the tests that are complete.
"""
import json
import os
import sys

REGS = ('pc', 's', 'p', 'a', 'x', 'y', 'dbr', 'd', 'pbr', 'e')


def regs(state):
    return ' '.join(str(state[k]) for k in REGS)


def ram(pairs):
    return '%d %s' % (len(pairs), ' '.join('%d %d' % tuple(p) for p in pairs))


def convert(text):
    decoder = json.JSONDecoder()
    i = text.index('[') + 1
    out = []
    while True:
        while i < len(text) and text[i] in ' \t\r\n,':
            i += 1
        try:
            test, i = decoder.raw_decode(text, i)
        except ValueError:
            break
        cycles = []
        for addr, value, pins in test['cycles']:
            # No VDA, VPA or VPB: an internal cycle. Otherwise a read or a write.
            kind = 'i' if pins[:3] == '---' else pins[3]
            cycles.append('%d %d %s' % (-1 if addr is None else addr, -1 if value is None else value, kind))
        out.append('T %s\nI %s\nR %s\nF %s\nM %s\nC %d %s\n' % (
            test['name'], regs(test['initial']), ram(test['initial']['ram']), regs(test['final']),
            ram(test['final']['ram']), len(cycles), ' '.join(cycles)))
    return out


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    src, dst = sys.argv[1], sys.argv[2]
    os.makedirs(dst, exist_ok=True)
    total = 0
    for name in sorted(os.listdir(src)):
        if not name.endswith('.json'):
            continue
        with open(os.path.join(src, name), encoding='utf-8') as f:
            tests = convert(f.read())
        total += len(tests)
        with open(os.path.join(dst, name[:-5] + '.txt'), 'w', newline='\n') as f:
            f.write(''.join(tests))
    print('%d tests' % total)


if __name__ == '__main__':
    main()
