# Sugar API spec: input + audio

Source: Ghidra decompile of `shotgun_king.exe` (PC build, SDL3), plus game Lua usage.
Addresses are given so the claims can be re-checked. **GUESS** marks an inference I did not verify in code.

Lua number to int conversion is `ROUND()` (x87 round-to-nearest) everywhere unless noted. A missing
numeric arg becomes `lua_tonumber(nil)` = 0.

---------------------------------------------------------------------------------------------------

## Part 1: Input

### 1.1 Data model

- **Players.** Each player is an integer id, and any int works (the game uses 0, 1..n and -41 in `gifkey.lua`).
  Two hash maps are keyed by player id: per-player button tables (`FUN_006cad60`, created on first
  use) and per-player input state (`FUN_004077e0`). The default player is 0.
  The player record holds `+0x1c` the assigned controller id (0 = none), `+0x24` the window and
  `+0x28` the "allinputs" flag.
- **Button.** A named entry in a player's table. The struct is at node+0x20:

  | off | type | meaning |
  |---|---|---|
  | +0x00 | u8 | `down` (current frame) |
  | +0x01 | u8 | `prev` (down on previous frame) |
  | +0x08 | double | analog value (`btnv`) |
  | +0x14/+0x18 | vector<u64> | bindings (input codes), kb/mouse codes first, then controller codes |
  | +0x20 | int | number of kb/mouse bindings (split index) |
  | +0x28 | double | analog press threshold, default **0.5** (`DAT_00701018`), set by `ctrlr("sensibility")` |
  | +0x30 | double | time when the button went down (used by btnp repeat) |
  | +0x38 | u8 | "cleared" latch set by `btnclr` while held (GUESS: suppresses `down` until physically released) |

- **Input code** (`FUN_00409b20`) parses a string into `{type:u32, value:u32}`:

  | type | id string form | value |
  |---|---|---|
  | 0 | invalid | error logged |
  | 1 | `k:<keyname>` (SDL key name, e.g. `space`, `escape`, `return`, `lshift`, `lalt`, `ralt`, `lctrl`, `pageup`, `pagedown`, `kp_plus`, `kp_minus`, `up/down/left/right`, `a`..`z`, `p` ...). `k:anypress` = any key (value 0x41). | SDL scancode |
  | 2 | `m:lb` `m:rb` `m:mb` `m:xb1` `m:xb2` | mouse button |
  | 3 | `m:x` `m:y` `m:dx` `m:dy`, `m:scroll:up/down/left/right` | mouse axis |
  | 4 | `c:<button>`, or `c:<N>` (raw joystick button N) | `btn<<16 \| 0x8000000` |
  | 5 | `c:<axis>` (`ltrigger`, `rtrigger`, ...), `c:lstick:left/right/up/down`, `c:rstick:...`, or raw `c:<N>+` / `c:<N>-` (raw axis; `-` sets bit 0x100) | axis+direction |
  | 6 | `c:dpad:left/right/up/down`, `c:hat:<N>:<dir>` | hat |
  | n>>28 | a pure decimal string = packed code from `inpnum` | |

  Controller button names known to the exe (SDL3 gamepad order): `south east west north back guide
  start lstickb rstickb lshoulder rshoulder dpadup dpaddown dpadleft dpadright touchpad lpaddle1
  rpaddle1 lpaddle2 rpaddle2 misc1..misc6`, plus the aliases `a b x y` used by the game (GUESS: a=south,
  b=east, x=west, y=north. They are stored as short strings and not seen in the string dump, but
  the PC layout depends on them). Axis-direction names: `lstickleft lstickright lstickup
  lstickdown rstickleft ... ltrigger rtrigger`.
  **The PC exe does NOT know `cross circle square triangle L1 R1 L2 R2 L3 R3 options plus minus`.**
  Those names appear only in the PS/NX layouts of `gamepad.lua`, which a PC build never selects
  (the game always applies the `PC` layout's INPUT_ASSIGNEMENT, see 1.4).
  Errors (logged, code becomes type 0): `"Empty input id: must be '[k/m/c]:[key/button/[axis:direction]]'."`,
  `"Malformed input id '...'"`, `" is not a known key."`, `" is not a known controller button."`, etc.

- **Lazy definition.** `btn/btnp/btnr/btnv/btnclr/btnlbl` look up `name` in the player's table. If
  it is missing, they log `Not recognizing button '<name>', attempting to parse it as input code.` and,
  when `name` parses as a valid code, auto-create `defbtn(name, player, name)`. So `btn("k:space")`
  works directly. Otherwise they log `Button <name> for player <p> doesn't exist.` and return the
  "absent" value (false / 0).

- **Per-frame update** (not fully decompiled; see Open questions). For each button: `prev = down`,
  `value = max over bindings` (GUESS: max, or the first nonzero value), and `down = value > threshold` for analog
  bindings (threshold is 0.5 by default), or the raw state for digital bindings. Digital bindings give value 0 or 1.
  Mouse `m:x/m:y` give the cursor position in **game pixels** (the game does `mx = btnv"mx"`). The down
  state for `m:x/m:y` = "moved this frame" (GUESS: the game uses `btn("mouse_move")` with `m:x, m:y` to detect mouse motion).
- **Analog axis read** (`FUN_0040c8c0`). The raw value is int16 and is halved and inverted for the negative
  direction (or relative to the axis initial state for raw joysticks). Each (joystick, axis) has an
  auto-calibration record `{max, lo, lo>>3, initial}`. If `v >= lo` and `v >= 8*(lo>>3)`, the result is
  `(v-lo)/(max-lo)`; when `v > max`, max is updated and the result is 1.0. Otherwise lo is set to v and the result is 0.
  So the result is in **[0,1] per direction** with a self-adjusting deadzone. Initial record values are not
  seen (GUESS: max ~ 32767, lo ~ a small deadzone). A reimplementation should use the
  direction value `clamp((|a| - dz)/(1 - dz), 0, 1)`, where dz is about 0.15-0.25 (PSP nub: about 0.25).

### 1.2 Functions

**`btn(name [, player=0]) -> bool`** (`FUN_00414db0`): returns `down`.

**`btnp(name [, player=0 [, delay [, interval]]]) -> bool`** (`FUN_00414e20`). With 1-2 args, delay is
-1 (no repeat). With 3 args, delay=arg3 and interval=`lua_tonumber(4)`=0.
```
if !down: return false
if !prev: return true                         -- press edge
if delay >= 0:
   e = time - press_time - delay
   if e >= 0: return fmod(e, interval) < dt   -- dt = frame delta (DAT_007efcb0)
return false
```
The game never passes delay. It has its own Lua `btnrp(id,p,fdel=.3,rdel=.15)` built on `btn`
and `delta()`.

**`btnr(name [, player]) -> bool`** (`FUN_00414f00`): `!down && prev` (release edge).

**`btnv(name [, player]) -> number`** (`FUN_00414f70`): the analog value as a double, 0 if the button is absent.
Sticks and triggers are 0..1 per direction (the game computes `btnv("leftStickX+") - btnv("leftStickX-")`).
Mouse `m:x/m:y` are game-pixel coords.

**`btnclr([name [, player]])`** (`FUN_00414fe0`). With a name: if down, set the latch at +0x38, then zero `down`,
`prev` and value. With no args (`FUN_00408230`): do the same for every button of every player. The game does not call it.

**`defbtn(name, player, "code, code, ...")`** (`FUN_004137f0`) replaces the bindings. The string has
whitespace stripped (`FUN_00407d90`) and is split on `,`. Each code is parsed; invalid ones are skipped.
kb/mouse codes are inserted at the front (the split index counts them), controller codes are appended.
Mouse codes bind the player to the current window. If the player has a raw (non-gamepad) joystick,
codes are remapped to raw indices (`FUN_00408370`).
`defbtn(name [, player]) -> string`: the getter returns `"name>code,code"` (comma-joined canonical codes, `""` if none).

**`controls(str [, player=0])`** (`FUN_00413b40`). The setter splits `str` on `\n`. Each nonblank line is
`name> code, code...` and is applied with `defbtn`. It logs `Defined N buttons for player P`. A negative player has
a special path that auto-assigns a controller (`FUN_00411af0`).
`controls([player]) -> string`: the getter returns all `defbtn` getters joined by `\n`.

**`inpnum(code) -> int`**: `(type<<28) | (value & 0x0fffffff)`.

**`allinputs(player) -> bool` / `allinputs(player, bool)`**: the player's "listen to all devices" flag
(+0x28 of the player state). `gifkey.lua` does `allinputs(-41,true)` so its GIF hotkeys fire from any device.

**`usingctrlr([player=0]) -> int|nil`**: returns the controller id if the player's last input came from a controller
(state +0x30), otherwise nil (GUESS on the meaning of +0x30). Not used by the game.

**`btnlbl(name [, player [, idx [, mode [, flag]]]]) -> string`** (`FUN_004150d0`). This is a display label for one
binding. mode 2 = controller bindings only, 3 = kb/mouse only, other values = all. mode <= 0 defaults to
`3 - player.usingController`. If idx < 0 (the default), idx = `round(time)`, so the label cycles every second.
The label comes from a wide string (`FUN_0040d560`) converted to UTF-8. **`btnlbls(...)`** returns a table of all
labels. Neither is used by the game.

**`catchinput([id=0]) -> code_string [, player]`** (`FUN_0040fdc0`) registers a catcher and returns the last
caught input code, for rebinding UIs. Not used by the game, so it can be a stub that returns nothing.

**`catchtxt([flag]) -> string|nothing`** (`FUN_0040bc00`). The first call does `SDL_StartTextInput` on the window. Each call
returns the text typed since the last call, or nothing when it is empty. The game uses it only in `toolkit.lua`
`cheatcode()`. **PSP: return nothing.**

**`txtinp(fn|nil)`**: registers a Lua callback that fires on each text-input event
(`___txtinp_foo` in the registry). `nil` stops text input. Not used.

**`rumble(player, low, high, seconds)`** (`FUN_004136a0`) calls `SDL_RumbleGamepad(low*65535, high*65535, seconds*1000)`
when the player has a controller with rumble. Intensities are clamped to 0..1. The game overrides `rumble` in
`gamepad.lua`: on PC it calls the original only if `RUMBLE` is set and it is not mouse mode. **PSP: no-op.**

**`ctrlr(spec, ...)`** (`api_ctrlr` @ 00472010). Controller ids are SDL joystick instance ids (nonzero).

| call | result |
|---|---|
| `ctrlr("count")` | int, number of open controllers |
| `ctrlr("list")` | `{id1, id2, ...}` (1-based array) |
| `ctrlr("which")` | error: needs a player id |
| `ctrlr("which", p)` | controller id assigned to player p, **0 if none** |
| `ctrlr("name", id)` | SDL joystick name, `"unnamed controller"`, or `"not connected"` |
| `ctrlr("type", id)` | `"Xbox360"` (SDL STANDARD/XBOX360), `"XboxOne"`, `"PS3"`, `"PS4"`, `"PS5"`, `"SwitchPro"`, `"SwitchLeft"`, `"SwitchRight"`, `"SwitchPair"`, `"unknown"`. Valve VID 0x28de gives `"SteamDeck"` (PID 0x1205) or `"SteamController"`. Unknown id gives `"not connected"`. |
| `ctrlr("assign", id, p)` | assign controller to player. An unknown id unassigns (player controller = 0). |
| `ctrlr("hasrumble", id)` | bool |
| `ctrlr("sensibility", v)` | set the analog threshold of every button plus the default (0.5) |
| `ctrlr("sensibility", name, p, v)` | per-button threshold (GUESS on argument order: decompile reads (2)=player, (3)=value, name from string arg) |
| anything else | error `'<spec>' is not a valid specification to get/set.` |

**`ctrlr("rumble", ...)` does not exist in the PC exe.** The game only calls it on the non-PC path.

**`mouse(spec, ...)`** (`api_mouse` @ 00471840)

| call | effect |
|---|---|
| `mouse("lock")` | 0 = free, 1 = confined to window rect, 2 = relative mode |
| `mouse("lock", n)` | set it |
| `mouse("global")` / `mouse("global", b)` | per-window "global" flag (setpos uses global warp) |
| `mouse("show")` / `mouse("show", b)` | `SDL_CursorVisible` / `SDL_Show/HideCursor` |
| `mouse("setpos", x, y)` | warp to game coords (converted using the window scale and letterbox offset) |
| `mouse("window", p)` | bind player p's mouse to the current window |
| `mouse("cursor", surf)` / `mouse("cursor", sheet, sx,sy,w,h,hx,hy)` / `mouse("cursor", surf, ...)` | custom cursor from a surface or a spritesheet cell |

Game use: `mouse("show", bool)` (often) and `mouse("setpos")` (Steam Deck only). **PSP: show/setpos are no-ops,
lock returns 0.**

### 1.3 How the game drives input

- `data/code/data.lua`: `BUILD_TYPE="PC"` gives `PC=true` and `GAMEPAD_LAYOUT="PC"`.
- `gamepad.lua:440` `use_gamepad_layout("PC", true)` gives **INPUT_ASSIGNEMENT = PC layout** (lines 262-313).
  `code.lua:188` calls `controls(INPUT_ASSIGNEMENT)`. Later `adjust_to_gamepad()` only changes glyphs
  (butInfo / CONFIRM_BUTTON / `console_sheet`) and `defbtn("info",0,"c:back"|"c:touchpad")`.
  For PS types the game binds `info` to `c:touchpad` (`code.lua:190`, `gamepad.lua:361/366`).
- PC layout bindings (controller part):
  `validate c:a`, `cancel c:b`, `shoot c:rtrigger`, `special c:x`, `reload c:y`, `unsafe c:ltrigger`,
  `pause c:start`, `info c:back`, `leftPage c:lshoulder`, `rightPage c:rshoulder`,
  `leftStick{X-,X+,Y-,Y+} c:lstick:* + c:dpad:*`, `rightStick* c:rstick:*`, `lstickb c:lstickb`,
  `rstickb c:rstickb`. `ctrlr` = all controller inputs (used to detect activity), `mouse` = mouse buttons +
  some keys, `mouse_move` = `m:x, m:y`, `mx/my` = `m:x/m:y`. Keyboard-only debug buttons: `u p l o a d k r f ctrl shift
  test speed_up speed_down force_shoot force_aim`.
- Mouse/controller switching (`gamepad_ctrl`): `MOUSE` mode is entered when `btn("mouse")` or
  `mouse_move` fires. Controller mode is entered when `btn("ctrlr")` fires. At frame 5 a forced recheck
  switches to controller iff `#ctrlr("list") > 0`. `adjust_to_gamepad()` uses
  `ctrlr("which",0)` (0 means PC glyphs), then `ctrlr("hasrumble",gc)` and `ctrlr("type",gc)`.
  `ctrlr_list()` calls `defbtn("ctrlr", i, ...)`, `ctrlr("assign", list[i], i)` and `ctrlr("assign", cur, 0)`,
  then `btn("ctrlr", i)` to see which pad is active.
- Glyph selection by type: `"PS4"`/`"PS3"` use the PS glyphs + `console_PS4` sheet; `"PS5"` uses `console_PS5`;
  `"SwitchPro"`/`"NX"` use NX; `"SteamDeck"` uses Xbox glyphs + `console_SteamDeck`; anything else uses Xbox glyphs.
- Actions and the inputs they need:
  - movement / cursor / menus: leftStick (dpad is enough), validate, cancel
  - **aim: the right stick** is required. `ctrl_mode="aim"` iff `normR>0.5` (gamepad.lua:1013-1029), with
    `smoothAim = lerp(.., 0.5)` per frame.
  - shoot: `btnp("shoot")` in aim mode (rtrigger). special (decree/grenade/...): `btnp("special")`. reload: `btnp("reload")`
  - unsafe (allow risky moves, hold): `btn("unsafe")` (ltrigger)
  - view wands / souls / level-up bonus-malus / pick card: **leftPage/rightPage (L1/R1), held and released**
  - info (card inspect): `btnp("info")`. pause: `btnp("pause")`
  - `lstickb` (toggle danger zone) is console-only (`not PC`), so it is unreachable in this build. `rstickb` is DEV only.

### 1.4 PSP mapping recommendation

Expose **one virtual gamepad**: `ctrlr("count")=1`, `ctrlr("list")={1}`, `ctrlr("which",p)=1`,
`ctrlr("type",1)="PS4"` (PS glyph sheet; cross/circle/square/triangle match the PSP), `hasrumble=false`,
`name="PSP"`. Feed PSP buttons into the SDL-gamepad-named codes the PC layout already uses. Never
report mouse or keyboard activity (otherwise the game flips into MOUSE mode).

| PSP | emits code(s) | game action |
|---|---|---|
| Cross | `c:a` | validate |
| Circle | `c:b` | cancel |
| Square | `c:x` | special |
| Triangle | `c:y` | reload |
| R | `c:rtrigger` (value 1.0) | shoot |
| L (held 0.25 s, or with any other button) | `c:ltrigger` (value 1.0) | unsafe (hold) |
| L (tap: released within 0.25 s, nothing else pressed; only when the soul menu can open, else L is unsafe at once) | `c:rshoulder` held until X is released, O, another L tap, or the menu can no longer open (O is swallowed) | rightPage: soul menu as a toggle |
| Start | `c:start` | pause |
| Select (tap, released without L/R) | `c:back` + `c:touchpad` pulse for 1 frame on release | info |
| Select + L (held) | `c:lshoulder` (suppress ltrigger) | leftPage (wands, bonus cards) |
| Select + R (held) | `c:rshoulder` (suppress rtrigger) | rightPage (souls too, malus cards) |
| D-pad | `c:dpad:*` | leftStick X/Y (move cursor, menus) |
| Analog nub | `c:rstick:*` (deadzone ~0.25, rescaled 0..1) | aim (right stick) |

Rationale: the PC layout already binds the dpad to leftStick, so the single nub is free for
aiming. Aim mode switches automatically when the nub passes 0.5. In aim mode the game uses
leftStick (dpad) to cycle the inspected piece. The two shoulders map to the triggers because
shoot and unsafe are the in-game actions. Page actions are less frequent, so they go behind a Select chord. The
runtime must hold back the `info` press until Select is released without L/R; `info` only uses `btnp`, so a
1-frame pulse is enough. Alternative if Select-chording feels bad: Select = modifier only, and
info = Select+Triangle (GUESS UX).
Souls moved to a tap of L because Select+R held while pressing X was too awkward (user report on the E1000).
Rule for later mappings: Start/Select chords only for rare actions; prefer L/R taps or L/R combos. psp.lua
tells the platform when the menu can open (`psp_soulkey`) and shows the souls prompt as "L".
Unreachable or needless on PSP: lstickb/rstickb (console/DEV only), mouse, keyboard debug keys,
rumble, `catchtxt` cheats.

---------------------------------------------------------------------------------------------------

## Part 2: Audio

### 2.1 Engine model (verified)

- Output: one SDL audio stream, **48000 Hz, S16, stereo** (`DAT_00701924=0xBB80`, fmt 0x8010),
  pull callback `FUN_00449f40` mixes into int32 then soft-clips (`FUN_00449db0`):
  `x>0x7000: y = 0x8000 - 0x1000000/(x-0x6000)`, `x<-0x7000: y = 0x1000000/(0x6000-x) - 0x8000`.
- **16 channels** shared by sfx and music (`DAT_00701620`, 0x30 bytes each):

  | off | meaning |
  |---|---|
  | +0x00 | current sample (NULL = idle) |
  | +0x04 | u8 `is_music` flag |
  | +0x08 | u64 position, 32.32 fixed (high = frame index) |
  | +0x10 | u32 speed, 16.16 (0x10000 = 1.0). **0 = channel skipped (paused)** |
  | +0x14 | s8 pan -127..127 |
  | +0x15 | u8 volume 0..128 |
  | +0x16 | u8 loop |
  | +0x18 | u32 crossfade length (ms), 0 = none |
  | +0x1c | u32 crossfade start (SDL_GetTicks) |
  | +0x20 | u64 incoming position |
  | +0x28 | incoming sample (crossfade target) |
  | +0x2c | queued sample (`nxtmusic`) |

- Sample object: `+0 int16* stereo-interleaved frames` (so mono sfx are stored as stereo, at the **source rate**),
  `+4 frames`, `+8 u8 per-sample volume 0..128`, `+0xc step = 65536*srcRate/48000` (GUESS on the exact formula;
  used as `pos += step*speed` per output frame), `+0x10 srcRate`.
- Mixing is **nearest-neighbour** (no interpolation) at a variable rate. Per frame:
  `s = sample[pos>>32] * sampleVol >> 7`, then `pos += step*speed`.
  Channel gain: `vol==128 ? s*global>>7 : s*vol*global>>14`, with global = musvol for music channels and sfxvol
  for others (both 0..128).
  Pan: `pan<0` gives `R *= (pan+127)/128`; `pan>0` gives `L *= (127-pan)/128`.
- Music end-of-track (`FUN_00449a00`), with no crossfade: if queued, switch to it (pos 0, clear the queue). Otherwise
  if loop, rewind. Otherwise stop and clear `is_music`. **The queue wins over loop.**
  During a crossfade the old track loops or stops at its end and the incoming track follows the same queue/loop rule.
  The output is a linear lerp `old + (new-old)*t/len` in ms. At the end, incoming becomes current.
- sfx channels (`FUN_00449ce0`) never loop and go idle at their end.
- Auto channel pick (`FUN_004490a0`, channel<0): (1) the first idle channel with `!is_music`, (2) else the first idle
  channel at all, (3) else steal the non-music channel with the fewest remaining frames. Returns -1 if none.
- `lockaudio()/unlockaudio()` hold the stream lock so several calls apply atomically. Every setter also
  locks internally unless it is already held. On PSP, implement with a mutex.

### 2.2 Functions

**`newsfx(pattern [, vol=1])`**: with a pattern like `"assets/sfx/<*>.wav"`, loads every match. The name is the
`<*>` capture. `vol` is the per-sample volume. Returns an int (GUESS: count). It goes through the async loader
(`FUN_004b1580`, type 'w').
**`newsfx(name, file [, vol=1]) -> string`** loads one file under `name`. The game does this per file via
`watch("assets/sfx/<*>.wav", function(file,name) newsfx(name,file) end, 2)`.
**`newmus(pattern|name, file [, vol])`** is the same for music (type 'm', `.ogg`/`.wav`). The game calls
`newmus("assets/music/<*>.ogg")`. The PC exe decodes whole tracks to memory.
**`delsfx(name)`, `delmus(name)`**: unload. Not used by the game (and forbidden for mods).

**`sfxlen(name)` / `muslen(name)` -> seconds** = frames / srcRate. 0 and an error log if missing. Not used.

**`sfxvol([v [, name]])`, `musvol([v [, name]])`**: with no args, returns the global volume (GUESS: v = byte/128).
With `v`, sets the global sfx/music volume byte = `v<=0 ? 0 : v>1 ? 128 : round(128*v)` (default 128).
`(v, name)` sets that sample's own volume byte. The game uses
`musvol(MUTE or map(SET.music,0,11,0,VOL_MAX)^2)` (0..1; `true` becomes 0).

**`sfx(name [, ch=-1 [, vol [, pan [, speed]]]]) -> channel|-1`** (`FUN_0044ebe0` / `FUN_0044ee10`)
- `ch` is nil or <0 for auto, else used directly (it overrides whatever plays there and clears `is_music`).
- With 1-2 args: vol=1, pan=0, speed=1. With 3+ args: missing pan=0. Missing speed: with 4 args it is 1; with 5 args
  `lua_tonumber(nil)`=0, which refuses the play.
- **Plays only if vol>0 and speed>0.** Otherwise it returns -1. vol>=1 gives 128, else round(128*vol).
  pan<=-1 gives -127, pan>1 gives 127, else round(127*pan). speed: 1 gives 0x10000; speed <= 65535 gives round(65536*speed),
  else 0xFFFF0000.
- It starts at pos 0, sets `is_music=0`, and does not loop. It returns the channel index (0..15), or -1 on a missing sample or no channel.
- **Pitch/speed is used** (`_sfx(name,-1,vol,pan,speed)`): about 15 call sites, speed in roughly 0.5-1.5
  (`.5+hrnd(.02)`, `1+hrnd(.4)`, `.6`, `1.3-k*.1`, `1+e.t/500`). The PSP mixer needs variable-rate
  resampling (nearest neighbour matches the original).
- Game wrapper (`code.lua:15832`): `sfx(str, vol=1)` calls `_sfx(str, -1, fast and .25 or vol)`. Explicit channel
  3 is used for `card_land` and `tic`. The return value is never used.

**`music([name [, ch=-1 [, loop=false [, fade=0 [, sync=-2 [, start=0]]]]]]) -> channel|-1`** (`FUN_0044f140`)
- `music()` with no args stops every channel with `is_music` (immediate).
- `name` nil or `""` means "silence" (fade the channel to nothing).
- The channel comes from the same allocator (ch<0 means auto). If the channel was not a music channel, it resets
  `speed=1, vol=128, pan=0`. **chnlfx settings persist on music channels.** It sets `is_music=1` and `loop`.
- Start offset = `start*rate` frames, plus: sync=-1 adds this channel's current position; sync=0..15 adds
  channel `sync`'s position (or its incoming position during a crossfade). Then mod the track length.
- fade<=0 replaces immediately. fade>0 sets incoming=track, crossfade length `fade*1000` ms (rounded), start=now.
- Game wrapper (`code.lua:15812`): `music(s, fade_sec=1, loop=true)`. It returns early if
  `s==current_music`. **If `s` ends in "A"** it calls `_music(s,0,false,fade)` then `nxtmusic(s:sub(1,-2).."B",-1,true)`
  (an intro track followed by a looping body). Otherwise it calls `_music(s,0,loop,fade)`. Music is on **channel 0**.
  Other direct uses: `_music("fireplace",1,true)` (layer on ch1), `_music(nil,1)` and `_music(nil,1,1000)`
  (both stop ch1 *immediately*: the 3rd arg is loop, fade=0), and charnier (below).

**`nxtmusic(name [, ch=-1 [, loop=false]]) -> channel|-1`** (`FUN_0044f5d0`, binding @ 0046e9be)
- ch>16 gives an error `nxtmusic call failed: N is not a valid channel.` ch<0 picks the first channel with `is_music`.
- If the channel is a music channel, set `queued=name`, `loop=loop` (the current track switches at its end and
  the new loop flag applies to the queued track). Otherwise it plays `name` immediately (no loop, no fade).

**`chnlfx(ch|{ch,...}, param, value)`**: `"volume"` (0..1 to 0..128), `"pan"` (-1..1), `"speed"`
(16.16, 0 pauses). It accepts a table of channels. Errors on any other param.
Game (charnier.lua:135-151): under lockaudio it starts `charnier_A` on ch0 and `charnier_shop_A` on ch1,
queues their B parts, sets ch1 volume 0, then crossfades the volumes over 60 frames to switch
between the shop and normal music. **Two music streams play sample-synchronously.**

**`chnlprog(ch) -> seconds`**: `pos/(rate*2^32) + speed/65536*(now - last_mix_time)`, which interpolates between
callbacks. It uses the incoming track if the channel is idle but crossfading. 0 if idle. (The bound check is `ch>16`,
an off-by-one.) Not used by the game.

### 2.3 PSP notes

- Music is 26 OGGs at **48 kHz stereo**, 11-229 s each (chase 229 s ~ 44 MB decoded). **Stream** with stb_vorbis
  per channel instead of decoding everything. Up to about 4 simultaneous decoders: ch0 + ch1 (charnier, codex
  fireplace), each possibly crossfading.
  `music(...,sync,start)` seeking is unused by the game; queue/loop must be gapless.
- sfx: 189 WAVs, 22050 Hz mono 16-bit (one, `crystal_xpl.wav`, is 48 kHz stereo), about 31 MB raw in total.
  Too big for PSP-1000 RAM. Keep them mono (don't widen to stereo); consider 8-bit/ADPCM or
  load on demand.
- Mix at 44100 (PSP native): `step = 65536*srcRate/44100`. The same 16-channel nearest-neighbour mixer is fine on the
  Allegrex. Keep the soft-clip.

---------------------------------------------------------------------------------------------------

## Open questions

1. The exact per-frame button update (combining multiple bindings: max vs first; digital
   threshold use; `m:x/m:y` `down` semantics; meaning of the +0x38 btnclr latch). Not located; it is likely in the
   SDL event pump. The PSP impl can use max() and pressed = value > threshold safely.
2. Initial values of the axis auto-calibration record (`FUN_006cb890`), i.e. the effective deadzone.
3. The `c:a/b/x/y` alias table was not dumped (assumed a=south ...).
4. `ctrlr("sensibility", ...)` 3-arg argument order. `usingctrlr` meaning of state +0x30.
5. `newsfx/newmus` pattern-form return value. Getter scale of `sfxvol()/musvol()`. The exact formula for
   the sample step field (+0xc).
6. PSP UX: whether the Select-chord for leftPage/rightPage is acceptable. It needs playtesting of the wand/soul
   and level-up card screens.
