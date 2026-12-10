libgcc soft-fp (GCC 15.2.0, GPLv3 + GCC Runtime Library Exception): double-precision routines for the PSP build.
The pspdev libgcc uses the older fp-bit.c (unpack/pack per op), 2-3x slower; Lua numbers are doubles, so this matters.
`libgcc_tm.h` is an empty stub. Fetched from gcc-mirror/gcc releases/gcc-15.2.0 (libgcc/soft-fp, config/mips/sfp-machine.h,
include/longlong.h).
