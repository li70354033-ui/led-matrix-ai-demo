"""Configure D1 over local USB Serial/JTAG. No network or credential files.

Legacy private maintenance AP only. The 5 s key gesture opens the separate public setup page.
Use --port auto --pair --window for legacy B01 maintenance with the project Python environment.
Requires pyserial. The optional local QR display uses OpenCV and tkinter.
The terminal version must run in a private terminal with no recording.
"""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import re
import secrets
import string
import sys
import time


BUILD = "D1-19D-B01"
# Per-worktree USB allowlist. Never add this file to version control.
def _local_b01_digest():
    try:
        value = (Path(__file__).resolve().parents[1] / ".local" / "b01.sha256").read_text(
            encoding="ascii").strip().lower()
    except (OSError, UnicodeError):
        return None
    return value if re.fullmatch("[0-9a-f]{64}", value) else None


B01_SERIAL_SHA256 = _local_b01_digest()


def b01_port(devices):
    if B01_SERIAL_SHA256 is None:
        raise ValueError("未配置本机 B01 设备摘要。请先核对 .local/b01.sha256，自动配对已停止。")
    matches = []
    for dev in devices:
        serial = (dev.serial_number or "").upper().replace(":", "").replace("-", "")
        if (dev.vid == 0x303A and dev.pid == 0x1001 and re.fullmatch("[0-9A-F]{12}", serial)
                and hashlib.sha256(serial.encode("ascii")).hexdigest() == B01_SERIAL_SHA256):
            matches.append(dev.device)
    if len(matches) != 1:
        raise ValueError("未唯一识别 B01。请确认该板已用 USB 数据线接入，且串口没有被其他程序占用。")
    return matches[0]


def exchange(port, line):
    sent = (line + "\n").encode("ascii")
    if port.write(sent) != len(sent):
        raise ValueError("串口未完整发送，不自动重试。")
    until = time.monotonic() + 6
    while time.monotonic() < until:
        raw = port.read_until(b"\n", 4096)
        if not raw.startswith(b"@") or not raw.endswith(b"\n"):
            continue
        try:
            result = json.loads(raw[1:])
        except (UnicodeError, ValueError):
            continue
        if not isinstance(result, dict) or result.get("cmd") != line.split()[0]:
            continue
        if result.get("ok") is not True or not isinstance(result.get("data"), dict):
            raise ValueError("设备拒绝操作，请核对供电及模式。配对失败后需复位。")
        return result["data"]
    raise ValueError("超时，设备状态可能已改变。复位并核查状态后再操作。")


def check_board(status, action, *, preparing=False):
    net = status.get("wifi")
    if (status.get("build") not in ("D1-09", BUILD) or not isinstance(net, dict) or
            status.get("boot_checks") is not True or status.get("nvs") is not True or
            status.get("fault_latched") is not False or net.get("trial") is not False):
        raise ValueError("请确认已烧录 D1-19D-B01 或 D1-09，自检通过，无故障且未在试连。")
    if action != "ota" and net.get("paired") is not (action == "rotate"):
        raise ValueError("首次配对请用 --pair。已配对时请用原密钥，只有丢失密钥或需要更新时才用 --rotate。")
    if preparing and status.get("build") == BUILD and action in ("pair","rotate"):
        if (net.get("mode") not in ("off","ap","sta") or not isinstance(status.get("ledpwr"),bool)
                or not re.fullmatch(r"LED-Demo-[A-F0-9]{4}",str(net.get("ap_ssid","")))):
            raise ValueError("未读取到完整设备状态，请稍后重试。")
        return
    if status.get("power_state") != "off" or status.get("ledpwr") is not False:
        raise ValueError("请确认灯轨已关闭并完成放电。")
    if action == "ota":
        if net.get("paired") is not True or net.get("mode") != "ap" or status.get("ota_allowed") is not True:
            raise ValueError("请先确认热点已开，灯轨放电完成且供电满足条件。")
    elif net.get("mode") != "off":
        raise ValueError("需关闭无线后才能配对。")


def stop_for_pair(port, status, action):
    if status["build"] != BUILD:
        return
    # Even if it is still waiting for power, cancel the scheduled autoplay.
    exchange(port, "ledpwr off")
    if status["wifi"]["mode"] != "off":
        exchange(port, "wifi off")
    until = time.monotonic() + 8
    while time.monotonic() < until:
        state = exchange(port, "status")
        check_board(state, action, preparing=True)
        net = state["wifi"]
        if state["build"] != BUILD or net.get("ap_ssid") != status["wifi"]["ap_ssid"]:
            raise ValueError("设备身份改变，未写入新配对信息。")
        if (net.get("mode") == "off" and state.get("power_state") == "off"
                and state.get("ledpwr") is False and not state.get("greeting_pending")
                and not state.get("autoplay") and not state.get("request",{}).get("display_arm")
                and state.get("feedback",{}).get("pwr_pg") is True):
            check_board(state, action)
            return
        time.sleep(0.15)
    raise ValueError("灯轨或无线尚未完全关闭。未写入新配对信息，请重启后检查。")


def image_digest(path, current):
    def version(s):
        if not isinstance(s, str) or not re.fullmatch(r"[0-9]{1,5}(\.[0-9]{1,5}){2}", s):
            raise ValueError("固件版本格式错误。")
        return tuple(map(int, s.split(".")))
    if not 288 < path.stat().st_size <= 3*1024*1024:
        raise ValueError("应用文件大小超限。")
    data = path.read_bytes()
    if (data[:1] != b"\xe9" or data[12:14] != b"\x09\x00" or
            data[32:36] != b"\x32\x54\xcd\xab" or data[80:96] != b"led_matrix_demo\0" or
            data[23] != 1 or hashlib.sha256(data[:-32]).digest() != data[-32:]):
        raise ValueError("请使用摘要正确的 D1 ESP32-S3 应用文件。")
    if version(data[48:80].split(b"\0")[0].decode("ascii")) <= version(current):
        raise ValueError("目标须高于当前版本。")
    return hashlib.sha256(data).hexdigest()


def qr_image(value):
    """Offline QR image in RAM. Plain text for the token, never a credential URL."""
    import cv2
    matrix = cv2.QRCodeEncoder_create().encode(value)
    quiet = cv2.copyMakeBorder(matrix,4,4,4,4,cv2.BORDER_CONSTANT,value=255)
    return cv2.resize(quiet,None,fx=5,fy=5,interpolation=cv2.INTER_NEAREST)


def qr_panel(window, ssid, password, token):
    import tkinter as tk
    box = tk.Frame(window,padx=18,pady=16)
    box.pack()
    def row(text):
        label = tk.Label(box,text=text,justify='left',wraplength=580,pady=5)
        label.grid(columnspan=2,sticky="w")
        return label
    row("D1 · 本机私密配对     " + ssid).configure(font=("Microsoft YaHei",14,"bold"))
    row("请保管好以下两项凭据，仅本次显示。请勿截图、转发或使用在线扫码服务。")
    for col,(title,content,printed) in enumerate((
            ("① 热点密码",f"WIFI:T:WPA;S:{ssid};P:{password};;",password),
            ("② 网页密钥（纯文本）",token,token))):
        arr = qr_image(content)
        h,w = arr.shape
        image = tk.PhotoImage(master=box,data=f"P5\n{w} {h}\n255\n".encode()+arr.tobytes(),format="PPM")
        cell = tk.Frame(box,padx=8,pady=6)
        cell.grid(row=2,column=col)
        tk.Label(cell,text=title).pack()
        label = tk.Label(cell,image=image)
        label.image = image
        label.pack()
        tk.Label(cell,text=printed,font=('Consolas',11)).pack()
    row("仅限维护。重启后通过 USB 串口发送 wifi ap，扫描左码连接加密维护热点。\n长按 5 秒打开的是另一个免密设置页，无需这两个码。"
        "提示无互联网时保留连接。再用系统相机扫右码并复制纯文本，勿选择网络搜索。")
    row("浏览器打开 http://192.168.4.1/ ，点“联网设置”，粘贴网页密钥。"
        "请在热点关闭前完成配置。使用后清除手机剪贴板。")
    status = row("密钥已写入。点击下方按钮重启，窗口将保留供手机扫码。")
    reboot = tk.Button(box,text="已保存，重启设备",padx=12,pady=6)
    reboot.grid(row=6,column=0)
    tk.Button(box,text="关闭并清除显示",command=window.destroy,padx=12,pady=6).grid(row=6,column=1)
    return reboot,status


def show_panel(window,panel,port):
    reboot,message=panel
    def restart():
        reboot.configure(state="disabled")
        try:
            if exchange(port,"reboot").get("reboot") is not True:
                raise ValueError()
            message.configure(text="已收到重启确认，请按上面的维护说明操作。")
        except (ValueError,OSError):
            message.configure(text="未收到重启确认。如未重启，请用数据线重新上电，无需再次配对。")
        finally:
            port.close()
    reboot.configure(command=restart)
    window.deiconify()
    window.mainloop()


def provision(port, action, path=None, *, window=None, automatic=False):
    status = exchange(port, "status")
    if (automatic or window is not None) and status.get("build") != BUILD:
        raise ValueError("请先确认 B01 已烧录 D1-19D-B01 固件。")
    check_board(status, action, preparing=True)
    if action == "ota":
        digest = image_digest(path, status.get("fw"))
        print("应用 SHA-256", digest)
        if input("请用可信发布清单核对摘要，相符后输入 ARM 允许一次升级 > ") != "ARM":
            return
        if exchange(port, "ota arm " + digest).get("armed") is not True:
            raise ValueError("设备没有授权。")
        print("请在 180 秒内从设备热点页面提交同一应用。可用有线 ota cancel 撤销。")
        return
    prompt = ("将更新原热点密码和网页密钥，旧密钥随即失效。" if action=="rotate" else
              "将生成这块屏独有的热点密码和网页密钥。")
    if status["build"] == BUILD:
        prompt += "本次会暂时关闭显示和无线，重启后恢复。"
    if window is not None:
        from tkinter import messagebox
        if not messagebox.askokcancel("D1 本机配对",f"{port.port} · {status['wifi']['ap_ssid']}\n"
                                      +prompt+"\n请确认所在环境私密。",parent=window):
            return
    elif input(prompt+"确认此串口及私密终端后输入 PAIR > ") != "PAIR":
        return
    password = "".join(secrets.choice(string.ascii_letters + string.digits) for _ in range(20))
    token = secrets.token_hex(16)
    # Prepare the whole display before changing a single device setting.
    if window is not None:
        panel=qr_panel(window,status["wifi"]["ap_ssid"],password,token)
    stop_for_pair(port,status,action)
    result = exchange(port, f"pair {password} {token}")
    if not (result.get("paired") is True and result.get("restart_required") is True):
        raise ValueError("响应异常，请复位后核对配对状态。")
    if window is not None:
        show_panel(window,panel,port)
        return
    print("仅在此处显示一次。请保存到密码管理器，勿转发或截屏。")
    if status["build"] == BUILD:
        print("设备热点",status["wifi"]["ap_ssid"])
    print("热点密码", password)
    print("网页密钥", token)
    if status["build"] == BUILD and input("输入 REBOOT 重启设备，或稍后手动重新上电 > ")=="REBOOT":
        exchange(port,"reboot")
    print("重启后通过 USB 串口发送 wifi ap 开启加密维护热点，再访问 http://192.168.4.1/。日常免密设置请长按侧键 5 秒。")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--port", required=True, help="本机目标端口，如 COM12。auto 仅匹配 B01。")
    ap.add_argument("--window",action="store_true",help="使用本机私密配对窗口和二维码，限 D1-19D-B01")
    group = ap.add_mutually_exclusive_group(required=True)
    group.add_argument("--pair", action="store_true")
    group.add_argument("--rotate", action="store_true")
    group.add_argument("--arm-ota", type=Path, metavar="APP.bin")
    args = ap.parse_args()
    if args.port != "auto" and not re.fullmatch(r"COM[1-9][0-9]{0,3}|/dev/(ttyACM|ttyUSB)[0-9]+", args.port, re.I):
        ap.error("仅允许本机串口。")
    if args.window and args.arm_ota:
        ap.error("升级授权仅支持私密交互终端。")
    if not args.window and not (sys.stdin and sys.stdout and sys.stdin.isatty() and sys.stdout.isatty()):
        ap.error("仅支持私密交互终端，禁止重定向。")
    window = None
    if args.window:
        import tkinter as tk
        from tkinter import messagebox
        window=tk.Tk()
        window.withdraw()
        window.title("D1 · B01 设备配对")
        window.resizable(False,False)
    try:
        import serial
        from serial.tools.list_ports import comports
        with serial.Serial(port=None, baudrate=115200, timeout=1, write_timeout=2) as port:
            port.port = b01_port(comports()) if args.port=="auto" else args.port
            port.dtr = port.rts = False
            port.open()
            port.reset_input_buffer()
            provision(port, "pair" if args.pair else "rotate" if args.rotate else "ota", args.arm_ota,
                      window=window,automatic=args.port=="auto")
    except (Exception, KeyboardInterrupt) as exc:
        msg=str(exc) if type(exc) is ValueError else "连接或读取失败，请核对串口、文件及设备状态。"
        if isinstance(exc,ImportError):
            msg="请使用项目 .venv 环境，配对窗口需要 pyserial、OpenCV 及 tkinter。"
        if window is not None:
            messagebox.showerror("配对未完成",msg,parent=window)
            sys.exit(1)
        sys.exit(msg)


if __name__ == "__main__":
    main()
