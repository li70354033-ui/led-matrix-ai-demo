"""D1 单块屏的离散事件模型。所有输入均为调用者提供的模拟量。"""

from dataclasses import dataclass

from .render import HEIGHT, ROW_BYTES, Matrix16, Motion, Strip

REFRESH_HZ = 200
FRAME_US = 1_000_000 // REFRESH_HZ
SAVE_FRAMES = 5 * REFRESH_HZ
DEFAULT_TEXT = "欢迎".encode("utf-8")


@dataclass(frozen=True)
class Content:
    image: Strip
    motion: Motion = Motion()
    brightness: int = 4

    def __post_init__(self):
        if type(self.brightness) is not int or not 0 <= self.brightness <= 8:
            raise ValueError("brightness")


@dataclass(frozen=True)
class Scene:
    serial: int
    source: str
    content: Content


@dataclass(frozen=True)
class Row:
    index: int
    serial: int
    data: bytes
    prefetched: bytes
    oe_allowed: bool
    completed: bool


class Panel:
    """tick() 是一个逻辑行周期。模型本身没有时钟、网络或持久化副作用。"""

    def __init__(self, font: Matrix16, topic: str = "matrixAtext",
                 saved: Content | None = None):
        self.font = font
        self.topic = topic
        self.saved = saved
        self._resume = saved or Content(font.text(DEFAULT_TEXT))
        self._serial = 0
        self._mode = "normal"
        self.online = False
        self.missed_rows = 0
        self.save_count = 0
        self.stop("blocked")

    def stop(self, reason: str = "blocked") -> None:
        """撤销许可，丢弃未完成帧，恢复须重新经过完整条件判断。"""
        self.enabled = False
        self.state = reason
        self.active: Scene | None = None
        self.pending: Scene | None = None
        self._frozen: Scene | None = None
        self._frame = self._next_frame = b""
        self._shifted = b""
        self._row = self._age = 0

    def authorize(self, *, supply_ok: bool, permission: bool,
                  quiet_ms: int, current_ok: bool, arm_fb: bool | None = None) -> str:
        """低层行模型。反馈缺失时禁止扫描，完整上电流程使用 Interlock。"""
        if supply_ok is not True or permission is not True:
            self.stop("blocked")
        elif type(quiet_ms) is not int or quiet_ms < 100:
            self.stop("settling")
        elif current_ok is not True:
            self.stop("current_fault")
        elif arm_fb is not True:
            self.stop("arm_unconfirmed")
        elif not self.enabled:
            self.enabled = True
            self.state = "primed"
            self._freeze(self._new("boot", self._resume), 0)
            self._shifted = self._next_frame[:ROW_BYTES]
        return self.state

    def set_online(self, connected: bool) -> None:
        self.online = connected
        if not connected:
            self._discard_cloud()

    def _discard_cloud(self):
        if self.pending and self.pending.source == "cloud":
            self.pending = None

    def mode(self, target: str) -> None:
        if target not in ("normal", "local", "test"):
            raise ValueError("mode")
        if target == self._mode:
            return
        if target != "normal":
            self._discard_cloud()
        if self._mode == "test":
            # 测试图不进入正常内容和保存记录。
            if self.pending and self.pending.source == "test":
                self.pending = None
            if self.enabled and self._frozen.source == "test":
                self.pending = self._new("restore", self._resume)
        self._mode = target

    def _new(self, source: str, content: Content) -> Scene:
        self._serial += 1
        return Scene(self._serial, source, content)

    def cloud(self, topic: str, payload: bytes, *, retained: bool = False) -> str:
        """V1 仅接收纯文本。返回值只供本地调试，不通过网络发回。"""
        if not self.online:
            return "offline"
        if not self.enabled:
            return "blocked"
        if (self._mode != "normal" or
                (self.pending and self.pending.source != "cloud") or
                (self._frozen.source == "local" and
                 (self.active is not self._frozen or self._age == 0))):
            return "busy"
        if topic != self.topic:
            return "topic"
        if retained:
            return "retained"
        try:
            image = self.font.text(payload)
        except ValueError as exc:
            return str(exc)
        # 方向、速度、强制滚动和亮度只能由本地设置改变。
        settings = self._resume
        return self._queue("cloud", Content(image, settings.motion, settings.brightness))

    def local(self, content: Content) -> str:
        if not self.enabled:
            return "blocked"
        if self._mode != "local":
            return "busy"
        return self._queue("local", content)

    def test_pattern(self, image: Strip) -> str:
        if not self.enabled:
            return "blocked"
        if self._mode != "test":
            return "busy"
        return self._queue("test", Content(image))

    def _queue(self, source: str, content: Content) -> str:
        self.pending = self._new(source, content)
        return "queued"

    def _freeze(self, scene: Scene, age: int) -> None:
        self._frozen = scene
        cmd = scene.content
        step = cmd.motion.step_at(age * FRAME_US)
        self._next_frame = cmd.image.frame(step, cmd.motion)

    def tick(self, *, transfer_ok: bool = True) -> Row | None:
        if not self.enabled:
            return None
        if not transfer_ok:
            self.missed_rows += 1
            self.stop("missed_row")
            return None

        y = self._row
        data = self._shifted
        if y == 0:
            if self.active is not self._frozen:
                self._age = 0
                self.state = "scanning"
            self.active = self._frozen
            self._frame = self._next_frame

        scene = self.active
        next_row = (y + 1) % HEIGHT
        if next_row == 0:
            self._age += 1
            self.state = "displaying"
            if scene.source != "test":
                self._resume = scene.content
                if self._age == SAVE_FRAMES and self.saved != scene.content:
                    self.saved = scene.content
                    self.save_count += 1

            # 必须先定下一帧，再发送其第 0 行。随后到达的内容只改 pending。
            if self.pending is not None:
                self._freeze(self.pending, 0)
                self.pending = None
            else:
                self._freeze(scene, self._age)
            self._shifted = self._next_frame[:ROW_BYTES]
        else:
            start = next_row * ROW_BYTES
            self._shifted = self._frame[start:start + ROW_BYTES]
        self._row = next_row
        return Row(y, scene.serial, data, self._shifted,
                   scene.content.brightness > 0, next_row == 0)
