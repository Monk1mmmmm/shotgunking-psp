# third_party
- `lua-5.2.4/` — PUC Lua 5.2.4 (lua.org). Chosen over 5.1 because game uses `goto`/`\x`/hex floats, and over 5.3+ because
  all numbers must stay doubles (LuaJIT semantics: tostring, %d, no int overflow). Patched, see `lua52-sugar.patch`:
  compound assignment `+= -= *= /= %= ..=` (Sugar dialect; used in code/codex.lua) on locals/upvalues/globals.
- `LuaBitOp-1.0.3/` — Mike Pall's `bit` module, same semantics as LuaJIT's built-in `bit`.
- `stb/stb_vorbis.c` — stb_vorbis v1.25 (public domain), OGG music streaming on PC and PSP.
