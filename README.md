# LED Matrix AI Demo

D1-19D · ESP32-S3 · 48 × 16 红色点阵 · 点阵信箱 v0.9.2

**[五台样品使用与开发手册](docs/D1-20D.md)**

**[D1-06G B01 薄款外壳 R4](hardware/D1-06G-R4/README.md)** · [两盘打印包](hardware/D1-06G-R4/D1-06G-R4-A1mini-FINAL.zip) · [结构源文件与复核](hardware/D1-06G-R4/BUILD.md)

适用 A1 mini、0.4 mm 喷嘴、纹理 PEI 板和 Bambu PLA Basic。下载打印包后解压，打开 `print/` 下的两份切片，在「预览」点「打印单盘」。[第一盘外壳](hardware/D1-06G-R4/print/D1_R4_01_case_A1mini.gcode.3mf) 用 6 道墙，适合现有偏小亚克力。足尺 142 × 48 mm 面板用备用第一盘替换。[第二盘挡板和两颗键帽](hardware/D1-06G-R4/print/D1_R4_02_mask_keys_A1mini.gcode.3mf) 通用，保留原 3 道墙切片。已完成本机切片和结构检查，待实物试装。

[手机加入和发字](docs/D1-20D.md#use) · [平台与代码](docs/D1-20D.md#map) · [免费额度与续期](docs/D1-20D.md#quota) · [编译与测试](docs/D1-20D.md#build) · [接入新屏](docs/D1-20D.md#deploy) · [恢复](docs/D1-20D.md#recovery) · [验收记录](docs/D1-20D.md#qa)

微信保留 0.9.1 体验版。0.9.2 固件空闲时约每小时补取一次，旧板仍每 15 分钟补取。屏上按键生成一次性六位码，多人可共享同一台屏。微信发字，uniCloud 保存最新文字，巴法云仅负责唤醒。设备离线时保留原文，联网后取最新一条。真实配置和维护凭据由维护人员单独保管。

两块样品的实测范围、即时唤醒验证及离线回归详见手册。新增一台样品前，请先核对原设备登记表、凭据备份和空间用量。

## 早期版本

v0.8.0 修复部分以 Stadia 名称广播的手柄绑定后仍停留在 PAD / BT 的问题。保留原生 Stadia 协议，并适配实测的 `045E:0B13` 蓝牙输入格式。游戏中心包含贪吃蛇、乒乓球、横向打砖块和三车道赛车。文字播放时短按两次侧键，连接手柄后左右选择、按 A 开始。详见[固件操作说明](firmware19d/README.md)。下文的 v0.6.1 清单仅对应原始基线。

本仓库的首批基线来自 D1-06G 样板的 v0.6.1 源码包。设备支持离线文字、北京时间、蓝牙手柄贪吃蛇、手机热点配置和巴法云 MQTT 消息。断电后恢复已保存的显示内容。首次入库范围包括固件、嵌入式页面、维护工具、字库、模拟测试和协作约定。PCB 源工程、机械模型、生产资料、已编译镜像和实际设备配置不在本次提交中。

## 开发入口

| 任务 | 入口 |
| --- | --- |
| 微信小程序、云函数与模拟测试 | [微信工程](wechat/README.md) |
| 日常操作、配网和固件构建 | [固件使用说明](firmware19d/README.md) |
| 板级接口 | [引脚映射](firmware19d/d1_pinmap.h) |
| 手机页面 | [本地配置](firmware19d/main/web/setup.html) · [管理页面](firmware19d/main/web/index.html) |
| 主机模拟和网页回归 | [测试说明](firmware19d/host_sim/README.md) |
| 字库 | [Matrix 19](firmware19d/font/README.md) · [Matrix 16 原始资料](docs/structure-network/font/README.md) |
| 多终端协作 | [AGENTS.md](AGENTS.md) · [PR 模板](.github/pull_request_template.md) |

## 构建和测试

构建使用 ESP-IDF 6.0.1。Windows 环境中需预先配置对应工具链，构建脚本支持 `-SdkRoot`。不同工作树须为 `-Out` 指定不同的英文路径。以下示例只构建固件，不连接或烧录设备。

```powershell
.\firmware19d\build-19d.ps1 -Project (Resolve-Path .\firmware19d).Path -Out 'D:\D1-build\example'
```

主机模拟需要 Python、项目依赖与 C11 编译器。已验证的 Windows 编译器为 MSVC。使用已准备好的独立 Python 环境，在仓库根目录执行以下命令。

```powershell
python -B -X utf8 firmware19d/font/build.py --check
python -B -X utf8 -m unittest discover -s firmware19d/host_sim -t .
python -B -X utf8 -m unittest discover -s firmware19d/service -p 'test_*.py'
```

## 实板和本机配置

- B01 曾完成六轮软件重启和 Wi-Fi、MQTT 订阅验证。游戏手柄、外壳和不同供电条件仍需分别确认。实板测试只允许单个已授权终端占用串口。
- 为避免发布设备标识，USB 维护工具的 `--port auto` 从每个工作树根目录的 `.local/b01.sha256` 读取本机允许的 B01 序列号摘要。文件应仅有经确认的 USB 序列号对应的 64 位十六进制 SHA-256 值。计算前去掉冒号和短横线并转成大写 ASCII。缺失或无效时自动匹配会停止。不要提交该文件，也不要把首次发现的任意设备自动设为目标。
- 不要上传真实配网信息、云端密钥、设备存储转储、原始串口日志或带凭据的截图。手机配网模式会开启临时开放热点，请在可信环境操作，完成后及时退出。
- [构建输入清单](inputs-v0.6.1.json) 的 48 项相对路径以 `firmware19d/` 为根，与 v0.6.1 一致。[源码校验清单](SHA256SUMS.txt) 记录 v0.6.1 首次导入的 118 项源码及依赖，包含设备标识本地化后的配对工具和新增测试。字库及测试样本中的 `.bin` 文件不用于烧录。

## 协作

每项任务使用独立分支和工作树。开始前核对 Issue、路径、分支及负责范围。提交 PR 时标明验证证据、未验证项和所需的实板操作。切换终端时先同步远端并交接提交 SHA。合并和发布由项目负责人确认。
