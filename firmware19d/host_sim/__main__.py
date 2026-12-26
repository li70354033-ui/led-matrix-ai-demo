"""只在终端输出逻辑帧，不读取串口、网络、外设或密钥。"""

import argparse
from hashlib import sha256

from .panel import DEFAULT_TEXT
from .render import Matrix16, Motion


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--text", default=DEFAULT_TEXT.decode())
    parser.add_argument("--force", action="store_true")
    parser.add_argument("--direction", choices=("left", "right"), default="left")
    parser.add_argument("--speed", type=int, default=60)
    parser.add_argument("--gap", type=int, default=16)
    parser.add_argument("--ms", type=int, default=0)
    parser.add_argument("--hex", action="store_true", help="仅输出单帧十六进制")
    args = parser.parse_args()
    try:
        image = Matrix16().text(args.text.encode())
        motion = Motion(args.speed, args.direction, args.gap, args.force)
        step = motion.step_at(args.ms * 1000)
        frame = image.frame(step, motion)
    except ValueError as exc:
        parser.error(str(exc))
    if args.hex:
        print(frame.hex())
        return
    moving = motion.force or image.width > 48
    print(f"文字 {args.text}  宽 {image.width} 列  "
          f"模式 {motion.direction if moving else 'static'}  "
          f"位移 {step if moving else 0} 列  "
          f"亮点 {sum(b.bit_count() for b in frame)}  帧长 {len(frame)} B")
    print("SHA-256", sha256(frame).hexdigest())
    for start in range(0, len(frame), 6):
        bits = "".join(f"{b:08b}" for b in frame[start:start+6])
        print(bits.replace("1", "#").replace("0", "."))


if __name__ == "__main__":
    main()
