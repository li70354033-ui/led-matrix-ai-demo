"""D1 逻辑像素。坐标从正面左上角起，独立于物理移位次序。"""

from dataclasses import dataclass
from hashlib import sha256
from pathlib import Path
from struct import Struct

WIDTH, HEIGHT = 48, 16
MAX_WIDTH, MAX_TEXT_BYTES = 4096, 1024
ROW_BYTES = WIDTH // 8
ROOT = Path(__file__).resolve().parents[2]
FONT_PATH = Path(__file__).resolve().parents[1] / "font/matrix16.bin"
FONT_SHA256 = "286f12d1bb247bbd044771a9ea1234ec0f3a26ebc267d4b8c869edc4a8c006aa"
RECORD = Struct(">HB32s")


@dataclass(frozen=True)
class Motion:
    speed: int = 60
    direction: str = "left"
    gap: int = 16
    force: bool = False

    def __post_init__(self):
        if type(self.speed) is not int or not 30 <= self.speed <= 120:
            raise ValueError("speed")
        if self.direction not in ("left", "right"):
            raise ValueError("direction")
        if type(self.gap) is not int or not 0 <= self.gap <= MAX_WIDTH:
            raise ValueError("gap")
        if type(self.force) is not bool:
            raise ValueError("force")

    def step_at(self, elapsed_us: int) -> int:
        if elapsed_us < 0:
            raise ValueError("time")
        return elapsed_us * self.speed // 1_000_000


@dataclass(frozen=True)
class Strip:
    """逻辑宽 width 的 16 行图像，每行 bit(width-1) 是最左列。"""

    width: int
    rows: tuple[int, ...]

    def __post_init__(self):
        if type(self.width) is not int or not 1 <= self.width <= MAX_TEXT_BYTES * 8:
            raise ValueError("width")
        if (not isinstance(self.rows, tuple) or len(self.rows) != HEIGHT or
                any(r < 0 or r.bit_length() > self.width for r in self.rows)):
            raise ValueError("rows")

    @classmethod
    def bitmap(cls, width: int, payload: bytes):
        if type(width) is not int or not 1 <= width <= MAX_WIDTH:
            raise ValueError("width")
        stride = (width + 7) // 8
        if len(payload) != HEIGHT * stride:
            raise ValueError("length")
        pad = 8 * stride - width
        rows = tuple(int.from_bytes(payload[i:i+stride], "big") >> pad
                     for i in range(0, len(payload), stride))
        return cls(width, rows)

    def frame(self, step: int = 0, motion: Motion = Motion()) -> bytes:
        """截取第 step 步的 96 B 画面，行内最高位对应 x=0。"""
        if type(step) is not int or step < 0:
            raise ValueError("step")
        short = self.width <= WIDTH
        margin = (WIDTH - self.width) // 2 if short else 0
        if short and not motion.force:
            shift = WIDTH - self.width - margin
            return b"".join((row << shift).to_bytes(ROW_BYTES, "big")
                            for row in self.rows)

        # 短字把相邻副本隔开至少 47 列。额外 gap 步让窗口完全空白。
        spacing = motion.gap + (WIDTH - 1 if short else 0)
        period = self.width + spacing
        advance = step if motion.direction == "left" else -step
        offset = (advance - margin) % period
        shift = 2 * period - WIDTH - offset
        mask = (1 << WIDTH) - 1
        result = bytearray()
        for row in self.rows:
            tape = row << spacing
            window = ((tape << period) | tape) >> shift
            result.extend((window & mask).to_bytes(ROW_BYTES, "big"))
        return bytes(result)


class Matrix16:
    """从项目已有的固定 35 字节记录中二分查找字模。"""

    def __init__(self, path: Path = FONT_PATH):
        self._raw = path.read_bytes()
        if sha256(self._raw).hexdigest() != FONT_SHA256:
            raise ValueError("font_integrity")

    def glyph(self, codepoint: int) -> tuple[int, bytes]:
        lo, hi = 0, len(self._raw) // RECORD.size
        while lo < hi:
            mid = (lo + hi) // 2
            code, width, bitmap = RECORD.unpack_from(self._raw, mid * RECORD.size)
            if codepoint == code:
                return width, bitmap
            if codepoint < code:
                hi = mid
            else:
                lo = mid + 1
        raise ValueError("missing_glyph")

    def text(self, payload: bytes) -> Strip:
        if len(payload) > MAX_TEXT_BYTES:
            raise ValueError("too_long")
        try:
            line = payload.decode("utf-8", errors="strict")
        except UnicodeDecodeError:
            raise ValueError("bad_utf8") from None
        if any(ord(c) < 32 or 127 <= ord(c) <= 159 or c in "\u2028\u2029"
               for c in line):
            raise ValueError("control")
        if not line.strip():
            raise ValueError("empty")
        width = 0
        rows = [0] * HEIGHT
        for c in line:
            size, bitmap = self.glyph(ord(c))
            width += size
            for y in range(HEIGHT):
                bits = int.from_bytes(bitmap[2*y:2*y+2], "big") >> (16 - size)
                rows[y] = (rows[y] << size) | bits
        return Strip(width, tuple(rows))
