#!/bin/sh
# Regenerate runtime/src/api_list.h from Ghidra binding dump.
cd "$(dirname "$0")/.." && { echo "/* generated from extracted/api_bindings.c by tools/gen_api_list.sh: every native global the Sugar exe registers */"; grep '^// MAP' extracted/api_bindings.c | awk '{print $3}' | sed 's/^/X(/; s/$/)/'; printf 'X(nxtmusic)\nX(endgif)\n'; } | sort -u > runtime/src/api_list.h
