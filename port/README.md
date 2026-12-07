# port —— Spider-Man 2（Xbox，World）PC 原生移植

`sm2.exe` 把你自己光盘里的 `default.xbe` 载入原地址，直接执行原版 x86 代码；`sm2rt.dll` 代替 Xbox 内核与 XDK 库（D3D8 → Direct3D 9、DSound → 软件混音＋XAudio2、XInput → PC 手柄与键鼠）。`SM2Launcher.exe` 是设置与首次安装程序。

- 架构、构建、测试：[../docs/DEVELOPMENT.md](../docs/DEVELOPMENT.md)
- 上游：[black-pc](https://github.com/Spark198rus/black-pc)（Spark198rus，GPL-2.0）→ zero2-pc → 本项目；上游原始文档在 `docs/upstream/`，只作参考。
- 授权：GPL-2.0（[../LICENSE](../LICENSE)）。
