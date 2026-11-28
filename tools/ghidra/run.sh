#!/bin/sh
# usage: [GHIDRA_PROJ=dir] tools/ghidra/run.sh <outfile> <depth> <"string" | @addr | ^addr(callers)>...
cd "$(dirname "$0")/../.." && exec ~/ghidra/support/analyzeHeadless "${GHIDRA_PROJ:-ghidra_proj}" sk -process shotgun_king.exe -noanalysis -readOnly \
  -scriptPath tools/ghidra -postScript DumpRefs.java "$(realpath -m "$1")" "$2" $(shift 2; echo "$@") >/dev/null 2>&1
