# D1 点阵屏｜给下一台电脑和 AI 的交接手册

**D1-06G · 样板 B01 · D1-19D v0.6.1 · Windows 10/11 x64 · PowerShell**

[公开仓库](https://github.com/li70354033-ui/led-matrix-ai-demo) · [可复现的源码基线](https://github.com/li70354033-ui/led-matrix-ai-demo/tree/1046aa0e8d1df7fe97139789df43fa6c81fe7420) · [任务](https://github.com/li70354033-ui/led-matrix-ai-demo/issues) · [合并请求](https://github.com/li70354033-ui/led-matrix-ai-demo/pulls)

**把这一份 Markdown 交给新 AI 即可。** 不依赖原电脑盘符、私有脚本或聊天历史。只想编译时读第 1、3、4 节。实板升级接着读第 5、6、8 节。已验硬件的空板走第 7 节。代码协作看第 9、10 节。文内唯一的 Python 代码块用于本地检查。它不会写 Flash。

**协作顺序**　分配 Issue 和文件 → 独立克隆 → 同步主线 → 修改与测试 → 推功能分支 → PR → 负责人依次合并 → 用合并后的新提交复测。

**最短路径**　复现 B01 时，按第 3 节默认变量克隆，首次装 SDK 后执行 4.2。看到 `build inputs 48 48` 且应用和分区表散列均相符，就完成了离线交付。需要实板时再选对应的烧录路径。使用功能分支开发时，把工作名和分支成对替换，例如 `game-a` 与 `feature/game`。

## 1　给 AI 的任务单

复制一行作为本次指令。保留与本次任务相符的授权，替换方括号。仅收到文档时，先复现基线并报告，保持串口空闲。

> **复现**　按本文在本机独立目录拉取固定基线、配置独立 SDK、编译并核对镜像。不要连接实板、推送或合并。报告完整 SHA、构建结果和未测项。

> **更新在用的 B01**　授权本机独占我接入的 D1-06G B01，用本文第 6 节将 [目标提交 SHA] 烧录到已确认的 ota_0，保留原配置。先核对旧应用、供电、槽位和分区。失败就停，禁止擦除整片。完成后检查自检、显示、Wi-Fi 与云订阅，不覆盖原消息。

> **开发**　负责 [分支] 的 [Issue 与验收标准]，只改 [文件范围]。允许提交并推送该分支、提 PR。禁止自行合并、实板烧写和发送云消息。报告测试、风险及下一步。

新环境要能运行本地终端、访问 GitHub 和乐鑫下载站。云端沙箱一般看不到本机 USB。此时在云端完成开发和测试，推送确定的提交，再让接有板子的电脑按同一 SHA 编译烧写。无需把 Wi-Fi 密码、GitHub 令牌、云 UID 或 USB 序列号交给 AI。

## 2　产品和硬件速查

这是一台单键桌面红色点阵屏。项目用 AI 协作完成从电路、结构、固件到样机调试的开发。当前仓库含固件、内嵌网页、字库、主机模拟和 USB 维护工具。PCB 工程、外壳、生产资料、设备配置和已编译固件另行管理。

| 功能 | 实现与定位 |
|---|---|
| 主控 | U6 **ESP32-S3-WROOM-1-N8R2**，板载天线，240 MHz。8 MB Flash，DIO 80 MHz。2 MB Quad PSRAM，40 MHz。目标 `esp32s3`，勿套用 N8R8 的管脚和存储配置 |
| 显示 | 板尺寸 142 × 48 mm，48 列 × 16 行，768 颗红灯。U1–U3 为 MBI5124GP-B，U4/U5 为 74LVC138APW。SPI2 模式 0，10 MHz，正常整帧约 200 Hz，16 行动态扫描 |
| 扫描引脚 | CLK 12、SDI 11、LE 10、OE_N 9、ROW_BLANK 14，行 A0…A3 为 GPIO4…7。逻辑分析仪可选，调试点 TRIG 15、ISR 1、MARK 2 |
| 电源 | U7 TUSB320LAIRWBR，地址 0x47。U10 INA219AIDCNR，地址 0x40，**只测 LED 支路**。I²C SDA 17、SCL 18。U12 TPS259474LRPWR。LED_IN_EN 47、LED_PWR_EN 16、DISPLAY_ARM 48、PG 39、ARM_FB 35（只输入，不加上下拉） |
| 操作与调试 | 侧键 GPIO13 低有效，BOOT 为 GPIO0，二者不同。状态指示 21、38。板载 USB Serial/JTAG 走 D− 19、D+ 20。备用 UART0 TX 43、RX 44。板级定义见 `firmware19d/d1_pinmap.h` |
| 工具 | 一根能传数据的 C 转 C 线直连电脑，板载 USB 可烧录和读串口。优先使用经核对的稳定 5 V C 口。禁止多路电源并接。万用表用于断电短路检查和通电测压。可选 USB 电流表测整机，逻辑分析仪看 CLK、LE、OE 和行选 |

**用户路径**

- 上电自检后播放最近保存的内容。没有记录时为“欢迎您进入AI时代”。短按侧键轮换文字、北京时间、Stadia 蓝牙贪吃蛇。未校时时为 `--:--`。Stadia 需已启用蓝牙模式，游戏中按 Stadia + Y 进入配对，方向键或左摇杆转向，A 开始，Menu 暂停。右栏显示连接、长度和最高纪录。
- 长按 5 秒进入临时开放热点 `D1-xxxx`。手机保持连接，若未弹页就打开 [192.168.4.1](http://192.168.4.1/)。仅在可信场所使用。热点期间暂停云接收，点“完成并退出”或短按侧键返回。可预览文字、调亮度和速度。要保留原文，清空输入框并确认“仅存设置并退出”。写入时不要拔线。
- 2.4 GHz Wi-Fi → 校时 → 巴法云 MQTT 3.1.1，TLS 端口 9503。示例主机 `bemfa.com`、主题 `LED001`，以这台设备实际绑定为准。账号 UID 与实例 appID/secretKey 是两种不同配置。建议用本机 `firmware19d/service/USB-Setup.cmd` 输入私密参数。该工具按唯一 USB VID/PID 选设备，先排除其他同类板。
- 手机控制台向对应主题发 UTF-8 纯文字。单条最多 1024 字节，48 列内默认居中，超宽左滚，可强制滚动。保存新文字将替换原文。游戏中云消息可能延后写入。未经授权仅观察订阅，勿试发覆盖用户内容。微信小程序属于后续方向。

## 3　拿到正确代码

所有命令使用 PowerShell，在同一会话分段执行。每段先看退出码，失败停止。示例将工作区放在 `C:\D1`，可改为任意有写权限的短英文路径。不同终端必须更换 `$job`。先装 [Git for Windows](https://git-scm.com/download/win) 和 [Python 3.12 x64](https://www.python.org/downloads/release/python-31210/)，含 py 启动器。公开仓库读取无需登录。

```powershell
$ErrorActionPreference = 'Stop'
$base = '1046aa0e8d1df7fe97139789df43fa6c81fe7420'
$url = 'https://github.com/li70354033-ui/led-matrix-ai-demo.git'
$root = 'C:\D1'
$job = 'b01-base'
$branch = 'main'
$repo = "$root\$job-src"
$sdk = "$root\sdk07"
$outDir = "$root\$job-out"
function Confirm-D1Exit {
    if ($LASTEXITCODE -ne 0) { throw "D1 command failed ($LASTEXITCODE)" }
}
git --version
Confirm-D1Exit
py -3.12 --version
Confirm-D1Exit
if ((Test-Path $repo) -or (Test-Path $outDir)) { throw 'Choose a new job name' }
New-Item -ItemType Directory -Force -Path $root | Out-Null
git clone --branch $branch $url $repo
Confirm-D1Exit
Set-Location -LiteralPath $repo
git remote get-url origin
git branch -avv
git status --short --branch
Get-Content -Encoding UTF8 AGENTS.md,README.md,firmware19d/README.md
```

**首次复现或按提交烧录**，再执行下面一段锁定版本。收到其他授权 SHA 时替换 `$target`。若是功能开发，在上段将 `$branch` 设为分配的 `feature/...`，跳过下面的分离检出，保留该分支并先读第 9 节。

```powershell
$target = $base
git switch --detach $target
Confirm-D1Exit
if ((git rev-parse HEAD) -ne $target) { throw 'Unexpected commit' }
if (git status --porcelain) { throw 'Worktree changed' }
git log -1 --format='%H %s'
```

只在已知基线检验首批 118 个文件。后续修改会使历史清单失效，不要为了通过检查重写历史清单。

```powershell
if ((git rev-parse HEAD) -eq $base) {
    $items = Get-Content -Encoding UTF8 -LiteralPath SHA256SUMS.txt
    if ($items.Count -ne 118) { throw 'Unexpected manifest' }
    foreach ($line in $items) {
        $hash,$name = $line -split '  ',2
        if ((Get-FileHash -LiteralPath $name -Algorithm SHA256).Hash -ne $hash) {
            throw "Checksum mismatch $name"
        }
    }
    'Baseline files verified'
}
```

## 4　从零安装、编译和离线测试

### 4.1　每台电脑准备一次

使用 [ESP-IDF 6.0.1 官方发布页](https://github.com/espressif/esp-idf/releases/tag/v6.0.1) 的完整包 `esp-idf-v6.0.1.zip`。GitHub 自动打包的 Source code 缺少子模块。以下方式与 B01 工作站的 SDK 目录一致。先确认磁盘空间和本地安装授权。关闭其他 IDF 环境，避免 Python 版本串用。已有相同环境时将 `$sdk` 指向其根目录并跳至 4.2。

```powershell
$env:PYTHONUTF8 = '1'
$env:IDF_TOOLS_PATH = "$sdk\tools"
$env:IDF_GITHUB_ASSETS = 'dl.espressif.com/github_assets'
$idf = "$sdk\esp-idf-v6.0.1"
$zip = "$sdk\esp-idf-v6.0.1.zip"
if (Test-Path $idf) { throw 'SDK exists. Check before reuse.' }
New-Item -ItemType Directory -Force -Path $sdk | Out-Null
if (!(Test-Path $zip)) {
    curl.exe --fail --location --retry 3 --output $zip https://github.com/espressif/esp-idf/releases/download/v6.0.1/esp-idf-v6.0.1.zip
    Confirm-D1Exit
}
if ((Get-FileHash $zip).Hash -ne '4F294F44DDCF7B6677AE2347808FC708768A4890FED3C6F7227B7D4C076B9019') { throw 'SDK archive mismatch' }
py -3.12 -m zipfile -e $zip $sdk
Confirm-D1Exit
if (!(Test-Path "$idf\tools\idf_tools.py")) { throw 'Check SDK extraction path' }
py -3.12 "$idf\tools\idf_tools.py" install --targets=esp32s3
Confirm-D1Exit
py -3.12 "$idf\tools\idf_tools.py" install-python-env
Confirm-D1Exit
```

网络受限时可从发布页下载同名完整包放在 `$zip`，保留校验。另可用 `git clone --recursive --branch v6.0.1 https://github.com/espressif/esp-idf.git "$idf"` 代替下载解压，然后执行最后两条安装命令。工具路径规则见[乐鑫说明](https://docs.espressif.com/projects/esp-idf/en/v6.0.1/esp32s3/api-guides/tools/idf-tools.html)。不要在 IDF 专用 Python 中混装主机模拟依赖。

### 4.2　每次构建

从仓库根目录操作。脚本会把源码复制到 `$outDir\inputs\firmware`，只修改仓库中的源文件。用显式 `-Project` 避免 Windows PowerShell 将默认路径解析为空。每个终端、分支和干净复现任务选不同的输出目录，首次构建预留数分钟。

```powershell
Set-Location -LiteralPath $repo
$fw = (Resolve-Path -LiteralPath '.\firmware19d').Path
$idfPy = "$sdk\tools\python_env\idf6.0_py3.12_env\Scripts\python.exe"
if (!(Test-Path $idfPy)) { throw 'Missing IDF Python 3.12' }
$sourceSha = git rev-parse HEAD
Confirm-D1Exit
if (git status --porcelain) { throw 'Commit or review local changes before release build' }
foreach ($action in @('check','build')) {
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$fw\build-19d.ps1" -Project $fw -SdkRoot $sdk -Out $outDir -Action $action
    Confirm-D1Exit
}
$app = "$outDir\led_matrix_demo.bin"
$pt = "$outDir\partition_table\partition-table.bin"
if ((Get-Item $app).Length -gt 0x300000) { throw 'App too large' }
& $idfPy -m esptool version
Confirm-D1Exit
& $idfPy -m esptool --chip esp32s3 image-info $app
Confirm-D1Exit
Get-Content "$outDir\flash_args"
Get-FileHash -Algorithm SHA256 -LiteralPath $app,$pt | Format-List
$appHash = (Get-FileHash $app).Hash
$ptHash = '583593BC9BFAB512C147D8E6B5B0A1AC52448374283433D3C3A5598AC49AEE29'
$baseHash = '447BBA424031F4757CE67192F9D1412D96B2B38D21978E9565353227838AE502'
if ((Get-FileHash $pt).Hash -ne $ptHash) { throw 'Partition layout changed' }
if ($sourceSha -eq $base) {
    & $idfPy -c "import json,pathlib,sys; read=lambda p:json.loads(pathlib.Path(p).read_text(encoding='utf-8-sig')); a,b=map(read,sys.argv[1:]); print('build inputs',len(a),len(b)); sys.exit(0 if len(a)==48 and a==b else 1)" inputs-v0.6.1.json "$outDir\inputs\input-sha256.json"
    Confirm-D1Exit
    if ($appHash -ne $baseHash) { Write-Warning 'Different binary. Investigate before flashing.' }
}
```

**B01 参考结果**　应用 `led_matrix_demo` 版本 0.6.1，1,712,480 字节，分区表 3,072 字节。上面两项散列均为 SHA-256。`image-info` 的应用内部校验和与文件 SHA-256 是不同字段。版本、目标芯片和内部校验均需通过。原机使用 Python 3.12.10、esptool 5.7.0、pyserial 3.5、CMake 4.0.3、Ninja 1.12.1、Xtensa esp-15.2.0_20251204。原机 IDF 报 `v6.0.1-dirty`，上游提交 `8c19b156084a0753687347cca1f5355782893533`。不同 SDK 工作树、工具版本或编译参数可能改变二进制。基线不一致时先核对 48 项输入、SDK 版本和配置，禁止伪造版本标识或改校验值放行。

日常改码可在提交前对工作区执行上面的 `check/build` 循环做开发试编译。拟烧录、交付时必须从已确认的干净提交重新执行 4.2。若增加源目录或资源，同时检查 `build-19d.ps1` 的复制清单和 `main/CMakeLists.txt`。`PROJECT_VER` 与 `main/version.h` 的 `FW_VERSION` 必须一致。Matrix 19 字库随应用嵌入，勿单烧任意 `matrix16.bin` 或测试样本。

### 4.3　主机回归

交叉编译可独立完成。跑完整主机测试再装 Visual Studio Build Tools 的“使用 C++ 的桌面开发”、x64/x86 工具及 Windows SDK。完整网页交互回归另需 Node.js、Playwright 和 Chromium，命令见 `firmware19d/host_sim/README.md`。

```powershell
Set-Location -LiteralPath $repo
py -3.12 -m venv .venv
Confirm-D1Exit
$testPy = "$repo\.venv\Scripts\python.exe"
& $testPy -m pip install -r tools/requirements.txt
Confirm-D1Exit
& $testPy -B -X utf8 firmware19d/font/build.py --check
Confirm-D1Exit
& $testPy -B -X utf8 -m unittest discover -s firmware19d/host_sim -t .
Confirm-D1Exit
& $testPy -B -X utf8 -m unittest discover -s firmware19d/service -p 'test_*.py'
Confirm-D1Exit
& "$fw\service\USB-Setup.cmd" --check
Confirm-D1Exit
```

此基线实测通过字库、258 项主机模拟及 28 项维护工具测试。`--check` 只检查维护工具环境。主机测试不能确认实际焊接、无线质量或屏幕字形。

## 5　目标板与串口检查

**一次只准一个已授权终端操作一块实物。** 在任务里登记板号、终端及占用时段。关闭 USB 配网、串口助手、Stadia Monitor、IDE Monitor 和其他烧录工具。烧录时不要拔线、休眠或推送云消息。硬件异常、过热、供电不稳或身份不清立即停。没有 USB 直通的环境只做第 4 节。

### 5.1　确认是哪一块板

先断开目标板观察端口列表，接入后再查一次，确认唯一新增的 USB Serial/JTAG。COM 号因电脑和重枚举而变。下面仅打印候选端口，不打印设备序列号。

```powershell
& $idfPy -c "from serial.tools.list_ports import comports; print([p.device for p in comports() if (p.vid,p.pid)==(0x303a,0x1001)])"
Confirm-D1Exit
```

由在场人员按实物标签、拔插变化及本机设备属性核对目标。**不能根据第一个端口或 VID/PID 自动决定写哪一块。** 在本机可信终端完成一次登记。AI 终端不支持 `Read-Host` 时，把下面 `$port` 一行替换为本次现场确认的端口赋值，保留后续校验。序列号只在本机取用。若已登记，检查端口与原摘要一致，不覆盖原文件。下面的 `.local/b01.sha256` 供本机的 `pair_device.py` 使用，这里只调用端口匹配函数，无需做配对。

```powershell
Set-Location -LiteralPath $repo
$port = (Read-Host 'Confirmed port, e.g. COM7').Trim().ToUpperInvariant()
if ($port -notmatch '^COM[1-9][0-9]*$') { throw 'Invalid port' }
$allow = "$repo\.local\b01.sha256"
if (!(Test-Path -LiteralPath $allow)) {
    $digest = & $idfPy -c "import sys,re,hashlib; from serial.tools.list_ports import comports; p,=[x for x in comports() if x.device==sys.argv[1] and (x.vid,x.pid)==(0x303a,0x1001)]; s=re.sub('[:-]','',p.serial_number or '').upper(); sys.exit('Bad serial') if not re.fullmatch('[A-F0-9]{12}',s) else print(hashlib.sha256(s.encode('ascii')).hexdigest())" $port
    Confirm-D1Exit
    if ($digest -notmatch '^[a-f0-9]{64}$') { throw 'Invalid identity' }
    New-Item -ItemType Directory -Force -Path "$repo\.local" | Out-Null
    Set-Content -LiteralPath $allow -Value $digest -Encoding ASCII
}
function Confirm-D1Port {
    $found = & $idfPy -B -c "from firmware19d.pair_device import b01_port; from serial.tools.list_ports import comports; print(b01_port(comports()))"
    Confirm-D1Exit
    if ($found -ne $port) { throw 'Port or device changed' }
}
Confirm-D1Port
git check-ignore .local/b01.sha256
Confirm-D1Exit
```

每个工作区只配一块板。换板请新建工作区重新核对，避免复用 B01 的绑定。正式版支持串口 115200、8N1，DTR/RTS 置低，命令以 LF 结束，响应为 `@` 开头的 JSON。只在本地读原始响应，交接仅发摘要。

### 5.2　内置检查程序

让 AI 把下方唯一的 Python 代码块原样保存到 `$repo\.local\d1_check.py`，UTF-8。它从当前仓库解析白名单，默认只查 `status`、`ota`、`fps`，打印脱敏结果。`--dark` 专用于已授权 B01 在写入前关无线与灯轨。空白板没有串口业务协议，跳至第 7 节。

```python
import sys, json, time
from pathlib import Path
import serial
from serial.tools.list_ports import comports
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from firmware19d.pair_device import b01_port

def require(value, reason):
    if not value:
        raise SystemExit("STOP " + reason)

def query(p, line):
    packet = (line + "\n").encode("ascii")
    require(p.write(packet) == len(packet), "short write")
    end = time.monotonic() + 6
    while time.monotonic() < end:
        raw = p.read_until(b"\n", 16384)
        if not raw.startswith(b"@") or not raw.endswith(b"\n"):
            continue
        try:
            obj = json.loads(raw[1:])
        except (ValueError, UnicodeError):
            continue
        if not isinstance(obj, dict) or obj.get("cmd") != line.split()[0]:
            continue
        require(obj.get("ok") is True and isinstance(obj.get("data"), dict), line)
        return obj["data"]
    raise SystemExit("STOP timeout " + line)

def guard(q):
    w, d = q["wifi"], q["display"]
    require((q["build"],q["fw"]) == ("D1-19D-B01","0.6.1"), "old firmware")
    require(all(q[k] is True for k in ("boot_checks","power_init","scan_init","nvs","ina219")), "boot")
    require(q["feedback"]["pwr_pg"] is True and q["usb"]["paused"] is False, "power")
    require(q["supply_mode"] == "host" and q["usb_current"] == "3A", "bench supply")
    require(q["fault_latched"] is False and q["fault_count"] == q["arm_fall_count"] == 0, "fault")
    require(q["ota_armed"] is False and w["trial"] is False and w["mode"] in ("off","sta"), "network")
    require(w["ui"] == "idle" and w["clients"] == w["hold_pct"] == 0, "setup active")
    require(q["pad"]["enabled"] is False and d["pending"] is False and q["store"] != "pending", "busy")

def run(p, dark):
    q = query(p, "status")
    slot = query(p, "ota")
    f = query(p, "fps")
    print({k:q[k] for k in ("build","fw","boot_checks","nvs","power_init","scan_init",
          "ina219","power_state","usb_current","fault_latched","fault_count","arm_fall_count")})
    print("mode/running",q["display"]["business"],q["display"]["running"],
          "wifi/time/cloud",q["wifi"]["connected"],q["cloud"]["time_synced"],q["cloud"]["connected"])
    print("slots/state",slot["running"],slot["next"],slot["state"],
          "fps/missed/clipped",f["refresh_hz_meas"],f["missed_rows"],f["clipped_rows"])
    if not dark:
        return
    guard(q)
    require(q["display"]["business"] == "text" and q["display"]["running"] is True, "text mode")
    require((slot["running"],slot["next"],slot["state"]) == ("ota_0","ota_1",2)
            and slot["upload_enabled"] is False, "OTA state")
    query(p, "wifi off")
    for _ in range(60):
        q = query(p,"status")
        guard(q)
        if q["wifi"]["mode"] == "off":
            break
        time.sleep(0.15)
    else:
        raise SystemExit("STOP wifi")
    query(p,"ledpwr off")
    for _ in range(16):
        time.sleep(0.105)
        q = query(p,"status")
        guard(q)
        require(q["wifi"]["mode"] == q["power_state"] == "off" and q["ledpwr"] is False, "rails")
        require(q["feedback"]["arm_fb"] is False and all(q["request"][k] is False
                for k in ("led_in_en","led_pwr_en","display_arm")), "interlock")
        require(0 <= q["v_led_mv"] < 80 and abs(q["i_led_ma"]) < 5, "discharge")
    print("DARK OK 16/16")

if __name__ == "__main__":
    require(sys.argv[1:] in ([],["--dark"]), "invalid arguments")
    with serial.Serial(port=None, baudrate=115200, timeout=0.5, write_timeout=2) as p:
        p.port = b01_port(comports())
        p.dtr = p.rts = False
        p.open()
        p.reset_input_buffer()
        run(p, sys.argv[1:] == ["--dark"])
```

```powershell
$check = "$repo\.local\d1_check.py"
Confirm-D1Port
& $idfPy -B -X utf8 $check
Confirm-D1Exit
```

只读模式输出供人和 AI 判断，进程退出码 0 仅代表读到数据。旧 B01 升级要求普通文字播放、无配网、无待存、无手柄占用、无故障，`ota` 返回 `ota_0 / ota_1 / 2`。本工具按原工作台的 `host + 3A` 复现。3 A 是 Type-C 声明档位，不能当作实测整机电流。其他电源档先重新评估台架，不要删保护判断。查不到板、原固件版本不同、OTA 状态未确认或处于另一槽，先停下核对，禁止改走空板命令。

## 6　在用 B01 的 USB 应用升级

**只适用已知旧版为 D1-19D-B01 v0.6.1、原分区、当前运行 ota_0、未启用安全启动和 Flash 加密的工作样板。** 本节写入当前槽，属于有线更新，中断可能导致无法开机。准备好受信旧镜像。需要 OTA 双槽切换时另走项目 OTA 流程。不要凭应用版本号推断设备、分区或启动槽，不要直接执行构建末尾提示的整套 `idf.py flash`。

1. 如果目标是复现 v0.6.1 且 `$appHash -eq $baseHash`，本次镜像即可作为旧版校验文件。开发新版时，先按第 3、4 节在另一个 `$job` 重建旧基线并保留其输出。也可用原始正式版应用文件，需核对下方摘要。标记好新旧文件，禁止混用。
2. 确认授权包含该板和目标提交。核对第 4 节输出，确保芯片为 ESP32-S3、项目为 `led_matrix_demo`、镜像校验有效且版本符合任务。若原应用和目标完全一致，普通验收可只校验并复位。只有明确要重烧时才重复写。
3. 新电脑若缺少完全匹配的旧文件，先核对原始完整包构建结果，或向负责人取得 `D1-19D-v0.6.1-app.bin`。还有一种仅限本人原 B01 的可选做法，见下方“缺少旧文件”。不允许跳过旧镜像校验。
4. 以下命令使用乐鑫 esptool 5.x。核对原板记录与目标身份，禁用其它串口工具，如屏幕处于配网或游戏先回到文字界面。下方关无线、关灯会中断当前业务。

```powershell
$oldApp = "$root\b01-base-out\led_matrix_demo.bin"
# If using a verified local copy, set $oldApp to its absolute path here.
if ($appHash -eq $baseHash) { $oldApp = $app }
if ((Get-FileHash $oldApp).Hash -ne $baseHash) { throw 'Need trusted old B01 app' }
if ((Get-FileHash $pt).Hash -ne $ptHash) { throw 'Unknown table' }
if ((Get-FileHash $app).Hash -ne $appHash) { throw 'Target image changed' }
if ((git rev-parse HEAD) -ne $sourceSha -or (git status --porcelain)) { throw 'Source changed' }
Confirm-D1Port
& $idfPy -B -X utf8 $check --dark
Confirm-D1Exit
Confirm-D1Port
$esp = @('-m','esptool','--chip','esp32s3','--port',$port,'--connect-attempts','3')
& $idfPy @esp --no-stub --after no-reset verify-flash 0x8000 $pt 0x20000 $oldApp
Confirm-D1Exit
```

必须看到 `DARK OK 16/16`，且原表和原应用均校验成功。程序会先发 `wifi off`，再发 `ledpwr off`，每隔约 105 ms 检查一次。要求灯轨关闭、三个请求均为假、ARM_FB 低、PG 高、灯轨电压低于 80 mV、支路电流绝对值低于 5 mA。esptool 核验后芯片暂留下载模式，屏幕暂黑属预期。只在本机比对 esptool 报告的芯片身份与预期目标。**任一步异常，或中途换板、换端口、复位、掉电，均不能直接继续下一段。**

确认以上条件并已获写入授权后，只写应用。

```powershell
Confirm-D1Port
if ((Get-FileHash $app).Hash -ne $appHash) { throw 'Target image changed' }
& $idfPy @esp --before no-reset --after hard-reset write-flash 0x20000 $app
Confirm-D1Exit
```

成功应有 `Hash of data verified`，接着做第 8 节。若只校验不写入，确认当前没有写入操作后重新上电。应用升级刻意保留引导、分区表、NVS、otadata 和备用槽。该方式不会替你修复不兼容的存储格式。原应用校验不符时须查明当前的真实版本，禁止以空板首烧覆盖。

### 缺少旧文件时的可选办法

仅当设备确认为自己的旧 B01 v0.6.1、当前槽为 ota_0 且得到应用回读授权时使用。先完成 5.1、5.2。以下操作只取已知应用长度，不涉及 NVS，不得提交读取的文件。先验证原表，原应用哈希必须与正式版完全一致。验证不符就停止，请负责人确认原板版本。无须读取整片 Flash。

```powershell
Confirm-D1Port
if ((Get-FileHash $pt).Hash -ne $ptHash) { throw 'Unknown table' }
$copy = "$repo\.local\old-b01.bin"
if (Test-Path $copy) { throw 'Review existing local copy first' }
& $idfPy -B -X utf8 $check --dark
Confirm-D1Exit
$esp = @('-m','esptool','--chip','esp32s3','--port',$port,'--connect-attempts','3')
Confirm-D1Port
& $idfPy @esp --no-stub --after no-reset verify-flash 0x8000 $pt
Confirm-D1Exit
Confirm-D1Port
& $idfPy @esp --before no-reset --after hard-reset read-flash 0x20000 1712480 $copy
Confirm-D1Exit
if ((Get-FileHash $copy).Hash -ne $baseHash) { throw 'Unexpected old image' }
```

读完设备会复位。等恢复文字后回到第 6 节开头，改为 `$oldApp = $copy`，重新执行完整检查。本步骤不能把存在差异的新构建自动变成可信烧录目标。

## 7　已确认空白的 D1-06G 首烧

**仅在明确授权首烧、硬件检查已通过、现场能监看并断电的全新同版板上使用。与第 6 节二选一。** 原 B01 首次上电先用了锁灯版，仓库 v0.6.1 已启用自动点亮。新焊样板应先检查装配极性、短路、5 V、3.3 V、关断状态及联锁，未获准自动点灯时不要使用这版首烧。第 5.1 节按实物独立工作区登记端口。若身份未知、Flash 有内容、检测到安全启动、加密或下载限制，立即停止。不要运行 `erase-flash`、`--force` 或改 eFuse。

| Flash 起始地址 | 内容 | 大小或含义 |
|---|---|---|
| `0x0000` / `0x8000` | 引导 / 分区表 | 仅首烧 |
| `0x9000` / `0xF000` / `0x11000` | NVS / OTA 选择 / PHY | 0x6000 / 0x2000 / 0x1000。首烧写 OTA 初始数据，不写入真实账号 |
| `0x20000` / `0x320000` | ota_0 / ota_1 | 各 3 MiB。应用 bin **不能**写入 0 地址 |
| `0x620000` / `0x630000` | coredump / matrix16 | 预留，字库已在应用内 |

先核对芯片、8 MB Flash 与安全状态。前两条查询完成后核对报告，再做空白校验。空白校验用本机生成的 8 MiB 全 FF 文件比较，不读取或保留整片私有内容。

```powershell
Confirm-D1Port
$esp = @('-m','esptool','--chip','esp32s3','--port',$port,'--connect-attempts','3')
& $idfPy @esp --no-stub --after no-reset flash-id
Confirm-D1Exit
Confirm-D1Port
& $idfPy @esp --no-stub --before no-reset --after no-reset get-security-info
Confirm-D1Exit
```

```powershell
Confirm-D1Port
$blank = "$outDir\blank-check-only.bin"
& $idfPy -c "import pathlib,sys; pathlib.Path(sys.argv[1]).write_bytes(bytes([255])*(8*1024*1024))" $blank
Confirm-D1Exit
& $idfPy @esp --no-stub --before no-reset --after no-reset verify-flash 0x0 $blank
Confirm-D1Exit
Get-Content "$outDir\flash_args"
```

**全 FF 比较文件只供验证，绝不能烧入。** 核对 `flash_args` 只有 DIO、80m、8MB 和本次生成的四项映射，即 `0x0 bootloader/bootloader.bin`、`0x8000 partition_table/partition-table.bin`、`0xf000 ota_data_initial.bin`、`0x20000 led_matrix_demo.bin`。确认无变动后才执行首烧。保持同一 USB 会话。

```powershell
Confirm-D1Port
if ((Get-FileHash $pt).Hash -ne $ptHash -or (Get-FileHash $app).Hash -ne $appHash) { throw 'Image changed' }
Push-Location -LiteralPath $outDir
try {
    & $idfPy @esp --before no-reset --after hard-reset write-flash '@flash_args'
    Confirm-D1Exit
} finally {
    Pop-Location
}
```

## 8　重启验收与恢复

先等 10 至 15 秒。若端口重新枚举，重新做 5.1 的原摘要匹配。首次空板如跳过了 5.2，先把该节唯一的 Python 代码块保存为 `$repo\.local\d1_check.py`，此时只读，不加 `--dark`。执行以下只读检查两次。

```powershell
Set-Location -LiteralPath $repo
$check = "$repo\.local\d1_check.py"
Confirm-D1Port
& $idfPy -B -X utf8 $check
Confirm-D1Exit
Start-Sleep -Seconds 5
& $idfPy -B -X utf8 $check
Confirm-D1Exit
```

| 查什么 | 期望或处理 |
|---|---|
| 启动 | `build=D1-19D-B01`，`fw` 与目标一致。`boot_checks / nvs / power_init / scan_init / ina219` 全真，`fault_latched=false`，两项故障计数为 0。旧 B01 查看当前槽和状态，空板初启 `state` 可能为 null，不能据此假定符合第 6 节 |
| 显示 | 正常时 `power_state=ready`，`display.running=true`，`fps` 约 200 Hz，`missed_rows` 与 `clipped_rows` 不持续增长。目视原文方向、亮度及行列完整性。驱动芯片无逐灯回读，不能只看串口宣布点亮正常 |
| 网络 | 分别查 `wifi.connected`、`cloud.time_synced`、`cloud.connected`。最后一项表示已收到 SUBACK。原 B01 六次软件重启记录中约 3 秒获 IP、9～10 秒订阅，仅供参考。无绑定可先离线显示。慢时查看 `status.radio` 中的 dbm、ip、start、auth、ack、sub |
| 用户路径 | 短按切换，长按进设置，用“欢迎”做临时预览。只有允许覆盖原消息时才向正确主题发新文并保存，待写入完成后断电约 5 秒，再上电查保存和重连。游戏需实物 Stadia 手柄验证，串口 `pad` 查状态 |
| 查不到端口 | 排查仅充电线、USB 集线器、驱动和端口独占。侧键不会强制下载。需人工恢复时核对板上 GPIO0 与 EN 接点和电压，再由熟悉该板的人操作，禁止随意短接 |
| 失败恢复 | 校验前失败且未写入，可在确认无写操作后复位。写入中断或新应用不能启动时保留原板和原包，维持可靠供电，记录最后成功的步骤。若已无法查询原应用，转入人工恢复。仅当身份、分区、槽、联锁和原镜像均已独立核实并获恢复授权，才可恢复原槽的可信应用。勿反复擦写或强制解锁 |

## 9　多电脑、多 AI 的开发流程

### 9.1　分配工作

`main` 是集成基线。四个长期功能分支已从 `1046aa0` 创建。每个分支同一时间只安排一个写入者、一个独立克隆目录和一个构建目录。没有单独开启 GitHub 强制保护的情况下，这些约定靠各终端和负责人执行。让 AI 先读仓库 `AGENTS.md` 和当前任务。以下源文件均相对 `firmware19d/main/`。

| 分支 | 主责和默认可改范围 | 需协调的部分 |
|---|---|---|
| [feature/wifi](https://github.com/li70354033-ui/led-matrix-ai-demo/tree/feature/wifi) | STA、热点、重连、Wi-Fi 性能。`d1_network.*`、`d1_setup.*` 及其专项测试 | `d1_network.c` 包含云连接状态机。云端分支先约定接口，由无线分支统一接入 |
| [feature/cloud](https://github.com/li70354033-ui/led-matrix-ai-demo/tree/feature/cloud) | 巴法云协议、消息校验。`d1_cloud.*` 与专项测试 | 主题、消息格式、TLS 和持久化联动先确认。小程序非现成功能 |
| [feature/display](https://github.com/li70354033-ui/led-matrix-ai-demo/tree/feature/display) | `d1_display.*`、`d1_render.*`、`d1_pattern.*`、`d1_greeting.h`、字库、显示测试 | 扫描时序、亮度上限、字库摘要及游戏共用接口需联审 |
| [feature/game](https://github.com/li70354033-ui/led-matrix-ai-demo/tree/feature/game) | `d1_snake.*`、`d1_pad.*`、`d1_stadia.*`、手柄和游戏测试 | 显示合成、按键、BLE 与 Wi-Fi 共存、最高分存储需协调 |

**公共文件一次只交给一个人整合。** 重点有 `main.c`、`d1_console.c`、`d1_store.*`、`d1_web.*`、`web/*.html`、`d1_control.h`、共用测试、版本号和构建脚本。引脚、供电、联锁、扫描、分区或 NVS 格式变更要单独评估兼容性。改动公共接口前先写清函数签名、输入输出及错误处理，再拆任务。

以云端设置亮度为例，cloud 负责报文解析和边界测试，display 负责渲染参数，wifi 负责连接和重试。指定一位集成人处理 `d1_console.c` 与存储。先合接口，再逐个合实现。即使 Git 自动合并，也要复测亮度限制和断电恢复。

建议每项工作在 GitHub Issue 记一行，不写客户信息。分配范例为 `#12 | feature/wifi | 终端 A | d1_network.c + test_d1_network.py | 验收重连 | 无实板 | 起点 SHA`。同一方向要拆给两个 AI 时，第二个从最新 `origin/main` 创建不同名字如 `task/13-wifi-metrics`，另用目录、另占文件，独立提 PR。Git 分支不会自动锁文件，也不会锁物理串口。

### 9.2　新电脑拉取和再次接手

首次开发直接按第 3 节把 `$job` 换成 `wifi-a`、`$branch` 换成 `feature/wifi`，克隆后不要执行 `switch --detach`。其他分支同理。后续在本终端已有的专用目录执行以下命令。重开 PowerShell 时先恢复第 3 节从 `$ErrorActionPreference` 到函数定义结束的变量和函数，保持原 `$job`，跳过克隆。若已提交本地任务但尚未推送，先核对任务和历史。先用 `git var GIT_AUTHOR_IDENT` 在本机检查提交身份。若身份未配置或不符合当前项目，在该克隆目录中执行 `git config --local user.name "你的 GitHub 用户名"` 和 `git config --local user.email "本人 GitHub 邮箱设置中显示的 noreply 地址"`，把引号里的文字换成真实值。避免把个人邮箱公开在 Git 历史中。

```powershell
$branch = 'feature/wifi'
Set-Location -LiteralPath $repo
git rev-parse --show-toplevel
git remote get-url origin
git status --short --branch
git log -1 --oneline
if ((git branch --show-current) -ne $branch -or (git status --porcelain)) { throw 'Wrong branch or local changes' }
git fetch origin --prune
Confirm-D1Exit
git pull --ff-only origin $branch
Confirm-D1Exit
git log --oneline --left-right "origin/main...HEAD"
git merge --no-edit origin/main
Confirm-D1Exit
```

首次同步若主线和功能线已分叉，最后一条会生成合并提交。需要本机已配置的提交身份。长期分支跟进主线用 merge，避免改写其他电脑已经拉取的历史。`pull --ff-only` 报分叉时先用 `git log --left-right --oneline "origin/$branch...HEAD"` 确认是否有另一名写入者，先完成交接。禁止强推。

### 9.3　提交到自己的分支

公开仓库允许读取。写入使用有权限的 GitHub 身份。每台新电脑可用 Git Credential Manager 在首次 push 时通过浏览器登录，或安装 [GitHub CLI](https://cli.github.com/) 后使用以下命令。共享同一 GitHub 账号时在 Issue 和 PR 写明终端代号。

```powershell
gh auth login --hostname github.com --git-protocol https --web
gh auth setup-git
gh auth status
```

下面示例只适用于 Wi-Fi 任务。完成修改后，运行第 4 节的开发试编译和相关测试，确认差异，再按实际路径暂存。不要提交 `.local`、`.env`、Token、SSID、设备标识、原始日志、NVS、构建输出或无关文件。避免 `git add .`。GitHub 网页已登录不代表本机 Git 已登录。

```powershell
if ((git branch --show-current) -ne $branch -or $branch -ne 'feature/wifi') { throw 'Review branch and paths' }
git status --short
git diff --check
Confirm-D1Exit
git diff
git add -- firmware19d/main/d1_network.c firmware19d/host_sim/test_d1_network.py
Confirm-D1Exit
git diff --cached --check
Confirm-D1Exit
git diff --cached
```

仔细审阅上面显示的暂存内容。将示例提交说明换成对应的实际改动和真实任务号。

```powershell
git commit -m 'wifi: test reconnect after the access point returns'
Confirm-D1Exit
git fetch origin
Confirm-D1Exit
git merge-base --is-ancestor "origin/$branch" HEAD
Confirm-D1Exit
git merge --no-edit origin/main
Confirm-D1Exit
git log -1 --oneline
git diff --stat origin/main...HEAD
```

对这个最新提交重跑第 4 节编译和回归。新会话记得恢复第 3 节变量和函数。确认没有未提交改动，再推送并检查服务器上的 SHA。

```powershell
if ((git branch --show-current) -ne $branch -or $branch -eq 'main' -or (git status --porcelain)) { throw 'Review branch or worktree' }
git push -u origin "HEAD:refs/heads/$branch"
Confirm-D1Exit
$remoteLine = git ls-remote --heads origin "refs/heads/$branch"
Confirm-D1Exit
if (($remoteLine -split '\s+')[0] -ne (git rev-parse HEAD)) { throw 'Remote SHA mismatch' }
git rev-parse HEAD
```

### 9.4　发起和合并 Pull Request

1. 打开 [新建 PR](https://github.com/li70354033-ui/led-matrix-ai-demo/compare)，选择 **base = main**、**compare = 自己的功能分支**。查看 Files changed，按 `.github/pull_request_template.md` 填写任务、证据、未测项、回退方案和下一位接手人。也可以执行 `gh pr create --base main --head $branch --web`。已有开放 PR 时再推送到相同分支即可更新。参考 [GitHub CLI 创建 PR](https://cli.github.com/manual/gh_pr_create)。
2. 指定一位集成人逐个处理 PR。核对 PR 指向的提交与测试报告一致。若主线先合入了其他 PR，先把最新 `origin/main` 合回功能分支，再编译、回归、推送和重新审核。没有 CI 结果时看实际测试记录，不能将空白检查页当作通过。
3. 由负责人批准合并后，在 GitHub 选择 **Create a merge commit → Confirm merge**。保留四个长期功能分支。用 CLI 时，以下示例由获准的合并者执行，核对实际 PR 号和审核过的完整 SHA。`--match-head-commit` 防止审核后被换成另一版。参考 [GitHub CLI 合并 PR](https://cli.github.com/manual/gh_pr_merge)。

```powershell
$pr = Read-Host 'Approved PR number'
gh pr view $pr --json baseRefName,headRefName,headRefOid,mergeable,reviewDecision
gh pr diff $pr --name-only
$reviewed = Read-Host 'Exact 40-character SHA already reviewed'
if ($reviewed -notmatch '^[0-9a-fA-F]{40}$') { throw 'Bad SHA' }
gh pr merge $pr --merge --match-head-commit $reviewed
Confirm-D1Exit
git fetch origin
Confirm-D1Exit
git merge-base --is-ancestor $reviewed origin/main
Confirm-D1Exit
git log -1 --format='%H %s' origin/main
```

4. 集成人从合并后的 `origin/main` 新建干净目录复测组合结果。主线工作区用 `git pull --ff-only origin main` 更新。功能分支的唯一写入者确认无人继续提交后，执行第 9.2 节再 `git push origin $branch`，让下一轮从已合入的主线开始。其他电脑也各自同步。跨电脑只交接已推送的 SHA。

## 10　冲突处理与完工回报

- **正在合并有冲突**　先用 `git status` 和 `git diff --name-only --diff-filter=U` 定位，再查看 `git diff`。对每个冲突文件确认双方意图，保留兼容的行为，删掉冲突标记，逐路径 `git add -- 文件名`。完成后执行 `git diff --cached --check`、`git merge --continue`，重跑测试并正常推送。若无法判断且本轮从干净状态开始，用 `git merge --abort` 退出本轮合并，保留自己已提交的改动。切勿整批选择 ours/theirs。
- **同一分支推送被拒**　暂停双方写入，核对远端新增提交。分配唯一整合人，确认后合入远端分支并复测。不要 `push --force`、`reset --hard` 或删除其他终端的文件。二进制字库冲突由一人按兼容的生成脚本重新生成，再校验字库和 CMake 摘要。
- **合并后出现回归**　停止发布，保留故障提交和复现步骤。由负责人基于最新主线新开修复分支，用 GitHub Revert 或核实主父提交后再撤销合并，走新 PR。代码回退与设备 Flash 回退分别确认。
- **物理资源**　同一时刻只有一个终端能使用某块板的 COM、USB/JTAG 和对应云主题。释放监视器和串口，确认板上在播放、关灯或处于何种故障状态，交接后再由下一位操作。

每次交付复制这份简报。只报已执行项，不把模拟通过写成实物通过。

```text
任务 / 终端 / 分支 / PR 链接
起始 SHA / 已推送完整 SHA / 合并后 SHA（如有）
负责路径 / 跨模块接口变化 / 兼容性影响
SDK 版本 / 应用版本 / 大小 / SHA-256 / 分区表 SHA-256
主机检查 / 模拟与网页测试 / 未测项
实板编号 / 已授权范围 / 烧录前后槽 / 关断与写入校验
自检 / 帧率 / 目视 / Wi-Fi / 校时 / 云订阅 / 断电恢复
已释放串口与云主题 / 风险 / 回退依据 / 下一位接手人
```

**查证入口**　[固定版本的固件说明](https://github.com/li70354033-ui/led-matrix-ai-demo/blob/1046aa0e8d1df7fe97139789df43fa6c81fe7420/firmware19d/README.md) · [引脚](https://github.com/li70354033-ui/led-matrix-ai-demo/blob/1046aa0e8d1df7fe97139789df43fa6c81fe7420/firmware19d/d1_pinmap.h) · [分区表](https://github.com/li70354033-ui/led-matrix-ai-demo/blob/1046aa0e8d1df7fe97139789df43fa6c81fe7420/firmware19d/partitions.csv) · [乐鑫写入命令](https://docs.espressif.com/projects/esptool/en/latest/esp32s3/esptool/basic-commands.html) · [乐鑫校验命令](https://docs.espressif.com/projects/esptool/en/latest/esp32s3/esptool/advanced-commands.html) · [USB/JTAG](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-guides/jtag-debugging/configure-builtin-jtag.html) · [Git 合并与中止](https://git-scm.com/docs/git-merge)

本文按 `1046aa0` 核验了全新克隆、原工作站既有 SDK 编译、字库与主机测试。串口检查使用模拟回复和历史槽位数据做离线测试。未在第二台裸机重装 SDK，未实际连接、刷写或验收新板。芯片、分区、固件协议或板号变化时，先按目标提交重新核对本手册。
