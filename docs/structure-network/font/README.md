# Matrix 16 离线字库

本目录将 [GNU Unifont 16.0.04](https://unifoundry.com/pub/unifont/unifont-16.0.04/) 的字形裁成子集，改名为 **Matrix 16**。字形像素保持原样，重新编排了记录，并给窄字符的右侧补零。衍生字体按 [SIL Open Font License 1.1](OFL-1.1.txt) 分发。随应用、网页或固件分发字库时，请同时保留本文件的原作者版权声明和完整许可文本。

## 原作者版权

以下原文取自同版 [BDF 文件](https://unifoundry.com/pub/unifont/unifont-16.0.04/font-builds/unifont-16.0.04.bdf.gz) 的 COPYRIGHT 字段。上游提供两种许可，本子集选择 OFL 1.1。许可全文来自[上游源码包](https://unifoundry.com/pub/unifont/unifont-16.0.04/unifont-16.0.04.tar.gz)内的 `OFL-1.1.txt`。

> Copyright (C) 1998-2025 Roman Czyborra, Paul Hardy, Qianqian Fang, Andrew Miller, Johnnie Weaver, David Corbett, Nils Moskopp, Rebecca Bettencourt, Minseo Lee, Ho-Seok Ee, et al. License: SIL Open Font License version 1.1 and GPLv2+: GNU GPL version 2 or later <http://gnu.org/licenses/gpl.html> with the GNU Font Embedding Exception.

## 覆盖范围与格式

共 7,016 个字形，含 GB2312 汉字 6,763 个、ASCII 可打印字符 95 个（含空格）、U+3000–303F 的 64 个字符和 U+FF01–FF5E 的 94 个全角字符。原始字体的 ASCII 和 U+303F 宽 8，其余宽 16。建议遇到缺字时提示发送端，并退回浏览器生成位图的方式。

* `matrix16.bin` 共 245,560 字节，无文件头。按 Unicode 码点升序排列，每条 35 字节，可直接二分查找。偏移 0–1 为大端无符号码点，偏移 2 为宽度（8 或 16），偏移 3–34 为 16 行像素，自上而下每行两字节，最高位在左。宽 8 的字形每行第二字节为零。
* `font.js` 把同一份二进制的 Base64 内容赋给 `window.MATRIX_FONT`，用于离线调试预览。固件只需二进制文件。

## 复现和校验

在此目录用 Python 3.10 或更高版本运行。构建只用标准库，默认在线读取[原始 HEX 压缩包](https://unifoundry.com/pub/unifont/unifont-16.0.04/font-builds/unifont-16.0.04.hex.gz)并校验，内存中筛选后仅写入两个子集文件。已有原始压缩包时可加 `--source 文件路径` 离线构建。

```text
python build_font.py
python build_font.py --check
```

`--check` 仅离线读取两个输出，检查摘要、码点全集、顺序、宽度、填充和浏览器副本。首版另将所有 7,016 个字形逐行与同版本 BDF 比对，结果一致。

| 文件 | SHA-256 |
| --- | --- |
| unifont-16.0.04.hex.gz | `f9c8c7802453f47be02677176aeac2342ee96d354fad7a26cedcce48e68e1d9f` |
| unifont-16.0.04.bdf.gz | `4a1689c0065666ac70e1310420ce67d7fa3dcf83c1a2e1e6b2c115aa22deb3cf` |
| matrix16.bin | `e17368571f4401a235efac41a9265fd17dad840abeb854d6b09faaa250b08ffe` |
| font.js（LF 换行） | `cf6f71e83ed9c99892e60285743364b983f434752fb707a7aeff4f9e9426cee3` |
