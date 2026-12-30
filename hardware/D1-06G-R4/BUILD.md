# R4 模型、切片与复核

打印说明见 [README](README.md)。[下载完整打印包](D1-06G-R4-A1mini-FINAL.zip) 即可使用，不需要配置开发环境。

## 源数据

本版结构以 D1-06G B01、PCB 成品 142 × 48 × 1.6 mm 为准。来源为本地投产资料，以下 SHA-256 方便定位原件。仓库仅包含设备外形所需的器件外框、焊盘坐标和生成脚本。

| 输入 | SHA-256 |
|---|---|
| PCB1.epcb2 | `ee9bc20a2a50feb1a306785521c8627ab9a086d823fc3e0563850d530c592d73` |
| Gerber_D1-06G.zip | `2bf8e5fbc16b66a232b52af32532bf7b976d008a7b00a4be04529e12e0a957f8` |
| CPL_924.csv | `cba82e0f137d67347672a154b97c03945ad4b60c3ce7fc1583d70e0f02432a68` |
| inputs/board-bbox.json，LF | `9fbbe9c87e7ccf2f35d0c7c5d8ee269a34950a0dbae8e9be604db1c02bf0ee6c` |

已用本地 PCB 图形和生产光绘数据核对 926 个器件引用、2,098 个铜焊盘及四个安装孔。发光面 768 个 LED，背面 158 个引用中 J_LA 和 J_UART 无锡膏、按不装处理。随附的 JSON 是冻结的 XY 包络，不含布线或完整电气设计。换版时须重新提取，补核机械孔、元件高度及侧键行程。

从 LED 面建立装配坐标，X 朝接口，Y 朝第 16 行，Z 从观看面向背面。板图换算为 X = 3 + 板 X、Y = 51 − 板 Y。SW1、J1、D769 的板 Y 分别是 39、24、9。端视图正面朝上时屏幕横坐标为 54 − Y。安装孔在板上 X 取 13、129，Y 取 6、42。前框、挡板和按钮分别按实物安装方向计算，后盖只在输出打印面时翻转。

## 本机构建

本次使用 Windows、Python 3.12、Bambu Studio 02.09.02.65 及本机 A1 mini 系统配置。先将代码放入单独的干净工作树。在当前文件夹下使用独立 Python 环境安装 requirements.txt，使用 Node.js 和 Playwright 验证图册。需要时以环境变量 D1_STUDIO 和 CHROME_PATH 指定程序位置。不可关闭 Python 断言。以下命令会重新生成本目录的交付文件，建议先备份。

```powershell
$dir = (Get-Location).Path
$work = Join-Path $env:TEMP ("D1R4-" + [guid]::NewGuid().ToString("N"))
$alt = Join-Path $work "alternate"
$full = Join-Path $alt "export"
python -B build.py $work $dir
python -B verify.py
python -B slicer.py $work $dir
python -B build.py $alt $full --nominal
python -B slicer.py $alt $full --case-only
python -B audit.py $full --nominal
foreach ($name in @("print","projects","review")) {
  Copy-Item -Path "$full/$name/*" -Destination "$dir/full142/$name"
}
Copy-Item -LiteralPath "$full/models/front.stl" -Destination "$dir/full142/front.stl"
python -B panel.py
python -B guide.py
node check-guide.cjs "$work/guide"
foreach ($view in @("normal","open","end")) {
  Copy-Item -LiteralPath "$work/guide/$view.png" -Destination "$dir/review/$view.png"
}
python -B release.py --zip D1-06G-R4-A1mini-FINAL.zip
```

切片使用 Bambu Studio 自带命令行，独立目录导出工程，再以该工程作为唯一模型输入回读切片，不调用打印机。work 下保存展开的配置、预设来源摘要、切片日志和 result.json。软件版本、系统配置、生成时间和模型标识会影响重新构建的文件哈希。更新切片时同步核对说明中的耗时、重量及图册配色。

- design.py 定义四个零件和装配包络。build.py 与 core3mf.py 检查闭合体、单体连通性、单位、摆放及 STL 回读。
- verify.py 在标称位置与离散偏移位置计算实体交集。测试 PCB 共移半径 0.145 mm、后壳偏移 X ±0.155、Y ±0.16、板厚方向浮动 0～0.2。按钮逐步推进至 0.30 mm。四处弹片分别核实原始接触与模拟侧移，未做材料力学求解。
- audit.py 用每个物体的实际挤出线段、层高与线宽计算截面，按后盖翻转关系还原装配位置。以线宽矩形包络筛查 USB 线头，从切片复核定位柱、摩擦垫、侧孔、限位和焊脚避空。不预测机器误差及耗材收缩。
- release.py 独立读取 Bambu 3MF 中的部件及变换，对比导出物、STL 和源模型。逐文件校验归档内容。SHA256SUMS.txt 只覆盖打印交付包内容，不包含源代码和 ZIP 自身。
