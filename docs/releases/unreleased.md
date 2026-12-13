# WebBug2 更新与修复（尚未发布）

2026-12-14 · [English](#english)

以下改动已加入 `main` 分支。已发布的 v0.4.3 安装包不包含这些改动。

## 英文字幕

将**游戏语言**设为 English，游戏会自动读取 `sm2.exe` 所在目录下的 `lang\en\SUBS_EN.bin`。仓库不附英文台词或字幕表。可以[用自己的英文稿生成字幕表](../../l10n/README.md#english-captions)。

- 英文和简中字幕共用语音计时、字号、底框和位置设置。暂停时字幕计时也会暂停，跳过过场后会清除对应字幕。
- 教学字幕会显示当前绑定的按键，并为教学卡留出空间。使用 4:3 画面和大字号时，英文长句会提前换行，避开右下角的「跳过」提示。
- 缺少字幕表时，启动器会显示「未安装英文字幕」。文件缺失或损坏时，游戏仍能以英文运行，原因会写入 `sm2.log`。

## 快速转动视角时的卡顿

在约 60 Hz 的屏幕上以 60 FPS 运行时，刚错过一次刷新的帧可能多等一轮。现在，如果刷新刚发生且这次刷新还没用过，游戏可以在 3 毫秒内直接提交这一帧。镜头灵敏度和转动速度保持不变。

模拟刷新测试验证了等待逻辑。本机后台测试使用计时器，没有重现玩家报告的连续掉帧。若在 60 Hz 屏幕上仍有卡顿，请注明游戏地点、屏幕刷新率、使用鼠标还是手柄，以及大致发生时间。

## 长时间游玩的稳定性

- 修复了音频缓冲区和音频流在停止使用后仍占用内存的问题。播放完成通知也不再依赖已释放的音频流对象。
- 分批回收长时间未使用的纹理副本。日志会定期记录内存、可用地址空间、句柄和纹理缓存的变化，并减少重复的内存分配记录。

定点和反复跨区两组后台测试各运行约 33 分钟，跨区组完成 200 次移动。期间均未闪退。**长时间游玩后闪退的原因仍未确认。**

如遇闪退，请在重新启动游戏前，打开启动器「文件 › 生成问题报告」保存报告，并记下游玩时长、最后所在场景和操作。公开反馈前请检查压缩包内容，崩溃转储（`.dmp`）可能含有内存中的个人信息，请仅私下分享。

---

## English

**WebBug2 changes and fixes · Unreleased · 2026-12-14**

These changes are on `main`. The published v0.4.3 download does not include them.

### English captions

Set **Game language** to English. The game looks for `lang\en\SUBS_EN.bin` in the folder containing `sm2.exe`. The repository omits the English transcript and caption file. You can [build the file from your own transcript](../../l10n/README.md#english-captions).

- English and Simplified Chinese captions share the same audio timing, text size, backdrop and position settings. Pausing freezes the caption clock. Skipping a cutscene clears its captions.
- Tutorial captions show your current button bindings and leave room for tutorial cards. In 4:3 with large text, long English lines wrap earlier to keep the Skip prompt visible.
- The launcher indicates when English captions are missing. If the file is missing or invalid, the game runs in English without captions and records the reason in `sm2.log`.

### Stutter when turning the camera quickly

At 60 FPS on a display running near 60 Hz, a frame that just missed a refresh could wait an extra cycle. The game can now submit that frame within 3 ms of the refresh if no other frame has used it. Camera sensitivity and turn speed are unchanged.

Simulated refresh tests verified the timing change. Local background tests used a timer and did not reproduce the reported sequence of dropped frames. If you still see stutter on a 60 Hz display, please include the in-game location, refresh rate, input device and approximate time of the stutter in your report.

### Stability during longer sessions

- Fixed a leak that kept unused audio buffers and streams in memory. Playback completion callbacks no longer depend on a stream object that may already have been released.
- The game now frees unused texture copies in batches. The log periodically records memory use, available address space, handle counts and texture cache activity, with fewer repeated allocation messages.

Two background sessions ran for about 33 minutes each. One stayed in place and the other moved between areas 200 times. Neither crashed. **The cause of the reported crash during longer sessions remains unconfirmed.**

If the game crashes, open **Files › Make a problem report** in the launcher before restarting the game. Include how long you played, where you were and what you did just before the crash. Check the archive before posting publicly. Crash dumps (`.dmp`) may contain personal information from memory, so please share them privately.
