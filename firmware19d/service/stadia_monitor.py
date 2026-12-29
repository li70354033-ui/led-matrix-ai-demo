"""Watch D1-19 by USB. No port opens on import. Never issue configuration commands."""
from __future__ import annotations

from pathlib import Path
import importlib.util
import threading
import time

spec = importlib.util.spec_from_file_location("d1_setup", Path(__file__).with_name("setup.py"))
usb = importlib.util.module_from_spec(spec)
spec.loader.exec_module(usb)

NAMES = ("↑", "→", "↓", "←", "A", "Menu")
SUPPORTED_FW = ("0.6.1", "0.6.2", "0.7.0", "0.8.0", "0.9.0", "0.9.1", "0.9.2")
HINT = {
    "pairing": "手柄进入橙灯闪烁配对模式",
    "reconnect": "打开已绑定的手柄",
    "wait_input": "轻按方向键再松开",
    "bad_identity": "手柄型号或数据不符，已停止重连",
    "no_dis": "未找到设备信息服务，已停止重连",
    "no_pnp": "未找到 PnP 型号字段，已停止重连",
    "bad_report": "输入格式不匹配，已停止重连",
    "sync_timeout": "等待蓝牙主机同步，检查内存",
    "init_failed": "蓝牙栈启动失败",
    "power_denied": "等待供电许可",
    "off": "短按侧键切换到游戏",
}

def read(port, stop, cmd):
    if cmd not in ("status", "pad"):
        raise ValueError("只允许读取状态")
    return usb.exchange(port, cmd, stop)


def health(port, stop):
    s = read(port, stop, "status")
    usb.validate_board(s, False)
    if s.get("fw") not in SUPPORTED_FW:
        raise usb.Problem("支持的 D1-19D 固件版本为 " + "、".join(SUPPORTED_FW) + "。")
    if not s.get("boot_checks") or s.get("fault_latched") or s.get("fault_count", 0):
        raise usb.Problem("板卡自检或保护状态异常，停止测试并检查供电。")
    return (f"业务 {s['display']['business']}   显示供电 {int(s['ledpwr'])}   "
            f"内部 RAM 剩余 {s['internal_free']} B   最低 {s['internal_min']} B   "
            f"最大连续块 {s['internal_largest']} B")


def line(d):
    p,g = d["pad"],d["game"]
    keys = "+".join(k for i,k in enumerate(NAMES) if p["buttons"] & (1 << i)) or "松开"
    hint = HINT.get(p["state"], "")
    if not p['enabled']:
        hint = "短按切到游戏，设置中请先退出"
    elif "name" in g and g["state"] == "ready" and p["connected"]:
        hint = "左右选游戏，" + ("上下调难度，" if g["name"] == "pong" else "") + "松开后按 A 开始"
    elif g["state"] in ("ready","pause") and p["connected"]:
        hint = "松开按键和摇杆，再按 A"
    if p["dark"]:
        hint = "连接准备中，暂时停屏"
    # Firmware 0.6.x only reports the snake's state and length.
    game = f"{g['state']}  长度 {g['length']}"
    if "name" in g:
        game = f"游戏 {g['name']}  {game}  得分 {g['score']}"
    protocol = ""
    if p.get("pnp_len") == 7:
        protocol = (f"PnP {p['vid']:04X}:{p['pid']:04X}  "
                    f"输入 {p['report_id']}/{p['report_len']} B  ")
    return (f"{p['state']}  连接 {int(p['connected'])}  绑定 {int(p['bonded'])}  "
            f"{protocol}{keys}  {game}  最佳 {g['best']}  已存 {g['saved_best']}  "
            f"断开 {p['disconnects']}  拒收 {p['rejected']}  错误 {p['error']}  "
            f"{'存储失败 ' if g['save_failed'] else ''}{'消息待写 ' if g['deferred'] else ''}{hint}")


def main():
    stop = threading.Event()
    try:
        with usb.open_board() as port:
            print("D1-19 · Stadia 只读监视   Ctrl+C 退出。检查按键时请按住半秒。")
            last = None
            check = 0
            while True:
                if time.monotonic() >= check:
                    print(time.strftime("%H:%M:%S"), health(port, stop), flush=True)
                    check = time.monotonic()+8
                d = read(port, stop, "pad")
                row = line(d)
                if row != last:
                    print(time.strftime("%H:%M:%S"), "帧",d["pad"]["seq"],row,flush=True)
                    last = row
                time.sleep(.11)
    except KeyboardInterrupt:
        return 0
    except usb.Problem as exc:
        print(exc)
    except ImportError:
        print("请安装 pyserial 3.5 后重试。")
    except (OSError, KeyError, TypeError, ValueError):
        print("串口不可用或响应不匹配，请关闭其他串口工具并确认板卡版本。")
    return 1

if __name__ == "__main__":
    raise SystemExit(main())
