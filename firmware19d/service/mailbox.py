"""Provision one enrolled D1 over Windows USB. Pipe one JSON line to python -B mailbox.py --apply."""
import hashlib
import json
import re
import sys
import time


class Problem(Exception):
    """Messages are static and contain no input, port metadata or device reply."""


HOST = re.compile(r"[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?\.dev-hz\.cloudbasefunction\.cn")
HEX64 = re.compile(r"[0-9a-f]{64}")


def unique_fields(pairs):
    result = dict(pairs)
    if len(result) != len(pairs):
        raise Problem("配置中有重复字段。")
    return result


def read_request(stream):
    if stream.isatty():
        raise Problem("请通过标准输入管道提供单行配置。")
    line = stream.readline(1025)
    if len(line) > 1024:
        raise Problem("配置过长。")
    try:
        cfg = json.loads(line, object_pairs_hook=unique_fields)
    except ValueError:
        raise Problem("无法读取单行 JSON 配置。") from None
    if (not isinstance(cfg, dict) or set(cfg) != {"host", "token", "usbSha256", "id"}
            or not all(isinstance(v, str) for v in cfg.values()) or not re.fullmatch("[A-Z0-9][A-Z0-9_-]{2,23}", cfg["id"])
            or not HOST.fullmatch(cfg["host"]) or not HEX64.fullmatch(cfg["token"])
            or not HEX64.fullmatch(cfg["usbSha256"])):
        raise Problem("请核对目标设备、云域名、凭证及 USB 摘要格式。")
    return cfg


def choose_port(devices, digest):
    matches = [p for p in devices if (p.vid, p.pid) == (0x303A, 0x1001)]
    if len(matches) != 1:
        raise Problem("请只接入一块目标点阵板。")
    board = matches[0]
    serial = board.serial_number or ""
    if not isinstance(serial, str) or not serial.isascii():
        raise Problem("无法识别 USB 序号。")
    normalized = serial.upper().replace(":", "").replace("-", "")
    if (not re.fullmatch("[0-9A-F]{12}", normalized)
            or hashlib.sha256(normalized.encode("ascii")).hexdigest() != digest
            or not re.fullmatch(r"COM[1-9][0-9]{0,3}", board.device, re.ASCII | re.I)):
        raise Problem("USB 设备或端口与目标不符。")
    return board.device


def exchange(port, line):
    command = line.partition(" ")[0]
    packet = bytearray(line + "\n", "ascii")
    try:
        if port.write(packet) != len(packet):
            raise Problem("串口发送不完整，未自动重试。")
    finally:
        packet[:] = b"\0" * len(packet)
    until = time.monotonic() + 6
    while time.monotonic() < until:
        raw = port.read_until(b"\n", 8192)
        if not raw.startswith(b"@") or not raw.endswith(b"\n"):
            continue
        try:
            result = json.loads(raw[1:])
        except ValueError:
            continue
        if not isinstance(result, dict) or result.get("cmd") != command:
            continue
        if result.get("ok") is not True or not isinstance(result.get("data"), dict):
            raise Problem("设备拒绝操作或回执异常，请检查设备状态。")
        return result["data"]
    raise Problem("设备回执超时，状态待核实，未自动重试。")


def check_board(state):
    wifi = state.get("wifi")
    if (state.get("build") != "D1-19D-B01" or state.get("fw") not in ("0.9.0", "0.9.1", "0.9.2")
            or state.get("supply_mode") != "host" or state.get("boot_checks") is not True
            or state.get("nvs") is not True or state.get("ota_armed") is not False
            or state.get("fault_latched") is not False or type(state.get("fault_count")) is not int
            or state["fault_count"] != 0 or not isinstance(state.get("ledpwr"), bool)
            or not isinstance(wifi, dict) or wifi.get("trial") is not False
            or wifi.get("mode") not in ("off", "ap", "sta")
            or not re.fullmatch(r"LED-Demo-[A-F0-9]{4}", wifi.get("ap_ssid", ""))):
        raise Problem("请核对 D1-19D-B01 固件 0.9.0、0.9.1 或 0.9.2、USB 供电、自检、故障及试连状态。")
    return wifi


def stop_board(port):
    initial = check_board(exchange(port, "status"))
    # Also cancel pending autoplay when the LED rail is already off.
    exchange(port, "ledpwr off")
    if initial["mode"] != "off":
        exchange(port, "wifi off")
    until = time.monotonic() + 8
    while time.monotonic() < until:
        state = exchange(port, "status")
        wifi = check_board(state)
        if wifi["ap_ssid"] != initial["ap_ssid"]:
            raise Problem("停机期间设备标识改变，未写入。")
        # An explicit "wifi off" latches RADIO_OFF until reboot. The network
        # reports allowed=False in this state even with a healthy supply.
        # The separate power gate requires active USB and all three outputs off.
        stopped = (wifi.get("allowed") is True or
                   (wifi.get("allowed") is False and wifi.get("reason") == "pairing_reboot"
                    and state.get("ota_allowed") is True))
        if (wifi["mode"] == "off" and stopped
                and state.get("power_state") == "off" and state["ledpwr"] is False
                and state.get("greeting_pending") is False and state.get("autoplay") is False
                and state.get("request", {}).get("display_arm") is False
                and state.get("feedback", {}).get("pwr_pg") is True):
            return
        time.sleep(.15)
    raise Problem("未确认无线和灯轨安全停机，未写入。")


def drivers():
    if sys.platform != "win32":
        raise Problem("仅支持 Windows 本机 USB 串口。")
    import serial
    from serial.tools import list_ports
    return list_ports.comports, serial.Serial


def apply(cfg):
    comports, serial_class = drivers()
    device = choose_port(comports(), cfg["usbSha256"])
    port = serial_class(port=None, baudrate=115200, timeout=.25, write_timeout=2)
    try:
        port.port = device
        port.dtr = port.rts = False
        port.open()
        port.reset_input_buffer()
        if choose_port(comports(), cfg["usbSha256"]) != device:
            raise Problem("打开串口时设备改变，已停止。")
        stop_board(port)
        if choose_port(comports(), cfg["usbSha256"]) != device:
            raise Problem("停机期间串口改变，未写入。")
        reply = exchange(port, "mailbox " + cfg["host"] + " " + cfg["token"])
        if reply.get("restart_required") is not True:
            raise Problem("写入回执异常，请核对设备状态，未自动重试。")
    finally:
        port.close()


def main():
    try:
        if sys.argv[1:] != ["--apply"]:
            raise Problem("需明确指定 --apply 并通过标准输入管道提供配置。")
        apply(read_request(sys.stdin))
    except Problem as exc:
        print(exc, file=sys.stderr)
        return 1
    except (Exception, KeyboardInterrupt):
        # Serial exceptions can contain port identifiers and full command bytes.
        print("USB 操作中止，请核对串口及设备状态，未自动重试。", file=sys.stderr)
        return 1
    print("目标点阵屏的信箱配置已写入，请手动重启设备生效。")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
