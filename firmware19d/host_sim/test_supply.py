import unittest
from dataclasses import replace
from .supply import Observation, display_supply_ok
from .panel import Panel
from .render import Matrix16


class SupplyTest(unittest.TestCase):
    valid = Observation(0x10, 0x80, True, True, False)

    def test_all_register_pairs(self):
        for x in range(256):
            for y in range(256):
                # Exact allow list with non-policy bits masked out.
                expected = {0x10: 1500, 0x30: 3000}.get(x & 0x3e) if y & 0xd0 == 0x80 else None
                self.assertEqual(Observation(x, y, True, True, False).advertised_ma, expected)

    def test_changes_invalid_and_suspend(self):
        for x in [None, 1, False] + [replace(self.valid, **kw) for kw in (
            {'fresh': False}, {'suspended': True}, {'voltage_ok': False},
            {'reg08': 0x00}, {'reg08': 0x20}, {'reg08': 0xc0}, {'reg09': 0x90},
            {'reg09': 0xA0}, {'reg08': 0x30}, {'reg08': -1}, {'reg09': 384})]:
            self.assertFalse(display_supply_ok(self.valid,x))
            self.assertFalse(display_supply_ok(x,self.valid))
        for mode in (0x10, 0x30):
            for state in (0x80, 0xA0):
                x = replace(self.valid, reg08=mode, reg09=state)
                self.assertTrue(display_supply_ok(x,x))

    def test_power_loss_during_scan(self):
        board=Panel(Matrix16())
        def update(a,b):
            return board.authorize(supply_ok=display_supply_ok(a,b), permission=True,
                                   quiet_ms=100,current_ok=True,arm_fb=True)
        update(self.valid,self.valid)
        self.assertTrue(board.tick().oe_allowed)
        self.assertEqual(update(self.valid,replace(self.valid,reg08=0)), 'blocked')
        self.assertFalse(board.enabled)
        self.assertIsNone(board.active)

