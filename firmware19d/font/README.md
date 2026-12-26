# D1 Matrix 19 正文字库

本目录的 `matrix16.bin` 用于 D1-19 的普通文字，包括本地发字、云消息和已存文字。字库是 245,560 字节的固件资源，不能单独当作应用固件烧录。原始 Matrix 16 资料留在 `docs/structure-network/font`。

## 设计和使用

- 手绘 62 个 ASCII 字形，含 A–Z、a–z、0–9。大写字母和数字位于 16 行中的第 2–15 行，实际高度 14 行。小写保留字身、升部和降部区别。保留大小写，不自动将 ai 改写为 AI。
- 英数宽度为 8 列，最右列留空。正文中的“AI时代”仍为 48 列，I 与“时”之间有 3 列空白。单条消息仍以 UTF-8 字节数计量。
- 其余 6,954 个记录原样保留，包含全部中文、标点和全角字符。内置默认欢迎语使用独立预绘图案。启动、游戏和时钟专用图案按各自设计绘制。
- 每条记录 35 字节，依次为大端 16 位 Unicode 码点、8 位宽度和 16 个大端 16 位行掩码，最高位朝左。8 列字形每行的低 8 位均为零。CMake 在嵌入前校验文件摘要。正文渲染以及设备提供的 `/setup/font` 和 `/matrix16.bin` 都使用同一份嵌入资源。更新固件后重开旧的手机设置页面，以加载新字体。

## 可复现构建

从项目根目录运行，构建器只使用 Python 标准库。

```powershell
python -B -X utf8 firmware19d/font/build.py --check
python -B -X utf8 -m unittest -v firmware19d.host_sim.test_d1_render
python -B -X utf8 -m firmware19d.host_sim.phone_frames
```

第一条只读验证，移除 `--check` 可重建本目录字库。第二条用生产 C 渲染器验证字形和 10 组评审画面，需要 C 编译器。第三条逐帧核对手机网页和 C 输出，需要主机测试环境、Playwright、Node.js 和 Chromium。若有意修改字模，应重新审核画面，并同步更新 CMake、主机测试与浏览器测试中固定的预期摘要。

- Matrix 16 输入 SHA-256 为 `e17368571f4401a235efac41a9265fd17dad840abeb854d6b09faaa250b08ffe`。
- D1 Matrix 19 输出 SHA-256 为 `286f12d1bb247bbd044771a9ea1234ec0f3a26ebc267d4b8c869edc4a8c006aa`。

## 字体版权

本字库继承 Matrix 16 对 GNU Unifont 16.0.04 的子集化结果，另为 D1 替换 62 个英数位图。衍生字体 D1 Matrix 19 选择 [SIL Open Font License 1.1](OFL-1.1.txt) 分发。分发时请保留本说明、下方原作者声明和完整许可全文。

> Copyright (C) 1998-2025 Roman Czyborra, Paul Hardy, Qianqian Fang, Andrew Miller, Johnnie Weaver, David Corbett, Nils Moskopp, Rebecca Bettencourt, Minseo Lee, Ho-Seok Ee, et al. License: SIL Open Font License version 1.1 and GPLv2+: GNU GPL version 2 or later <http://gnu.org/licenses/gpl.html> with the GNU Font Embedding Exception.
