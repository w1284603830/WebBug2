<p align="center"><img src="docs/images/header.png" alt="WebBug2" width="100%"></p>

<p align="center"><a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a></p>

# WebBug2 —— 《蜘蛛侠 2》（Xbox）PC 原生移植与简体中文版

**简体中文** · [English](#english) · [v0.4.4 更新与修复](docs/releases/v0.4.4.md)

把 Xbox 版《Spider-Man 2》（Treyarch，2004）变成可以在 Windows 上直接运行的 PC 版，并附上简体中文翻译和中英文字幕。

- `sm2.exe` 读取**你自己光盘里的** `default.xbe`，在 PC 上直接执行原版的 x86 代码；Xbox 内核、Direct3D 8、DirectSound、XInput 由 `sm2rt.dll` 代替。它不是模拟器，也不是重制版。
- 游戏文件不做修改，补丁只在内存中生效。
- 简体中文版和英文字幕由语言补丁配合你自己的游戏文件在本机生成。**本仓库和发布包都不含任何游戏代码或游戏资料。**
- 在原版之上重新做了菜单、镜头、键鼠操作、按键提示和字幕，详见[与原版的不同](#与原版的不同)。
- 游戏内菜单和启动器都有简体中文与英文两种界面。

## 截图

<table>
<tr>
<td width="50%"><img src="docs/images/zh/menu-pause.jpg" alt="暂停菜单"><br><sub>暂停菜单</sub></td>
<td width="50%"><img src="docs/images/zh/menu-options-video.jpg" alt="选项：画面"><br><sub>选项 › 画面</sub></td>
</tr>
<tr>
<td><img src="docs/images/zh/menu-options-controls.jpg" alt="选项：操作"><br><sub>选项 › 操作，右侧解释每个选项</sub></td>
<td><img src="docs/images/zh/menu-missions.jpg" alt="进度：任务"><br><sub>进度 › 任务清单与完成度</sub></td>
</tr>
<tr>
<td><img src="docs/images/zh/menu-saves.jpg" alt="进度：保存与读取"><br><sub>进度 › 保存／读取</sub></td>
<td><img src="docs/images/zh/menu-shop.jpg" alt="升级商店"><br><sub>升级商店</sub></td>
</tr>
<tr>
<td><img src="docs/images/zh/menu-result.jpg" alt="任务结算"><br><sub>任务结算</sub></td>
<td><img src="docs/images/zh/menu-name-entry.jpg" alt="起名"><br><sub>开新游戏的起名页：键盘直接打字，鼠标、手柄也能点选</sub></td>
</tr>
<tr>
<td><img src="docs/images/zh/subtitles.jpg" alt="中文字幕"><br><sub>中文字幕（半透明底框）</sub></td>
<td><img src="docs/images/zh/tutorial-card.jpg" alt="教学卡"><br><sub>教学卡，按键图示跟着键位与设备变化</sub></td>
</tr>
<tr>
<td><img src="docs/images/zh/launcher-quality.jpg" alt="启动器：画质"><br><sub>启动器 › 画质</sub></td>
<td><img src="docs/images/zh/launcher-camera.jpg" alt="启动器：镜头"><br><sub>启动器 › 镜头</sub></td>
</tr>
</table>

菜单图由 `port/tools/menu_preview` 用移植自己的绘制代码离线画出，背景是本项目的标志图，不含游戏画面；任务、商店、结算里的文字是示例（游戏里显示的是游戏自己的文字）。启动器图由 `SM2Launcher.exe --shot` 生成。英文界面的截图在[英文部分](#screenshots)。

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
3. 启动器接着用两个语言补丁生成 `lang\zh-Hans` 和 `lang\en\SUBS_EN.bin`。全程逐一核对 SHA-256，几秒到一分钟。
4. 按「开始游戏」。游戏语言在「系统」页切换，简体中文或 English。

设置保存在 `sm2.ini`，存档在 `savedata\`，记录在 `sm2.log`，都在程序旁边。

也可以用 [RecompLauncher](https://recomplauncher.com)：发布包里附有 `recomplauncher.json`。在 RecompLauncher 里选好光盘镜像（或解出的文件夹）后，它用同样的步骤复制游戏文件、生成简体中文版和英文字幕，之后按 Play 直接启动 `sm2.exe`。从 RecompLauncher 安装时游戏默认是英文，要玩中文版，在它的游戏页把「Game language」改成「Simplified Chinese」。语言和主要的画面设置都在这个游戏页里，其余设置打开游戏文件夹里的 `SM2Launcher.exe` 修改。更新由 RecompLauncher 负责，从它启动时启动器不会自己检查更新。

## 与原版的不同

移植执行的是原版的游戏代码：关卡、剧情、任务、战斗数值和存档格式都没有改。改动集中在显示、镜头、操作和界面这几层，大部分可以在启动器或暂停菜单里关掉，回到原版的行为。

### 一览

| 项目 | Xbox 原版 | WebBug2 |
|---|---|---|
| 帧率 | 约 30 帧 | 30 或 60 帧（游戏代码自带的 60 帧模式，不插帧） |
| 画面比例 | 4:3；宽屏模式沿用 4:3 的水平视野，等于把画面上下裁掉 | 4:3 或 16:9；16:9 看得更宽（Hor+），视野 75–110° 可调，HUD 重新摆放 |
| 分辨率与画质 | 640×480 | 任意窗口大小，内部渲染分辨率另设；SMAA／FXAA、各向异性过滤 |
| 镜头 | 右摇杆；固定构图 | 鼠标镜头；原版、抬高、越肩三种构图，距离可调；屏幕准星 |
| 出丝与出招 | 游戏自己选方向 | 可以沿准星射网；鼠标镜头下出拳、出网转向准星 |
| 操作 | Xbox 手柄 | 键盘鼠标（现代默认键位）、Xbox 手柄、PlayStation／Switch 等手柄；游戏内改键 |
| 按键提示 | 只有 Xbox 手柄图示 | 按你实际的键位和设备显示键盘、鼠标、Xbox 或 PlayStation 图示 |
| 菜单 | 原版菜单 | 重新绘制标题、暂停、选项、进度、存读档、商店、结算、教学卡、读取画面；流程仍由原版处理 |
| 起名 | 用手柄逐个选字母 | 重新绘制的起名页：键盘直接打字，鼠标或手柄点选 |
| 字幕 | 没有 | 约 2300 句中文字幕和 2937 段英文字幕，两种语言共用显示设置 |
| 中文 | 没有 | 简体中文界面 1103 条，可与 English 切换 |
| 读取 | — | 快速读取：开机到可操作约 10 秒 → 约 5 秒（后台测试） |
| 存档 | Xbox 硬盘 | 程序旁的 `savedata\`；启动器可以备份与还原 |

### 画面

- **60 帧**：原版每两次垂直刷新才换一帧，约 30 帧。游戏代码里本来就有 59.94 Hz 的模式（`0x4BF938`），移植把它打开。游戏逻辑按真实时间推进，所以速度不变；不插帧，也不改游戏的每帧常数。帧节奏用高精度的虚拟垂直刷新（参考 sm2port），刚错过 3 毫秒以内的帧还能赶上这次刷新。
- **16:9 宽屏**：用游戏自带的 16:9 模式。原版在宽屏下沿用 4:3 的水平视野，垂直视野从 73.7° 缩到 58.7°，等于把画面放大 1.33 倍再裁掉上下。移植改成 Hor+：16:9 的垂直视野与 4:3 相同，水平视野从 90° 增到约 106°。用鼠标镜头或改了视野时自动启用，也可以在 `sm2.ini` 用 `cam_projection` 固定为原版或 Hor+。视野滑杆 75–110°。
- **HUD**：血量、小地图和屏幕标记按 16:9 重新摆放，可以调整到画面边缘的距离（HUD 位置）、大小（70–130%），或者整个隐藏。
- **分辨率**：输出分辨率就是窗口或全屏的大小；内部渲染分辨率另外设置（按 480 行的倍数，最高 8 倍）。所有渲染目标一起放大，阴影也跟着变清楚。
- **抗锯齿（新增）**：SMAA（默认）与 FXAA，都是本项目按公开方法自己写的着色器。SMAA 只改约 8% 的像素，HUD 和细节较清楚；FXAA 会把树叶和灯光一起抹软。游戏把深度缓冲当纹理读，Direct3D 9 读不了多重采样的深度，所以没有 MSAA。
- **各向异性过滤（新增）**：关、2×、4×、8×、16×，斜看的地面和墙面更清楚。
- **运动模糊**：游戏自己的全屏运动模糊会把上一帧半透明叠回画面。早期的移植把本帧当成上一帧，等于没有拖影；现在有独立的前缓冲，效果和原版一样，也可以关掉。
- **亮度**：独立的 gamma 调整。

### 镜头

- **鼠标镜头**：鼠标直接转动镜头，灵敏度、上下反转可调。用鼠标转过镜头之后要不要自动回正可以选：关、奔跑一阵后慢慢回正（默认）、原版（一松手就回正）。用手柄时始终是原版行为。
- **构图**：原版、抬高（默认）、越肩三种，距离 80–150%。
  - 原版的注视点在主角腰部，准星和人物常挤在画面中央。「抬高」把注视点抬高 1.65 米、机位抬高 1.35 米、镜臂拉长到 1.45 倍，人物不再挡住画面中央，前方看得更清楚。
  - 摆荡时镜臂至少 4.4 米。碰到墙或楼会当帧收近，空出来后在 0.35 秒内恢复；碰撞检测用游戏自己的函数。
- **屏幕准星**：画在游戏区高度 40% 处（`crosshair_y` 20–70%），可以选只在用鼠标时显示。

### 操作与按键

- **键盘鼠标**：默认键位参考现代的蜘蛛侠 PC 游戏：
  - 移动 WASD；跳跃 空格；攻击／动作 鼠标左键、E；蛛丝 右键、F；闪避／吸附 左 Ctrl；
  - 摆荡 鼠标侧键 1、C；冲刺 左 Shift；
  - 蜘蛛反射 Q；视角复位 Z；观察 R；锁定视角 鼠标中键；地图 Tab；暂停 Esc。
- **沿准星射网**：右键或 F 把蛛网射向准星指着的位置；冲击蛛网会命中准星对准的敌人，射空时按原版的 30 米射程结束。选「原版」则保留游戏自己选方向的方式。
- **出招朝准星**：鼠标镜头下，在地面、空中和爬墙时出拳、出网，主角会转向准星。每一段连击开始时重新读一次方向，起手 150 毫秒内还能继续转镜头。命中范围、伤害、阵营和锁定仍由原版判定。
- **游戏内改键**：暂停菜单「选项 › 操作」里的「键盘与鼠标按键」「手柄按键」和启动器都能改，本局立即生效并写进 `sm2.ini`，两边共用同一份设置。
  - 键鼠：24 个动作，每个两个键位，可以用键盘、鼠标五个键和滚轮。
  - 手柄：16 个动作，可以互换、使用扳机、恢复默认。
- **手柄**：
  - Xbox 手柄走 XInput；PlayStation 3／4／5、Switch Pro、Joy-Con 等经由 [SDL3](https://libsdl.org)，可以热插拔，都会震动。
  - 按位置对应 Xbox 布局：例如 Switch 下方的 B 键等于 Xbox 的 A。
  - 右摇杆灵敏度 0.5–2.0、摇杆死区 0–0.3（0＝游戏自带）；冲刺和摆荡可以设成「按一下切换」。
  - 游戏自己的标准／简易摆荡选项直接读写原版设定，两种模式共用键位。
- **按键提示**：原版的教学卡和页面只画 Xbox 按键。现在按实际键位显示：用键鼠时画键名和鼠标图示，用手柄时画 Xbox 或 PlayStation（× ○ □ △）图示；改了键，提示跟着变。教学卡里的 17 种按键都有对应的图。按键提示图由作者用 Google Gemini 绘制。
- **游戏原页面也能用鼠标**：还沿用原版画面的页面也可以用鼠标点选和滚动。

### 重新绘制的菜单与页面

替换的是菜单的外观和操作方式；选项、按钮和流程交给原版处理，保存、读取、购买、重试这些动作仍由游戏自己执行。手柄和键鼠都能用。菜单按游戏语言显示简体中文或英文。

- **标题与暂停菜单**：暂停菜单列出继续游戏、任务、地图、状态与奖励、保存／读取、选项、退出游戏，旁边显示当前目标。退出前会确认。
- **选项**：游戏、画面、声音、操作四页。右侧说明每个选项的作用，选项有几种选择时逐一说明；改动立即生效，较长的页面可以滚动。游戏自带的选项（摆荡模式、手柄配置、震动、反转镜头、音效与音乐音量）在游戏中直接读写原版的设定，不重复做一份。
- **进度**：任务清单与完成度、游戏统计、三个存档位。覆盖存档前会确认，存档仍由原版的存档系统写入。
- **商店**：商品图示取自游戏当下正在画的纹理；较长的中文名分两行排；点数、已购买、点数不足的状态照原版。
- **结算、竞速、失败、是／否、提示框**：重新排版。竞速追平纪录时显示红色「新纪录！」；按键提示只列出当下真的能按的键。
- **起名**：开机开新游戏和存档页的「新游戏」都换成重新绘制的整页起名页。键盘直接输入名字（英文字母、数字、空格，最多 10 个字），显示已输入的字数，输入法自动关掉；鼠标点字母和按钮，手柄照原版用十字键选字母。输入仍逐键交给原版处理，原版的秘籍名字照样有效。从标题按开始以后，原版前端换页时的背景也换成移植的背景。
- **教学卡与读取画面**：教学卡按原版的段落重新排版，行内的按键图示跟着键位变化；读取画面重画，显示地区名称。
- **全屏地图**：保留原版的 3D 城市，重新排列分类、罗盘、时间和操作栏；16:9 下任务图示与实际位置的误差在 1 像素以内。

### 字幕与中文

- 过场、电影和剧情对话有约 2300 句中文字幕。月海汉化组参考 Whisper 听写稿进行翻译和中文校对。
- 将**游戏语言**切换到 English 即可显示英文字幕。升级时请一并解压 `patches\en.sm2p`，首次以英文启动时会自动补齐缺失的字幕表，保留已有的自定义字幕。英文字幕根据原版配音听写，可能有听写错误。详见[字幕生成说明](l10n/README.md#english-captions)。
- 字幕用 DirectWrite 按实际分辨率绘制，可以选底框（无描边／半透明／深色）、大小（小／标准／大）和位置（偏低／标准／偏高）。打开游戏页面时自动隐藏，教学卡出现时自动往上让开。
- **简体中文界面**：1103 条，字形用 Noto Sans SC，开场致谢卡的组名用 MoonStarsKai。
- **中文存档修正**：用中文名字的存档，读档时会被当成别的存档而跳回起名页。原因是移植的内核函数对存档名的编码与 Xbox 不同，写入和读回时不一致；现在改成和 Xbox 内核一样，旧存档不用转换。

### 读取与流畅度

- **快速读取（默认开）**：原版的串流线程每读 128 KB 就睡 30 毫秒，而且和游戏主线程挤在同一个核上。PC 的文件快取让读取几乎立刻完成，这段等待反而成了瓶颈。现在读完就继续下一块，读与读之间仍会休息，不会空转。后台测试中，开机到第一个可操作的画面从约 10 秒缩到约 5 秒，最长的无画面时间从约 6.7 秒缩到约 3 秒。关掉就是原版行为。
- **调度**：游戏的线程全部在一个核上，别的程序抢走这个核时游戏会停住。进程默认使用「高于正常」优先级。后台测试中另开 12 个满载程序时，送出的帧数与没有负载时几乎相同；用正常优先级只剩约五分之一。
- **着色器快取**：翻译好的着色器存在本机，下次启动直接读回，减少第一次遇到新效果时的卡顿。
- **渲染热点**：大纹理只重算改过的部分；顶点常数只送有变化的寄存器；顶点着色器查找改用更快的哈希。

### 修正的画面问题

下面这些是早期移植层（Direct3D 8 → 9）没做对，或在新的镜头和 16:9 下才看得到的问题：

- **天空的黑色云带、海面与远景地面错位**：游戏会把后缓冲临时切成 2×2 或 2×1 的采样布局（Xbox NV2A 的特性），现在照样还原。
- **屋顶中线的阴影断开**：模板阴影按 2×1 布局合成，同上。
- **楼面檐口的阴影断裂与闪烁**：还原游戏设定的深度偏移（ZBias）。
- **16:9 下教学关卡的目的地光团偏离**：同属采样布局问题，已修正。
- **海岸缺口**：抬高的镜头和 16:9 看得到原版看不到的地方，海岸边会露出黑色缝隙；沿曼哈顿海岸 56 条边用游戏原有的海面补上，海面下方再铺一整层同材质的底面，其余街口望出去也不再露黑。

### 启动器

`SM2Launcher.exe` 是新写的（Direct2D）：

- 七页设置：画面、画质、操作、镜头、音频、系统、文件；Ctrl+K 快捷指令；浅色与深色主题。
- 界面有简体中文与英文两种：「系统 › 启动器语言」，默认跟随 Windows 的显示语言。游戏语言另外设置。
- 首次安装：选 ISO 或游戏文件夹，校验后复制，再用语言补丁生成中文版。
- 存档备份与还原：还原前会先自动再备份一次。
- 检查更新：只读 GitHub 上的最新版本号，可以关。
- 一键生成问题报告：打包记录、设置和系统信息，路径会隐去，不自动上传。

### 其他

- F12 截图到 `screenshots\`；可选的帧率显示；切到别的窗口时静音。
- 声音：主音量、混响与混响强度、立体声或 5.1。

### 没有改的

- 关卡、剧情、任务、战斗数值、难度和存档格式。
- 远景细节受原版内存池限制（8 个区域槽），与 Xbox 相同。远裁剪面本来就能看到整座城，所以不需要加大视距。

## 已知问题

- 只支持 World 版。
- Xbox 以外的手柄（PlayStation、Switch 等）经由 SDL3 读取，只用 SDL 的虚拟手柄测试过，还没有在实机上验证；有问题请回报。
- 手柄按位置对应：Switch 手柄下方的 B 键等于 Xbox 的 A。Switch 和其他手柄显示 Xbox 的按键提示。
- 不支持任意宽高比（例如 16:10、21:9），只有 4:3 与 16:9。
- 回报问题时，在启动器「文件 › 生成问题报告」保存压缩包。在 [Issues](../../issues) 分享前请检查内容，崩溃转储（`.dmp`）可能含有个人信息，请仅私下分享。

## 从源码构建

需要 Visual Studio 2022（C++ 桌面开发、x86 工具）。

```
cmake --preset vs2022
cmake --build --preset vs2022-release
```

产物在 `build\vs2022\port\loader\RelWithDebInfo\`。第一次配置时 CMake 会从 SDL 官方的 GitHub Releases 下载 SDL3 的 VC 包（按 SHA-256 核对）；不想下载可以加 `-DSM2_SDL3=OFF`，PS4／PS5 手柄改走自带的 HID 读取。汉化管线（Python）、语言补丁和测试方法见 [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md)，翻译数据见 [l10n/README.md](l10n/README.md)。

## 授权

| 内容 | 授权 |
|---|---|
| 程序代码：`port/`、`l10n/tools/`、`l10n/patch/` | [GPL-2.0](LICENSE)，承自 black-pc |
| 翻译数据：`l10n/loc/`（中文译文、字幕时间轴）和语言补丁 | [CC BY-NC-SA 4.0](licenses/CC-BY-NC-SA-4.0.md)：署名、非商业、相同方式共享 |
| 中文字形 | Noto Sans SC，[SIL OFL 1.1](licenses/OFL-1.1.txt)；见 [licenses/](licenses/README.md) |
| SDL3（发布包里的 `SDL3.dll`） | [zlib](licenses/SDL3-zlib.txt) |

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

- [SDL3](https://libsdl.org)（zlib）：Xbox 以外的手柄、热插拔与震动。发布包里的 `SDL3.dll` 是官方编译版，授权见 [licenses/SDL3-zlib.txt](licenses/SDL3-zlib.txt)。
- [XbSymbolDatabase](https://github.com/Cxbx-Reloaded/XbSymbolDatabase)：识别 XBE 里静态链接的 XDK 函数（`port/notes/`、`port/tools/xbe/`）。
- [extract-xiso](https://github.com/XboxDev/extract-xiso)：XDVDFS 格式的参考。启动器与 `l10n/tools/xiso_*.py` 是自己写的实现。
- [Capstone](https://www.capstone-engine.org/)：开发工具里的反汇编。
- IDA、Ghidra：逆向分析。
- [Whisper large-v3](https://github.com/openai/whisper)，经由 [faster-whisper](https://github.com/SYSTRAN/faster-whisper)：游戏没有字幕，英文台词先由它听写，再由汉化组翻译并校对中文。
- Google Gemini：按键提示图。

**算法**

- FXAA（Timothy Lottes 公开的方法）、MLAA／SMAA（Reshetov；Jimenez 等人公开的方法）。本项目的着色器按公开的思路自己编写。

**字体**

- [Noto Sans SC](https://fonts.google.com/noto/specimen/Noto+Sans+SC)（OFL）：游戏内的中文字形。
- MoonStarsKai（OFL）：开场致谢卡上的组名。

**翻译与校对**：月海汉化组。

---

## English

[Changes and fixes in v0.4.4](docs/releases/v0.4.4.md#english)

WebBug2 is a native Windows port of the original Xbox **Spider-Man 2** (Treyarch, 2004) with a Simplified Chinese translation and new subtitles.

- `sm2.exe` loads the `default.xbe` from **your own disc** and runs its x86 code directly. `sm2rt.dll` stands in for the Xbox kernel, Direct3D 8, DirectSound and XInput. It is neither an emulator nor a remake.
- Game files are never modified; patches live in memory.
- Language patches build the Chinese version and English captions on your PC from your own game files. **Neither this repository nor its releases contain any game code or data.**
- On top of the original game, the menus, camera, keyboard and mouse controls, button prompts and subtitles were redone. See [What differs from the original](#what-differs-from-the-original).
- The in-game menus and the launcher are in English or Simplified Chinese.

### Screenshots

<table>
<tr>
<td width="50%"><img src="docs/images/en/menu-pause.jpg" alt="Pause menu"><br><sub>Pause menu</sub></td>
<td width="50%"><img src="docs/images/en/menu-options-video.jpg" alt="Options: Display"><br><sub>Options › Display</sub></td>
</tr>
<tr>
<td><img src="docs/images/en/menu-options-controls.jpg" alt="Options: Controls"><br><sub>Options › Controls, with an explanation of each choice on the right</sub></td>
<td><img src="docs/images/en/menu-missions.jpg" alt="Progress: Missions"><br><sub>Progress › Missions, the to-do list and completion</sub></td>
</tr>
<tr>
<td><img src="docs/images/en/menu-saves.jpg" alt="Progress: Save / Load"><br><sub>Progress › Save / Load</sub></td>
<td><img src="docs/images/en/menu-shop.jpg" alt="Upgrade shop"><br><sub>Upgrade shop</sub></td>
</tr>
<tr>
<td><img src="docs/images/en/menu-result.jpg" alt="Mission results"><br><sub>Mission results</sub></td>
<td><img src="docs/images/en/menu-name-entry.jpg" alt="Name entry"><br><sub>The name page of a new game: type, click or use the pad</sub></td>
</tr>
<tr>
<td><img src="docs/images/zh/subtitles.jpg" alt="Chinese subtitles"><br><sub>Subtitles (Simplified Chinese version), translucent box</sub></td>
<td><img src="docs/images/en/tutorial-card.jpg" alt="Tutorial card"><br><sub>Tutorial card; the button pictures follow your bindings and device</sub></td>
</tr>
<tr>
<td><img src="docs/images/en/launcher-quality.jpg" alt="Launcher: Quality"><br><sub>Launcher › Quality</sub></td>
<td><img src="docs/images/en/launcher-camera.jpg" alt="Launcher: Camera"><br><sub>Launcher › Camera</sub></td>
</tr>
</table>

The menu pictures are drawn offline by `port/tools/menu_preview --en` with the port's own drawing code over the project logo, not taken from the game; the goals, shop items and results in them are made-up samples (in the game they are the game's own text). The launcher pictures come from `SM2Launcher.exe --shot --ui-lang en`.

### Requirements

- Your own **Spider-Man 2 (World)** disc image (region 7, English voices): a redump ISO (about 7.8 GB), an xiso, or an extracted game folder.
  - `default.xbe` must have SHA-256 `e8353bf6d975b281a77c5f41f49bb9a05e9e82db93bfa8ba73af0c424a4313af`.
  - The US and European builds have different address tables and are not supported.
- Windows 10 or 11 with a Direct3D 9 GPU.
- About 2 GB of disk space: 1.6 GB of game files and 310 MB for the Chinese version.

### Install

1. Download `WebBug2-<version>-win32.zip` from [Releases](../../releases) and unzip it anywhere.
2. Run `SM2Launcher.exe`. The first time, it opens Files › Game files & Simplified Chinese:
   - **Choose ISO…** picks your disc image; the game files are checked and copied to `game\` next to the launcher;
   - or **Choose folder…** picks an extracted folder that contains `default.xbe`.
3. The launcher builds `lang\zh-Hans` and `lang\en\SUBS_EN.bin` from the two language patches, checking SHA-256 throughout. This takes a few seconds to a minute.
4. Press Start game. Switch the game language (Simplified Chinese or English) on the System page.

Settings are kept in `sm2.ini`, saves in `savedata\` and the log in `sm2.log`, all next to the program.

[RecompLauncher](https://recomplauncher.com) works too: every release carries a `recomplauncher.json`. Once you pick your disc image (or extracted folder) there, it copies the game files and builds Simplified Chinese and English captions the same way, and Play starts `sm2.exe` directly. Installed this way the game starts in English; to play in Simplified Chinese, set Game language on its game page. The language and the main video settings are on that page; for the rest, open `SM2Launcher.exe` in the game's folder. RecompLauncher keeps WebBug2 up to date, so the launcher doesn't check for updates when started from it.

### What differs from the original

The port runs the original game code: levels, story, missions, combat numbers and the save format are unchanged. The changes sit in the display, camera, controls and interface layers, and most of them can be turned off in the launcher or the pause menu to get the original behaviour back.

**At a glance**

| | Original Xbox game | WebBug2 |
|---|---|---|
| Frame rate | About 30 fps | 30 or 60 fps (the game's own 60 fps mode, no interpolation) |
| Aspect ratio | 4:3; its widescreen mode keeps the 4:3 horizontal view and crops top and bottom | 4:3 or 16:9; 16:9 shows more (Hor+), field of view 75–110°, HUD repositioned |
| Resolution and quality | 640×480 | Any window size, separate internal resolution; SMAA/FXAA, anisotropic filtering |
| Camera | Right stick; fixed framing | Mouse camera; original, raised and over-the-shoulder framing, adjustable distance; on-screen crosshair |
| Webs and attacks | The game picks the direction | Webs can follow the crosshair; with the mouse camera, punches and webs turn toward it |
| Controls | Xbox controller | Keyboard and mouse (modern default layout), Xbox controllers, PlayStation/Switch and other controllers; in-game rebinding |
| Button prompts | Xbox controller pictures only | Keyboard, mouse, Xbox or PlayStation pictures that match your actual bindings and device |
| Menus | Original menus | Redrawn title, pause, options, progress, save/load, shop, results, tutorial cards and loading screen; the original game still runs the flow |
| Naming a save | Picking letters one by one with the pad | A redrawn name page: type on the keyboard, or pick with the mouse or pad |
| Subtitles | None | About 2,300 Chinese lines and 2,937 English cues, with shared display settings |
| Chinese | None | 1,103 Simplified Chinese interface strings; switchable with English |
| Loading | — | Fast loading: about 10 s → about 5 s from start-up to the first playable frame (background tests) |
| Saves | Xbox hard disk | `savedata\` next to the program; the launcher can back them up and restore them |

**Graphics**

- **60 fps.** The original swaps frames every second vertical refresh, about 30 fps. The game code already contains a 59.94 Hz mode (`0x4BF938`), and the port turns it on. Game logic advances by real time, so the game speed stays the same; there is no frame interpolation and no change to per-frame constants. Frame pacing uses a high-precision virtual vertical refresh (after sm2port), so a frame that misses its deadline by less than 3 ms can still make the current refresh.
- **16:9.** The port uses the game's own 16:9 mode. In widescreen the original keeps the 4:3 horizontal view, so the vertical view shrinks from 73.7° to 58.7°: the picture is zoomed 1.33 times and cropped at the top and bottom. The port switches to Hor+: in 16:9 the vertical view matches 4:3 and the horizontal view grows from 90° to about 106°. Hor+ turns on automatically with the mouse camera or a changed field of view, or it can be forced to original or Hor+ with `cam_projection` in `sm2.ini`. The field-of-view slider covers 75–110°.
- **HUD.** Health, minimap and on-screen markers are placed for 16:9. Their distance from the screen edge and their size (70–130%) can be adjusted, or the HUD can be hidden.
- **Resolution.** The output resolution is the window or full-screen size. The internal resolution is set separately (multiples of 480 lines, up to 8×). Every render target is scaled with it, so shadows get sharper too.
- **Anti-aliasing (new).** SMAA (the default) and FXAA, both shaders written for this project from the published methods. SMAA changes only about 8% of the pixels and keeps the HUD and fine detail sharp; FXAA softens foliage and lights as well. The game reads its depth buffer as a texture, and Direct3D 9 cannot read multisampled depth, so MSAA is not possible.
- **Anisotropic filtering (new).** Off, 2×, 4×, 8× or 16×, for sharper ground and walls at an angle.
- **Motion blur.** The game's full-screen motion blur blends the previous frame back over the picture. An earlier version of the port handed it the current frame instead, so there was no trail. The port now keeps a separate front buffer, the effect matches the original, and it can be turned off.
- **Brightness.** A separate gamma control.

**Camera**

- **Mouse camera.** The mouse turns the camera directly, with adjustable sensitivity and vertical invert. After you turn the camera with the mouse, it can stay put, slowly swing back behind you after a while of running (the default), or return as soon as you let go (original). With a controller the camera always behaves as in the original.
- **Framing.** Original, raised (the default) and over-the-shoulder, with a distance of 80–150%.
  - The original looks at the hero's waist, so the crosshair and the hero often crowd the middle of the screen. Raised lifts the look-at point by 1.65 m and the camera by 1.35 m and lengthens the camera arm 1.45 times, so the hero no longer blocks the middle of the screen and you can see further ahead.
  - While swinging, the camera arm is at least 4.4 m long. It pulls in on the frame it would hit a wall or building and returns within 0.35 s once the way is clear. Collision uses the game's own functions.
- **Crosshair.** Drawn at 40% of the play area's height (`crosshair_y`, 20–70%); it can be shown only while you use the mouse.

**Controls and button prompts**

- **Keyboard and mouse.** The default layout follows modern Spider-Man PC games:
  - Move WASD; Jump Space; Attack/Action left mouse button or E; Web right mouse button or F; Dodge/Stick left Ctrl;
  - Swing mouse side button 1 (Mouse 4) or C; Sprint left Shift;
  - Spider Reflexes Q; Reset view Z; Look R; Lock view middle mouse button; Map Tab; Pause Esc.
- **Webs along the crosshair.** The right mouse button or F shoots a web where the crosshair points. Impact webs hit the enemy under the crosshair; a web into empty space ends at the original 30 m range. The Original choice keeps the game's own direction picking.
- **Attacks toward the crosshair.** With the mouse camera, punches and webs on the ground, in the air and while wall-crawling turn the hero toward the crosshair. The direction is read again at the start of every combo hit, and the camera can still turn during the first 150 ms. Hit range, damage, factions and lock-on are still decided by the original game.
- **In-game rebinding.** Rebind in the pause menu (Options › Controls: Keyboard & mouse bindings, Controller bindings) or in the launcher. Changes apply at once, are written to `sm2.ini`, and both places share the same settings.
  - Keyboard and mouse: 24 actions with two bindings each, using keys, five mouse buttons and the wheel.
  - Controller: 16 actions that can be swapped, put on the triggers, or reset to the default.
- **Controllers.**
  - Xbox controllers use XInput. PlayStation 3/4/5, Switch Pro, Joy-Con and other controllers go through [SDL3](https://libsdl.org), with hot-plugging and rumble.
  - Buttons map by position to the Xbox layout: for example, the bottom B button on a Switch controller is Xbox A.
  - Right-stick sensitivity 0.5–2.0 and stick dead zone 0–0.3 (0 = the game's own). Sprint and swing can be set to toggle.
  - The game's own standard/easy swing option is read and written in the original settings; both modes share the bindings.
- **Button prompts.** The original tutorial cards and pages show Xbox buttons only. The port draws your actual bindings: key names and mouse pictures with keyboard and mouse, and Xbox or PlayStation (× ○ □ △) pictures with a controller. Rebind a key and the prompts follow. All 17 buttons used by the tutorial cards have pictures. The button prompt pictures were drawn by the author with Google Gemini.
- **Mouse on the game's own pages.** Pages that still use the original screens can be clicked and scrolled with the mouse too.

**Redrawn menus and pages**

The port replaces how the menus look and how you operate them. Choices, buttons and the flow are handed to the original game, which still does the saving, loading, buying and retrying. Both controllers and keyboard and mouse work. The menus are in English or Simplified Chinese, following the game language.

- **Title and pause menus.** The pause menu lists Resume, Missions, Map, Stats, Save / Load, Options and Quit game, with the current objective beside it. Quitting asks first.
- **Options.** Four pages: Game, Display, Sound, Controls. The right-hand side explains each option, and each of its choices when it has several; changes apply at once, and long pages scroll. In the game, the game's own options (swing mode, controller layout, vibration, camera invert, sound and music volume) are read and written in the original settings instead of being duplicated.
- **Progress.** Mission list and completion, game statistics, and three save slots. Overwriting a save asks first; saves are still written by the original save system.
- **Shop.** Item pictures come from the textures the game is drawing at that moment. Long Chinese names wrap onto two lines. Points, bought and not-enough-points states follow the original.
- **Results, races, failure, yes/no and message boxes.** New layouts. Tying a race record shows a red "New record!" banner, and button prompts list only the buttons that actually work at that moment.
- **Naming.** A new game from the title and New game on the save page both open a redrawn, full-screen name page. Type the name on the keyboard (letters, digits and spaces, up to 10 characters), with a character count; the input method editor is switched off. The mouse clicks letters and buttons, and a controller picks letters with the D-pad as in the original. Each key is still passed to the original code, so the game's cheat names keep working. After Start on the title, the backdrop the original front end shows between its pages is replaced with the port's.
- **Tutorial cards and loading screen.** Tutorial cards are laid out again from the original paragraphs, with inline button pictures that follow your bindings. The loading screen is redrawn and shows the district name.
- **Full-screen map.** The original 3D city stays; categories, compass, time and the control bar are rearranged. In 16:9, mission icons sit within 1 pixel of their true positions.

**Subtitles and Chinese**

- Cutscenes, movies and story dialogue have about 2,300 Chinese subtitle lines. The Yuehai translation group (月海汉化组) used Whisper transcripts to translate and proofread the Chinese text.
- Set **Game language** to English for captions. When upgrading, include `patches\en.sm2p`. The first launch in English builds any missing caption file and preserves existing custom captions. The captions are transcribed from the original voices and may contain errors. See [how captions are built](l10n/README.md#english-captions).
- Subtitles are drawn with DirectWrite at the actual resolution. You can choose the box (outline, translucent or dark), the size (small, standard or large) and the position (low, standard or high). They hide while a game page is open and move up out of the way of tutorial cards.
- **Simplified Chinese interface.** 1,103 strings, with Noto Sans SC glyphs; the group name on the opening credits card uses MoonStarsKai.
- **Chinese save names.** A save with a Chinese name used to be mistaken for another save when loading, sending you back to the naming page. The port's kernel function encoded save names differently from the Xbox, so writing and reading did not match. It now matches the Xbox kernel, and old saves need no conversion.

**Loading and smoothness**

- **Fast loading (on by default).** The original streaming thread sleeps 30 ms after every 128 KB read and shares a CPU core with the game's main thread. On a PC, the file cache finishes reads almost at once, so that waiting became the bottleneck. The thread now moves on to the next block as soon as a read completes, and still rests between reads instead of spinning. In background tests, start-up to the first playable frame went from about 10 s to about 5 s, and the longest stretch without a picture from about 6.7 s to about 3 s. Turning it off restores the original behaviour.
- **Scheduling.** All game threads run on one core, so the game stalls when another program takes that core. The process now runs at "above normal" priority by default; in background tests with 12 other fully loaded processes, it delivered almost as many frames as with no load, against about a fifth at normal priority.
- **Shader cache.** Translated shaders are stored on your PC and read back on the next start, which cuts the stutter the first time a new effect appears.
- **Rendering hot spots.** Large textures are rehashed only where they changed, only changed vertex shader constants are sent, and vertex shader lookup uses a faster hash.

**Fixed rendering problems**

These were mistakes in the earlier port layer (Direct3D 8 → 9), or problems that only show with the new camera and 16:9:

- **A black cloud band in the sky, misplaced sea and distant ground.** The game temporarily switches the back buffer to a 2×2 or 2×1 sample layout (an Xbox NV2A feature), which the port now reproduces.
- **Shadows cut off at the middle of the screen on rooftops.** The stencil shadows are composited in the 2×1 layout, as above.
- **Broken and flickering shadows on building cornices.** The game's depth bias (ZBias) settings are now honoured.
- **The destination marker in the tutorial drifting away in 16:9.** The same sample layout problem; fixed.
- **Gaps in the coastline.** The raised camera and 16:9 show places the original never shows, and black gaps appeared along the shore. All 56 edges of the Manhattan coastline are now covered with the game's own sea surface, and a floor of the same sea lies under the whole ocean, so the other street ends no longer show black either.

**Launcher**

`SM2Launcher.exe` is new (Direct2D):

- Seven settings pages: Display, Quality, Controls, Camera, Audio, System, Files; a Ctrl+K command palette; light and dark themes.
- English or Simplified Chinese interface: System › Launcher language, following the Windows display language by default. The game language is a separate setting.
- First-run setup: choose an ISO or a game folder, check and copy it, then build the Chinese version from the language patch.
- Save backup and restore; restoring makes another backup first.
- Update check: reads only the latest version number from GitHub, and can be turned off.
- Issue report: zips the log, settings and system information with paths removed; nothing is uploaded automatically.

**Other**

- F12 screenshots to `screenshots\`, an optional frame-rate display, and muting when the window is in the background.
- Audio: master volume, reverb and reverb strength, stereo or 5.1.

**Unchanged**

- Levels, story, missions, combat numbers, difficulty and the save format.
- Distant detail is limited by the original memory pool (8 area slots), as on the Xbox. The far clipping plane already covers the whole city, so the view distance does not need raising.

### Known issues

- Only the World version is supported.
- Controllers other than Xbox ones (PlayStation, Switch and others) go through SDL3 and have only been tested with SDL's virtual controllers, not real hardware. Please report problems.
- Buttons map by position: the bottom B button on a Switch controller is Xbox A. Switch and other controllers show Xbox button prompts.
- Only 4:3 and 16:9 are supported, not other aspect ratios such as 16:10 or 21:9.
- Use Files › Make a problem report in the launcher. Check the archive before posting to [Issues](../../issues). Crash dumps (`.dmp`) may contain personal information, so please share them privately.

### Build from source

You need Visual Studio 2022 with the C++ desktop workload and the x86 tools.

```
cmake --preset vs2022
cmake --build --preset vs2022-release
```

The output is in `build\vs2022\port\loader\RelWithDebInfo\`. On the first configure, CMake downloads the SDL3 VC package from SDL's official GitHub Releases and checks its SHA-256. To skip it, add `-DSM2_SDL3=OFF`; PS4/PS5 controllers then use the built-in HID reader. The translation pipeline (Python), the language patch and the tests are described in [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md); the translation data in [l10n/README.md](l10n/README.md).

### Licences

| What | Licence |
|---|---|
| Code: `port/`, `l10n/tools/`, `l10n/patch/` | [GPL-2.0](LICENSE), inherited from black-pc |
| Translation data: `l10n/loc/` (Chinese text, subtitle timings) and the language patch | [CC BY-NC-SA 4.0](licenses/CC-BY-NC-SA-4.0.md): attribution, non-commercial, share alike |
| Chinese glyphs | Noto Sans SC, [SIL OFL 1.1](licenses/OFL-1.1.txt); see [licenses/](licenses/README.md) |
| SDL3 (`SDL3.dll` in the release) | [zlib](licenses/SDL3-zlib.txt) |

Spider-Man 2 and related characters and marks belong to their owners. This project is not affiliated with Activision, Treyarch, Marvel, Sony Pictures or Microsoft. Please use a disc you legally own.

### Credits

**Main reference**

- [sm2port](https://github.com/SickSartori/sm2port) by SickSartori (MIT): another native Windows port of the same game, and the project we learned the most from, both about the game itself and about porting methods such as high-precision 60 fps timing and slow-frame analysis. Its licence is in [licenses/sm2port-MIT.txt](licenses/sm2port-MIT.txt).

**Upstream and sibling ports**

All of these load the original XBE, run its x86 code directly and replace the kernel and XDK libraries at their entry points.

- [black-pc](https://github.com/Spark198rus/black-pc) by Spark198rus (GPL-2.0): the native PC port of BLACK where this architecture started. The loader, HLE kernel and D3D8 → D3D9 layer grew from it. Its original documentation is kept in [port/docs/upstream/](port/docs/upstream/).
- zero2-pc: the PC port of Fatal Frame II, derived from black-pc. It uses the same XDK version as this game (5849) and is the direct base of this port.
- otogi2-pc: the PC port of OTOGI 2, for its test tooling, performance work and approach to 16:9.
- genma-pc: the PC port of Genma Onimusha, for experience with native 60 fps frame pacing.

**Read for reference only (no code copied)**

- [Cxbx-Reloaded](https://github.com/Cxbx-Reloaded/Cxbx-Reloaded) and [xemu](https://xemu.app): Xbox kernel, NV2A and XDK behaviour.

**Tools and resources**

- [SDL3](https://libsdl.org) (zlib): controllers other than Xbox ones, hot-plugging and rumble. The `SDL3.dll` in the release is the official build; its licence is in [licenses/SDL3-zlib.txt](licenses/SDL3-zlib.txt).
- [XbSymbolDatabase](https://github.com/Cxbx-Reloaded/XbSymbolDatabase): identifying the XDK functions statically linked into the XBE (`port/notes/`, `port/tools/xbe/`).
- [extract-xiso](https://github.com/XboxDev/extract-xiso): reference for the XDVDFS format. The launcher and `l10n/tools/xiso_*.py` are our own implementations.
- [Capstone](https://www.capstone-engine.org/): disassembly in the development tools.
- IDA and Ghidra: reverse engineering.
- [Whisper large-v3](https://github.com/openai/whisper) through [faster-whisper](https://github.com/SYSTRAN/faster-whisper): the game has no subtitles, so the team transcribed the English voices with Whisper, then translated and proofread the Chinese text.
- Google Gemini: the button prompt pictures.

**Algorithms**

- FXAA (the method published by Timothy Lottes) and MLAA/SMAA (Reshetov; Jimenez et al.). The shaders here were written from the published ideas.

**Fonts**

- [Noto Sans SC](https://fonts.google.com/noto/specimen/Noto+Sans+SC) (OFL): Chinese glyphs in the game.
- MoonStarsKai (OFL): the group name on the opening credits card.

**Translation and proofreading:** 月海汉化组 (Yuehai translation group).
