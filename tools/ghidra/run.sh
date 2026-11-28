#!/bin/sh
# usage: tools/ghidra/run.sh <outfile> <depth> <substring|@addr>...
cd "$(dirname "$0")/../.." && exec ~/ghidra/support/analyzeHeadless ghidra_proj sk -process shotgun_king.exe -noanalysis -readOnly \
  -scriptPath tools/ghidra -postScript DumpRefs.java "$(realpath -m "$1")" "$2" $(shift 2; echo "$@") >/dev/null 2>&1
