# 游戏自带开发开关（data/game.ini）实测清单 —— 回归第 0 步

2026-12-02，Claude。IDA 后台静态分析（独立副本 `work\ida\task_gameini\default.xbe.i64`）＋ PC 移植版后台短跑。
脚本：`tools/probe_gameini.py`（每个探针一份测试 `game.ini`，经 `--game-override` 注入，空存档目录，单核，英文、30 帧、4:3）；
截图拼图：`tools/shot_sheet.py`。全部输出在 `pc\run\regress\probe0\<探针名>\`（`t.log`、`sheet.png`；单张截图 `shots\` 已于 2026-12-03 删除）。
没有改 loader、游戏文件、`sm2.ini` 或现有存档。

## 机制（静态）

- 开机 `0x28E1D0` 调 `sub_2B2F00("D:\data\game.ini", dword_501450)`，读进开发选项对象 `dword_501450`；解析器在零售版完整保留。
- 三段：`[Flags]` 145 个（名字表 `0x4D0C60`，值 `obj+4+i` 字节）、`[Ints]` 34 个（`0x4D1150`，`obj+0x128+4i`）、`[Strings]` 12 个（`0x4D10EC`，`obj+0x98+12i`）。
- 读取方式：原生代码按索引读（`sub_2A4C50` flag、`sub_2A4C80` int、`sub_2A4C90` string）；脚本按名字读 flag（`sub_2F6560`）和 int（`sub_2F6610`），**脚本读不到 string**。
- 原生代码直接读到的键约 60 个（扫描全部 `dword_501450` 引用）；604 个脚本（`.t0C`）里只有 `CITY` 等少数脚本按名字读键（见下）。

## 可用（回归要用的）

| 键 | 效果 | 证据 | 回归用途 |
|---|---|---|---|
| `NO_LOAD_SCREEN`（flag 67） | 不进前端（标题、选荡网方式、建档全跳过），直接以新游戏状态进城市。`sub_21F280` 不调 `sub_20DD60`，改设 `dword_501124+92=1` | 静态＋实测（三键合用：16 s 到城市，正常流程 28 s） | 快速入口 |
| `NO_MOVIES`（flag 65） | 跳过片头影片与演示影片（`sub_1FEB90` 等，都和 `byte_500E94` 并列判断） | 静态（实测只测了三键合用） | 快速入口 |
| `NO_INTRO`（flag 71） | 跳过载入完成后的「按键继续」等待（`sub_25E9E0`：固定 4 s＋最多 30 s 等确认键） | 静态 | 快速入口 |
| `LAUNDRY_LIST`（int 17） | **剧情进度跳转**：城市脚本 `CITY.t0C` 按名字读，设定第 N 张「待办清单」（暂停菜单 MISSIONS 页）。有效值 **1–16**，≥17 回到新游戏 | 实测（见下表） | 各章节的城市状态 |
| `FRAME_LOCK`（int 13） | 逻辑步长固定为 1/N 秒（`sub_25EBD0`，主循环 `sub_2BCC50`），不再按真实时间 | 静态＋实测（下节） | **可重现的回归** |
| `RANDOM_SEED`（int 10） | 开机 `srand(值)`（`0x28E1FB`）；不写时是 `srand(0)` | 静态 | 和 `FRAME_LOCK` 一起用 |
| `GOD_MODE`（int 20） | `sub_2CD3A0`→`sub_18CB10`：1＝主角不受伤；2＝不受伤＋一击必杀；4＝只有一击必杀；3、5 另开 `byte_4F4EB2`（`sub_187C80` 的战斗分支，作用未查） | 仅静态，未实测 | 战斗目标不被打死 |
| `DIFFICULTY`（int 0） | `CITY`、`SH_GANG_WAR_00` 脚本读取 | 仅静态（只确认有读取） | 备用 |
| `FREE_MINI_MAP`（flag 131） | 小地图不用在商店买 | 静态 | 备用 |

### `LAUNDRY_LIST` 实测（加 `NO_INTRO/NO_MOVIES/NO_LOAD_SCREEN`，暂停菜单截图）

| 值 | 完成度 | 待办清单 |
|---|---|---|
| 1 | 2.89% | 打击犯罪；买荡网速度升级 |
| 2 | — | 去披萨店；再赚 2000 英雄点数 |
| 3 | — | 到号角日报找詹姆森；买 2 级荡网升级；再赚 3000 点 |
| 4 | 10.61% | — |
| 5 | — | 找 5 个拍照点；去玛丽·简的公寓；买 3 级荡网升级；再赚 2000 点 |
| 8 | 18.33% | — |
| 10 | — | 到银行见梅婶；再赚 4000 点 |
| 12 | 32.80% | — |
| 15 | 44.38% | — |
| 16 | 44.38% | — |
| 17、19 | 0.96%（＝新游戏） | — |
| 20 | — | 买小地图；学习基础（＝第一章） |
| 40 | — | 「找 3000 个拍照点」等错乱内容 |

「—」表示那次没截到该页。这个开关把城市设到某章的待办状态，**不会直接开始剧情任务**；任务要走到地图标记处才触发。

### 可重现性（`FRAME_LOCK=30`＋`RANDOM_SEED=1`＋按帧计时的 `--press`）

同一脚本（走、跳、连击、转镜头、蛛网、荡网，按键用帧号 `N:键`）各跑两次，每 30 帧截图，共 22 张：

- 开 `FRAME_LOCK`：**21 张逐像素完全相同**；第 180 帧只有天空云层一小块不同（云的漂移按真实时间走）。
- 不开：第 90 帧起就不同，300 帧后平均差约 20/255（位置、镜头都不同）。

所以回归可以做「逐像素比对＋云层容差（或遮掉天空）」，这是 OTOGI 和零红都做不到的。

> **第 2 步更正**：上面两次是碰巧对齐。同一版本跑四次（4 个并行，`pc\run\regress\r1–r4`）：主角落地早晚一帧取决于串流（游戏自己的线程），之后全部错开一帧；载入画面后可错开几十帧；车流不同；跳跃后主角位置有浮点末位漂移。逻辑仍大致可重现，但**不能逐像素比对**。`tools/regress.py` 改用容许错位的比对（见文件说明）。

注意：
- 按键必须按帧计时（`N:键`）；按秒计时（`Ns:键`）会随载入时间漂移。
- 帧号从第一次 Present 开始算；用 `NO_LOAD_SCREEN` 时载入期间不出帧（第一帧约在开机 12 s）。
- `FRAME_LOCK` 本身改变了计时路径，基准必须同一模式；仍要保留几个不开 `FRAME_LOCK` 的目标，覆盖玩家实际走的「真实时间」路径。

## 不可用

| 键 | 结果 | 证据 |
|---|---|---|
| `STORY_MISSION`（int 18） | 任何非零值（1、2、10，有无快速开关都一样）都**卡在 LOADING**：画面一直在出帧，没有新的文件读取，是脚本里的逻辑等待 | 实测；只有 `CITY.t0C` 读它（旁边是 `debug_set_story_for_laundry_list(num)`、`mission_called_from_debug_menu(num,str)`）。第 1 步已改用 `LAUNDRY_LIST`＋`--game-do` 设 `g_mission_status`，见 `story_missions.md` |
| `SMOKE_TEST`、`SMOKE_TEST_LEVEL`、`SOAK_SMOKE` | 只建了冒烟测试对象（场景表只有 `city\shared\city`），零售版没有驱动它的代码（只剩析构和崩溃报告会读）；实测跟平常一样在标题闲置后进演示 | 静态＋实测 |
| `MONKEY_MODE`（int 9） | 只用来压掉「声音不存在」警告，没有随机输入 | 静态 |
| `FORCE_WIN`（int 11） | `sub_23D460` 里非零就跳过整个游戏更新 → 画面冻结 | 静态 |
| `CONSOLE_EXEC`（string 11） | 读了但值被丢弃 | 静态 |
| `LEVEL_WARP`、`EMULATE_PLAYTHROUGH`、`FORCE_DEBUG_MISSION`、`SHOW_FPS`、`ENABLE_FRAME_RATE_LOGGING`、`TIMER_SLOWDOWN` 等 | XBE 和全部脚本里都没有读取者 | 静态 |
| `SCENE_NAME`（string 1） | 不冒烟测试时被复制进场景名缓冲区 `byte_4F7F08`（`sub_27F9F0`）；没实测，剧情都在城市里，用处不大 | 静态 |
| 作弊名 `HCRAYERT` | 名字输入画面认这个名字后调脚本 `cheat_code_entered()`；没测（要用屏幕键盘输入），`LAUNDRY_LIST` 已能跳章节 | 静态 |

## 对第 1、2 步的影响

1. **进剧情任务**：`STORY_MISSION` 不能用。**已解决（第 1 步）**：`LAUNDRY_LIST=N`＋loader 测试参数 `--game-do` 在第 300 帧把 `g_mission_status` 设 8，11 个任务实测能进，见 `story_missions.md`。
2. **中文测试**：`--game-override` 已被 `lang\zh-Hans` 占用 → **已加** `--game-ini 文件`（第 1 步）。
3. 逾时退出时最后一张截图可能写到一半（PNG 损坏），回归脚本要跳过读不了的图。
4. 回归默认组合：`NO_INTRO`＋`NO_MOVIES`＋`NO_LOAD_SCREEN`＋`LAUNDRY_LIST=N`＋`FRAME_LOCK=30`＋`RANDOM_SEED=1`＋按帧计时的按键；开机、标题、新游戏、影片等固定情境另走不加开关的完整流程。
