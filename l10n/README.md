# l10n —— 简体中文版

| 位置 | 内容 |
|---|---|
| `loc/` | 翻译数据（[CC BY-NC-SA 4.0](../licenses/CC-BY-NC-SA-4.0.md)）：只有编号、中文、字幕时间轴，不含游戏原文 |
| `loc/text/zh/*.tsv` | 界面文字：`编号<TAB>中文`，编号是游戏全局字串表的索引 |
| `loc/subs/cutscenes.csv` | 过场与电影字幕：场景、段、开始／结束时间（分:秒）、中文 |
| `loc/subs/dialogue.csv` | 对话字幕：语音编号、时长（秒）、中文 |
| `loc/xbe/` | XBE 里自带的少量文字：地区名（`en_check` 是英文原文 SHA-256 的前 8 位，用来核对）和小游戏标签 |
| `loc/VERSION` | 译文版本，写进 `manifest.json` 和语言补丁 |
| `tools/` | 构建管线（Python，GPL-2.0） |
| `patch/` | 注入 XBE 的中文文字与字幕代码（C，MSVC x86，GPL-2.0） |
| `patches/zh-Hans.sm2p` | 发布用的语言补丁，启动器套用它 |

## 玩家

不需要这里的任何东西：启动器用 `patches/zh-Hans.sm2p` 加上你自己的游戏文件，在本机生成 `lang\zh-Hans`。

## 构建中文版（维护者）

需要：
- Python 3.10 以上：`pip install -r requirements.txt`；
- Visual Studio 2022（C++ x86 工具）；
- Noto Sans SC 可变字体，Windows 10／11 自带 `C:\Windows\Fonts\NotoSansSC-VF.ttf`，其他位置可在 `paths.local.json` 用 `font` 指定；
- 你自己的 World 版游戏文件。

```
copy l10n\paths.local.example.json l10n\paths.local.json   :: 填上 "game"：解出的游戏文件夹
python -I -X utf8 l10n/tools/build_zh.py                   :: -> l10n/work/zh_build/pc_lang/zh-Hans
python -I -X utf8 l10n/tools/langpatch.py make             :: -> l10n/patches/zh-Hans.sm2p（会套用一次核对）
```

`build_zh.py` 依次执行：

1. `prepare_src.py`：从你的 `amalga_xb.pak` 读出英文等原文，套用翻译范围（`scope.py`），写到 `work/src`；
2. `merge_zh.py`：合并译文，检查按键标签、格式码与换行；
3. `zh_encode.py`：编码字符集与字串表；
4. `make_cjk_atlas.py`：渲染中文字库图集；
5. `subs_pack.py`：打包字幕；
6. `pak_build.py`：重建资源包；
7. `patch/build.bat`：编译注入代码；
8. `xbe_patch.py`：生成补丁版 XBE；
9. 写出 `lang\zh-Hans` 和 `manifest.json`。

加 `--iso` 还会生成 Xbox 光盘镜像，能在原版主机上运行；这条路径目前没有在实机上测过。

**可重现性。** 同样的译文、同样的 MSVC 版本，输出逐字节相同（注入代码用 `/Brepro`）。语言补丁记录了输入与输出的 SHA-256；换了编译器版本，补丁版 XBE 的哈希会变，要重新 `langpatch.py make`。

## 改翻译

- 直接编辑 `loc/text/zh/*.tsv` 与 `loc/subs/*.csv`，然后重新构建。
- 需要对照英文时，构建后看 `work/src/text/globaltext_todo.csv`：待译行，附英文原文；看 `work/src/text/globaltext_en.txt`：全表。这些文件是从你自己的游戏文件读出来的，不进仓库。
- 必须保留的写法：
  - `~` 开头的按键标签（如 `~a_button`）；
  - `%d`、`%s` 等格式码；
  - `\n` 的个数；
  - `merge_zh.py` 会逐条检查。
- 人名、地名用大陆官方译名，与现有译文一致（蜘蛛侠、章鱼博士、惊悚……）。

维护者自己的校对稿带英文原文和听写稿，用 `tools/loc_export.py` 导出成这里的精简格式；导出时只读校对稿，不改动它。
