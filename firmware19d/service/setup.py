"""D1-19D-B01 local USB setup. No command-line options, network or configuration files."""
from __future__ import annotations

import base64
from contextlib import contextmanager
import ipaddress
import json
import queue
import re
import threading
import time

BUILD = "D1-19D-B01"
HOST = re.compile(r"(?:[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?\.)*bemfa\.com")
TOPIC = re.compile(r"[a-zA-Z0-9]{1,64}")


class Problem(Exception):
    """Only static, credential-free messages are allowed."""


def encode_request(ssid, password, host, topic, appid, secret, *, wifi_only=False, uid=None):
    try:
        name = ssid.encode("utf-8")
    except UnicodeError:
        raise Problem("Wi-Fi 名称不能转换为 UTF-8。") from None
    if not 1 <= len(name) <= 32 or any(x < 32 or x == 127 for x in name):
        raise Problem("Wi-Fi 名称需占 1～32 个 UTF-8 字节，不能含控制字符。")
    if not re.fullmatch(r"[ -~]{8,63}|[A-Fa-f0-9]{64}", password):
        raise Problem("Wi-Fi 密码应为 8～63 位可打印 ASCII 字符，或 64 位十六进制数。")
    command = b"provision "
    if wifi_only:
        if uid is not None:
            raise Problem("仅 Wi-Fi 方式不能同时设置账号私钥。")
        host = topic = appid = secret = ""
    else:
        host = host.strip().lower()
        if len(host) > 96 or not HOST.fullmatch(host):
            raise Problem("请输入巴法云实例的 MQTT 域名，不含协议、端口或路径。")
        if not TOPIC.fullmatch(topic):
            raise Problem("主题需为 1～64 位英文字母或数字，大小写与控制台一致。")
        if uid is not None:
            if appid or secret or not re.fullmatch(r"[0-9A-Fa-f]{32}", uid):
                raise Problem("账号私钥 UID 应为 32 位十六进制字符，不能与连接密钥混用。")
            command = b"provision_uid "
            secret = uid
        else:
            if not re.fullmatch(r"[!-~]{1,64}", appid):
                raise Problem("请填写连接密钥中的 appID，最长 64 位，不含空格。")
            if not re.fullmatch(r"[!-~]{1,96}", secret):
                raise Problem("请填写连接密钥中的 secretKey，最长 96 位，不含空格。")
    fields = (ssid, password, host, topic, appid, secret)
    body = ("\0".join(fields) + "\0").encode("utf-8")
    return bytearray(command + base64.b64encode(body) + b"\n")


def form_packet(method, values):
    ssid, password, host, topic, appid, secret, uid = values
    if method == "uid":
        return encode_request(ssid, password, host, topic, "", "", uid=uid)
    if method == "key":
        return encode_request(ssid, password, host, topic, appid, secret)
    if method == "wifi":
        return encode_request(ssid, password, "", "", "", "", wifi_only=True)
    raise Problem("请选择配网方式。")


def choose_port(ports):
    matches = [p.device for p in ports if (p.vid, p.pid) == (0x303A, 0x1001)]
    if not matches:
        raise Problem("未发现点阵板。请用 USB 数据线连接电脑，等几秒后重试。")
    if len(matches) != 1:
        raise Problem("发现多块 ESP 设备。请只保留目标点阵板后重试。")
    if not re.fullmatch(r"COM[1-9][0-9]{0,3}", matches[0], re.I):
        raise Problem("未识别到本机 Windows 串口。")
    return matches[0]


@contextmanager
def open_board():
    import serial
    from serial.tools import list_ports

    device = choose_port(list_ports.comports())
    port = serial.Serial(port=None, baudrate=115200, timeout=.25, write_timeout=2)
    try:
        port.port = device
        port.dtr = port.rts = False
        port.open()
        port.reset_input_buffer()
        yield port
    finally:
        port.close()


REJECTIONS = {
    "boot_checks_failed": "板卡自检未通过，请检查供电及固件。",
    "busy": "板卡正在忙，请稍后重试。",
    "updating": "固件正在升级，请等待完成。",
    "provision_rejected": "设备拒绝配置，请检查供电、无线状态和填写内容。",
    "wifi_denied": "无线未获准，请检查供电和故障状态。",
    "stop_autoplay_first": "固件阻止了配网，请核对 D1-19 版本。",
}


def exchange(port, command, stop, packet=None):
    raw = packet if packet is not None else (command + "\n").encode("ascii")
    try:
        if port.write(raw) != len(raw):
            raise Problem("串口发送不完整。请重新连接后先读取状态。")
    finally:
        if packet is not None:
            packet[:] = b"\0" * len(packet)
    deadline = time.monotonic() + 6
    while not stop.is_set() and time.monotonic() < deadline:
        line = port.read_until(b"\n", 8192)
        if not line.startswith(b"@") or not line.endswith(b"\n"):
            continue
        try:
            msg = json.loads(line[1:])
        except (ValueError, UnicodeError):
            continue
        if not isinstance(msg, dict) or msg.get("cmd") != command:
            continue
        if msg.get("ok") is not True:
            code = msg.get("err")
            if isinstance(code, str) and code in REJECTIONS:
                raise Problem(REJECTIONS[code])
            raise Problem("设备拒绝请求，请核对输入、固件和工作状态。")
        if not isinstance(msg.get("data"), dict):
            raise Problem("设备回包格式异常，请核对固件。")
        return msg["data"]
    raise Problem("等待设备响应超时。不会重复发送配置，请先读取状态。")


def validate_board(s, sending):
    if s.get("build") != BUILD or any(not isinstance(s.get(k), dict) for k in ("wifi", "cloud")):
        raise Problem("固件不匹配。仅支持 D1-19D-B01，未发送配置。")
    if sending:
        if (s.get("boot_checks") is not True or s.get("nvs") is not True
                or s.get("fault_latched") is not False):
            raise Problem("自检、存储或电源状态异常。请先读取状态并排查。")
        if s["wifi"].get("mode")=="ap" or s["wifi"].get("cloud_result")=="pending":
            raise Problem("手机配网进行中。请先完成或退出，当前只可查看状态。")
        if s["wifi"].get("trial") is not False:
            raise Problem("尚有试连未结束，请先读取状态。")
        if s["wifi"].get("allowed") is not True:
            raise Problem("无线尚未获准。请检查供电，稍后重试。")


WIFI = {
    "unpaired": "等待配网", "standby": "待命", "saved": "已保存",
    "provisioning": "配网热点", "connecting": "正在连接", "pending": "已排队",
    "power": "供电条件未满足", "pairing_reboot": "配对后需重启",
    "link_lost": "网络断开，正在重试", "dhcp_timeout": "获取 IP 超时",
    "wifi_start_failed": "无线启动失败", "stop_failed": "无线切换失败",
    "http_busy": "本机热点忙", "closing_http": "正在关闭热点",
    "save_failed": "板上保存失败", "trial_failed": "试连超时，请核对 Wi-Fi 名称和密码",
    "cancelled": "试连已取消", "connected": "已连接",
}
CLOUD = {
    "connack_invalid": "云端握手回包异常，请核对实例",
    "connack_session": "云端返回的会话状态异常",
    "client_id_refused": "客户端标识被拒，请核对账号 UID 及实例",
    "credentials_refused": "云端拒绝凭据，请核对实例和私钥或连接密钥",
    "not_authorized": "云端未授权，请核对实例和账号权限",
    "broker_unavailable": "服务暂时不可用，请稍后重试",
    "protocol_refused": "服务不支持 MQTT 3.1.1，请核对实例",
    "off": "未连接", "waiting_time": "等待网络校时", "connecting": "正在连接",
    "tcp": "正在连接服务器", "tcp_timeout": "连接服务器超时，请检查网络与实例域名",
    "tls": "正在加密连接", "tls_memory": "内存不足，无法建立加密连接",
    "auth": "正在认证", "subscribing": "正在订阅",
    "tls_failed": "TLS 失败，核对实例域名和网络", "tls_timeout": "TLS 超时，检查网络",
    "auth_failed": "认证失败，请核对账号私钥 UID 或 appID + secretKey",
    "subscribe_failed": "订阅失败，核对主题和订阅权限",
    "send_failed": "发送失败", "ack_timeout": "服务器应答超时", "disconnected": "已断开",
    "packet_timeout": "接收超时", "ping_timeout": "心跳超时", "protocol": "协议错误",
    "time_timeout": "校时超时，请检查网络能否访问时间服务器",
    "bind_timeout": "绑定超时，请核对网络和实例域名",
    "save_failed": "板上保存失败，请检查存储状态",
    "power": "供电条件未满足，请检查供电",
    "link_lost": "Wi-Fi 连接中断，请检查信号",
    "interrupted": "绑定中断，请重新验证",
}
TRIAL = {"none": "暂无", "pending": "正在试连", "saved": "已保存到板上", "failed": "失败"}
TRIAL_REASON = {
    "power": "供电条件未满足", "save_failed": "板上保存失败",
    "trial_failed": "试连超时，请核对 Wi-Fi 名称和密码",
    "radio_start": "无线启动失败", "link_lost": "无线连接中断",
    "no_ap": "未找到热点，请检查 2.4 GHz Wi-Fi 名称和信号",
    "wifi_auth": "Wi-Fi 认证失败，请核对密码",
    "dhcp_timeout": "获取 IP 超时，请检查路由器 DHCP",
    "http_busy": "配网页面忙，请稍后重试", "cancelled": "试连已取消",
}
SCENE = {
    "pending": "尚未保存，请勿断电", "saved": "已保存到板上",
    "write_failed": "写入失败，未保存", "no_memory": "存储内存不足，未保存",
}
RX_REASON = {
    "too_long": "超过 1024 字节", "empty": "内容为空或只有空白",
    "missing_glyph": "没有字库支持的可见字符", "control": "含换行或控制字符",
    "bad_utf8": "UTF-8 编码无效", "wrong_topic": "主题不匹配",
    "publish_flags": "非实时 QoS 0 消息", "retained": "保留消息",
    "before_suback": "尚未确认订阅", "link_changed": "连接状态改变",
    "busy": "设备忙", "local test busy": "正在本地测试", "local_mode": "本地模式",
    "display_off": "显示已停用", "power_denied": "供电检查未通过",
    "brightness_locked": "亮度已锁定", "updating": "固件更新中",
    "packet_limit": "MQTT 数据包过大", "bad_header": "MQTT 格式错误",
    "font_integrity": "字库校验失败", "capacity": "显示缓冲区不足",
}
MODE = {"scroll": "滚动", "static": "静态", "test": "本地测试", "selftest": "自检"}


def saved_binding(cloud):
    """Display only validated, committed public settings, never a candidate or UID."""
    if cloud.get("bound") is not True:
        return "未绑定" if cloud.get("bound") is False else "待确认"
    topic, host = cloud.get("topic"), cloud.get("host")
    if (not isinstance(topic, str) or not TOPIC.fullmatch(topic)
            or not isinstance(host, str) or len(host) > 96 or not HOST.fullmatch(host)
            or re.search(r"\b[a-fA-F0-9]{32}\b", topic + "." + host)):
        return "已绑定，设备未提供可显示的主题和主机"
    return f"主题　{topic}\n主机　{host}"


def describe(s, submitted=False, wifi_only=False):
    """Only show recognized codes and validated public fields, never raw replies."""
    w, c, d = s["wifi"], s["cloud"], s.get("display") or {}
    result = w.get("last_trial")
    pending = w.get("trial") is True or result == "pending"
    trial = "正在试连" if pending else TRIAL.get(result, "待确认")
    reason = w.get("trial_reason")
    failure = TRIAL_REASON.get(reason) if isinstance(reason, str) else None
    if result == "failed" and not pending and failure:
        trial += " · " + failure
    link = w.get("mode") == "sta" and w.get("connected") is True
    wifi = WIFI.get(w.get("reason"), "未连接")
    if link:
        try:
            ip = str(ipaddress.IPv4Address(w["ip"]))
        except (KeyError, ValueError):
            ip = ""
        wifi = ("已连接  " + ip).rstrip()
    elif w.get("mode") == "ap" and w.get("reason") == "provisioning":
        wifi = "配网热点已开"
    verifying = w.get("cloud_result") == "pending"
    online = link and not verifying and c.get("connected") is True and c.get("bound") is True
    state = c.get("state")
    cloud = CLOUD.get(state, "待确认") if isinstance(state, str) else "待确认"
    if verifying:
        cloud = "正在验证新绑定" if c.get("connected") else "正在验证新绑定 · " + cloud
    elif online:
        cloud = "已订阅"
    elif w.get("mode") == "ap":
        cloud = "热点设置期间暂停云连接"
    elif not c.get("bound") and not pending:
        cloud = "未绑定，请核对账号私钥 UID 或 appID + secretKey"
    previous = c.get("last_error")
    if (previous and previous != "none") or w.get("cloud_result") == "failed":
        why = CLOUD.get(previous) if isinstance(previous, str) else None
        cloud += "\n上次绑定失败 · " + (why or "设备未提供具体原因")
    def count(key):
        value = c.get(key)
        return str(value) if type(value) is int and 0 <= value <= 0xffffffff else "—"
    stats = f"已接收 {count('accepted')}　拒绝 {count('rejected')}　重连 {count('reconnects')}"
    code = c.get("last_reject")
    rejected = RX_REASON.get(code, "原因未知") if isinstance(code, str) else "原因未知"
    if code and code != "none":
        size = count("rejected_bytes")
        units = f"（{size} 字节）" if size not in ("0", "—") else ""
        stats += f"\n上次拒收　{rejected}{units}"
    if c.get("accepted") and c.get("limit_bytes") == 1024:
        stats += f"\n上次接收　{count('last_bytes')} / 1024 字节　缺字替换 {count('last_replaced')} 个"
    display = MODE.get(d.get("mode"), "待确认")
    if not s.get("ledpwr") or not d.get("running") or not d.get("bright"):
        display = "未点亮"
    source, store = s.get("source"), s.get("store")
    if source == "cloud":
        display = "云端画面 · " + display
        if d.get("pending") or d.get("content_id") != d.get("committed_id"):
            display += "（等待提交）"
        if isinstance(store, str) and store in SCENE:
            display += " · " + SCENE[store]
    elif source == "saved" or (store == "restored" and source in (None, "boot")):
        display = "已从板上恢复 · " + display
    if s.get("fault_latched"):
        note = "板卡电源故障，停止配置并检查供电。"
    elif pending:
        note = "正在试连，请保持连接约 35 秒。"
    elif w.get("mode")=="ap":
        note = {"confirm":"只在手机与点阵的数字相同时短按侧键。",
                "authorized":"手机已获授权，请在手机页面上选择网络。"
                }.get(w.get("ui"),"请用手机连接点阵所示热点。无弹窗时打开 http://192.168.4.1。")
    elif verifying:
        note = "Wi-Fi 已连通，正在验证云端订阅。"
    elif result == "failed":
        action = failure or "请核对 2.4 GHz 网络和密码"
        note = f"最近试连失败，{action}。当前状态可能来自原配置。"
    elif submitted and result != "saved":
        note = "已提交，等待本次配置的保存结果。"
    elif submitted and wifi_only:
        note = "Wi-Fi 配置已保存，未启用云订阅。"
    elif source == "cloud" and store in ("write_failed", "no_memory"):
        note = "最新云消息未保存，断电后可能恢复为旧画面。请检查板上存储状态。"
    elif source == "cloud" and store == "pending":
        note = "最新云消息尚未保存，请保持供电，等待点阵显示栏出现“已保存到板上”。"
    elif w.get("cloud_result") == "failed":
        note = ("新的云绑定未保存，原绑定已保留。请检查上方失败原因。"
                if c.get("bound") is True else "云绑定未保存。请核对上方失败原因后重新验证。")
    elif online and c.get("last_failed") is True:
        note = f"最近一条未显示，{rejected}。保留之前的画面。"
        if code == "too_long":
            note += "请将原文缩短到 1024 个 UTF-8 字节以内。"
    elif online and c.get("last_replaced") and count("last_replaced") != "—":
        note = f"最新消息已接收，{count('last_replaced')} 个缺字已用半角问号代替。"
    elif online and c.get("accepted") and c.get("limit_bytes") == 1024:
        note = "最近一条已接收。再次发送前可用离线文字检查工具确认字节数和缺字。"
    elif online:
        note = "已订阅。请在巴法云手机控制台向指定主题发送纯文字「欢迎」，观察接收计数和屏幕。"
    elif not link:
        note = "检查 Wi-Fi 名称、密码和信号，或等待自动重连。"
    elif not c.get("bound"):
        note = "Wi-Fi 已连接。请核对账号私钥 UID 或 appID + secretKey 后重新提交。"
    elif c.get("state") == "auth_failed":
        note = "认证失败。请核对账号私钥 UID 或 appID + secretKey，并检查所选登录方式。"
    else:
        note = "Wi-Fi 已连接，等待云端订阅。请留意校时、域名和认证状态。"
    return (trial, wifi, cloud, stats, display, saved_binding(c)), note


def run_session(packet, wifi_only, report, stop, opener=open_board):
    """Run off the Tk event loop. Never retry a configuration write."""
    submitted = packet is not None
    try:
        with opener() as port:
            s = exchange(port, "status", stop)
            validate_board(s, submitted)
            if submitted and wifi_only and s["cloud"].get("bound") is not False:
                raise Problem("已绑定设备请用侧键热点换网，保留原账号。USB 未发送配置。")
            if submitted:
                if stop.is_set():
                    return
                command = "provision_uid" if packet.startswith(b"provision_uid ") else "provision"
                exchange(port, command, stop, packet)
                report("submitted", "配置已提交。请保持 USB 连接约 35 秒，等待板上试连和保存。")
            else:
                report("state", describe(s))
            while not stop.wait(1.0):
                s = exchange(port, "status", stop)
                validate_board(s, False)
                report("state", describe(s, submitted, wifi_only))
    except Problem as exc:
        if not stop.is_set():
            report("error", str(exc))
    except ImportError:
        report("error", "请使用项目的 .venv 环境，需已安装 pyserial。")
    except Exception:
        if not stop.is_set():
            report("error", "串口不可用或已断开。关闭其他串口工具后重试，先读取状态。")
    finally:
        if packet is not None:
            packet[:] = b"\0" * len(packet)
        report("done", None)


def main():
    import tkinter as tk
    from tkinter import ttk, messagebox

    root = tk.Tk()
    root.title("D1-19D v0.9.2   /   USB 维修 · 状态与配网")
    root.option_add("*Font", "{Microsoft YaHei UI} 10")
    root.columnconfigure(0, weight=1)
    root.rowconfigure(0, weight=1)
    canvas = tk.Canvas(root, highlightthickness=0, borderwidth=0)
    sy = ttk.Scrollbar(root, orient="vertical", command=canvas.yview)
    sx = ttk.Scrollbar(root, orient="horizontal", command=canvas.xview)
    canvas.configure(yscrollcommand=sy.set, xscrollcommand=sx.set)
    canvas.grid(row=0, column=0, sticky="nsew")
    sy.grid(row=0, column=1, sticky="ns")
    sx.grid(row=1, column=0, sticky="ew")
    panel = ttk.Frame(canvas, padding=(22, 15))
    window = canvas.create_window(0, 0, anchor="nw", window=panel)

    def layout(_event=None):
        width = max(panel.winfo_reqwidth(), canvas.winfo_width())
        if panel.winfo_width() != width:
            canvas.itemconfigure(window, width=width)
        canvas.configure(scrollregion=(0, 0, width, panel.winfo_reqheight()))

    def wheel(event):
        if not event.delta:
            return
        scroll = canvas.xview_scroll if event.state & 1 else canvas.yview_scroll
        scroll(-1 if event.delta > 0 else 1, "units")
        return "break"

    canvas.bind("<Configure>", layout)
    panel.bind("<Configure>", layout)
    root.bind("<MouseWheel>", wheel)
    panel.columnconfigure(1, weight=1)
    ttk.Label(panel, text="点阵屏配网   ·   D1-19D-B01",
              font=("Microsoft YaHei UI", 15, "bold")).grid(row=0, column=0, columnspan=2, sticky="w")
    ttk.Label(panel, text="只连接一块板，关闭其他串口工具。通过本机 USB 发送，不在电脑保存配置。",
              foreground="#455875").grid(row=1, column=0, columnspan=2, sticky="w", pady=(4, 9))
    method = tk.StringVar(value="uid")
    choices = ttk.Frame(panel)
    choices.grid(row=2, column=0, columnspan=2, sticky="ew", pady=(0, 6))
    labels = ("2.4 GHz Wi-Fi 名称", "Wi-Fi 密码", "待设置的 MQTT 主机", "待订阅的主题",
              "appID", "secretKey", "账号私钥 UID")
    entries, names = [], []
    for i, label in enumerate(labels):
        name = ttk.Label(panel, text=label)
        name.grid(row=3+i, column=0, sticky="w", padx=(0, 18))
        names.append(name)
        ent = ttk.Entry(panel, width=40, show="●" if i in (1, 4, 5, 6) else "", exportselection=False)
        ent.grid(row=3+i, column=1, sticky="ew", pady=3)
        entries.append(ent)
    entries[2].insert(0, "mqtt.bemfa.com")
    hint = tk.StringVar()
    ttk.Label(panel, textvariable=hint, foreground="#455875", justify="left").grid(
        row=10, column=0, columnspan=2, sticky="w", pady=(6, 1))

    def mode():
        which = method.get()
        visible = {"uid": (2, 3, 6), "key": (2, 3, 4, 5), "wifi": ()}[which]
        for i in range(2, len(entries)):
            for widget in (names[i], entries[i]):
                if i in visible:
                    widget.grid()
                else:
                    widget.grid_remove()
        hint.set({
            "uid": "按实例填写 MQTT 主机。巴法云将账号私钥 UID 用作 Client ID。\n曾公开的私钥请先重置，再输入新的 32 位私钥。不要把私钥填入 appID。",
            "key": "按实例填写 MQTT 主机。请用连接密钥页面的 appID 和 secretKey。\n请不要把账号私钥 UID 当作 appID。",
            "wifi": "只连接 2.4 GHz Wi-Fi。仅限未绑定设备。已绑定请用侧键热点换网。",
        }[which])

    radios = []
    for key, title in (("uid", "账号私钥 UID"), ("key", "appID + secretKey"), ("wifi", "仅 Wi-Fi")):
        btn = ttk.Radiobutton(choices, text=title, value=key, variable=method, command=mode)
        btn.pack(side="left", padx=(0, 18))
        radios.append(btn)
    actions = ttk.Frame(panel)
    actions.grid(row=11, column=0, columnspan=2, sticky="ew", pady=(12, 8))
    keep_for_retry = tk.BooleanVar(value=False)
    retry_box = ttk.Checkbutton(panel, variable=keep_for_retry,
        text="试连失败时保留输入供手动重试（仅此窗口，最多 5 分钟）")
    retry_box.grid(row=14, column=0, columnspan=2, sticky="w", pady=(5,0))
    message = tk.StringVar(value="点击「读取状态」查看板上绑定。上方输入框仅用于新配置，读取不会改动输入。")
    fields = []
    frame = ttk.LabelFrame(panel, text="设备状态", padding=(12, 7))
    frame.grid(row=12, column=0, columnspan=2, sticky="ew")
    for i, label in enumerate(("Wi-Fi 试连", "Wi-Fi", "巴法云", "消息计数", "点阵显示", "板上绑定")):
        ttk.Label(frame, text=label, foreground="#495e75").grid(row=i, column=0, sticky="w", padx=(0, 18))
        value = tk.StringVar(value="—")
        ttk.Label(frame, textvariable=value, justify="left", wraplength=430).grid(row=i, column=1, sticky="w")
        fields.append(value)
    notice = ttk.Label(panel, textvariable=message, foreground="#006355", justify="left",
                       wraplength=540, anchor="w")
    notice.grid(row=13, column=0, columnspan=2, sticky="ew", pady=(11, 0))

    channel = queue.Queue()
    stop = threading.Event()
    busy = closing = False
    error = False

    def report(kind, payload):
        channel.put((kind, payload))

    def note(text, is_error=False):
        message.set(text)
        notice.configure(foreground="#ad351f" if is_error else "#006355")
        if is_error:
            root.after_idle(show_feedback)

    def enable(running):
        nonlocal busy
        busy = running
        for b in (send, read, retry_box, *radios, *entries):
            b.configure(state="disabled" if running else "normal")
        if not running:
            mode()
        pause.configure(state="normal" if running else "disabled")

    def begin(sending):
        nonlocal error
        if busy or closing:
            return
        packet = None
        wifi_only = method.get() == "wifi"
        if sending:
            try:
                packet = form_packet(method.get(), (e.get() for e in entries))
            except Problem as exc:
                note(str(exc), True)
                return
            if wifi_only and not messagebox.askokcancel("只连 Wi-Fi", "只适用于尚未绑定云端的设备，确定继续吗？", parent=root):
                packet[:] = b"\0" * len(packet)
                return
        for field in fields:
            field.set("—")
        stop.clear()
        error = False
        enable(True)
        note("正在识别唯一的 ESP32-S3 并核对固件。")
        root.after_idle(show_feedback)
        threading.Thread(target=run_session, args=(packet, wifi_only, report, stop), daemon=True).start()

    def finish(close=False):
        nonlocal closing
        closing = closing or close
        if busy:
            note("正在释放串口。停止查看不会取消板上试连。")
            stop.set()
        elif closing:
            root.destroy()

    def show_feedback():
        # When the panel is taller than the display, reveal the result and the controls.
        if panel.winfo_reqheight() > canvas.winfo_height():
            canvas.yview_moveto(1.0)

    expiry = None
    def clear_secrets():
        nonlocal expiry
        if expiry is not None:
            root.after_cancel(expiry)
            expiry = None
        for i in (1, 4, 5, 6):
            entries[i].configure(state="normal")
            entries[i].delete(0, "end")
            entries[i].configure(state="disabled" if busy else "normal")
    retry_box.configure(command=lambda: clear_secrets() if not keep_for_retry.get() and expiry else None)

    def refresh():
        nonlocal error, expiry
        while True:
            try:
                kind, payload = channel.get_nowait()
            except queue.Empty:
                break
            if kind == "done":
                enable(False)
                if closing:
                    root.destroy()
                    return
                if not error:
                    note("已释放串口。显示的是最后一次状态，可重新读取或发送配置。")
            elif kind == "submitted":
                if not keep_for_retry.get():
                    clear_secrets()
                elif expiry is None:
                    expiry = root.after(300000, clear_secrets)
                note(payload)
            elif stop.is_set():
                continue
            elif kind == "state":
                values, hint = payload
                if expiry is not None and values[0] == TRIAL["saved"]:
                    clear_secrets()
                for field, val in zip(fields, values):
                    field.set(val)
                note(hint)
            elif kind == "error":
                error = True
                note(payload, True)
            else:
                note(payload)
        root.after(120, refresh)

    send = ttk.Button(actions, text="发送并试连", command=lambda: begin(True))
    read = ttk.Button(actions, text="读取状态", command=lambda: begin(False))
    pause = ttk.Button(actions, text="停止查看", command=finish)
    quit_button = ttk.Button(actions, text="关闭窗口", command=lambda: finish(True))
    for btn in (send, read, pause):
        btn.pack(side="left", padx=(0, 7))
    quit_button.pack(side="right")
    root.protocol("WM_DELETE_WINDOW", lambda: finish(True))
    root.report_callback_exception = lambda *_: note("界面操作失败，请关闭窗口再重试。", True)
    enable(False)
    root.update_idletasks()
    # Keep both scroll axes reachable with large Windows text / display scaling.
    width = min(panel.winfo_reqwidth() + sy.winfo_reqwidth() + 10, int(root.winfo_screenwidth() * .94))
    height = min(panel.winfo_reqheight() + sx.winfo_reqheight() + 65, int(root.winfo_screenheight() * .84))
    root.geometry(f"{width}x{height}")
    entries[0].focus_set()
    root.after(120, refresh)
    root.lift()
    root.attributes("-topmost", True)
    root.after(4500, lambda: root.attributes("-topmost", False))
    root.mainloop()


if __name__ == "__main__":
    main()
