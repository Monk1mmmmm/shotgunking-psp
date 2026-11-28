#!/usr/bin/env python3
"""List global functions called by game Lua but not defined in it (= engine API). usage: api_census.py extracted/data [exe_strings.txt]"""
import sys, os, re, collections
root = sys.argv[1]
src = {}
for dp, _, fs in os.walk(root):
    for f in fs:
        if f.endswith('.lua'):
            src[os.path.join(dp, f)] = open(os.path.join(dp, f), encoding='utf-8', errors='replace').read()
def strip(s):
    s = re.sub(r'--\[(=*)\[.*?\]\1\]', '', s, flags=re.S)
    s = re.sub(r'--[^\n]*', '', s)
    s = re.sub(r'\[(=*)\[.*?\]\1\]', '""', s, flags=re.S)
    s = re.sub(r'"(\\.|[^"\\\n])*"|\'(\\.|[^\'\\\n])*\'', '""', s)
    return s
code = {k: strip(v) for k, v in src.items()}
defined = set()
for s in code.values():
    defined |= set(re.findall(r'\bfunction\s+([A-Za-z_]\w*)\s*\(', s))
    defined |= set(re.findall(r'(?m)^\s*(?:local\s+)?([A-Za-z_]\w*)\s*=\s*function\b', s))
    defined |= set(re.findall(r'\blocal\s+function\s+([A-Za-z_]\w*)', s))
    defined |= set(re.findall(r'\blocal\s+([A-Za-z_]\w*(?:\s*,\s*[A-Za-z_]\w*)*)\s*=', s) and
                   [n.strip() for m in re.findall(r'\blocal\s+([A-Za-z_]\w*(?:\s*,\s*[A-Za-z_]\w*)*)', s) for n in m.split(',')])
    defined |= set(re.findall(r'\bfunction\s*\(([^)]*)\)', s) and
                   [n.strip() for m in re.findall(r'\bfunction\s*\w*\s*\(([^)]*)\)', s) for n in m.split(',')])
kw = set('and break do else elseif end false for function goto if in local nil not or repeat return then true until while'.split())
calls = collections.Counter()
for s in code.values():
    for m in re.finditer(r'(?<![.:\w])([A-Za-z_]\w*)\s*\(', s):
        n = m.group(1)
        if n not in kw and n not in defined:
            calls[n] += 1
exe = set()
if len(sys.argv) > 2:
    exe = set(open(sys.argv[2], errors='replace').read().split())
for n, c in sorted(calls.items(), key=lambda x: -x[1]):
    print(f'{c:6} {n}{"  [exe]" if n in exe else ""}')
