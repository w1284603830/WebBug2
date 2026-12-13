# 开发说明

## 结构

```
port/                 PC 移植（GPL-2.0）
  loader/stub/        sm2.exe：只保留 0x10000–0x04600000 的地址空间，然后交给 sm2rt.dll
  loader/src/         sm2rt.dll：XBE 载入、HLE 内核、D3D8 → D3D9、DSound、输入、本作补丁
  loader/launcher/    SM2Launcher.exe（Direct2D）：设置、首次安装（gamesetup.h、setup_panel.inc）
  loader/art/         移植自己的图片（按键提示、致谢卡），编进 sm2rt.dll
  tools/              回归测试 regress.py、脚本 sm2script.py、XBE 分析 tools/xbe/
  notes/              XBE 分析结果（函数表 functions.csv 供崩溃报告用、SDK 审核）
  docs/upstream/      black-pc 的原始文档（只作参考，地址与做法不适用于本作）
l10n/                 简体中文版：见 l10n/README.md
  tools/              Python 管线；langpatch.py = 语言补丁的制作与套用
  patch/              注入 XBE 的 C 代码
  loc/                翻译数据（CC BY-NC-SA 4.0）
  patches/            发布用语言补丁
tools/publish_check.py  公开前检查（CI、pre-commit）
```

本机的 `game/`（游戏文件）、`run/`（测试运行目录）、`build/`、`l10n/work/` 都在 `.gitignore` 里，可以是目录链接。

## 运行原理

1. `sm2.exe` 以固定基址 0x10000 链接，占住 XBE 的地址范围，再调用 `sm2rt.dll`。
2. `sm2rt.dll` 把玩家的 `default.xbe` 映射到原地址，解析内核导入（HLE 内核在 `src/kernel/`），在静态链接的 XDK 5849 库函数入口装上跳转，然后执行 XBE 的入口点。
   - 函数表：`src/d3d/sm2_d3d.cpp`、`src/audio/dsound.cpp` 的 `kSM2Table`、`src/input/xinput.cpp`。
   - 地址来自 `notes/` 与 `tools/xbe/gen_tables.py`。
3. 游戏自己的逻辑与渲染照原样执行：
   - D3D8 调用转成 Direct3D 9，NV2A 着色器即时翻译成 D3D9 着色器（`src/d3d/nv2a_*`）；
   - 声音由软件混音、经 XAudio2 输出；
   - 手柄与键鼠转成 Xbox 手柄状态：Xbox 手柄走 XInput；其他手柄走 SDL3（`src/input/gamepads.cpp`，全部 SDL 调用在一个背景线程，按位置对应成 XInput 按键；Xbox 类型的交给 XInput，不会读两次）。没有 `SDL3.dll` 时退回 `ps_pad.cpp` 的 PS4／PS5 HID 读取。
4. 本作专用的补丁在 `src/sm2_*.cpp`：
   - 60 帧：游戏自己的 `0x4BF938`；
   - 16:9 视频模式与 HUD；
   - 快速读取；
   - 运动模糊开关；
   - 鼠标镜头、蛛丝瞄准；
   - 重绘的菜单与页面、字幕。

**中文版**：`lang\zh-Hans\default.xbe` 是汉化补丁版 XBE（多一个 `.zhpatch` 区段：双字节中文编码、第二遍绘制的中文字库、字幕挂钩）。`manifest.json` 记录它的哈希和底版哈希，载入器核对后才使用。

英文原版由 `sm2_english_subs.cpp` 在缺少字幕表时调用与启动器相同的 `setup::ensure_english_captions`，校验字幕表和两个语音入口后，再接入 `l10n/patch/subs_clock.h`。简中补丁和英文版共用语音计时、暂停状态和过场优先级，使用同一个 DirectWrite 字幕层。详见[本地生成步骤](../l10n/README.md#english-captions)。

## 构建

```
cmake --preset vs2022                 # 或 vs2026；CI 用 ci（/WX）
cmake --build --preset vs2022-release
```

- 只能 32 位（Win32）。
- 构建目录要是纯英文路径。
- 需要 Python 和 Pillow：按键提示图集在构建时由 `port/loader/art/pack_prompts.py` 生成。
- SDL3：配置时 CMake 的 FetchContent 下载官方 `SDL3-devel-3.4.20-VC.zip`（固定 SHA-256），`SDL3.dll` 复制到程序旁边，`sm2rt.dll` 与启动器都延迟载入它。`-DSM2_SDL3=OFF` 不下载、不用 SDL。
- 要求 0 错误、0 警告：CI 的 `ci` preset 打开 `/WX`。
- 版本号在 `port/loader/CMakeLists.txt` 的 `project(VERSION)`（例如 `0.4`、`0.4.1`），与中文版版本一致；`launcher.rc` 的文件版本要一起改。发布的 tag 必须是 `v` 加同一个版本号，CI 会核对。
- `-DSM2_UPDATE_REPO=owner/repo`：启动器检查更新与问题回报用的 GitHub 仓库，默认 `w1284603830/WebBug2`。CI 自动填入正在编译的仓库（fork 会填 fork 自己）；设成空字符串时这两行显示「未设定」并停用。

运行：把 `sm2.exe`、`sm2rt.dll`、`SDL3.dll`、`SM2Launcher.exe` 放进一个文件夹，第一次用启动器的向导准备游戏文件。开发时常用一个 `run\` 目录：放程序，`game\` 指向解出的游戏文件。

## 设置与启动

- `sm2.ini` 的键由载入器（`src/settings.cpp`）、启动器、游戏内菜单共用，定义在 `src/sm2_ini.h`。新键加在那里，三处同时生效。
- 游戏位置按以下顺序查找：
  1. 命令行指定的路径；
  2. `sm2.ini` 的 `game_path`（启动器向导写入，可以有空格，UTF-8）；
  3. 程序旁或上方 4 层以内的 `game\default.xbe`。
- 命令行选项：`sm2.exe --help`。测试用 `--background`：隐藏视窗、不抢焦点、除 `game_path` 外不读 `sm2.ini`。
- 界面语言：游戏内菜单跟随 `game_language`（`sm2_menu.cpp` 的 `T(中文, English)`）；启动器有自己的 `launcher_language = auto | zh-Hans | en`（`launcher/ui_lang.h`，auto 跟随 Windows 显示语言），启动器里的每段文字都写成 `T(L"中文", L"English")`，不要只写一种语言。

## 测试

| 测试 | 需要游戏文件 | 在哪跑 |
|---|---|---|
| `tests/run_tests.py`：语言补丁往返（合成数据）、XDVDFS 打包与解出（合成小镜像，Python 与启动器各解一次）、启动器 7 个页面离线截图（英文界面用 `--ui-lang en --dump-text` 检查画出的文字里没有中文）、「文件」页的存档备份与还原和问题报告（路径是否隐去）、手柄（SDL 虚拟的 DualSense、DualShock 4、Switch Pro、通用手柄与 Xbox 360 经过 `gamepads.cpp` 的类型判断、按键与摇杆对应和震动；没有 `SDL3.dll` 时的退回）、`publish_check` | 否 | CI 与本机 |
| `SM2Launcher.exe --pad-selftest LOG`：上面的手柄自检，单独运行 | 否 | CI 与本机 |
| `SM2Launcher.exe --shot PNG --script "0.1:page=N" [--ui-lang en] [--dump-text TXT]`：启动器离线截图；`port/tools/menu_preview/build.bat run BG.png OUT`（加 `--en` 画英文）：游戏内菜单的离线图 | 否 | 本机 |
| `SM2Launcher.exe --files-job backup\|restore\|report\|update ARG`：「文件」页的功能，不开视窗；`update owner/repo` 会连 GitHub，不在 CI 里跑 | 否 | 本机 |
| `sm2.exe --background --fps-overlay --press-file F`：`F` 里写一行 `f12` 等于按 F12 截图，`shot:名字` 存测试截图 | 是 | 本机 |
| `l10n/tools/langpatch.py make` 的自检：套用一次补丁，与构建结果逐字节比较 | 是 | 本机 |
| `SM2Launcher.exe --setup-extract ISO OUT`、`--setup-patch PATCH GAME OUT`、`--setup-job iso\|folder\|lang PATH`：首次安装的各步骤，不开视窗 | 是 | 本机 |
| `SM2Launcher.exe --prepare [--game=ISO或资料夹] [--setup-log F]`：RecompLauncher 的安装步骤（见「发布」）。`run_tests.py` 的 `recomp` 只测拒绝（合成镜像印出 `wrong-input game …`）、清理与不改 `sm2.ini` | 完整安装要，拒绝不要 | CI 与本机（拒绝）；本机（完整） |
| `port/tools/regress.py`：14 个场景（新游戏、读档、剧情任务、暂停菜单、中文版……）后台全量回归，与基线比较画面、逻辑与记录 | 是 | 本机 |

`regress.py` 的用法见文件开头。改动之后先跑一次，与改动前的基线比较；要逐帧比较时序时加 `--loader-args --no-fast-loading`。

## 硬规则与陷阱

- **帧率。** 本作逻辑按真实时间步进：不要加插帧，不要把每帧常数减半，不要在 `pace_swap` 里强制翻页间隔。60 帧只改游戏自己的 `0x4BF938`。
- **顶点着色器常数。** 只送有变化的寄存器（`draw.cpp` 的 `upload_vs_constants`）。编译出的着色器会把 HLSL 常量 `def` 进 c0–c191，换掉着色器后这些寄存器视为未知。移植层自己改了设备状态（`SetVertexShader`、状态块 `Apply`、重置）之后，必须调用 `forget_sent_shaders()` 或 `forget_sent_state()`。怀疑常数有问题时用 `SM2_VSC_FULL=1` 对照。
- **全屏后处理。** ps_2_x 用 `fullscreen_pass`（XYZRHW 顶点）。ps_3_0（循环、`tex2Dlod`）在 Direct3D 9 只能配 vs_3_0，必须走 `post_pass`。两者都会恢复游戏的设备状态。
- **前缓冲。** 游戏的全屏运动模糊读前缓冲：`GetBackBuffer2(-1)` 返回上一帧的副本 `g_frontbuffer`。
- **MSAA 不可行。** 游戏会采样深度缓冲（INTZ）。抗锯齿只能做后处理（SMAA、FXAA）。
- **不能进仓库的东西。** 游戏文件、`*.xbe`、`*.iso`、`*.pak`、分析数据库、测试输出。提交前跑 `python tools/publish_check.py`。
- **先查证再下结论。** 静态分析、后台测试、实际游玩要分开记录。

## 语言补丁

格式见 `l10n/tools/langpatch.py` 开头：`COPY` 按偏移量和长度复制原文件片段，`COPY_LOWER` 在复制时将 ASCII 大写字母转为小写，`DATA` 写入新增数据。输入与输出都校验 SHA-256。

- 启动器里的实现：`port/loader/launcher/gamesetup.h` 的 `lp_read`、`lp_apply`，格式相同。
- 简中补丁包含中文字库、字串表、注入代码与字幕。英文补丁用 World 版英文字符串池的片段重建听写稿，带有语音编号、时间轴和排版数据。两者均不附原盘文件。

## 发布

- 每次 push 与 PR：GitHub Actions（`.github/workflows/build.yml`）跑 `publish_check`、用 `ci` preset 编译、跑 `tests/run_tests.py`、打包成 artifact。
- 打 tag `vX.Y.Z` 后，同一个流程再把包发布到 Releases。打包用 `tools/make_release.ps1`：
  - `WebBug2-<版本>-win32.zip`：程序、`SDL3.dll`、启动器、`patches/zh-Hans.sm2p`、`patches/en.sm2p`、`licenses/`、`README.md`、`LICENSE`；
  - 另附 `-symbols.zip`：`sm2rt.pdb` 与 `.map`，用来解读崩溃报告。
- 本机也可以直接运行 `tools/make_release.ps1`。

### RecompLauncher

仓库根目录的 `recomplauncher.json`（格式见 [RecompLauncher 的 DEVELOPERS.md](https://github.com/elripalda/RecompLauncher/blob/main/docs/DEVELOPERS.md)）由 `make_release.ps1` 放进每个发布包的 `WebBug2\`，和程序在一起。RecompLauncher 只认发布包里的这一份。

- **安装步骤**：`SM2Launcher.exe --prepare --game={input:game}`（`setup_panel.inc` 的 `prepare_cli`）。不开视窗、不问问题，沿用视窗里的同一套工作：
  1. 把镜像解出，或把解出的资料夹复制到 `game\`。`game\` 已经是 World 版时保留。
  2. 缺少 `lang\en\SUBS_EN.bin` 时生成英文字幕。`lang\zh-Hans` 没有或比语言补丁旧时重新生成。
  3. 都已就绪时印 `progress 1 Already built` 并以 0 结束。
- **输出**：进度是 stdout 上的 `progress <0–1> <文字>`（UTF-8）。选错的镜像印 `wrong-input game <原因>`。失败时最后一行是原因。
- **不需要原盘的重跑**：RecompLauncher 在每次更新后都会再跑一次，这时可能不带 `--game`（`keeps_copy`），所以安装步骤只靠 `game\` 就要能完成。
- **设置与启动**：安装步骤不改 `sm2.ini`。第一份由 `config.new` 写入 `game_language = en`：从 RecompLauncher 来的多半是英文玩家，所以默认英文（视窗安装后则设成 `zh-Hans`）。中文版照样在安装时生成好，在 RecompLauncher 的游戏页改语言即可。之后 RecompLauncher 只改 `settings` 列出的键。Play 直接启动 `sm2.exe`。
- **更新检查**：RecompLauncher 启动程序时会设 `RECOMPLAUNCHER=1`。这时启动器的更新检查一律不跑（`files_tools.inc` 的 `up_managed`），「检查更新」那一行改为显示由 RecompLauncher 保持最新。
- **改设置键时**：新增或改名 `sm2.ini` 的键（`src/sm2_ini.h`）时，`recomplauncher.json` 的 `settings` 要一起改。`settings` 里的值要照 `sm2ini::write` 写出的格式，例如 `scale = 3.000`。
