# WebBug2 — notes for coding agents

Spider-Man 2 (Xbox, World) native PC port (`port/`, GPL-2.0) and its Simplified Chinese version (`l10n/`, data
CC BY-NC-SA 4.0). Read `docs/DEVELOPMENT.md` first: layout, how the port runs, build, tests, the language patch.
Machine-specific notes (paths, deployment, progress log) go in `CLAUDE.local.md`, which git ignores.

## Rules

- **No game data in the repository.** Never add `default.xbe`, `*.iso`, `*.pak`, analysis databases, dumps, test
  output, or text/pictures copied from the game. The language patch holds only new bytes. Run
  `python tools/publish_check.py` before committing (the pre-commit hook in `.githooks/` runs it on staged files).
- **Translation data.** `l10n/loc/` is exported from the translators' proofread files; do not edit translations here
  without being asked. English text is never stored: `l10n/tools/prepare_src.py` reads it from the player's disc.
- **Frame rate.** The game steps its logic by real time: no frame interpolation, no halving per-frame constants, no
  forced present intervals in `pace_swap`. 60 fps only through the game's own `0x4BF938`.
- **Vertex shader constants.** Only changed registers are sent (`draw.cpp` `upload_vs_constants`). Compiled shaders
  `def` HLSL constants into c0–c191, which then count as unknown (`vshader.cpp` `note_def_registers`). After the
  port changes device state itself (`SetVertexShader`, state block `Apply`, reset) call `forget_sent_shaders()` /
  `forget_sent_state()`. To rule constants out, compare with `SM2_VSC_FULL=1`.
- **Full-screen passes.** ps_2_x uses `fullscreen_pass` (XYZRHW); ps_3_0 (loops, `tex2Dlod`) needs vs_3_0 in D3D9
  and must go through `post_pass`. Both restore the game's device state.
- **Build.** Win32 only, through the CMake presets; the build folder path must be ASCII. Zero errors, zero warnings
  (the `ci` preset uses `/WX`).
- **Tests run hidden.** Start the port with `--background` (hidden window, no focus, ignores `sm2.ini` except
  `game_path`); never drive the user's windows. Keep static analysis, background test results and real play apart
  when reporting.
- **Git.** The repository owner decides about commits and pushes.

## Code map (`port/loader/`)

| Where | What |
|---|---|
| `stub/stub.c` | `sm2.exe`: reserves 0x10000–0x04600000 |
| `src/main.cpp`, `settings.cpp`, `sm2_ini.h` | start-up, command line, `sm2.ini` (keys shared by loader, launcher and in-game menu) |
| `src/kernel/` | HLE kernel (`k_extra.cpp`: KeTickCount clock, system memory, `NtUserIoApcDispatcher`) |
| `src/d3d/` | D3D8 → D3D9: `sm2_d3d.cpp` binding table; `device.cpp` present and pacing (front buffer copy `g_frontbuffer` for the game's motion blur; gamma, seam fix, FXAA/SMAA, SM3 `post_pass`); `draw.cpp` drawing (16:9 2D squeeze `squeeze_2d`; coast strips `island_water_edge` and the plane under the sea `ocean_floor`, left out while the full-screen map is up); `nv2a_*` shader translation |
| `src/audio/`, `src/input/` | DSound mixer; XInput (Xbox pads), `gamepads.cpp` (other pads through SDL3 on one thread; `ps_pad.cpp` HID fallback without SDL3.dll), keyboard and mouse |
| `src/timing.cpp` | 733.33 MHz clock (QPC, XMV, the raw rdtsc at `0x34EC6C`) |
| `src/sm2_patches.cpp` | game patches: 60 fps (`0x4BF938`), 16:9 video mode (`0x28E0D3`), fast loading (streaming thread `0x38DF79`), motion blur switch (flag 86, `sm2_effects_frame`), and installs the modules below |
| `src/sm2_camera.cpp`, `sm2_mousecam.cpp`, `sm2_webaim.cpp`, `sm2_crosshair.cpp` | camera framing, mouse camera, web aiming, crosshair |
| `src/sm2_hud.cpp`, `sm2_city_map.cpp` | widescreen HUD, full-screen map |
| `src/sm2_menu.cpp`, `menu/`, `sm2_pages.cpp`, `sm2_batch3.cpp` | redrawn pause menu, native pages (shop, results, save/load, tutorial cards, loading screen) |
| `src/sm2_prompts*.cpp`, `sm2_uimouse*.cpp`, `sm2_gametext.cpp`, `sm2_subtitles.cpp` | button prompt pictures, mouse on the game's own pages, game text, subtitles |
| `src/sm2_testlog.cpp`, `sm2_gamedo.cpp`, `sm2_uimouse_test.cpp` | logging and script hooks for background tests |
| `launcher/` | `SM2Launcher.exe` (Direct2D): settings, first-run setup (`gamesetup.h`, `setup_panel.inc`; `--prepare` is the same setup without a window for RecompLauncher, see `recomplauncher.json` and docs/DEVELOPMENT.md), `--shot` / `--film` offline screenshots; every text is `T(L"中文", L"English")` (`ui_lang.h`, `launcher_language`, `--ui-lang`; `--dump-text` lists what was drawn) |

Tools: `port/tools/regress.py` (full background regression; `--loader-args` adds loader options per scene, e.g.
`--no-fast-loading` for frame-comparable timing), `port/tools/sm2script.py`, `port/tools/xbe/` (XBE scans, function
tables `gen_tables.py`). `tests/run_tests.py` needs no game files.
