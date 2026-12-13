#!/usr/bin/env python3
"""Lint: a `for (set .@i,N; getarg(.@i, "\\x7F") != "\\x7F"; ...)` loop compares the argument with a STRING.
When a caller passes a number at that index, the engine stops the script with
`script:op_2: invalid data for operator C_NE` (Blacksmith Thorn's weapon choice, 2026-12-13).
For every label/function that has such a loop, check the callsub/callfunc callers: the argument at the loop's
start index must not be a number literal. Usage: getarg_sentinel_test.py <server root>"""
import os, re, sys

LOOP = re.compile(r'for\s*\(\s*set\s+\.@(\w+)\s*,\s*(\d+)\s*;\s*getarg\(\s*\.@\1\s*,\s*"\\x7F"\s*\)\s*!=\s*"\\x7F"')
LABEL = re.compile(r'^\s*(\w+):\s*$')
FUNC = re.compile(r'^function\s+script\s+(\w+)\s*\{')
HEADER = re.compile(r'^(function\s+script\s|[^/\t][^\t]*\t(script|duplicate\([^)]*\))\t)')

def split_args(s):
    out, cur, q = [], '', False
    for ch in s:
        if ch == '"':
            q = not q
        if ch == ',' and not q:
            out.append(cur.strip()); cur = ''
        else:
            cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out

def main(root):
    bad = []
    for dp, _, fs in os.walk(os.path.join(root, 'npc')):
        for f in fs:
            if not f.endswith('.txt'):
                continue
            p = os.path.join(dp, f)
            lines = open(p, encoding='latin-1').read().split('\n')
            # one block per NPC / function: labels are local to it, callsub reaches only its own labels
            starts = [i for i, ln in enumerate(lines) if HEADER.search(ln)] or [0]
            if starts[0] != 0:
                starts.insert(0, 0)
            starts.append(len(lines))
            for a, b in zip(starts, starts[1:]):
                block = lines[a:b]
                owner, loops = None, []
                for i, ln in enumerate(block):
                    m = LABEL.match(ln) or FUNC.match(ln)
                    if m:
                        owner = m.group(1)
                    m = LOOP.search(ln)
                    if m and owner:
                        loops.append((owner, int(m.group(2)), a + i + 1))
                if not loops:
                    continue
                # callfunc reaches a function from anywhere: scan the whole file for those, the block for callsub
                for owner, start, at in loops:
                    scopes = [('callsub\\s*\\(?\\s*%s' % owner, '\n'.join(block), a)]
                    if FUNC.match(block[0]):
                        scopes = [('callfunc\\s*\\(?\\s*"%s"\\s*' % owner, '\n'.join(lines), 0)]
                    for pat, text, base in scopes:
                        for cm in re.finditer(r'%s\s*,(.*?);' % pat, text, re.S):
                            args = split_args(cm.group(1).rstrip(') \n\t'))
                            if start < len(args) and re.fullmatch(r'-?\d+', args[start]):
                                line = base + text.count('\n', 0, cm.start()) + 1
                                bad.append('%s:%d: %s passes number %s at getarg(%d), the "\\x7F" loop at line %d '
                                           'compares it with a string' % (os.path.relpath(p, root), line, owner,
                                                                          args[start], start, at))
    for b in bad:
        print('FAIL', b)
    print('getarg sentinel: %d bad call(s)' % len(bad))
    return 1 if bad else 0

if __name__ == '__main__':
    sys.exit(main(sys.argv[1]))
