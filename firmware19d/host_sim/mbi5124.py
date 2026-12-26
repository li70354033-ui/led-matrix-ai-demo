"""Logic analyser reference, no pin I/O. MBI5124 VA.01 Table p.12."""
from typing import NamedTuple


class Pins(NamedTuple):
    clk: int
    sdi: int
    le: int
    oe_n: int = 1
    row_blank: int = 1


def burst(payload: bytes, *, red_config=False) -> tuple[Pins, ...]:
    """Three serial devices. Input order is wire order, before any GPIO mapping."""
    if type(payload) is not bytes or len(payload) != 6:
        raise ValueError("expected 48 serial bits")
    samples = [Pins(0, 0, 0)]
    for n in range(48):
        bit = (payload[n // 8] >> (7 - n % 8)) & 1
        le = int(red_config and n >= 44)
        samples.extend(Pins(clock, bit, le) for clock in (0, 1, 0))
    if not red_config:
        samples.append(Pins(0, bit, 1))
    samples.extend((Pins(0, bit, 0), Pins(0, 0, 0)))
    return tuple(samples)


def initialize_red() -> tuple[Pins, ...]:
    return burst(bytes.fromhex('7D6B') * 3, red_config=True) + burst(bytes(6))


def decode(samples):
    """Extract (LE-qualified clock count, 48-bit word) at LE falling edges."""
    result = []
    prev = Pins(0, 0, 0)
    value = count = qualified = 0
    for p in samples:
        if not p.oe_n or not p.row_blank:
            raise ValueError("unblanked initialization")
        if prev.clk == 0 and p.clk == 1:
            if p.sdi != prev.sdi or p.le != prev.le:
                raise ValueError("data or latch edge at sampling instant")
            value = value * 2 + p.sdi
            count += 1
            qualified += p.le
        if prev.le and not p.le:
            if count != 48 or p.clk or qualified not in (0, 4):
                raise ValueError("unexpected latch command")
            result.append((qualified, value.to_bytes(6, "big")))
            value = count = qualified = 0
        prev = p
    if count or prev.le or prev.clk:
        raise ValueError("incomplete command")
    return result

