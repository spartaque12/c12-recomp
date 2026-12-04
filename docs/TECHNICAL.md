# How C-12 Recomp works

C-12: Final Resistance (SCE Cambridge, PlayStation, 2001) runs here as a native Windows program. The game's
MIPS R3000A code is translated ahead of time into C, compiled with MSVC and linked against a hand-written
runtime that stands in for the console: memory, interrupts, timers, the BIOS, the GPU, the GTE, sound and the
CD-ROM. Nothing of the game is in this repository: the C code is generated on your machine from your own disc.

This document is a tour of the parts that turned out to be interesting. Addresses are those of the European
executable (SCES-03364) unless noted.

- [1. The recompiler](#1-the-recompiler)
- [2. Level overlays](#2-level-overlays)
- [3. The runtime](#3-the-runtime)
- [4. Fibres and save states](#4-fibres-and-save-states)
- [5. The native 3D renderer](#5-the-native-3d-renderer)
- [6. Widescreen](#6-widescreen)
- [7. Smooth motion at any refresh rate](#7-smooth-motion-at-any-refresh-rate)
- [8. HD textures](#8-hd-textures)
- [9. Three releases, one set of addresses](#9-three-releases-one-set-of-addresses)
- [10. Mods](#10-mods)
- [11. VR](#11-vr)
- [12. Debugging tools](#12-debugging-tools)
- [13. Limits](#13-limits)

## 1. The recompiler

`tools/recomp/recomp.py` reads the executable (and each level overlay) and writes C.

- **Discovery.** It starts at the entry point and at a short list of seed addresses (`seeds_main.txt`), follows
  calls and branches, and recovers `jr` jump tables from the code that indexes them. A function is the closure
  of blocks reachable from its entry through local control flow, so odd layouts (shared tails, fall-through
  into another function) simply duplicate code instead of breaking.
- **Output.** Every function becomes `void f_main_<addr>(Ctx*)` over a context of the 32 registers, HI/LO
  and the program counter. Branch delay slots are emitted inline before the jump. Direct calls become C calls;
  returns are C returns. Indirect jumps that cannot be resolved statically go through `jump_out`, which looks
  the target up in the function table.
- **Timing.** Each emitted block adds its instruction count to a cycle counter (`ADV(n)`), and functions and
  loop heads check whether a scheduled event is due (`CHK()`). The scheduler then runs timers, VBlank, DMA,
  CD-ROM and SPU events like an ordinary emulator, without stepping instructions one by one.
- **Hooks.** Each function is wrapped: `f_..._<addr>` calls a hook if one is installed, else the original body
  `o_..._<addr>`. That is how the runtime and mods replace or extend game functions by address.
- **Fallback.** Code the static pass did not find runs in an interpreter (`runtime/core.cpp`). Each such entry
  is logged to `interp_entries.txt`; adding it to the seeds and rebuilding makes it native.

The main executable comes out as about 1700 functions, the 25 level overlays as about 3900 more.

## 2. Level overlays

Each level carries its own code in a relocatable file (`RELOCS\*.LVB`) that the game loads at a different
address and fixes up itself. The recompiler emits these position-independently: every address inside the
overlay is `B + offset`, with `B` (`ovl_<name>_base`) a run-time variable. The runtime hooks the game's
relocation routine (800612b8), checksums the loaded image and, if it matches the disc's file, sets `B` and
switches the overlay's functions to native code. A modified level file does not match and runs in the
interpreter, so code mods to levels keep working.

## 3. The runtime

- **Memory and scheduler** (`core.cpp`): 2 MB RAM, scratchpad, I/O registers, an event scheduler driven by the
  cycle counter, interrupts, DMA.
- **High-level BIOS** (`bios.cpp`): no BIOS image is needed; the A0/B0/C0 function tables are implemented in
  C. One bug is worth telling. At boot the game's controller library asks the BIOS for its exception handler
  (C0 table, entry 6), reads two instructions inside it (`lui`/`addiu` at +0x70 and +0x74) to compute an
  address, and installs a five-instruction hook there. With placeholder handlers that computed address landed
  in the middle of the game's effect-drawing code at 80080028. Nothing noticed until a cutscene in the bunker
  tunnel drew an effect through that code, jumped into the controller routine and spun forever: black screen,
  music still playing. The emulated BIOS now gives the exception handler a realistic shape, so the library
  patches a harmless spot. A write watch with guest call stacks (section 12) found it in one run.
- **GPU** (`gpu.cpp`, `gpu_d3d11.cpp`, `gpu_sw.cpp`): a front-end that walks the game's display lists, a
  Direct3D 11 renderer at any internal resolution and a software reference renderer for tests.
- **GTE** (`gte.cpp`): the geometry coprocessor in C, with the console's division table, and hooks for the
  widescreen projection.
- **Sound and disc** (`spu.cpp`, `cdrom.cpp`): SPU with interpolation and reverb, CD-ROM with XA audio
  streams; loading can be sped up (`cd_fast`).
- **Memory card** (`memcard.cpp`): a raw 128 KB card image, used both through the BIOS file API and raw
  sector access.

## 4. Fibres and save states

The game runs several cooperative threads ("fibres") that switch on their own stacks. In the runtime they are
native coroutines (`costack.cpp`, `ctxswitch.asm`): each fibre has a real host stack at a fixed address.

That makes save states possible without understanding every fibre: a state (`savestate.cpp`) stores the
emulated machine plus the native stacks of all fibres, and restores them byte for byte. For the return
addresses on those stacks to stay valid, `c12.exe` is linked without ASLR and without CET shadow stacks, and
mods are loaded at fixed addresses and built without stack cookies (`/GS-`). The cost: a state loads only into
the same build of the exe and mods.

## 5. The native 3D renderer

The PS1 draws in 2D: the GTE projects vertices to the screen, the game sorts polygons into an ordering table,
and the GPU fills screen-space triangles without a depth buffer and with affine textures. That is where the
console's wobble, warping and sorting errors come from.

In the remastered view (`level3d.cpp`, `gpu3d.h`) the runtime instead reads the game's scene from RAM each
frame and draws it as real 3D:

- **The level:** the game walks its cell grid and lists up to 150 visible cells; each cell's faces, materials
  and lighting are read and drawn with depth.
- **Objects:** the hero, enemies, weapons, doors and crates are drawn by a model renderer with per-part
  matrices; those matrices are captured and the parts drawn natively, with the game's lighting and fog.
- **Effect meshes, sky dome, blob shadows and bullet marks** the same way.

Everything is drawn with a depth buffer, perspective-correct textures and near-plane clipping. What still goes
through the PS1 path (sprites, particles, lines, the HUD) is depth-tested against the native scene at the depth
of its ordering-table slot, so a flame behind a wall is hidden by the wall. Tab switches to the classic view,
the game's own renderer.

The camera, the screen stretch and the field of view come from the game's view structure (*800efde0), so mods
that change the camera (first person, VR) change both renderers.

## 6. Widescreen

- **Projection:** the GTE's horizontal projection is narrowed by (4/3) / aspect (`g_ws_scale`: 3/4 at 16:9,
  4/7 at 21:9), which shows a wider horizontal view at the same vertical one. The aspect is `aspect` in c12.ini
  (16:9 by default, or the window's own shape with `aspect=auto`), kept within 4:3 to 32:9; `video_aspect()`
  is the one place that knows it, and everything else (frustum rays, native renderer, HUD layout, window
  viewport) follows `g_ws_scale` linearly.
- **Saturation flag:** the game throws away polygons whose projected X saturates (far off-screen). Up to 16:9
  the flag is raised exactly when the original 4:3 projection would have raised it. Wider than that, the 4:3
  test would reach into the sides of the picture, so the tested X is scaled by `g_ws_scale / 0.75`: the
  off-screen margin stays what it is at 16:9. `ws_flags=2` restores the strict 4:3 test for comparison
  (`ws_flags=0` tests the squeezed coordinate).
- **Visibility:** the game culls by four frustum corner rays built from a fixed 160x120 half-screen (80065db8).
  Widening those rays is enough for the extra screen area to get its geometry.
- **HUD and menus** (`hud_fix`): 2D layers are recognised (the HUD's own small ordering table, or any list
  while no 3D is on screen) and their elements re-proportioned and anchored to the screen edges instead of
  stretched.

## 7. Smooth motion at any refresh rate

The game logic runs at a fixed 25 frames a second (30 on the US disc). Two layers make it look smooth:

- **In-between frames** (`interp=1`): the native scene of the two newest game frames is kept; between them the
  camera and every object part are blended (rotations stay rotations).
- **A picture per refresh** (`smooth_present=1`): while the game waits for its next frame, the window gets a
  new picture on every monitor refresh, the newest display lists drawn again with the scene blended to that
  moment.

The blend is on a steady timeline: each game frame is stamped with the emulated console's VBlank clock (not
when the emulation happened to reach it), and each picture shows the moment of its display time minus a small
delay that follows how far ahead pictures run. Three frames are kept so that moment always lies between two of
them. Timing the blend by arrival instead made motion speed up and stall, which a VR headset at 120 Hz showed
plainly.

## 8. HD textures

DuckStation-style `texupload-*` packs are supported (`hdtex.cpp`): a replacement is keyed by the hash of the
VRAM upload that carries the texture, the hash of its palette and a rectangle inside the upload. Two details
matter for speed:

- PNGs are decoded on a background thread, starting as soon as the game uploads the texture they replace; the
  original is drawn until the replacement is ready.
- The native renderer groups opaque triangles by texture before drawing. With a pack, almost every triangle of
  a level uses another image, and drawing them in the game's order cost one draw call per triangle (a VR
  headset at 120 Hz dropped to 62 frames a second; grouped, 120).

## 9. Three releases, one set of addresses

The US release (SCUS-94666) is the same program as the European one with small edits, so its code and data
sit at shifted addresses. `tools/region_map.py` pairs them:

- **Functions** whose instructions match once jump targets and absolute addresses are masked (1666 of 1706),
  plus edited functions found by their first instructions.
- **Data addresses** from the identical functions: the same instruction forms an absolute address (lui + offset
  or gp + offset) in both.

The table becomes `runtime/region_usa.inc`. The runtime and mods name everything by European address through
`GA()` (`region.h`), which is the identity in a European build and a lookup in a US build (`build.ps1 -Region
USA`, `c12_usa.exe`).

The comparison also shows what the US conversion changed: timers rescaled by 1.2 (25 to 30, 75 to 90 in the
weapon code), and screen constants for the 240-line NTSC picture (256 to 240, 128 to 120). Animations that
step once per frame were left alone, so effects run 20% faster on the US disc, as on a US console.

The Russian release (SCES-03426) went through the same tools: the European program rebuilt with Russian text,
1705 of 1706 functions matched (`runtime/region_rus.inc`, `build.ps1 -Region RUS`, `c12_rus.exe`). Only a few
functions were edited: the text-table loader (it lost the hard-coded web address strings), the character
conversion for memory-card titles, and two near them; the code after them is shifted by 48 to 108 bytes. It keeps
the European timing. `region.h` holds one table of the three releases (boot file, program, `c12.ini` key), which
drives the `--disc` hand-over between the three exes and their messages.

## 10. Mods

- **Native DLL mods** (`mods\*.dll`, API in `runtime/c12_mod_api.h`, example in `mods_src/example_mod.c`):
  hook any game function by its address, call game functions, read and write RAM, add settings to the Mods
  tab of the menu, change the field of view, and (API 4 and later) take part in VR. Addresses are European;
  `addr()` translates data addresses in a US build.
- **Disc file replacement:** `mods\disc\<PATH>` replaces a file on the disc, `mods\disc\<PATH>@<HEX>` patches
  one at a byte offset.
- **First-person mod** (`mods_src/first_person.c`): the game's third-person camera keeps running for the game
  logic (ladders, boxes and cutscenes rely on it), while the view is moved to the hero's head, the hero faces
  where you look so shots go to the crosshair, and the scope view can drop its scan lines and tint.

## 11. VR

`mods\vr.dll` (`mods_src/vr`) runs an OpenXR session on the renderer's Direct3D 11 device and takes over frame
pacing: while the game waits for its next frame, the mod renders headset frames.

- **Stereo:** the runtime records each world frame's display lists and native scene, and replays them once per
  eye from that eye's pose and lens, at the headset's rate. Flat primitives are moved into each eye at their
  sort depth.
- **Head look:** with the first-person mod the head turns the game camera; each frame's head turn is taken out
  of its camera before frames are blended, and the eye adds the head pose of the moment, so looking around is
  as smooth as the headset.
- **Controllers:** the right controller aims (shots follow its ray, a laser beam stops at walls) and holds the
  weapon; sticks and buttons map to the pad.
- **HUD and menus** are drawn into the eye images (a panel ahead of you, a screen for menus and films).

Without a headset the mod can be tested against a simulated OpenXR runtime (`mods_src/vr/test`) that composes
and saves what each eye would see.

## 12. Debugging tools

Command-line options that made this work possible:

- `--headless --hw --frames N --input script.txt --shots DIR --every K`: scripted runs with screenshots
  (button scripts in `tests\`).
- `--store_watch ADDR`: logs every write to a RAM word, with the guest call stack.
- `--trace_fn ADDR`: logs calls of a function with its arguments and call stack.
- `--ramdump N`, `--dbg_frame N`: RAM dump and the frame's display list as text.
- `--save_state_at` / `--load_state_at`: save states inside scripted runs.
- `C12_PROFILE=1`: a sampling profiler that writes `profile.txt` at exit.

## 13. Limits

- Code the static pass misses runs in the interpreter until it is added as a seed.
- Sprites, particles and lines (fire, sparks, the HUD) are not interpolated: they move at the game's rate.
- `texpage-*` and `vram-write-*` replacement images are not used, and the GPU mask-bit test is not
  implemented in the Direct3D 11 renderer.
- Save states belong to one build of the exe and its mods.
