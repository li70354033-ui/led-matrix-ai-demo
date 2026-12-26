"""Independent serial command checks. No real board access."""
import unittest
from .mbi5124 import burst, decode, initialize_red


class RedDriverTest(unittest.TestCase):
    def test_init_then_zeros(self):
        bits = '0111110101101011'
        self.assertEqual(decode(initialize_red()),
                         [(4, int(bits*3, 2).to_bytes(6, 'big')), (0, bytes(6))])

    def test_latch_only(self):
        for k in range(48):
            row = (1 << k).to_bytes(6, 'big')
            self.assertEqual(decode(burst(row)), [(0, row)])

    def test_invalid(self):
        with self.assertRaises(ValueError):
            burst(bytes(5))
        trace = list(initialize_red())
        for i, p in enumerate(trace):
            if p.le:
                break
        for wrong in (trace[:i], trace[:i]+trace[i+3:], [p._replace(oe_n=0)]+trace):
            with self.assertRaises(ValueError):
                decode(wrong)

