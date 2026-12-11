# Development

The README covers packing and playing. This page is for working on nxnative itself: how it is built, the script's options, running games on the Mac, and adding a game (per-game notes are in [dm/games](../dm/games/README.md#games)). Agent-oriented details (bring-up failure catalogue, graphics specifics, debugging recipes) are in [docs/agents](agents/README.md).

## How it works

| Part | State |
|---|---|
| Rewriter (`dm/tools/patch_nso.py`) | Runs unchanged on every module of every supported game. Per-build cuts are keyed by the module's build ID, in the profile's `patches.py` (a game's own modules) or `dm/tools/sdk_patches.py` (Nintendo's `sdk` modules). Profiles can opt verified cuts into [function matching](reference/rewriter.md#function-matched-cuts-for-unregistered-builds) across updates |
| Host (`dm/host`) | Stands in for the Horizon kernel and the system services the games call: threads and synchronization, memory, file system with transactional saves, HID, audio, movies (VP9 through libvpx, Vorbis sound through stb_vorbis), software keyboard, focus and lifecycle |
| Graphics (`dm/gfx`) | NVN on Metal. Ordinary and [tiled resolves](reference/rendering.md#tiled-multisample-resolves) share the recorded resolve path, including texture views. Shaders are extracted by `shader_split.py` from Nintendo's containers and from Unity's `Shader` objects, then translated offline. Mario: 16,266 of 16,268 shaders compile. Engage: 9,268 of 9,269. Games that render with Vulkan (Hades) or OpenGL (Digimon Story Cyber Sleuth) go through layers of their own on Metal (`dm/gfx/vk`, `dm/gfx/gl`) |
| Audio | Games that carry the SDK's audio renderer (Mario) run it in-process; games that use AudioOut directly (Engage: Wwise) feed it straight. Output goes through Core Audio (default on iOS, `DM_AUDIO=1` on the Mac) |
| Input | iOS: the touch gamepad (hidden while a physical controller is connected) and physical controllers; shaking the phone shakes the controller (its six-axis sensor, `hle_hid.c`; the accelerometer in `DmGamepad.m`, threshold `DM_SHAKE_G`, 1.5 G by default). Mac: scripted input (`DM_KEYS=<seconds>:<button>,…`, `Shake` for a shake, with `DM_KBD=<text>` answering the system keyboard; `DM_REC=<file>` records what the player does in that syntax, [05](agents/05-debugging.md#scripted-input-and-thread-scheduling)) or `DM_WINDOW=1` for a window with keyboard input (Space shakes; Shift + arrow keys move the right stick, the arrow keys alone are the D-pad; key map in `front_mac.m`) and physical controllers (face buttons by position as on the iPhone, a Nintendo pad by its labels: `pad_apple.h`). On the Mac and iOS each controller is a player of its own, for local co-op: the first one connected is player 1, together with the keyboard (iOS: the touch gamepad and the phone's gyro), the next player 2, and so on up to 8 (`pad_slots.h`); a controller that is removed frees its player and gets it back when it reconnects, and the log names each one's player and npad (`controller 'Xbox Wireless Controller' connected: player 2 (npad 1)`). Player 1 is the Handheld npad in handheld mode and No1 docked, player n is No n; the game's supported npad ids decide how many play (`hle_hid.c`): a one-player game gets every controller as player 1, and a controller past a game's last player is not used. `DM_PAD_MERGE=1` makes every controller player 1, as before (on iOS from `Documents/env.txt`); `DM_KBD_PLAYER=own` makes the keyboard player 1 on its own, with the controllers from player 2 on. The window goes fullscreen from its green button or ⌃⌘F; `DM_FULLSCREEN=1` starts it that way. In fullscreen, a screen whose refresh rate is not a multiple of the game's (144 or 165 Hz) runs at one that is (120 Hz) until the window leaves fullscreen; `DM_SCREEN_MATCH=0` keeps its rate. The drawable follows the window in pixels (fullscreen at the screen's resolution); `DM_METAL_HUD=1` shows Apple's performance HUD (on the iPhone too, from `Documents/env.txt`). The left mouse button is the touchscreen, on the 16:9 picture. Motion: a controller with a gyroscope drives its player's six-axis sensor (`motion_apple.h` → `dm_motion_set`, `hle_hid.c`; orientation from the gyro with tilt correction toward gravity, `motion_fusion.h`), and on iOS the phone's own device motion drives player 1's while no controller supplies fresh motion (`DmGamepad.m`, in the Switch frame: the pad view's own frame on iOS 27 and later (`deviceMotionBody`), turned for the screen's orientation before that ([The phone's motion in the picture's frame](reference/services.md#the-phones-motion-in-the-pictures-frame)); `DM_PHONE_MOTION=0|1|auto`; `1` selects only the phone). On the Mac, a Switch Pro Controller whose GameController motion is empty can use passive HID reports instead (`motion_pro_mac.h`; `DM_MOTION_HID=0` turns this reader off). This requires exactly one Pro in each API so it can use the same player slot without guessing; multiple Pros retain GameController input. Raw HID has its own orientation and nominal sensor scales; hardware validation of the reworked reader remains open ([Pro Controller fallback](reference/services.md#switch-pro-controller-advertises-motion-but-sends-zeroes)). `DM_MOTION_AXES` / `DM_MOTION_ACC_SIGN` apply only to GameController. Each source keeps its own orientation. Without live motion the sensor lies flat as before. `DM_MOTION_LOG=1` logs player 1's mapped sample once a second per source; `DM_MOTION_AXES` (e.g. `x,-z,y`) and `DM_MOTION_ACC_SIGN=-1` remap a controller whose axes differ, `DM_MOTION_GAIN` sets the tilt correction (0.5), `DM_MOTION=0` turns motion off (the NSP script's `--no-motion` builds it in). The console's own sensor (`SevenSixAxisSensor`, read in handheld mode) still reports no states. In handheld mode the touches also drive `hid::GetGestureStates` (taps, presses, pans, swipes, pinches and rotations recognized by the host, `hle_touch.c`) |
| iOS app | One unsigned IPA for iPhone and iPad. The rewritten code is embedded in the executable; the shader libraries, the RomFS and the game icon are inside the app. A settings screen comes before the game (`Launcher.swift`, drawn from `dm/launcher.json`, which `dm/games/settings.py` writes from `dm/games/settings.tsv`); the host's loading starts at app launch meanwhile, and the frame rate and render scale go into the frame step state when the game starts (`loader.c` `dm_fps_state_apply`) |
| Known gaps | Conditional render is always drawn; `MultiDraw*IndirectCount` waits on the CPU for the GPU-written count; geometry shaders do not translate. TBDR optimizations are off by default (they don't understand bindless textures yet). No amiibo. On the Mac, Mario's menu and dialogue text render blank (fine on the iPhone) |

## Cheats

How a Switch with Atmosphère runs cheats, and where this host differs, is in [Cheats on a Switch](reference/cheats.md).

Atmosphère-format cheat code files (`atmosphere/contents/<title ID>/cheats/<build ID>.txt` files that cheat sites share) apply to the running game (`dm/host/hle_cheats.c`): the file of the running build is chosen by the first 16 hex digits of the main NSO's build ID (FFCC 1.0.1: `DF154E1D08E39646`), from a folder holding either the flat `<build ID>.txt` layout, the Atmosphère tree under it, or both. The Mac window (`DM_WINDOW=1`) has a **Cheats** menu: each `[Name]` cheat is a checkmark row that toggles when clicked, a `{Name}` master code is always on and not toggleable, a cheat the VM cannot run shows its reason (`unsupported opcode FFF`) and stays off, and with no file of this build the menu lists `No cheats for build …` plus each other build's `.txt` in the folder as `another version of the game` (all disabled; `DM_CHEATS_ANY_BUILD=1` loads one, with a `[RED]` warning). The menu also reloads the file in place (**Reload cheats**, ⌘R) and opens the folder (creating it when missing). Which cheats are on is remembered per build in `<build ID>.enabled` (one name per line) in the folder, restored at the next launch. A cheat that writes code does so on the Mac only, and never over a word the rewriter changed or moved (`main.changed.tsv` beside the modules, written by `patch_nso.py`): such a cheat turns off with the reason ([what the host does differently](reference/cheats.md#what-this-host-does-differently)). The menu's first item **Show Cheats Window** (⌘⇧C, or `DM_CHEATS_WINDOW=1` at launch) opens a **Cheats panel** (`dm/host/front_mac.m`, `DmCheatsPanel`), a floating utility panel beside the game. A click never takes the key window from the game, so the game keeps keyboard and controllers; the panel takes the keyboard only while the player types in its search field or a value field: Return gives it back with the value applied, Escape gives it back with the typed value abandoned, and a click anywhere else in the panel never keeps it. It shows:
- a header with the build and its version ("1.0.3 (build E1D8…): 18 cheats, 5 on", or "No cheats for …"), and a line with **Restore** in safe mode;
- **Cheats On** (the master switch), **Select All** / **Deselect All** (plain cheats only: never masters, disabled cheats, "set" cheats or the off half of a pair; both off while Cheats On is off) and a search field that filters by name and section;
- the rows: section headers, labels, one row per cheat (an on / off pair is one row without its " - on"; a "set" cheat has an **Apply** button; an "ask" cheat a value field; ⓘ shows the cheat's dry run and note below the rows), then the cheats the compiler left out, the other builds' files with their versions, and, with no file of this build, the anchored sources with a **Copy Command** for compiling them;
- **Reload**, **Open Folder**, **Find Cheats…** (this game's files in Ryujinx's mods tree, the yuzu family's load trees and SD cards' Atmosphère trees, this build's first) and **Report** (the load report).

A `.txt` or `.cheats.toml` dropped on the panel (from a Finder window in the background: the panel hides while another app is in front), or picked in Find Cheats…, is copied into the cheats folder and the file reloaded: a build-ID name keeps its name, any other `.txt` (also one named after the title ID) becomes this build's after the player confirms, and a file already there is kept as `.bak` (replacing an older `.bak`). Find Cheats… lists only files named after a build ID, so Ryujinx's `enabled.txt` stays out. The menu shows the same rows in short, with Cheats On and, in safe mode, Restore Saved Cheats. Every click, a menu toggle and a ~1 s timer while the panel is visible refresh it. Closing the panel only hides it; its place and size are remembered. The enabled cheats run once per presented frame and at ~60 Hz from a host thread whenever the game is not presenting: one pass reads the keys once, then runs the masters, then the enabled cheats in file order, with the registers and the saved values reset once per pass and shared between the cheats, as dmnt's one concatenated program has them (a pointer chain compiled by `cheat_anchor.py` zeroes its register 15 behind itself for that reason); each cheat is still its own program, with its condition depth and loop tops (word indexes into its own words) starting fresh, so an unclosed block in one cannot swallow the next cheat's words, and a loop end without its start jumps to the first word of its own cheat, never into another cheat's. A failed conditional block is skipped like the reference's. An access to memory that is not mapped (a pointer the game has not set yet, at start-up or on a loading screen) is ignored as on a Switch: a load leaves the register as it was, a conditional compares against 0, a store writes nothing, and the cheat stays on and retries next pass; the first failure of a cheat logs one `[RED]` line, every one is counted, and the row shows ` (no effect: N accesses out of mapped memory)` while the cheat's latest pass had one (the note goes on the first pass without). A run of hex digits is cut into 8-digit words wherever whitespace falls, as dmnt reads it (`0400000000123456` is two words). A line that mixes code words with a token that is not one, or holds hex digits that are not whole words (`0400000`, `dead beef`), turns its cheat off (`malformed line N`): a silently dropped word could be a begin or an end whose absence leaves a body running every frame. A cheat that names the heap before the game's first `SetHeapSize` waits (logged once): it runs as soon as the game opens its heap. Writes into main's code pages go through a writable alias of the whole image (`mach_vm_remap`, same physical pages) mapped when a cheat file is picked: the game's own mapping never changes protection, so a running core cannot fetch a page mid-toggle (RWX is denied on Apple Silicon, and toggling the original page race-faults fetches, found on FFCC), and a run without a cheat file never maps one. If the alias fails to map the writes fall back to the per-page mprotect toggle with a `[RED]`, and every code-page write is passed through `sys_icache_invalidate`.

Switches:

- `DM_CHEATS=<folder>`: cheats folder. Default `<DM_ROOT>/cheats` (the game's work folder). A flat folder and the Atmosphère tree both work.
- `DM_CHEATS_ANY_BUILD=1`: with no file of this build, load the folder's single `.txt` of another build with a `[RED]` warning that addresses may be wrong.
- `DM_CHEATS_ON=<name>,…`: cheats turned on by name at launch (case-insensitive; the `<build ID>.enabled` states still apply).
- `DM_CHEATS_DEBUG=1`: log every write the cheats make (cheat name, bytes, value, guest address), and with no file of this build the other-build `.txt` list.
- `DM_CHEATS_WINDOW=1`: open the Cheats panel at launch.

Implemented opcodes, all with the reference's word order and block-skipping (`dmnt_cheat_vm.cpp`):
- 0 store static, 1 (the six memory comparisons), 2 end/else, 3 loop, 4/5 load register (a load narrower than 8 bytes keeps the register's upper bytes, as dmnt's does), 6 store static to a register address, 7 legacy arithmetic, 8 key-press conditional (a 28-bit mask of keys held on any controller: button bits 0–15, stick directions 16–23; the Joy-Cons' SL / SR on 24–27 are never held here, no input source reports them), 9 register arithmetic (add, sub, mul, shl, shr, and, or, not, xor, move, and float add / sub / mul / div at width 4 or 8, with a register or an immediate operand; the result truncated to the width, an unknown math type storing 0, a shift count taken modulo 64 as the Switch's own core does where dmnt's C++ leaves it undefined);
- A, store register, with its six offset types and the increment;
- C0, register conditional, against memory, a static value or another register;
- C1 / C2, save and restore of registers (one by index, or by a 16-bit mask; save, restore, clear the saved value, clear the register): the 16 saved values reset once per pass like the registers and are shared by the cheats of the pass the same way;
- C3, static registers: a cheat reads 0x00–0x7F and writes 0x80–0xFF; they persist across passes and are cleared when a file is loaded. On a Switch an overlay tool fills the readable ones; nothing does here yet, so a cheat reads 0;
- C4, extended key-press conditional (a 64-bit mask; bits above 23 are never held here): with auto-repeat as 8, without it met only on the pass where the mask became fully held, against one previous-keys value shared by every C4 of the pass and set at the end of each pass that ran a VM cheat (a pass of only never-decrease cheats leaves it), as dmnt's static is (a dry run never changes it).

The others (pause/resume, the debug log) mark the whole cheat `(unsupported opcode N)`, shown disabled in the menu and never run; so does an instruction whose last words are missing (`truncated`), where dmnt would run the whole words and end the pass. An else at depth 0 turns its cheat off (dmnt aborts there); an end at depth 0 is a no-op; a loop that never ends (a counter of 0) is stopped by a step cap and turns its cheat off, where dmnt's VM thread stays blocked. The memory-type nybble selects dmnt's regions from the host's own layout: 0 main NSO, 1 heap (a cheat that names it before the game's first `SetHeapSize` waits, logged once), 2 alias (virtual address memory), 3 aslr (the whole guest block), 4 absolute, 5–F main. What an access reaches is the kernel's rule as on a Switch, restricted to the game's own memory: a read any page of the guest block or of a module (a stack, the alias region, another NSO or NRO), a write main (through its alias), the opened heap, another module's data and bss, or any other mapped guest page, never another module's code or read-only data nor the host's key page. Pages the game maps and unmaps while a pass runs (stacks, the alias region) are copied through the kernel (`vm_read_overwrite`, `vm_write`), which fail instead of faulting on a page gone in between; the heap goes through `hle_svc.c`'s map lock as before. The state files (`<build ID>.enabled`, the safe-mode flag) are written by a serial dispatch queue, never on the presenting thread, in the order they were asked.

On top of the format (`hle_cheats.c`; the `dm_cheat*` calls of `dm.h` give them to a front end, the Mac panel above):
- **Labels and sections.** An entry without code words is a label, not a broken cheat: a credits line, or EdiZon's `[--SectionStart:Name--]` / `[--SectionEnd:Name--]`, whose entries in between carry that section. A header glued to the previous code word (`00000008[Next]`, found in a cheat-site file) still starts its own entry. Code words on the header's own line belong to the entry, as in dmnt. An entry whose lines were all dropped as prose is broken (`no code words`), not a label.
- **On / off pairs.** "X - on" / "X - off" entries (also "X on", "X (off)", …, or a pair the meta file names) are one switch. Turning the on half on turns the off half off. Turning it off runs the off half, the restore, for one pass. A saved state is kept as it is.
- **Duplicate names.** `<build ID>.enabled` saves the second entry of a name as `Name #2`, and so on. A plain name, as older files have it, turns on the next entry of that name that is still off. One-pass cheats ("set", a pending restore) are never saved as on.
- **The meta file.** `<build ID>.meta.tsv` beside the file ([Cheats that survive game updates](#cheats-that-survive-game-updates)) adds per entry:
  - its section, note and type, and its on / off pair;
  - a typed value the panel may set ("ask", within its bounds, written into the program words the meta file names and kept in `<build ID>.values`);
  - "set" cheats that run one pass and turn themselves off;
  - never-decrease: a host action on a typed address that puts back the highest value seen since it was turned on (signed and float types compare as such). Atmosphère's VM keeps no state of a cheat between passes, so the `.txt` holds an empty entry that other engines show as a label.

  The meta file also gives the display versions and lists the cheats the compiler left out, with their reasons.
- **Toggles of a new build.** A compiled file (one with a meta file) of a build without `<build ID>.enabled` takes its toggles, by name, from the newest other build's `<build ID>.enabled` whose meta file names the same source.
- **Dry run.** `dm_cheat_preview` lists what a cheat would write right now (`main+0x5607AAE (2 bytes): 37 -> 999`), or why nothing (a condition not met, a patch whose code is not the original any more, an access that fails). It replays the cheats a pass runs before it, so its registers are a real pass's; it writes nothing and changes no state.
- **Master switch.** A `.cheats-off-<title ID>` file in the folder stops every cheat of that game, masters included, without touching the toggles.
- **Safe mode** (Mac only: an iOS or Android app usually ends killed; the Android launcher keeps the switches itself, [docs/frontends.md](frontends.md#cheats)). While some cheat runs, the folder holds `.cheats-running-<title ID>`; a clean exit (`exit`, or `dm_host_exit` before its `_exit`) removes it. A launch that finds it starts with every cheat off, masters too, with a `[RED]` line. The saved toggles are kept, and come back when the player restores them or turns a cheat on.
- **Load report.** `dm_cheats_report` gives the counts, duplicate names, ignored or split lines, carried-over toggles, safe mode, the master switch, left-out cheats, and Atmosphère's limits (0x80 cheats, 0x100 words per cheat, 0x400 enabled words: a Switch refuses past them, this host does not).

`dm/host/tests/t_cheats.c` covers the opcodes and this layer on a synthetic image.

### Cheats that survive game updates

`scripts/cheat_anchor.py` carries cheats from one build of a game to another. An Atmosphère file names fixed offsets of one build. The script first converts such a file into a version-independent source, `<game>.cheats.toml`, where each address is described by the game's own code. Then it compiles that source into the plain `<build ID>.txt` of any build. It needs only the build's `ExeFS/main`, which the NSP script extracts to `<title ID>_build/extract/v<version>/ExeFS/`. The compiled file is ordinary Atmosphère text: this host, a Switch, Ryujinx and yuzu forks all run it.

```
python3 scripts/cheat_anchor.py import E1D8B399B787AE41.txt --nso <build folder>/extract/v196608/ExeFS/main -o FFCC.cheats.toml
python3 scripts/cheat_anchor.py compile FFCC.cheats.toml --nso <another build's ExeFS/main> -o <cheats folder>
python3 scripts/cheat_anchor.py check FFCC.cheats.toml --nso <ExeFS/main>    # the report only
```

- **Anchors** (written by `import`, kept at the end of the source):
  - *data*: the nearest address at or below the target that the code references, plus a field offset. The nearest keeps the offset from crossing into an unrelated variable. The anchor stores up to four adrp + add / ldr / str pairs that compute it, in functions identified as below. With `deref = true` the pairs compute `.data` slots, and the anchor is the target of their relative relocations (RELA or RELR; FFCC's stats live in the object behind such a slot). At least two references must agree on the address (one when there is only one) and none may disagree. An anchor with a single reference is reported as weak, and so is one whose agreeing references were found only among identical copies by order.
    - The anchor lies in the target's own segment (`.rodata`, `.data` or `.bss`, from the NSO header). An object never spans two segments, and an update moves them apart: a `.rodata` base for a `.data` target would land wrong once `.rodata` grows. `compile` also refuses an anchor whose field offset crosses into another segment.
  - *code*: the words one cheat writes in one contiguous run (they move together), with their original words.
  - *cave*: the zero padding between the end of the text and the read-only data, kept at the same distance before the read-only data. ASM cheats put their own code there.
- **Finding a function:**
  1. a unique function with the same length and fingerprint (its body and its direct callees): the test of the rewriter's [function-matched cuts](reference/rewriter.md#function-matched-cuts-for-unregistered-builds) (`dm/tools/nso_match.py`);
  2. this tool's first fallback: a unique function with the same body digest alone (a callee changed);
  3. its second fallback: a window of 9 to 33 relocation-masked instructions around the site that occurs once in the whole text.

  The first way that finds a candidate decides. No approximate similarity is used. A code site's original words must match at the new place, raw or, when only relocation bits moved, masked. A relocated word may be overwritten only by:
  - its restore, which writes this build's own word;
  - a branch token;
  - a word with no address bits: NOP and other hints, MOVZ / MOVN / MOVK, register-only data processing, RET, FMOV register / immediate (`carries_address_bits`). Any other word would keep the old build's address bits, so it is refused.

  The same rule holds for patches and for stores inside `code` programs, gated or not. Some more rules apply to every write into the code:
  - Each write is checked by the whole word it leaves, 1- and 2-byte writes included.
  - A new word that takes the page of an adrp up to 8 instructions before it (an add / ldr / str on the adrp's register) is bound to its build. Its low page bits hold only there, because the data can move inside its page while the code does not.
  - Only opcode 0 literals carry values into the code. A register store (opcode A) into the code, or a store offset by a register the cheat sets (r0 included: the VM always adds it), stays bound to its build.
  - An opcode 1 compare with a moved word's authored original compares with this build's word, so an "if still original" gate still opens.

  Identical copies of a function are taken in address order. The copy is confirmed when the window finds the same one, refused when the window points to another, and otherwise reported as weak (`by order: weak`). Data references are checked by decoding the adrp pair at the found place.
- **Cheats** in the source, in file order:
  - `target` + `type` (u8…u64, s8…s64, f32, f64) + `action` + `value`, where the action is one of:
    - `freeze`: written on every pass;
    - `set`: the meta file marks it to be applied once;
    - `min` / `max`: an opcode 1 comparison, which is unsigned, so only unsigned types;
    - `never-decrease`: nxnative's host only. It puts back the highest value seen (static targets; the `.txt` gets an empty entry, the meta file the type and the `address`).

    `value = "ask"` with `min`, `max` and `default` marks the value for the panel to ask for. A target can be a pointer chain, `[anchor+0x8]+0x38` (freeze and set only). The chain uses register 15 and zeroes it afterwards, because dmnt runs all enabled cheats as one program. `import` turns a single store into data into this form.
  - `patch`: stores into the code and the cave.
    - Each word is guarded with "if it still holds this build's original" (`--plain` drops the guards, for build-time baking). The optional off entry puts the originals back.
    - A B / BL to outside the run it is written in is a token (`bl:cave+0x10`), re-encoded per build.
    - A B.cond / CBZ / CBNZ / TBZ / TBNZ (the "flip b.ne to b.eq" cheat) whose target lies in the site's own function stays as written. `compile` writes it only when that function was found by fingerprint or body digest, which implies the same layout; a window match is refused. Any other PC-relative word aimed outside the cheat's own words is refused.
    - The NSP script puts the rewriter's output of the build at `<title ID>_build/patched_v<version>/main.patched.bin`. When it is there, a word the rewriter changed is reported: the guard leaves such a word alone. A patch that changes other words as well is skipped whole, because the guards would apply a partial hook (`--plain` writes all of them).
    - `import` merges an "X - on" / "X - off" pair whose off entry restores exactly the on entry's code sites. Both names, their order and their master flags stay (`master`, `off_master`), so saved toggles stay valid.
  - `code`: any other program, kept word for word with `{anchor+offset}` tokens in place of its main-relative addresses.
  - `label`: an empty entry (a credits line). `section` puts EdiZon's `[--SectionStart:Name--]` / `[--SectionEnd:Name--]` entries around a run of cheats.
  - Addresses that cannot be anchored, such as heap or alias addresses or a store into the code indexed by a register, keep their words. They come with `builds = [...]` and compile only for those builds. A program the decoder cannot read is kept the same way and written word for word on those builds.
  - Words glued together (`0400000000123456`) are split into 8-digit words, as Atmosphère reads them. A line with no code word is prose (a credits or author line) and is ignored with a warning, as the host ignores it; a token of hex digits only counts as a cut code word. Any other token on a code line makes the cheat malformed: it keeps the token, is bound to its build, is listed with its line, and never compiles. Dropping the token instead could lose an end-of-block word and let an open conditional swallow the next cheats.
- **Outputs:**
  - `compile` writes `<build ID>.txt` and `<build ID>.meta.tsv`. The meta file has one row per entry: kind, section, type, action, value, ask bounds, the program words that hold the value, on/off pair, how each anchor was resolved, and the reason a cheat was skipped. Its header names the source and the builds' display versions.
  - Only an unchanged `.txt` that this source compiled is rewritten. The meta file records the `.txt`'s SHA-256 and the source's name. A hand-made, edited or other source's `.txt` is kept: the output goes to `<build ID>.txt.new`, or with `--replace` the old file is kept as `.orig`.
  - Skipped cheats are left out of the `.txt` with a `[RED]` line in the report. Weak resolutions are listed, and so is a cheat over Atmosphère's 0x100 words, which a Switch refuses (the guards make patches longer).
  - Exit status: 0 everything resolved, 2 some cheats skipped (or, for `import`, kept bound to one build), 1 an error.
  - `import` refuses a file named after another build unless `--assume-build`; its unanchored cheats then stay bound to the file's own build. A file named after the game's title ID names no build, so it is taken as written for the NSO's build. `import` also counts the writes into the code that put back the word already there (restore entries): evidence that the file belongs to the NSO's build.
- **Not yet:** `min` / `max` and never-decrease through pointer chains, anchors by IL2CPP names. Validation on FFCC and 13 Sentinels: [Cheats carried across game updates](reference/rewriter.md#cheats-carried-across-game-updates).

## Guest memory SVCs

`dm/host/hle_svc.c` serializes heap resizing, physical map/unmap, stack
map/unmap and memory queries with one memory-state lock. The alias bitmap is
the source of committed/free runs for `QueryMemory` and of committed-byte
accounting. With `mem_map_limit`, heap growth and physical maps check the same
application-pool budget; overlapping maps charge only newly committed pages.
Unexpected host protection failures abort before publishing state, including
the `SetHeapSize` fail-fast check from PR #127.

`MapMemory` borrows opened heap memory, committed alias memory or writable
static-module data until an exact unmap copies it back. Another borrow,
decommit, heap shrink or permission/attribute request cannot invalidate that
source. Queries report its original state with borrowed attribute bit 0 and
no user permissions. The implementation still copies bytes: source permissions
are logical, and native host pages cannot isolate adjacent 4 KiB slices.
Dynamic NRO backing is rejected because reload can restore it outside this
ownership lifetime. Host-created guest threads allocate their stack backing
through SDK malloc and free it after SDK thread destruction/copyback. Physical
recommit may overlap a borrowed source: SDK allocators extend committed windows
this way, and existing committed bytes are preserved.

A host-page exposure bitmap preserves lazy zero-fill on first commitment.
Later commits clear only newly committed logical slices, preserving live
neighbors on a 16 KiB host page. GPU dirty tracking is notified when a mapping
opens a host page and before stack copyback. The SDK retains address-region
reservation ownership and its existing build patches.

`make -C dm/host/tests GAME=<id> run` includes the production-dispatcher memory
tests, real GPU dirty-tracker integration and heap-probe log compatibility.
The focused targets are `heap_size`, `memory`, `memory-dirty`, `memory-profile`
and `memory-tsan`; `memory` includes undefined-behavior and address sanitizers.
The heap-probe check imports the production profile reader and needs only the
Python standard library; LZ4 is loaded when decoding NSO files.

## Continuous integration

`.github/workflows/tests.yml` runs host and CPU graphics tests, Python tool
tests, Mac builds for NVN/Vulkan/OpenGL profiles, and iOS source compilation.
It also runs the CPU texture layout/deswizzle test (`dm/gfx/tex/tests/t_tex`)
and the host's `tsan` and `memory-tsan` targets for audio and memory races.
The texture format test (`t_fmt_mtl`) creates Metal textures and stays local.
All five macOS jobs, including the sanitizer job, run with the toolchain the
project supports: Xcode 27.2 on GitHub's `xcode-27` image, named by path in
`DEVELOPER_DIR` so a new default Xcode on the image does not change CI. The
jobs that compile Metal first install the selected Xcode's separate Metal
Toolchain component (`xcodebuild -downloadComponent MetalToolchain`), which
the image does not include. The build check then compares the Metal compiler
with `dmsh_chain.lock` (`own_compilers.py --check-metal`), and
`dm/tools/tests/test_ci_toolchain.py`
keeps the workflow, the image, README and the NSP script naming the same
Xcode: raising the toolchain changes them together.

A separate `sanitizers` job builds the same tests again with sanitizers, each
build in a folder of its own (`build/asan`, `build/tsan`, `asan/`): every host
unit test and the CPU texture test under AddressSanitizer and
UndefinedBehaviorSanitizer (`asan`), and the host tests that start threads under
ThreadSanitizer (`tsan-threads`). Documented exceptions live in
`dm/sanitizers/`: ASan and UBSan in `ignorelist.txt` (compile time), TSan in
`tsan.supp` (run time). These cover custom HLE sections, synthetic NRO offsets,
an intentionally unjoined test and uninstrumented CoreAudio synchronization.
The job fails on other findings. The initial header-alignment, AudioUnit
publication and thread-registration bugs were fixed and their suppressions
removed ([audio](reference/audio.md#unaligned-command-headers-during-layout-probing),
[AudioUnit publication](reference/audio.md#audiounit-construction-before-output-publication),
[thread registration](reference/threads.md#publishing-a-new-threads-scheduler-fields)). To run it
locally (about a minute on an Apple-silicon Mac):

```sh
make -C dm/host/tests GAME=010015100B514000 -j8 asan tsan-threads
make -C dm/gfx/tex/tests asan
```

A new finding is fixed, not listed, unless its cause lies outside the code under
test (an uninstrumented system framework, a test fixture); then it gets an entry
with its reason. A fix removes any existing entry in the same change: the job
then checks the repaired code. A change to `ignorelist.txt` rebuilds the ASan tests.

A `coverage` job measures which lines the tests run, and reports only: no
threshold fails it. It builds the host unit tests and the CPU texture test again
with clang's source-based coverage (`make coverage`, into `build/cov` and `cov/`;
`dm/sanitizers/coverage.mk`), and runs the tool tests (`dm/tools/tests`) under
coverage.py over `dm/tools`, `dm/gfx/tools`, `dm/games` and `scripts`
(configured in `pyproject.toml`, pinned in `.github/requirements/coverage.txt`).
`dm/tools/coverage_report.py` turns the reports into the job summary: line
coverage per area, the 15 largest files and, on a pull request, the changed lines
the tests run and those they do not. The C areas list only the files a test
compiles. The raw reports are the job's `coverage` artifact. Locally (about two
minutes on an Apple-silicon Mac, most of it the tool tests):

```sh
make -C dm/host/tests GAME=010015100B514000 -j8 coverage
make -C dm/gfx/tex/tests coverage
python3 -m pip install -r .github/requirements/coverage.txt   # in a venv
DM_GAME=010015100B514000 python3 -m coverage run -m unittest discover -s dm/tools/tests
python3 -m coverage combine && python3 -m coverage json   # writes coverage.json
python3 dm/tools/coverage_report.py --host dm/host/tests/build/cov/coverage.lcov \
    --textures dm/gfx/tex/tests/cov/coverage.lcov --python coverage.json --base main
```

A separate iOS job uses XcodeGen and the production project template to compile
`Launcher.swift`, link the complete app and stage synthetic resources. It uses
tiny zero-filled embedded modules, needs no game files or keys, and neither
signs nor installs the app. This checks build integration, not game execution.
To reproduce it with Xcode and XcodeGen installed, choose a new scratch folder:

```sh
GAME=010015100B514000 python3 dm/ios/tools/build_smoke.py --output /path/to/scratch/ios-smoke
```

Generated projects and Xcode build products stay in that folder; the host profile
header is generated under `dm/host/gen/` as usual. CI uploads failure logs.
GPU regression tests still run locally with `make -C dm/gfx/tests GAME=<id> run`.

`.github/workflows/lint-python.yml` lints `scripts/` and the Python tools under
`dm/` with ruff (rules for bugs, never reformatting) and type-checks them with
pyright in basic mode (`pyproject.toml`). It is a ratchet: today's findings are
in `dm/tools/lint_python_baseline.tsv`, so it fails only on a new finding, or on
a fixed one still listed there. Astral's ty, a faster type checker, can replace
pyright once it is stable. With the pinned tools in a new venv:

```sh
python3 -m venv /path/to/lint-venv && /path/to/lint-venv/bin/pip install -r .github/requirements/lint.txt
/path/to/lint-venv/bin/python3 dm/tools/lint_python.py            # the check CI runs
/path/to/lint-venv/bin/python3 dm/tools/lint_python.py --update   # after fixing findings: shrink the baseline
```

The baseline never gains entries: fix a new finding, or silence it on its line
(`# noqa: <rule>`, `# pyright: ignore[<rule>]`) with a reason. Only a raised tool
version in `.github/requirements/lint.txt` rewrites it (`--rebaseline`). On pull
requests, only the checker whose pinned release version increased may gain
baseline entries or counts. Comments, dependency updates and checker downgrades
do not allow growth.

`scripts/bug_report.py` (`-h`) collects the logs, versions and settings a bug report needs into one zip ([CONTRIBUTING.md](../CONTRIBUTING.md#reporting-a-problem)); it reads an allow-list of text files only.
For a Mac app, it reads the name, title ID and game version from `Info.plist`, lists the chain folders in `Contents/Resources/msl`, and includes both the player's and the bundle's `env.txt`. Recorded `DMCommit` and `DMChain` values take precedence; `dm/mac/pack_app.py` and `dm/ios/tools/build_ipa.sh` write them (the packing checkout's short hash, `+dirty` with uncommitted changes to tracked files, and the chain of the libraries the app carries), and the host logs them at start (`build: commit …, shader chain …, profile …`). An app without a commit stamp (packed before these keys) reports its commit as unknown. The collector's checkout and chain are labeled separately. An NSP build lists available chain folders under `shader/cache` (Mac), `shader/ios` (iOS) and `shader`; old cached folders do not identify the chain that ran. The 4 MB file limit and 20 MB bundle limit include `report.md` and truncation markers; space for the report is reserved before logs are collected. Explicit `.keys` inputs are refused.

`scripts/clean_metal_cache.py` (`-h`, `--dry-run`) frees the internal disk of the build folders Metal's pipeline archive compiler leaves in `getconf DARWIN_USER_CACHE_DIR`/`com.apple.gpuarchiver`, up to about 127 MB for each archive flush of a Mac run, which the host cannot remove itself ([Metal's build folders left by pipeline archive flushes](reference/shaders.md#metals-build-folders-left-by-pipeline-archive-flushes)). It removes only folders idle for an hour and older than every running `dmhost`; `scripts/regress.py` runs it too.

`.github/workflows/fuzz.yml` fuzzes the Python parsers of files a player
supplies, nightly and by hand (never on pull requests): the RomFS image reader
(`romfs.py`), the control data (`nacp.py`), the NSO loader, the shader
containers of `shader_split.py` (BNSH, BAHS, MSHD, SARC / Yaz0, GLSLC, SDF,
[NXSD](reference/shaders.md#nxsd-single-stage-shader-containers),
[NXVS / NXFS](reference/shaders.md#mediavision-wide-mvgl-archives-and-nxvs--nxfs--nxcs-shader-containers),
ARH1 and the others `scan_blob` recognizes) and the Unreal paks and shader
archives of `uepak.py`. Each harness, `dm/tools/fuzz/fuzz_<parser>.py`, builds
its seeds in code and mutates them for 60 s; nothing comes from a game. A
finding is an exception other than the parser's declared rejection (each
harness's docstring says which), a hang or an oversized allocation. Its input
goes into `dm/tools/fuzz/corpus/<parser>/`, and `dm/tools/tests/test_fuzz_corpus.py`
replays the corpus with the tool tests on every pull request; an open finding
has a row in `dm/tools/fuzz/known.tsv` (its signature, its issue) and replays as
an expected failure until the parser is fixed, when the row comes out. Locally,
`python3 dm/tools/fuzz/fuzz_romfs.py --time 300` runs a harness: with atheris
(`.github/requirements/fuzz.txt`) coverage-guided, without it on a blind random
engine. atheris has no macOS wheel; it builds from source with an LLVM that
ships libFuzzer (Apple's Clang does not):

```sh
python3 -m venv /path/to/fuzz-venv && /path/to/fuzz-venv/bin/pip install lz4
SDKROOT=$(xcrun --show-sdk-path) CLANG_BIN=/path/to/llvm/bin/clang CC=/path/to/llvm/bin/clang CXX=/path/to/llvm/bin/clang++ \
  /path/to/fuzz-venv/bin/pip install 'git+https://github.com/google/atheris@e36da74cf42b5834c4e31d7cabb58d796695d29f'   # 3.1.0 (Python 3.14 support) has no source release on PyPI
/path/to/fuzz-venv/bin/python dm/tools/fuzz/fuzz_shader_split.py --time 300 --findings /path/to/scratch/findings
```

`.github/workflows/lint-c.yml` checks the C and Objective-C of `dm/host` and
`dm/gfx` on a Mac (the sources need the macOS SDK), in about five minutes. It
builds a compile database from dry runs of the Makefiles, then runs clang-tidy
with the bug-finding checks of `.clang-tidy` and clang's static analyzer. That
is a ratchet like the Python one: `dm/tools/lint_c_baseline.tsv` counts the
findings per file and check (no line numbers, so moving code changes nothing),
and the job fails when a file has more findings of a check than listed, when it
has fewer (a fixed finding still listed), and when a pull request's baseline
grew over its base's. So the baseline only shrinks: a new finding is fixed, or,
when it is a false positive, silenced on its line with `// NOLINT(<check>)` and
a reason. Apple's toolchain has no clang-tidy: use the LLVM release CI
