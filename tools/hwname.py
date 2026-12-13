# hwname.py LOG SYMFILE: print the log's [hwprof] lines with C:0x... replaced by function names
import sys, re
sym = dict(l.split()[:2] for l in open(sys.argv[2]) if len(l.split()) >= 2)
for l in open(sys.argv[1], errors='replace'):
    if '[hwprof]' in l:
        l = re.sub(r'C:(0x[0-9a-f]+)', lambda m: 'C:' + sym.get(m.group(1), m.group(1)), l)
        print(l.rstrip().replace('; ', ';\n    ') if 'self' in l or 'pairs' in l else l.rstrip())
