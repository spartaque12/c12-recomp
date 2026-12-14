# C-12: Final Resistance (PS1) — static recompilation

<a href="https://recomplauncher.com/game/c12-recomp"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

An unofficial fan project, not affiliated with or endorsed by Sony Interactive Entertainment.

The game's MIPS executable is translated ahead of time to C, compiled with MSVC and linked against a native
runtime (`runtime/`). No game data is shipped: everything is read from your own disc image (`cue=` in `c12.ini`).

## Screenshots

Classic (the game's own renderer, 4:3) and remastered (native 3D renderer, 16:9), the same frame; Tab switches
between them in game.

![Classic vs remastered: alley](docs/screens/alley_wipe.webp)

![Classic vs remastered: street](docs/screens/street_wipe.webp)

| Classic | Remastered |
|---|---|
| <a href="docs/screens/alley_classic.jpg"><img src="docs/screens/alley_classic.jpg" width="420"></a> | <a href="docs/screens/alley_remastered.jpg"><img src="docs/screens/alley_remastered.jpg" width="420"></a> |
| <a href="docs/screens/street_classic.jpg"><img src="docs/screens/street_classic.jpg" width="420"></a> | <a href="docs/screens/street_remastered.jpg"><img src="docs/screens/street_remastered.jpg" width="420"></a> |

## Download (you need your own disc)

Get the ready-to-play build from [Releases](https://github.com/spartaque12/c12-recomp/releases/latest), unzip it,
and run the exe for your disc:

* `c12_usa.exe`: the US release (SCUS-94666); 60 Hz, 30 game frames a second.
* `c12.exe`: the European release (SCES-03364); 50 Hz, 25 game frames a second.
* `c12_rus.exe`: the Russian release (SCES-03426); 50 Hz, 25 game frames a second, Russian text and speech.

The first time, point it at your `.cue` file. The release exes contain the game's recompiled code; no game data is
included. Make the `.cue`/`.bin` image from your own disc with a disc-imaging tool that writes raw BIN/CUE (for
example ImgBurn: "Create image file from disc"). This project does not link to or help with game images from
anywhere else.

**With [RecompLauncher](https://recomplauncher.com/game/c12-recomp):** install it from the launcher and pick your `.cue` on the
setup screen; any of the three releases works, and the launcher starts the right exe for it (`--disc <path to .cue>`). Its
settings, memory card backups and folders come from `recomplauncher.json`.

## Build from source

The repository itself contains **no game data and no game code**: the recompiled sources (`gen/`) are produced on
your machine from your own disc image.

    python tools\extract_disc.py "<Track 1>.bin" disc     # extract the disc's files once
    copy c12.ini.example c12.ini                           # then set cue= to your .cue
    powershell -File build.ps1                             # recompile + build (VS 2022 Build Tools, CMake, Ninja)

**US release (SCUS-94666):** `c12_usa.exe` plays the North American disc. It runs the game as released there:
60 Hz video and 30 game frames a second (the European one: 50 Hz, 25), which divides evenly into 60, 90, 120 and
240 Hz displays and headsets. Extract it into `disc_usa\`, set `cue_usa=` in `c12.ini` and build with
`build.ps1 -Region USA` (`gen_usa\`, `build_usa\`). The runtime and mods keep naming game code by its European
address; `tools\region_map.py` matches the two executables (1666 of 1706 functions) and the US build translates
(`runtime\region.cpp`, mod API 7 `addr()`).

    python tools\extract_disc.py "<USA Track 1>.bin" disc_usa
    powershell -File build.ps1 -Region USA

**Russian release (SCES-03426):** `c12_rus.exe` plays the Russian-language European disc: the European program
rebuilt with Russian text, so its code sits at shifted addresses too (1705 of 1706 functions matched). Timing is
the European one (50 Hz, 25 game frames a second). Extract it into `disc_rus\`, set `cue_rus=` in `c12.ini` and
build with `build.ps1 -Region RUS` (`gen_rus\`, `build_rus\`). The HD texture pack works as on the European disc
(the same matches through the first level); any texture redrawn with Russian text keeps its original look.

    python tools\extract_disc.py "<Russia Track 1>.bin" disc_rus
    powershell -File build.ps1 -Region RUS

Recommended: the [HD texture pack](https://drive.usercontent.google.com/download?id=1V-yUDHBOOER6eeMb6mEISXu1vibefYNk&export=download).
Unpack it so the `.png` files sit directly in the `hd_textures` folder, not in a subfolder (any DuckStation-style `texupload-*` pack works).

## Run / build

    build\c12.exe                 # play (settings in c12.ini; any key can be overridden: --scale 6)
    build\c12.exe --disc X.cue    # play this disc, any release (that release's exe beside it takes over)
    .\build.ps1                   # regenerate gen\*.c from the disc EXE and rebuild
    .\build.ps1 -NoRecomp         # rebuild the runtime only

Hotkeys: **Tab** = switch classic / remastered presentation, **F1** or **Esc** = settings menu (all options live,
rebindable keys, save to `c12.ini`), **`** (hold) = fast-forward, **Alt+Enter** / **F11** = fullscreen, **F5** = save state, **F9** = load state, **F6** / **F7** = previous / next save state slot (1-9).

Default keyboard + mouse (rebind in the menu, Controls tab): WASD or arrows = move, mouse = camera (right stick),
left click or Space = attack / accept (Cross), right click = first-person view (R2), Left Shift or middle click =
lock on / strafe (R1), Q or mouse wheel = cycle weapons (L1), E = Square, F = Circle, R or Backspace = Triangle (back),
C = L2, Enter = Start, G = Select. Controllers work at the same time (analog sticks + rumble): Xbox, DualSense, DualShock 4, Switch Pro and most others, through SDL. Saves go to
`saves\card1.mcd`, a standard raw memory-card image (readable by emulators).

## Features

**Recompilation**
* The whole main EXE and the level overlays (`RELOCS\*.LVB`) run as native code. Overlays are recompiled
  position-independently (`gen/<name>_*.c`) and bound when the game relocates them (checksum-verified; a modded LVB
  falls back to the interpreter automatically). Code reached only through the interpreter is logged to
  `interp_entries.txt`: add main-EXE addresses to `seeds_main.txt` (overlay offsets to `seeds_<name>.txt`) and rebuild.
* High-level BIOS: no BIOS image needed. The game's fibres run as native coroutines. The memory card is a real raw card
  image (`saves\card1.mcd`, readable by emulators) and file I/O doesn't wait.
* The whole game is playable start to finish, in classic and remastered view and with the first-person mod.

**Remastered graphics** (Tab switches between classic and remastered)
* Native 3D renderer (`runtime/level3d.cpp`, `gpu3d.h`): the level geometry, every object model (hero, enemies,
  weapons, doors, crates: per-part matrices, the game's lighting and fog), effect meshes (control panels, lamps,
  screens, with the PS1's stacking order kept), the sky dome, blob shadows and bullet marks are read from the game's data
  and drawn as real 3D triangles. They get a depth buffer, per-pixel perspective and near-plane clipping instead of the
  game's screen-space projection, subdivision and sort order. Sprites, particles, lines and the HUD still go through the
  PS1 path and are depth-tested against the native scene at the depth of their sort slot. Options: `level3d`
  (also in the menu), `n3_parts` (debug mask: 1 level, 2 effects, 4 objects, 8 sky, 16 shadows and marks),
  `n3_depth_ps1`.
* Internal resolution up to many times native (`scale`), optional bilinear filtering and DuckStation `texupload-*`
  HD texture packs (`hd_textures`).
* Widescreen and ultrawide: real wider field of view at any aspect ratio from 4:3 to 32:9. `widescreen=1` turns it
  on and `aspect` gives the shape: `16:9` (default), `21:9`, `32:9` (experimental), any `W:H` such as `3440x1440`,
  a number, or `auto` to fill the window or monitor whatever its shape (the setting for ultrawide monitors: a
  3440x1440 panel is 2.39:1, not exactly 21:9). Also in the menu ("Aspect ratio") and on the command line
  (`--aspect 21:9`). The view-frustum corner rays (80065db8) are widened so geometry at the screen edges isn't
  culled. Screen-facing effects (lamp glows) stay on their lamps at any aspect ratio and field of view. HUD, menus,
  inventory and map panels are re-proportioned and anchored automatically (`hud_fix`).
* Menus: item icons are drawn by the native renderer with perspective-correct textures, steady sub-pixel positions and
  smooth spinning.

**Smooth motion**
* The game's logic is fixed-step at 25 Hz. `interp=1` (default) draws a motion-interpolated in-between frame for every
  game frame: 50 pictures a second at correct game speed, with about 20 ms extra display delay. The camera and every
  object part are blended between game frames, and rotations stay rotations.
* `smooth_present=1` (default; Video tab) gives the window a picture on every monitor refresh (60, 144, 240 Hz...),
  with the native scene blended to that moment.

**Controls and comfort**
* Keyboard + mouse with rebindable keys, controllers (Xbox, DualSense, DualShock 4, Switch Pro and most others, through SDL 3) with analog sticks and rumble (can be switched off) at the same time; the controller's camera stick can be inverted on either axis (`pad_invert_x`, `pad_invert_y`).
* Raw mouse camera in third-person view, a camera auto-centre toggle, and mouse aim in the scope view and on gun turrets
  (own speed setting).
* Settings menu (F1 / Esc) with every option live and saved to `c12.ini`. Also fast-forward, fullscreen, and fast
  loading (`cd_fast`).
* Sound: SPU with console-like interpolation and reverb, CD-XA audio.

**Save states**
* F5 / F9 / F6-F7 (also in the settings menu with a slot picker). `states\slotN.c12s` holds the whole running game,
  including the native stacks of its coroutines. A state therefore only loads into the same build of c12.exe with the
  same mods: rebuilding makes older states unusable. Loading a state doesn't touch the memory card.

**First-person mod**
* Play the whole game from the hero's eyes with the normal controls. You get CS-style movement, direct mouse look and
  shots that go to the crosshair. Climbing, ladders, ledges, crouching and gun turrets all work.
* The view steps aside for cutscenes and menus. The hero's body is hidden.
* Options: a clean scope view (R2) without the scan lines, tint and hum, field of view, eye height and crouch drop,
  and walking speed while aiming.

**VR mod**
* Any OpenXR headset, with real stereo at the headset's refresh rate: the native 3D scene is drawn for each eye and
  blended between game frames.
* Head look, a floating HUD, and menus and films on a virtual screen.
* Motion controllers, with the weapon in your hand and a laser that shows where shots go. Snap or smooth turn.

**Modding**
* Native DLL mods with hooks on any game function, a Mods tab with their settings, and disc file replacement.

## Layout

How it all works (recompiler, overlays, BIOS, fibres and save states, the native renderer, smooth motion, the
US port, VR): [docs/TECHNICAL.md](docs/TECHNICAL.md).

| Path | What |
|---|---|
| `tools/recomp/` | The recompiler: function discovery, jump tables, MIPS → C |
| `gen/` | Generated on your machine by `build.ps1` from your disc (not in the repository): main EXE (1704 functions) + 25 overlays (~3900), `*_map.txt` = function lists |
| `runtime/core.cpp` | Memory map, scheduler, IRQs, dispatch, interpreter fallback |
| `runtime/bios.cpp`, `memcard.cpp` | High-level BIOS (no BIOS image needed), memory card image (file API + raw sectors) |
| `runtime/gte.cpp` | GTE with widescreen projection |
| `runtime/gpu*.cpp`, `hdtex.cpp` | GPU front-end, D3D11 renderer, software reference renderer, HD textures |
| `runtime/level3d.cpp`, `gpu3d.h` | Native 3D renderer: level, object models, effect meshes as real 3D triangles |
| `runtime/spu.cpp`, `cdrom.cpp`, `hw.cpp` | Sound, CD-ROM + XA, timers/DMA/pad |
| `runtime/game_c12.cpp` | Game-specific glue: fibres → native coroutines, frame pacing |
| `runtime/savestate.cpp`, `costack.cpp`, `ctxswitch.asm` | Save states; coroutine stacks at fixed addresses |
| `runtime/mods.cpp`, `c12_mod_api.h` | Mod loader and native mod API |
| `re/` | Local reverse-engineering notes and a Ghidra decompilation of the EXE, made from your own disc (not in the repository) |

## Modding

* `mods\disc\<PATH>` replaces a disc file, `mods\disc\<PATH>@<HEX>` patches it at a byte offset
  (e.g. `mods\disc\PROJFILE.MWD@1A2000`).
* `mods\*.dll` — native mods. Every original function can be hooked by its PSX address;
  see `runtime\c12_mod_api.h` and `mods_src\example_mod.c`. A mod can register itself and its settings
  (on/off switch, sliders) for the **Mods** tab of the settings menu, change the field of view and a few
  runtime options; settings are stored in `c12.ini` as `mod.<name>.<key>`. One hook per game function.
  Build all mods with `mods_src\build_mods.ps1`.
* `mods_src\first_person.c`: a first-person view mod. The eye sits at the hero's head while the normal
  controls keep working, with CS-style movement and direct mouse look. The hero faces the view, so shots go to the
  crosshair. Climbing, ladders, ledges, crouching and turrets all work. The mod steps aside in cutscenes and menus.
  It hides the body and has an optional clean scope view (R2) without the scan lines, tint and hum, and an adjustable
  field of view.
* HD textures: DuckStation `texupload-*.png` packs in the `hd_textures=` folder.

## VR (OpenXR headset)

`mods\vr.dll` (source `mods_src\vr`, build `mods_src\vr\build_vr.ps1`) plays the game in a headset through any OpenXR
runtime (SteamVR, Oculus/Meta, WMR, Virtual Desktop...). Switch it on in the settings menu, Mods tab ("VR"); F8 recentres.
`openxr_loader.dll` must be next to it in `mods\`.

* Real stereo: the runtime draws the last world frame once per eye at the headset's rate (72-120 Hz) from each eye's
  own pose and lens. The native 3D scene (level, characters, objects, effects, sky, shadows) is re-projected per eye
  and blended between the game's 25 Hz frames, so head motion is always smooth; sprites, glows and lines are moved
  into each eye at their sort depth.
* With the first-person mod the camera turns with your head: W/A/S/D and aiming follow where you look, the mouse
  turns the body. Without it the head looks around the game's own camera.
* The HUD floats in front of you; menus, loading screens and films are shown on a screen ahead. Both are drawn
  into the eye pictures (some runtimes, such as SteamVR with a PSVR2, did not show separate panels). Tab (classic
  view) is off while VR is on; the level is drawn as wide as the headset sees (`vr_frustum`, degrees of margin).
* Settings (Mods tab): world scale, render scale, HUD and screen distance / width.
* Testing without a headset: `--vr_test 1` with test screenshots writes both eyes and the HUD; `mods_src\vr\README.md`
  describes the simulated OpenXR runtime (`vr_xr_test_runtime.dll`, captures of what each eye sees). With
  `XRTEST_PSVR2_FOV=1` it reports a PSVR2's field of view and render size.
* Frame timing (for stutter): `vr.log` gets a summary every 10 s - what a headset frame costs on the CPU and GPU, how long the
  game's own frame takes between headset frames, skipped refreshes. With the environment variable `C12_VR_TIMING_CSV` set,
  `vr_timing.csv` next to the exe gets a row per headset frame (columns described in `mods_src\vr\vr_mod.cpp`).
* Motion controllers (Touch, Index, Vive, WMR, HP Reverb, simple): left stick move, right stick turn (30 degree
  snaps or smooth), right trigger fire / accept, left trigger crouch, right grip lock on, left grip next weapon,
  A use, B back, X scope view, Y Select, menu Start, right stick click look. Shots go where the right controller
  points (a laser beam shows it, stopped by walls); with the first-person mod the weapon is in your hand. A short
  rumble on firing. Keyboard / mouse / pad keep working.
* Comfort: snap or smooth turn, the HUD follows your head lazily (or fixed to the view), all in the Mods tab.


## Notes

* `texpage-*` and `vram-write-*` replacement images are not used (only `texupload-*`).
* The mask-bit test (a rarely used GPU feature) is not implemented in the D3D11 renderer.
* 2D effects drawn inside the 3D scene (not through the HUD layer) are still stretched in widescreen.
* Debug / tests: `--headless --hw --frames N --shots DIR --every K --input tests\input2.txt` runs scripted tests
  (button scripts live in `tests\`);
  `--load_state FILE`, or `--state_file FILE` with `--save_state_at FRAME` / `--load_state_at FRAME`;
  `--store_watch ADDR` logs writes to a guest address with call stacks. Mods must be built with `/GS-`
  (see `c12_mod_api.h`).

## License

The project's own code (recompiler, runtime, tools, mods) is under the [MIT License](LICENSE). C-12: Final Resistance
and its code and data belong to their owners and are not part of this repository. Dear ImGui (MIT), xxHash
(BSD-2-Clause), SDL 3 (zlib) and the OpenXR loader (Apache-2.0 OR MIT) keep their own licences.
