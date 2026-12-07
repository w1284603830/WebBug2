# 进剧情任务（回归用）

2026-12-02，Claude。脚本虚拟机静态分析（`tools/sm2script.py` 反汇编 `.t0C`；IDA 独立副本 `work\ida\task_gameini`）＋ PC 移植版后台实测。
测试输出：`pc\run\regress\s1\<名字>\`（`t.log`、`sheet.png`；单张截图 `shots\` 已于 2026-12-03 删除，要看就用下表配方重跑）。**都是后台脚本测试，不是实玩。**

## 机制（静态）

- 城市脚本 `CITY.t0C` 的「去任务点」触发器：主角走进 `ll_story_vector_arr[章]` 的位置后，把全局变量
  `story_checkpoint` 设 0、`g_mission_status` 设 8。
- 任务表 `CITY.t15`：每个剧情任务的启动条件是 `g_mission_status == 8` 且城市脚本的静态变量（sv，偏移 `0x0d6c`）等于该任务的编号
  （story_00＝0、tut_00＝1、tut_01＝2、01＝3、02＝4、03＝5、04＝6、05＝7、05b＝8、06＝9、09＝12、10＝13、11＝14、12＝15、13＝16、14＝17、
  15＝18、16＝19、17＝20、19＝22、22＝25、27＝30、28＝31、29＝32、30＝33、32＝35、33＝36、34＝37、35＝38、36＝39、37＝40、38＝41）。
- `game.ini` 的 `LAUNDRY_LIST=N` 把这个静态变量设成：0→0、1→2、2→4、3→7、4→9、5→12、6→13、7→14、8→17、9→20、10→25、11→30、12→32、
  13→35、14→38、15→41、16→41。所以 `LAUNDRY_LIST=N` 后只要把 `g_mission_status` 设 8，就会启动该章的第一个剧情任务。
- 有的任务的开始点是「换衣服」开关（实体 `change_clothes_switch`）：要站在开关上按 X。
- `STORY_MISSION`（int 18）不能用：城市脚本读到它就在开机时把 `g_mission_status` 设成 8，画面一直停在 LOADING（实测，见 `game_ini_switches.md`）。
- 全局变量地址：脚本全局区运行时基址 `0x8065D090`；`story_checkpoint`＋0x18、`g_mission_status`＋0x2C、`g_game_over`＋0x30、
  `ll_story_vector_arr`＋0x5CC（17 个 vec3，例如 [0]＝(771.35, 87, 39.1) 号角日报）。完整名字表：`pc\run\regress\s1\gv_names.txt`。

## 做法（loader 测试参数 `--game-do`，`sm2_gamedo.cpp`）

```
data\game.ini: NO_INTRO/NO_MOVIES/NO_LOAD_SCREEN=1，FRAME_LOCK=30，RANDOM_SEED=1，LAUNDRY_LIST=N，GOD_MODE=1
一般任务：  --game-do "300:set story_checkpoint 0;300:set g_mission_status 8"
换衣服任务：--game-do "300:set story_checkpoint 0;300:set g_mission_status 8;610:warpto change_clothes_switch 0 0 0"
            --press "700:x,760:x,820:x"
看变量：    --game-watch "pos,g_mission_status,story_checkpoint,g_game_over"
```

`--game-do` 在游戏线程（每次 Present）执行，指令：`pos`、`warp X Y Z`、`ent 名字`、`warpto 名字 [DX DY DZ]`、`get 名字[*N]`、
`set 名字 值`、`getall 文件`、`peek 表达式 [N]`、`poke 表达式 值`、`call 函数(参数) 值…`。只给测试用，不加参数时不做任何事。
回归脚本 `tools/regress.py` 的场景表就是用这些配方。

## 实测结果（后台，英文，FRAME_LOCK）

| LAUNDRY_LIST | 任务 | 配方 | 结果 | 目录 |
|---|---|---|---|---|
| 0 | story_00 | 不用（新游戏自动开始） | 开场飞越城市 | `s1\b0` |
| 3 | story_05 | 一般 | 室内（熨斗区洗手间，彼得），镜头固定 | `s1\st3` |
| 4 | story_06 | 换衣服 | 奥托实验室过场 | `s1\c4` |
| 5 | story_09 | 一般 | 珠宝店过场，然后街头（车流、行人） | `s1\st5` |
| 6 | story_10 | 一般 | 号角日报办公室过场，然后彼得在办公室里走 | `s1\ll6` |
| 7 | story_11 | 换衣服 | 奥托核聚变实验室过场，结束后回城市 | `s1\w7` |
| 8 | story_14 | 一般 | 号角日报过场（詹姆森），然后办公室里出现 TALK 提示 | `s1\b8` |
| 9 | story_17 | 换衣服 | 室内实战（电弧、蜘蛛感应教学框） | `s1\w9` |
| 10 | story_22 | 换衣服 | 曼哈顿银行过场、八爪博士 | `s1\w10` |
| 11 | story_27 | 一般＋`warpto ST_27_NULLO` | 彼得公寓过场，**镜头一分钟不动**（地上有人影，角色没出现）；日志没有错误。可能是脚本在等条件，也可能是移植问题，待查 | `s1\w11` |
| 12 | story_29 | 一般 | 号角日报过场，然后彼得的办公桌 | `s1\b12` |
| 2、14 | story_02、story_35 | 换衣服 | 找不到 `change_clothes_switch`，没启动 | `s1\w2`、`s1\w14` |
| 1、13、15、16 | tut_01、story_32、story_38 | — | 没解决（教学冲突；`ST_BC_MARKER`；第 38 关） | — |

## 任意剧情状态（部分验证）

- 运行时可以直接改剧情状态 `sv[0x0d6c]`：
  `--game-do "290:poke {[[[[[0x501F44]+32]+76]+156]+12]+0x7e4} 值"`
  （城市脚本对象 → 类 `+32` → 函数表 `+76` → 第 39 个函数 `set_store_availability` → 代码 `+12`；代码里 `+0x7e2` 是
  `POP m17 0x0d6c`，运行时操作数已换成绝对地址，`{}` 读出来）。`sm2script.py funcs` 列出的索引与运行时函数表一致。
- 实测（`s1\sv19`）：`LAUNDRY_LIST=9` 时读到 20（正确），写 22 成功；但只设 `g_mission_status=8` 或再加换衣服开关，story_19 都**没有开始**
  （该章没有 `change_clothes_switch`）。每个任务的开始条件（标记、实体）还要从 `CITY.t15`／任务脚本查。
- `mission_called_from_debug_menu(num,str)` 里有 18 处写这个状态（`STORY_MISSION` 走的路），可以对照它找各任务的开始方式。

## 还没做

- story_02、story_35、story_19 等：查各自的开始触发。
- story_27 的静止过场：拿实玩（或 xemu）对照，判断是不是移植问题。
