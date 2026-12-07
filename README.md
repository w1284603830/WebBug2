# WebBug2 —— 《蜘蛛侠 2》（Xbox）PC 原生移植与简体中文版

[English](#english)

把 Xbox 版《Spider-Man 2》（Treyarch，2004）变成可以在 Windows 上直接运行的 PC 版，并附上简体中文翻译和中文字幕。

- `sm2.exe` 读取**你自己光盘里的** `default.xbe`，在 PC 上直接执行原版的 x86 代码；Xbox 内核、Direct3D 8、DirectSound、XInput 由 `sm2rt.dll` 代替。
- 游戏文件不做修改，补丁只在内存中生效。
- 简体中文版在你的电脑上用语言补丁从你自己的游戏文件生成。**本仓库和发布包都不含任何游戏代码或游戏资料。**

## 需要什么

- 你自己的 **Spider-Man 2（World）** 光盘镜像（区域代码 7，带英文语音）。可以是 redump 整盘 ISO（约 7.8 GB）、xiso，或已经解出的游戏文件夹。
  - `default.xbe` 的 SHA-256 必须是 `e8353bf6d975b281a77c5f41f49bb9a05e9e82db93bfa8ba73af0c424a4313af`。
  - 美版、欧版的地址表不同，不支持。
- Windows 10 或 11，支持 Direct3D 9 的显卡。
- 约 2 GB 磁盘空间：游戏文件 1.6 GB，中文版 310 MB。

## 安装

1. 从 [Releases](../../releases) 下载 `WebBug2-<版本>-win32.zip`，解压到任意文件夹。路径可以有中文。
2. 运行 `SM2Launcher.exe`。第一次会自动打开「文件 › 游戏文件与简体中文版」：
   - **选择 ISO…**：选你的光盘镜像。游戏文件会校验并复制到启动器旁边的 `game\`。
   - 或者 **选择资料夹…**：选已经解出、里面有 `default.xbe` 的文件夹。
3. 启动器接着用语言补丁生成 `lang\zh-Hans`。全程逐一核对 SHA-256，几秒到一分钟。
4. 按「开始游戏」。游戏语言在「系统」页切换，简体中文或 English。

设置保存在 `sm2.ini`，存档在 `savedata\`，记录在 `sm2.log`，都在程序旁边。

## 功能

- 原生 60 帧（游戏自己的 60 帧模式）、16:9 宽屏（含 HUD 修正）、任意内部分辨率、SMAA／FXAA、各向异性过滤；可选景深和运动模糊。
- 键盘鼠标、Xbox 手柄、PS4／PS5 手柄（两种都会震动）；可以改键；按键提示会跟着输入设备切换。
- 右摇杆灵敏度、摇杆死区；冲刺、摆荡可设为「按一下切换」。
- 鼠标转动镜头、蛛丝瞄准与准星；重新绘制的暂停菜单与游戏内页面。
- 简体中文界面（1103 条），过场、电影、剧情对话的中文字幕（约 2300 句）；字幕样式可调。
- F12 截图（`screenshots\`）、可选的帧率显示、切到别的窗口时静音。
- 启动器：设置、首次安装向导、语言补丁、存档备份与还原、检查更新（只读 GitHub 上的最新版本号，可关闭）、一键生成问题报告。

## 已知问题

- 只支持 World 版。
- PS4／PS5 手柄的震动按公开的报告格式实现，还没有在实机上验证；有问题请回报。
- 不支持任意宽高比（例如 16:10、21:9），只有 4:3 与 16:9。
- 远景细节受原版内存池限制（8 个区域槽），与 Xbox 相同。
- 回报问题：在启动器「文件 › 生成问题报告」生成压缩包（`sm2.log`、设置、崩溃转储与系统信息，路径已隐去），附到 [Issues](../../issues)。

## 从源码构建

需要 Visual Studio 2022（C++ 桌面开发、x86 工具）。

```
cmake --preset vs2022
cmake --build --preset vs2022-release
```

产物在 `build\vs2022\port\loader\RelWithDebInfo\`。汉化管线（Python）、语言补丁和测试方法见 [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md)，翻译数据见 [l10n/README.md](l10n/README.md)。

## 授权

| 内容 | 授权 |
|---|---|
| 程序代码：`port/`、`l10n/tools/`、`l10n/patch/` | [GPL-2.0](LICENSE)，承自 black-pc |
| 翻译数据：`l10n/loc/`（中文译文、字幕时间轴）和语言补丁 | [CC BY-NC-SA 4.0](licenses/CC-BY-NC-SA-4.0.md)：署名、非商业、相同方式共享 |
| 中文字形 | Noto Sans SC，[SIL OFL 1.1](licenses/OFL-1.1.txt)；见 [licenses/](licenses/README.md) |

《Spider-Man 2》及相关角色、商标归各自权利人所有。本项目与 Activision、Treyarch、Marvel、Sony Pictures、Microsoft 无关。请使用你合法拥有的光盘。

## 致谢与参考

本项目建立在以下项目和公开资料上：

**主要参考**

- [sm2port](https://github.com/SickSartori/sm2port)（SickSartori，MIT）：同一款游戏的另一个原生 Windows 移植，是本项目参考最多的项目。游戏本身的行为、移植的做法（例如 60 帧的高精度计时、慢帧分析）都从它学到很多。它的授权声明见 [licenses/sm2port-MIT.txt](licenses/sm2port-MIT.txt)。

**移植的上游与同系列移植**

这几个项目都是「载入原版 XBE、直接执行 x86 代码、内核与 XDK 库在入口处替换」的做法。

- [black-pc](https://github.com/Spark198rus/black-pc)（Spark198rus，GPL-2.0）：《BLACK》的 PC 原生移植，是这个架构的源头。本项目的载入器、HLE 内核与 D3D8 → D3D9 层都由它演变而来。原始文档保留在 [port/docs/upstream/](port/docs/upstream/)。
- zero2-pc：《零～红蝶～》的 PC 移植，派生自 black-pc。它与本作的 XDK 版本相同（5849），是本项目直接的底子。
- otogi2-pc：《OTOGI 2》的 PC 移植。参考了它的测试设施、性能优化和 16:9 的处理思路。
- genma-pc：《幻魔鬼武者》的 PC 移植。参考了原生 60 帧游戏帧节奏的经验。

**参考阅读（只读，不复制代码）**

- [Cxbx-Reloaded](https://github.com/Cxbx-Reloaded/Cxbx-Reloaded)、[xemu](https://xemu.app)：Xbox 内核、NV2A 与 XDK 行为的参考。

**工具与资料**

- [XbSymbolDatabase](https://github.com/Cxbx-Reloaded/XbSymbolDatabase)：识别 XBE 里静态链接的 XDK 函数（`port/notes/`、`port/tools/xbe/`）。
- [extract-xiso](https://github.com/XboxDev/extract-xiso)：XDVDFS 格式的参考。启动器与 `l10n/tools/xiso_*.py` 是自己写的实现。
- [Capstone](https://www.capstone-engine.org/)：开发工具里的反汇编。
- IDA、Ghidra：逆向分析。
- [Whisper large-v3](https://github.com/openai/whisper)，经由 [faster-whisper](https://github.com/SYSTRAN/faster-whisper)：游戏没有字幕，英文台词先由它听写，再人工校对和翻译。

**算法**

- FXAA（Timothy Lottes 公开的方法）、MLAA／SMAA（Reshetov；Jimenez 等人公开的方法）。本项目的着色器按公开的思路自己编写。

**字体**

- [Noto Sans SC](https://fonts.google.com/noto/specimen/Noto+Sans+SC)（OFL）：游戏内的中文字形。
- MoonStarsKai（OFL）：开场致谢卡上的组名。

**翻译与校对**：月海汉化组。

---

## English

WebBug2 is a native Windows port of the original Xbox **Spider-Man 2** (Treyarch, 2004) with a Simplified Chinese translation and new subtitles.

- `sm2.exe` loads the `default.xbe` from **your own disc** and runs its x86 code directly.
- `sm2rt.dll` stands in for the Xbox kernel, Direct3D 8, DirectSound and XInput.
- Game files are never modified; patches live in memory.
- The Chinese version is generated on your PC from your own game files by a language patch. **Neither this repository nor its releases contain any game code or data.**

**Requirements**

- Your own **Spider-Man 2 (World)** disc image. `default.xbe` must have SHA-256 `e8353bf6…4313af`. Other regions are not supported.
- Windows 10 or 11 with a Direct3D 9 GPU.

**Install**

1. Download the release zip and unzip it anywhere.
2. Run `SM2Launcher.exe`. Its first-run setup copies the game files from your ISO (or a folder) and builds `lang\zh-Hans` from the language patch, checking SHA-256 throughout.
3. Press Start. Switch the game language on the System page.

**Features**

- Native 60 fps, 16:9 with HUD fixes, any internal resolution, SMAA/FXAA, anisotropic filtering, optional depth of field.
- Keyboard and mouse, Xbox and PS4/PS5 controllers (both rumble) with rebinding; right-stick sensitivity, dead zone, toggle sprint/swing.
- Mouse camera, web aiming, redrawn menus.
- Chinese UI and subtitles.
- F12 screenshots, optional frame-rate display, mute when in the background.
- Launcher: first-run setup, save backup and restore, update check (reads only the latest version number from GitHub; can be turned off), issue report zip.

**Build from source**

`cmake --preset vs2022 && cmake --build --preset vs2022-release`, which needs Visual Studio 2022 with the x86 C++ tools. See [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md).

**Licenses**

- Code: GPL-2.0, inherited from black-pc.
- Translation data and language patch: CC BY-NC-SA 4.0.
- Chinese glyphs: Noto Sans SC, OFL 1.1.

**Credits**

- [sm2port](https://github.com/SickSartori/sm2port) by SickSartori (MIT): another native Windows port of the same game, and the project we learned the most from. Its licence is in `licenses/sm2port-MIT.txt`.
- [black-pc](https://github.com/Spark198rus/black-pc) by Spark198rus: the architecture this port grew from.
- zero2-pc, otogi2-pc, genma-pc: sibling ports of the same lineage.
- Cxbx-Reloaded and xemu, read for reference only.
- XbSymbolDatabase, extract-xiso, Capstone, Whisper / faster-whisper.
- FXAA (Lottes) and MLAA/SMAA (Reshetov; Jimenez et al.), implemented from the published ideas.
- Noto Sans SC and MoonStarsKai fonts.

Spider-Man and related marks belong to their owners. This project is not affiliated with Activision, Treyarch, Marvel, Sony Pictures or Microsoft.
