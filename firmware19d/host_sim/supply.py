"""TUSB320LAI status interpreter. No physical I2C, GPIO or USB traffic."""
from dataclasses import dataclass


@dataclass(frozen=True)
class Observation:
    # Caller must start over after loss of power, an interrupt, or a failed read.
    reg08: int
    reg09: int
    voltage_ok: bool
    fresh: bool
    suspended: bool

    @property
    def advertised_ma(self) -> int | None:
        if any(type(x) is not int or not 0 <= x <= 255 for x in (self.reg08, self.reg09)):
            return None
        if self.voltage_ok is not True or self.fresh is not True or self.suspended is not False:
            return None
        # Attached.SNK only. Reject pending change until cleared and reread.
        if self.reg09 >> 6 != 2 or self.reg09 & 0x10 or self.reg08 & 0x0E:
            return None
        # Do not decode [7:6], that is the source advertisement setting.
        return {1: 1500, 3: 3000}.get((self.reg08 >> 4) & 3)


def display_supply_ok(a: Observation | None, b: Observation | None) -> bool:
    """Conservative host model. Demand consistent fresh reads in the same orientation."""
    return (isinstance(a, Observation) and isinstance(b, Observation)
            and a.advertised_ma is not None and a.advertised_ma == b.advertised_ma
            and (a.reg09 ^ b.reg09) & 0x20 == 0)

