"""D1 GPIO35 feedback, deterministic host events only. No GPIO, USB or timer I/O."""

from collections import deque
from dataclasses import asdict, dataclass
import json

from .panel import Panel, Row
from .supply import Observation, display_supply_ok


@dataclass(frozen=True)
class Sample:
    """Caller supplies actual *observations*, including their freshness.

    input_settled and discharged are externally timed checks, not MCU signals.
    rail_ok means U10's VLED_IN is in range, not that VROW has been measured.
    current_ok is evaluated against the current phase (dark or scanning).
    """
    first: Observation | None
    second: Observation | None
    permission: bool
    pg: bool
    ina_fresh: bool
    current_ok: bool
    arm_fb: bool | None
    input_settled: bool = False
    rail_ok: bool = False
    discharged: bool = False


@dataclass(frozen=True)
class Outputs:
    led_in_en: bool
    led_pwr_en: bool
    display_arm: bool
    scan_allowed: bool


@dataclass(frozen=True)
class FaultEvent:
    """One first-cause record per software lock. Sensor data may predate the event."""
    seq: int
    time_ms: int | None
    prior_state: str
    reason: str
    sample_ms: int | None
    sample_pg: bool | None
    sample_arm_fb: bool | None
    sample_cc_ma: int | None
    arm_fall_count: int
    ledpwr: bool = False

    def serial_line(self) -> str:
        payload = dict(type='led_power_fault', **asdict(self))
        return '!' + json.dumps(dict(evt='fault', data=payload), separators=(',', ':'))


class Interlock:
    """Single-threaded gate around Panel. Call update for every sensor event.

    A real interrupt must revoke permission immediately, independent of the
    sensor poll. This model cannot discover an edge the hardware did not report.
    Deadlines are caller-supplied test parameters, not measured device timings.
    """

    def __init__(self, panel: Panel, *, timeout_ms: int):
        if type(timeout_ms) is not int or timeout_ms <= 0:
            raise ValueError('positive test deadline required')
        self.panel = panel
        self.panel.stop()
        self.timeout_ms = timeout_ms
        self.state = 'off'
        self.reason = None
        self.arm_fall_count = 0
        self.fault_count = 0
        self._events = deque(maxlen=16)
        self._sample = None
        self._sample_ms = None
        self._last = -1
        self._since = 0
        self._grant = None

    @property
    def outputs(self) -> Outputs:
        return Outputs(
            self.state not in ('off', 'fault'),
            self.state in ('ramping', 'dark_check', 'arm_wait', 'ready'),
            self.state in ('arm_wait', 'ready'),
            self.state == 'ready' and self.panel.enabled,
        )

    def _enter(self, state: str):
        self.state = state
        self._since = self._last
        return self.outputs

    @property
    def fault_history(self) -> tuple[FaultEvent, ...]:
        """Volatile, oldest first. Clearing the fault lock keeps the history."""
        return tuple(self._events)

    def _trip(self, reason: str, *, asynchronous=False, event_ms=None):
        prior = self.state
        self.panel.stop('fault')
        self._grant = None
        safe = self._enter('fault')
        if prior == 'fault':
            return safe
        self.reason = reason
        self.fault_count += 1
        # Record after revocation. A GPIO edge can occur between input snapshots.
        s = self._sample
        if not asynchronous:
            event_ms = self._last
        elif type(event_ms) is not int or event_ms < max(0, self._last):
            event_ms = None
        if event_ms is not None:
            self._last = event_ms
        self._events.append(FaultEvent(
            self.fault_count, event_ms, prior, reason, self._sample_ms,
            s.pg if s and type(s.pg) is bool else None,
            s.arm_fb if s and type(s.arm_fb) is bool else None,
            s.second.advertised_ma if s and display_supply_ok(s.first, s.second) else None,
            self.arm_fall_count))
        return safe

    def falling_edge(self, now_ms: int | None = None) -> Outputs:
        """Captured unexpected edge remains a fault even if sampled high later."""
        if self.outputs.display_arm:
            self.arm_fall_count += 1
            return self._trip('arm_fell', asynchronous=True, event_ms=now_ms)
        return self.outputs  # expected after explicit withdrawal

    def update(self, now_ms: int, s: Sample, *, command: str = '') -> Outputs:
        """Send 'on', 'off', or 'reset' as separate events, never level triggers."""
        if type(now_ms) is not int or now_ms < 0 or now_ms < self._last:
            return self._trip('bad_clock', asynchronous=True)
        self._last = now_ms
        elapsed = now_ms - self._since
        if not isinstance(s, Sample):
            return self._trip('invalid_sample')
        self._sample = s
        self._sample_ms = now_ms
        if self.state == 'fault':
            if command == 'reset' and s.arm_fb is False and s.discharged is True:
                self.reason = None
                return self._enter('off')  # reset cannot imply a fresh on request
            return self.outputs
        if command == 'off' and self.state not in ('off', 'discharging'):
            self.panel.stop()
            self._grant = None
            return self._enter('discharging')
        if self.state == 'discharging':
            if s.discharged is True and s.arm_fb is False:
                return self._enter('off')
            if elapsed >= self.timeout_ms:
                return self._trip('discharge_timeout')
            return self.outputs
        if self.state == 'off' and command != 'on':
            return self.outputs
        if s.permission is not True:
            return self._trip('not_authorized')
        if s.pg is not True:
            return self._trip('pg_low')
        if not display_supply_ok(s.first, s.second):
            return self._trip('cc_invalid')
        # Also catch a transition between two internally consistent sample pairs.
        grant = (s.second.advertised_ma, s.second.reg09 & 0x20)
        if self._grant is not None and grant != self._grant:
            return self._trip('cc_changed')
        if s.ina_fresh is not True:
            return self._trip('ina_invalid')
        if s.current_ok is not True:
            return self._trip('current_fault')
        if type(s.arm_fb) is not bool:
            return self._trip('arm_unknown')
        if not self.outputs.display_arm and s.arm_fb:
            return self._trip('arm_stuck_high')
        if self.state == 'off':
            self._grant = grant
            return self._enter('input')
        if self.state in ('input', 'ramping', 'arm_wait') and elapsed >= self.timeout_ms:
            return self._trip(self.state + '_timeout')
        if self.state == 'input':
            if s.input_settled is True:
                return self._enter('ramping')
        elif self.state == 'ramping':
            if s.rail_ok is True:
                return self._enter('dark_check')
        elif s.rail_ok is not True:
            return self._trip('rail_lost')
        elif self.state == 'dark_check':
            if elapsed >= 100:
                return self._enter('arm_wait')  # both OE_N and BLANK still high
        elif self.state == 'arm_wait':
            if elapsed > 0 and s.arm_fb is True:
                self.panel.authorize(supply_ok=True, permission=s.permission,
                                     quiet_ms=100, current_ok=s.current_ok, arm_fb=s.arm_fb)
                return self._enter('ready')
        elif self.state == 'ready':
            if not s.arm_fb:
                return self._trip('arm_lost')
            if not self.panel.enabled:
                return self._trip('scan_stopped')
        return self.outputs

    def tick(self, *, transfer_ok: bool = True) -> Row | None:
        if not self.outputs.scan_allowed:
            return None
        row = self.panel.tick(transfer_ok=transfer_ok)
        if row is None:
            self._trip('scan_stopped', asynchronous=True)
        return row
