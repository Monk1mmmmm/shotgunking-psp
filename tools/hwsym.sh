#!/bin/bash
# usage: tools/hwsym.sh log.txt [ELF] > sym.txt; python3 tools/hwname.py log.txt sym.txt
# hwsym.sh LOG ELF: name the C:0x... addresses in a --hwprof log (load offset from the "[hwprof] on" line)
LOG=$1; ELF=${2:-$(dirname "$0")/../build/sugar_psp_hwprof.elf}
export PATH=$HOME/pspdev/bin:$PATH
rt=$(grep -o 'hwprof_report = 0x[0-9a-f]*' "$LOG" | tail -1 | awk '{print $3}')
lk=0x$(psp-nm "$ELF" | awk '$3=="hwprof_report"{print $1}')
for a in $(grep -o 'C:0x[0-9a-f]*' "$LOG" | sort -u | cut -c3-); do
  la=$(printf '0x%x' $(( a - rt + lk )))
  echo "$a $(psp-addr2line -f -e "$ELF" $la | head -1)"
done
