# Licenses and third-party material

| What | Where | License |
|---|---|---|
| The port, the launcher, the localization tools and the injected patch code | `port/`, `l10n/tools/`, `l10n/patch/` | GPL-2.0 ([LICENSE](../LICENSE)). Derived from [black-pc](https://github.com/Spark198rus/black-pc) (Spark198rus, GPL-2.0) by way of zero2-pc. |
| Translation data: Chinese strings, subtitle text and timing | `l10n/loc/` | CC BY-NC-SA 4.0 ([CC-BY-NC-SA-4.0.md](CC-BY-NC-SA-4.0.md)) |
| The language patch (`patches/zh-Hans.sm2p`) | release zip, `l10n/patches/` | CC BY-NC-SA 4.0 for the translation it carries; the Chinese glyph images in it are rendered from Noto Sans SC (OFL 1.1, below). It holds no game data: only new bytes and "copy from the original file" ranges. |
| English caption patch (`patches/en.sm2p`) | release zip, `l10n/patches/` | Uses the project’s subtitle timings above and copy ranges into the player’s World game files. No game audio or original game files are bundled. |
| Noto Sans SC | rendered into the language patch's font atlas (not shipped as a font) | SIL Open Font License 1.1 ([OFL-1.1.txt](OFL-1.1.txt)). Copyright 2014-2021 Adobe (Source Han Sans / Noto Sans CJK). |
| MoonStarsKai | rendered into `port/loader/art/splash_hans.jpg` (not shipped as a font) | SIL Open Font License 1.1 ([OFL-1.1.txt](OFL-1.1.txt)) |
| SDL 3.4.20, by Sam Lantinga and contributors | `SDL3.dll` in the release (downloaded by CMake while building, not in the repository) | zlib ([SDL3-zlib.txt](SDL3-zlib.txt)) |
| Button prompt pictures | `port/loader/art/prompts/` | Generated for this project with Google Gemini; distributed with the port under GPL-2.0 |
| sm2port, by SickSartori (the port we referenced most) | ideas and methods; any part adapted from it keeps its notice | MIT ([sm2port-MIT.txt](sm2port-MIT.txt)) |

The release zip carries this folder, `LICENSE` and `README.md`.

Spider-Man 2, its characters and marks belong to their owners. The game's code and data are not part of this project; players use their own disc.
