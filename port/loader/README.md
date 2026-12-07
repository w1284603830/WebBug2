# loader

| Target | Source | What |
|---|---|---|
| `sm2.exe` | `stub/stub.c` | Address-space stub linked at 0x10000 (no CRT); calls into sm2rt.dll, which maps the XBE over it |
| `sm2rt.dll` | `src/` | XBE loader, HLE kernel (`src/kernel/`), D3D8 → D3D9 (`src/d3d/`), DSound (`src/audio/`), input (`src/input/`), the game's patches (`src/sm2_*.cpp`) |
| `SM2Launcher.exe` | `launcher/` | Settings (sm2.ini), first-run setup (`gamesetup.h`: XDVDFS, language patch), offline screenshots (`--shot`, `--film`) |

Built from the repository root with the CMake presets (see `docs/DEVELOPMENT.md`). The build runs
`art/pack_prompts.py` (Python + Pillow) to pack the button prompt pictures into sm2rt.dll.
