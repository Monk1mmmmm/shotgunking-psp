# Sugar API spec: system (boot, main loop, time, banks/memory, filesystem, require, misc)

How to read this: exe addresses are `FUN_xxxxxxxx` in `shotgun_king.exe`, from Ghidra project `ghidra_proj_e`.
Decompiles used: `extracted/api_bindings.c`, `extracted/main.c` and `extracted/init.c`, plus my own dumps.
Anything marked **GUESS** is inferred and not verified line by line.
"Used" means the game Lua calls it (`extracted/data/**`); "stub OK" means nothing the game runs depends on it.

Engine: LuaJIT 2.1 (`LuaJIT 2.1.1784580905`), built with **LUAJIT_ENABLE_LUA52COMPAT**. The binary has `__pairs`, `__ipairs` and `rawlen`.
hoard.lua (the save system) relies on `__pairs`, `__ipairs` and `__len` on tables, so any replacement VM must honour them.
For example, Lua 5.4 honours `__pairs` but not `__ipairs`, so you need a shim for `ipairs`.

---

## 1. Boot & main loop

### 1.1 Boot sequence (FUN_004017b0 = main, which appears to act as the SDL init)
1. Logging setup. Prints "Initializing SUGAR", "Running from: <dir>" and "Running on Windows".
2. `FUN_00478730`: sets **cwd = the directory of the exe** (`_wchdir`) and stores it as the engine cwd `DAT_007f1fd4`.
   Every relative path in the FS API resolves against this cwd (`cd()` can change it).
3. `FUN_0049ecf0`: loads `data.sgr` (title, author and main file from the header), then calls `FUN_00479100`, which calls `SDL_GetPrefPath(author,title)`.
   That creates `%APPDATA%/PUNKCAKE Delicieux/Shotgun King - The Final Checkmate/`. The game never uses it.
4. The subsystems start: video, time (`FUN_004175a0`), input, audio, RNG and so on.
   `FUN_00456f20(argc,argv)` stores the args. `FUN_00456f40` creates the Lua state (below).
5. `FUN_00457430(main)`: sets the cart main file to `code.lua`, appending `.lua` if missing, and flags "run pending".
6. Each frame then calls `FUN_00403690` (§1.3). On the first frame the pending run executes `code.lua` and then `_init`.

### 1.2 Lua state creation (FUN_00456f40 → FUN_0046c9d0 → FUN_0046a490), in this exact order
1. `luaL_openlibs` (all std libs, including `jit`, `bit`, `debug`, `os` and `io`).
2. Register the C function `is_table`.
3. Run **prelude chunk A** (`extracted/exe_lua/chunk_0030bf9c.lua`). It does the following:
   - Builds the `keep` whitelist, then **deletes every global** (`getfenv(0)` cleared) and copies `keep` back in.
     After this the globals are only:
     `jit, corout(=coroutine), _G, ipairs, pairs, type, unpack, pack(=nil in LJ), error, traceback(=debug.traceback),
     getfenv, setfenv, add(=table.insert, later replaced), deli(=table.remove), concat, sort, getmetatable, setmetatable,
     rawset, rawget, chr, sub, tostr(=tostring), tonum(=tonumber), find, match, sbs(=gsub), format,
     bnot, band, bor, bxor, shl(=lshift), shr(=arshift), lshr(=rshift), rotl, rotr, abs, flr, sqrt, max, min, expn, loga`.
   - **Gone for game code:** `string, math, table, os, io, debug, bit, coroutine, print (until re-added), tostring,
     tonumber, pcall, xpcall, select, next, loadstring, load, dofile, require (until re-added), collectgarbage, rawequal, rawlen, is_table`.
     The game uses none of these. I grepped and found 0 uses of pcall, next, select, string. and math.
   - Defines in Lua: `argtype, add, del, all, foreach, split, ord, atan2, cos, sin, mid, min, max, twv, warp, sqrdist, dist, lerp, sqr, cub, pow, round, ceil, sgn, init_rng, srand, rnd, irnd` and the lib hooks
     `_lib_init, _lib_update, _lib_draw, _lib_window_resize, _lib_window_focus = {}` plus `lib_call(key,...)`.
     `lib_call` calls every function in `_G["_lib"..key]`.
     These are pure Lua: **run the original chunk text verbatim**, extracted from the exe.
4. Register all the C APIs (`require, _o_srand, _o_rnd, _o_irnd, fpslimit, t, dt, time, delta, fst, sleep, freeze, fps, aft,
   rawtime, ltime, gtime, perf, log, wlog, rlog, logdupe, hex, assert, abort, abort_brutal, clipboard, newchk ... poke4, camera, ...`).
   The full list and its order are in `FUN_0046c9d0`. Note that `t`/`time` and `dt`/`delta` are the same C functions.
5. In the middle of that registration, more prelude chunks run in order:
   - The print wrapper (`chunk_00310f38`), after `print/print_col/console_print/bprint/bprint_col` are registered.
   - The watch wrapper (`chunk_00311e78`), the unwatch wrapper (`chunk_00312404`) and the askfile wrapper (`chunk_00312610`), after the FS APIs are registered.
6. The final chunk (exe offset 0x312940) runs last:
   ```lua
   init_rng() init_rng=nil
   _S = {} _O = {}
   for k,v in pairs(_G) do
     if sub(k,1,3)=='_o_' then _O[sub(k,4)]=v _G[k]=nil else _S[k]=v end
   end
   ```
   `_S` is a snapshot of every engine and prelude global. The game uses `_S.print`, `_S.bprint`, `_S.log` and `_S.concat`,
   and mods.lua passes `_S` around. `_O` holds the C RNG (`rnd, srand, irnd`).
7. Then `EXE_ARGS = {[0]=argv[0], [1]=argv[1], ...}` is set. It is **0-based**, and argv[0] is the exe path.
   It is created after `_S`, so it is not in `_S`. The game checks `EXE_ARGS[1]=="shaderless"`; the .bat passes `shaderless`.
8. There is no `PC` global from the engine. `code.lua` sets `PC = true` itself. `live` and `psn` are not defined on PC,
   and the game only calls them when `not PC`.

### 1.3 Per-frame iteration (FUN_00403690)
```
if reset_pending then full reinit (time reset, gfx/audio/input reset, new Lua state FUN_00458030, resources cleared) end
lua_frame():                              -- FUN_004595e0
    if run_pending then run_cart() end    -- FUN_004590d0, see 1.4; on success falls through to a frame in the same iteration
    if cart_running then
        u = call_global("_update")        -- FUN_00457e80
        d = call_global("_draw")
        lua_gc(L, LUA_GCSTEP, 16); if it returns 1 then lua_gc(L, LUA_GCRESTART, 0)   -- GUESS: normal GC is fine for a port
        if not u and not d then stop() end   -- no _update/_draw means the cart stops ("Stopped.")
    end
flip/present (FUN_00428d20)
async file writes and hot-reload polling, given the time left in the frame (FUN_00480660(FUN_004178f0()))
frame limiter + dt (FUN_004176a0, "turnover"), see §3
steam/discord callbacks (FUN_004b68c0, FUN_004b95f0)
input poll (FUN_004164b0)
dev console (FUN_004854f0)
```
`call_global(name)` (FUN_00457e80):
- If `_G[name]` is a function, it runs it in protected mode with no arguments.
- Then, if `_G.lib_call` is a function, it calls `lib_call(name)`. That expands to `_G["_lib"..name]`, so `lib_call("_update")` runs the `_lib_update.*` functions.
- If `_G[name]` is not a function, the lib hooks are **not** called either.

So the order is: `_update`, then `_lib_update.*`, then `_draw`, then `_lib_draw.*`. hoard's `_lib_update.hoard` autosaves through this.

Callbacks:
- `_init` (+`_lib_init`) runs once, after the main chunk.
- `_window_resize(name,w,h)` is defined by the game (gamepad.lua:781) and called by the window system. GUESS: also followed by `lib_call("_window_resize", ...)`.
- `_window_focus` is not used by the game.
- `_shutdown` (FUN_00457f90) is called when the Lua state closes. The game does not define it.

Fixed or variable timestep: there is **no fixed timestep**. Each loop iteration runs exactly one `_update` and one `_draw`, with a sleep-based frame cap (§3).
The game calls `fpslimit(60)`, which gives a period of 1000/60 = **16 ms** (integer ms, about 62.5 Hz).
Game logic mostly counts frames; some intros use `dt()`.

### 1.4 run_cart (FUN_004590d0): also what `run()` does from Lua
- If nothing is loaded it logs "Can't run: nothing is loaded.".
- Otherwise it fully resets the subsystems (`FUN_00403770`), which **recreates the Lua state**, and logs "Running...".
- It pushes the main path onto the "current file" stack, then loads `code.lua` (§2 loader).
  - On a syntax error it logs ERR and stays stopped.
  - Otherwise it pcalls the chunk with 0 args, pops the stack, sets running=1 and calls `call_global("_init")`.
- The game calls `run()` itself at menu.lua:818 ("rebooting...") to restart after changing mods.
  A port must support a **full VM restart**: close the state, rebuild per §1.2, rerun code.lua.

### 1.5 Errors (FUN_004570f0 pcall wrapper + FUN_00456940 message handler + FUN_004054e0)
- Every engine→Lua call is `lua_pcall` with a message handler.
  - If the message is `"STOP_5709_STOP"` (raised by `stop()` from inside Lua), the handler returns `"STOP"` and the stop is **silent**.
  - Otherwise the message becomes `err .. "\n\nStack traceback:\n" ..` the `traceback` output, with the `\t[C]` frames filtered out.
- `FUN_004054e0` ("error") then does the following:
  - stops the cart (`FUN_00457530(1)`): no more `_update`/`_draw`, "Stopped.";
  - writes a crash log (`FUN_00406730("crash_log")`; GUESS: a file named like `crash_log*.txt` in cwd);
  - prints `ERR <msg>` to the console/log and shows the console overlay.
  - If it is called while Lua code is running, it also raises a `lua_error` to unwind.
  The window stays open and the engine loop continues, but the game is frozen on the console.
- Port behaviour: show the error text on screen and log it, then halt game callbacks. Do not exit.
- `rlog(msg)` and `assert(false,msg)` go down this same fatal path (§6).

---

## 2. require / script loading

`require(path [, once])` (api_require → FUN_00458c70):
1. Appends `.lua` unless `path` already ends in `.lua`.
2. If `once` is truthy and `path` is already in the loaded-set (std::set `DAT_007f1dd0`), it returns nothing. Otherwise it inserts the path and continues.
   **Without `once` there is no caching**: every `require` re-executes the file. The game never passes `once`.
3. It goes through the resource loader `FUN_004b1580(path,'l',2,0)` and then `FUN_00459620`:
   - pushes `path` onto the current-file stack;
   - loads the chunk with `FUN_004572b0`;
   - runs `lua_pcall(L,0,LUA_MULTRET)` through the error wrapper;
   - pops the stack.
   - If the load fails: `"require failed: "..msg` goes to error (fatal, §1.5).
4. Returns **all values the chunk returned**. hoard.lua returns `init_hoard` (the game ignores it); mods.lua uses `require("mods/modlist.lua")`'s return value.

Loader `FUN_004572b0(L,path)`:
1. First it looks `path` up **verbatim** in the data.sgr file table (`FUN_004a78e0` → hash lookup `FUN_00680510`, then the entry is decrypted). It logs "Loading <path>".
   - There is **no normalisation**: `"../../libs/hoard.lua"` is literally the archive key (stored on disk in the extract as `_up/_up/libs/hoard.lua`).
   - `"code/menu.lua"` is relative to the archive root and not to the requiring file.
   - If found, it calls `lua_load(buffer, chunkname=path)`.
2. If it is not in the archive, it loads from **disk** relative to cwd with `luaL_loadfile`. Mods use this: `mods/<x>/script.lua`, `mods/modlist.lua`, `mods/<x>/modes/*.lua`.
3. The chunk's environment is the thread's current globals table (standard `lua_load` behaviour).
   mods.lua and menu.lua's `safe_require` do `setfenv(0, ctrl); require(...); setfenv(0, env)` to sandbox chunks.
   **This also applies to the core gameplay modes**: `safe_require("", "code/modes/<id>.lua", ...)`.
   The port must give newly loaded chunks `getfenv(0)` (the thread env), not a fixed `_G`.
4. Glob patterns (`<*>`) also pass through this loader. See watch (§5) and the asset APIs. They are expanded against the archive's glob-listing entries (flag=1) and the disk.

---

## 3. Time (FUN_004175xx–00417cxx; all values come from `SDL_GetTicks()` in ms)

State:
- `start_ms`: set at time init and reset at every run/reset (FUN_00417680).
- `limit_ms`: 16 by default; `fpslimit(n)` sets it to `1000/n` (integer), and `0` means unlimited.
- `last_ms`: the tick count at the last turnover.
- `dt`: initial value 0.033.
- Two 64-slot ring buffers: raw frame time and post-sleep frame time.

Turnover (FUN_004176a0), at the end of every frame:
```
now = ticks(); raw = now - last_ms; ring_raw[i=(i+1)&63] = raw
if raw < limit_ms then SDL_Delay(last_ms + limit_ms - now); now2 = ticks(); frame = now2 - last_ms; last_ms = now2
else frame = raw; last_ms = now end
ring_frame[i] = frame; dt = frame/1000; fst = last_ms/1000
```

| API | Signature → returns | Semantics | Used |
|---|---|---|---|
| `t()` = `time()` | → number | `(ticks()-start_ms)/1000`, seconds since the cart started, live (not frame-quantised) | yes (time 15×; hoard uses `time` for autosave timing) |
| `dt()` = `delta()` | → number | duration of the previous frame in seconds, in 1 ms steps, including the limiter sleep; ≈0.016 at 60 fps | yes |
| `fst()` | → number | `last_ms/1000`: absolute SDL ticks at the last turnover, **not** relative to start_ms (GUESS on intent: "frame start time") | no (stub OK) |
| `fps()` | → number | `64000/(1+Σ ring_frame)`, the average fps over 64 frames | no |
| `aft()` | → number | `(Σ ring_raw /64)/1000`, the average frame work time (before sleep) in s | no |
| `fpslimit([n])` | → nothing | no arg or 0 means no cap; otherwise `limit_ms = 1000/round(n)` (negative values clamped to 0) | yes: `fpslimit(60)` |
| `freeze(s)` | → nothing | `SDL_Delay(round(s*1000))` and `last_ms += that`, so the frozen time is excluded from the next dt. Blocks. | yes: `freeze(0.016)` in console-only paths |
| `sleep(x)` | → nothing | SDL_Delay; GUESS: units are seconds like freeze, but without the dt compensation | no |
| `rawtime()` | → integer | `_time64(NULL)`, Unix epoch seconds. Used by the prelude `init_rng` seed | prelude |
| `ltime([epoch])` | → sec,min,hour,mday,month(1-12),year,wday | `localtime` of now or of `epoch` | no |
| `gtime([epoch])` | → same 7 | `gmtime` | no |
| `perf(label)` | → integer ms | returns the profiler slot `label`. The engine records `"lua_update"`, `"lua_draw"`, `"flip"`, `"file"`, `"turnover"`, `"input"`, `"console"` | no (stub 0) |

RNG note: the prelude replaces `rnd/srand/irnd` with a Lua xorshift seeded from `flr(t()*1000) ~ rawtime()`. The C versions survive as `_O.*`. Nothing for the port to implement beyond `t`/`rawtime`.

---

## 4. Banks & memory

### 4.1 Memory model
The engine has one flat virtual byte arena (`*(DAT_007ef440+0x66c)`, base +0x18, size +0x1c), addressed by integers.
Surfaces (palette-indexed, 1 byte/px) and banks are allocated inside it (`FUN_00455330`), and `srfmem()` returns (addr, len).

`peek/peek2/peek4(addr)`, `poke/poke2/poke4(addr,v)`, `memcpy(dst,src,len)` (FUN_00451ee0), `memset(addr,len,val)` (note the argument order), `memsbs`, `wipe([v])` (fill the whole arena) and `mem()` (arena size/used) all work on this arena. Accesses out of range are clipped or ignored.

**Game use: none.** `memcpy` appears only in toolkit.lua `crop_to`, which nothing calls.

`newchk/delchk/modchk/chunk/chkinfo/write/read/transfer/hex` are not used, so **stub OK**. If you want them, a plain `uint8_t arena[]` with LE multi-byte access is faithful enough.

### 4.2 Banks: what the game actually uses
A bank is a named 2D grid of cells, each 1, 2 or 4 bytes (`depth`), stored row-major (`x + y*w`) and **little-endian**.
The engine keeps a registry name→bank and a **current bank**.

Bank struct: `{name, w, h, depth, mem*, size, addr}`. In the exe the key is the Lua string pointer, which works because Lua interns strings. A port should key by string content.

| API | Semantics |
|---|---|
| `newbnk(name, w, h [,depth=1 [,addr]])` → bool | Creates a bank zero-filled (memset 0). If `name` exists: wlog "Bank 'x' already exists, deleting it.", then frees and replaces it. Becomes the **current** bank. `addr` places it at an arena address; omitted or -1 means allocate. Returns false if the allocation fails ("memory req failed", fatal). |
| `newbnk(name, str [,addr])` → bool | If `str` ends in `.bnk` (and is longer than 4 chars), it is a **filename**: read the file (disk first, then archive) and recurse with its contents. Otherwise `str` is bank data in `"W:H:D:" .. HEX` form. The three fields are decimal (stoi); the rest is hex, 2 chars per byte, high nibble first, case-insensitive. If fewer bytes are given than w*h*d, the rest stays 0; extra bytes are ignored. If the 3 `:` are missing: error "Couldn't make bank 'x': data string is misformatted." (fatal path) and returns false. Becomes current. |
| `bank()` → name or `""` / `bank(name)` | Selects the current bank. Unknown name: wlog "'x' doesn't exist." and the current bank is unchanged (not fatal). |
| `bnksize()` → w,h,depth | Always reports the **current** bank; arguments are ignored. save.lua calls `bnksize("stats")` right after `newbnk("stats")`, so this works. If there is no current bank it returns garbage/0; return 0,0,0. |
| `bset(x,y,v [,byte])` / `bset(name,x,y,v [,byte])` | x,y,v are rounded. Out-of-range x,y: no-op. Unknown name: no-op. The named form does **not** change the current bank. depth 1: store `v&0xff`. depth 2/4: if `0<=byte<depth`, write only that byte (LE byte index) = `v&0xff`; otherwise (default -1) write the whole cell truncated to 16/32 bits. |
| `bget(x,y [,byte])` / `bget(name,x,y [,byte])` → integer | Unsigned read with the same rules; returns 0 when out of range or the name is unknown. |
| `expbnk([name])` → string | `"W:H:D:"` + uppercase hex of the raw bytes (`"0123456789ABCDEF"`). No arg means the current bank. Unknown or no bank: wlog "Tried to export inexistant bank" and returns `""`. Note: export then `newbnk(name, str)` must round-trip; save.lua's stats upgrade does exactly that. |
| `delbnk([name])` | No arg deletes the current bank (the current bank becomes none). Unknown name: wlog "Couldn't delete inexistant bank 'x'." |

Game usage of banks:
- Legacy-save migration only: save.lua `init_banks`, reading old `save/save.bnk`, `stats.bnk` and `achievements.bnk`.
- dirload.lua (`file(reg,"1:1:1:00"); newbnk("tmp",reg)`).
- Mods' `SAVE` banks (mods.lua, menu.lua).

Current saves do not use banks (§5.3).

---

## 5. Filesystem

### 5.1 Path rules
- An absolute path (`X:`, `/` or `\` prefix) is used as is.
- Anything else is relative to the engine cwd (initially the **exe dir**; changed by `cd`). The engine uses `std::filesystem`, so both `/` and `\` work.
- **Reads** via `file`, `encfile` and `newbnk(*.bnk)` try the **data.sgr table first**, with the path as an exact key, then the disk.
- **Existence and listing** (`isfile`, `isfolder`, `ls`) and **writes** are **disk-only**. GUESS on isfile: the decompile shows only `stat`, no archive lookup.
- In a port, map cwd to a writable save root (PSP: `ms0:/PSP/SAVEDATA/...`). Put the read-only `lang/` and data next to it, or overlay them.

### 5.2 APIs

| API | Semantics | Used / stub |
|---|---|---|
| `file(path)` → string or nil | Reads the whole file: archive first, then disk (binary ifstream). Pushed with `lua_pushstring`, so the result is **truncated at the first NUL**. Text only. A missing or empty file returns `nil` (plus a logged "'path': <strerror>." warning on a disk error). | yes: lang files, legacy .bnk, `map_edit.ini` (dev) |
| `file(path, str)` | Plain write that overwrites (FUN_0047dc40). str is taken as a C string. A failure goes to the error log. GUESS: does not create parent dirs; the game always calls `mkdir` first. | yes: `lang/safe_english.txt`, `mods/modlist.lua`, legacy dumps |
| `encfile(path)` → string or nil | Reads (archive, then disk) and decodes **`[u32 BE rawlen][zlib stream]`** (miniz `uncompress`). This is **not** the data.sgr XOR cipher, just zlib. On a decode error: wlog "Failed to decode 'p' with error code N" and returns nil. | yes: hoard (`.sav`), `save/achievements.enc` (legacy) |
| `encfile(path, str)` | Writes `BE32(len(str)) ‖ zlib_compress2(str, level=1)`. The file header bytes are `78 01`. | yes |
| `afile(path, str [,enc=false])` → fn | **Async** write on a worker thread, the same format as file or encfile depending on `enc`. Returns a closure `fn()` that reports whether the write is still pending (GUESS: true = still writing). hoard keeps the return value but its use is commented out ("broken in Sugar v0.0.7b"). A port can write synchronously and return `function() return false end`. | yes: hoard save + `.bak` |
| `isfile(p)` / `isfolder(p)` → bool | disk `stat`: regular file / directory | yes |
| `mkdir(p)` | creates the directory (GUESS: recursive, `create_directories`) | yes: `save`, `save/mods`, `save/old`, `mods` |
| `rm(p)` | `_wremove`, files only; logs "'p'." or "'p': <err>" | yes (hoard `remove_file`, legacy cleanup) |
| `ls([dir [,quiet]])` → {names} | Array of entry names (no path), both files and folders. **Includes `"."` and `".."`**; data.lua deletes them explicitly, and mods.lua relies on `isfolder` to filter them. Order: filesystem order (Windows: alphabetical); sorting is recommended. Missing dir: "Directory not found." and `{}`. If not quiet, it also prints the listing to the console. | yes: `lang`, `mods/`, `mods/x/modes`, `mods/x/lang` |
| `cd([p])` → cwd string | No arg returns the cwd. With an arg it changes the engine cwd if the directory exists and persists it in config (`"last_cd"`, `"memory"`). Dev-only. | no (stub: return the root) |
| `folder([p])` | Opens Explorer (`explorer "p"` or `/select,`) | no, stub |
| `pref_path()` → string | `SDL_GetPrefPath(author,title)` | no, stub |
| `desktop_path()` → string | `SHGetFolderPathW(CSIDL_DESKTOP)` | gifkey.lua sets `GIF_FOLDER` at load time, so it must return a string; return the save root |
| `namefind(prefix, suffix [,digits=3])` → string | First non-existing `prefix..NNN..suffix` (zero-padded) | gif/snap keys (dev), stub OK |
| `watch(...)` / `unwatch(...)` / `toggle_watch` / `watch_me` | See below | partly **required** |
| `askfile(...)` / `close_askfile` | native file dialog | no, stub |

**watch (needed even without hot reload).** The prelude Lua wrapper `watch(ptrn, cb, act)` stores `_cbs[ptrn]=cb` and calls the C `_watch(ptrn, act or 2)`.
- It always passes **2 args**, so the C side always takes the `mode=2` branch (`FUN_004b1580(ptrn,'f',2,1)`). The `act` value is effectively ignored.
- Mode 2 means: expand the `<*>` glob against the archive and disk **immediately**, and for each match call `_watch_callback(ptrn, path, name)`.
  The C side finds `_watch_callback` as an upvalue of `_S.watch`. That calls `cb(path, name)`, where `name` is the text matched by `<*>` (nil without a glob).
- If watching is enabled, it also registers the file for change polling, re-firing on modification ("Detected change on file ...").
- The game **loads all SFX this way**: `watch("assets/sfx/<*>.wav", function(file,name) newsfx(name,file) end, 2)`.
- lang.lua uses `watch(file, cb, 0)`, which also fires immediately. That is harmless because it parses again.

Port: `watch(ptrn,cb)` means: glob, call `cb(path,name)` for each match now, and skip change detection.
- `watch(bool)` sets the global "watch enabled" flag and returns the previous value. The game uses `local wa=watch(false) ... watch(wa)`.
- `watch()` with no args forces a poll.
- `unwatch(a, ...)` removes patterns; stub it as a no-op.

### 5.3 Save files (hoard.lua): enough to read and write compatibly
`code.lua _init` calls:
```lua
init_hoard{
  DEN   ={encode=true, folder="save",      rootfile="reg",      ext=".sav", backup=".bak", wait=0.5},
  SET   ={             folder=".",         rootfile="settings", rootonly=true, ext=".txt", wait=2},
  MODSAV={folder="save/mods", rootfile="reg", ext=".sav", backup=".bak"} }
```
(MODSAV has no `encode` flag, so it uses plain `file`/`afile` without zlib.)

Files:
- `save/reg.sav`: the DEN root.
- One file per root-level table: `save/<key>.sav` (prog, stats, runs, misc, achievements).
- `save/*.sav.bak`: written 5 s after each save.
- `./settings.txt`: SET, plain text.
- `save/mods/reg.sav`, plain text.

Writes happen through `_lib_update.hoard`: after `wait` seconds with no modifications, `afile(path, "PUNKCAKE\n"..T.."\nFOREVER", encode)`.

**Container** (`encode=true`): `[u32 big-endian uncompressed length][zlib stream, level 1]`. Verified on the real saves: `reg.sav` = `00 00 00 E1 78 01 ...`.
With `encode=false` it is the same text without the container.

**Payload text grammar** (hoard `formats` / `read_formats`):
```
file   := "PUNKCAKE\n" table "\nFOREVER"
value  := table | number | string | bool | fileref
table  := "t{\n" { key ": " value ",\n" } "}"
key    := number | string                      (no table keys)
number := "n" tostr(v)                          e.g. n12, n99.624, n-1 (Lua %.14g formatting)
string := "s\"" raw-bytes "\"\x1f"              (no escaping; terminator is the 2-byte sequence "\x1f, i.e. 0x22 0x1F)
bool   := "bTrue" | "bFalse"
fileref:= "f\"" path "\""                       (root file only: table stored in its own file, e.g. f"save/prog.sav")
```
Example (decompressed `save/reg.sav`):
```
PUNKCAKE
t{
s"version"\x1f: s"1.624b"\x1f,
s"prog"\x1f: f"save/prog.sav",
s"vernum"\x1f: n99.624,
...
}
FOREVER
```
- Pair order is whatever `pairs()` order the writer had; readers must not depend on it.
- The reader skips to the next `%a` char for each token, so whitespace is not significant. The number token runs up to the first char outside `[0-9.\-x]`.
- On load: if `reg.sav` is missing or unreadable, the reader tries `reg.sav.bak`.
- `fileref` values load as functions and are turned into tables by re-reading `save/<key>.sav`.
- Legacy fallback: `save/save.bnk` and friends, in the bank text format (§4.2), read with `file()` and `newbnk(name,data)`.

Steam Cloud syncs `save/` (`steam_autocloud.vdf`). It is irrelevant offline.

Other paths the game touches:
- `lang/*.txt` (disk, read-only; `ls("lang")`, `isfile`);
- `lang/safe_english.txt` (written once);
- `mods/`, `mods/modlist.lua`, `mods/<m>/{info.lua,script.lua,modes/,lang/}`;
- `save/old/`, `save/legacy_save.bnk`, `save/corrupted_save.bnk`;
- `map_edit.ini` (dev);
- the desktop for gifs (dev).

---

## 6. Misc

| API | Semantics | Port |
|---|---|---|
| `log(...)` | Concatenates the args with tostring-like conversion (`[nil]`, `true`/`false`, numbers via lua_tolstring) and writes an info line to stdout, the log and the console. | print to stderr/log (used a lot; `_log=log`) |
| `wlog(...)` | Same, at warning level. | log |
| `rlog(...)` | Same, at **error** level, which takes the fatal path (§1.5): the cart stops and a Lua error is raised. | must halt like an error (mods.lua sandbox relies on it) |
| `logdupe([file])` | Duplicates the log to a file. | stub |
| `assert(cond, msg)` | If `cond` is falsy, error(msg) via the fatal path (not the Lua std assert). | implement |
| `abort([msg])` | Logs msg; with no args it shuts down and calls `exit(1)`. | not used |
| `abort_brutal()` | Immediate termination. | not used |
| `clipboard()` → str / `clipboard(str)` | SDL clipboard | toolkit dev only (`load_params`); stub "" |
| `quit()` | Sets the quit flag (logs "Quitting requested."); the app exits after the frame. | yes (menu quit) |
| `quitting()` → bool | the quit flag | no |
| `reset()` | Engine version: schedules a full reinit and stops. **The game overrides `reset` with its own function (code.lua:282)**, so the engine version is never reachable. | stub |
| `run()` | Restarts the cart (§1.4). | yes (menu.lua:818) |
| `stop()` | Stops the cart; from inside Lua it raises a silent `"STOP_5709_STOP"` error. | no |
| `step()` | Runs one `_update`/`_draw` frame. | no |
| `resume()` | Resumes the cart (dev). | no |
| `load(path)` | Loads a cart (dev). The game wraps it as `_load` in toolkit.lua `load(s,params)`, which is dev only. | stub |
| `execute(str)` | Executes a Lua/console string (dev; toolkit `load_params`, never called). | stub |
| `sugar_step()` | runs one whole engine iteration | no |
| `restype(...)`, `config(k[,v])` | Config key/value store (sgr `.dat` format, FUN_0048ddb0); `config(k)` returns string or nil. | stub: nil |
| `sysbat()` → percent, onBattery(bool), secondsLeft | `SDL_GetPowerInfo` | not used; PSP could implement |
| `syslang()` → lang, country | From `SDL_GetPreferredLocales()[0]`, e.g. `"en","US"` or `"fr",nil`; returns nil,nil on failure. The game maps `SUPPORTED_LANG[lang.."_"..country] or SUPPORTED_LANG[lang]`. | implement (PSP: from the system language) |
| `url(u)` | Opens the browser (discord/rickroll buttons). | stub |
| `hex(n [,a [,b]])` | Formats n as hex (flags unknown). | not used |
| `psyms(bool)` | Toggles print symbols (other spec). | — |
| `steam(cmd, ...)` | Commands: `init(appid)`→bool, `set_achievement(name)`, `clear_achievement`, `get_achievement(name)`→bool, `set_stat_int/float`, `get_stat_int/float`; unknown cmd: warn "'x' is not a known steam API action." | **stub: `steam("init",…)` returns false**. The game sets `STEAM=false`, which skips achievements sync and steamws. |
| `steamws(cmd, ...)` | `subbed`→{folders}, `on_install`(fn), `downloading`/`uploading`/`updating`→bool, `error`→str, `new`(...), `update`(...) | only reached when `STEAM`; stub `{}` / false / "" |
| `steamlb(...)` | leaderboards (`retrieve`, entries `{username,score,...}`) | unused, stub |
| `discord(cmd, ...)` | activity/state (`state, largeimg, largetxt, smallimg, smalltxt, start`) | the game never calls it; stub nil |
| `EXE_ARGS` | 0-based argv table (§1.2) | supply `{[0]="sk", [1]=opt}`; `"shaderless"` disables the CRT shader |
| `help/man/mantxt/changelog/export/ffi` | dev | stub |

---

## Open questions
1. **settings.txt and .bak files.** The real install dir has `save/*.sav` but no `settings.txt` and no `*.bak`, yet hoard should write both (and `SET.save()` runs on first boot).
   Possibilities: the saves came from Steam Cloud and the game hasn't run since, or the cwd is not the exe dir at run time.
   The decompile says the cwd is the exe dir. The pref-path dir exists and is empty.
2. **afile closure polarity.** Does `afile(...)()` return true while writing or when done? It is unused in practice.
3. **sleep() units** (ms or s) and whether `sleep` compensates dt the way `freeze` does.
4. **fst()** is absolute ticks/1000, not relative to cart start. Probably a quirk; it is unused.
5. **Crash-log filename and location** (`FUN_00406730("crash_log")` was not followed).
6. **`_window_resize`/`_window_focus` invocation**: exact arguments and whether `lib_call` follows. This belongs with the window spec.
7. **GC policy.** Does the engine stop the incremental GC and step it manually (`GCSTEP 16`, then `GCRESTART`)? Relevant to PSP perf only.
8. **mkdir recursion and file() write parent-dir creation** were not verified.
9. **ls ordering** is not specified.
10. **Glob expansion** order and source precedence (archive glob-listing entries vs disk) for `watch` and `require` with `<*>`. Needs a look at FUN_004ae3f0 if the asset spec doesn't cover it.
