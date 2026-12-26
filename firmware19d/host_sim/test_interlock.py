"""Synthetic D1 power events. No hardware assumptions about timeouts or GPIO latency."""
from dataclasses import replace
from itertools import product
import json
import unittest

from .interlock import Interlock, Outputs, Sample
from .panel import Panel
from .render import Matrix16
from .supply import Observation


OFF = Outputs(False, False, False, False)
INPUT = Outputs(True, False, False, False)
BUCK = Outputs(True, True, False, False)
ARMED_BLANK = Outputs(True, True, True, False)
RUN = Outputs(True, True, True, True)
CC = Observation(0x30, 0x80, True, True, False)
COLD = Sample(CC, CC, permission=True, pg=True, ina_fresh=True, current_ok=True, arm_fb=False)
SETTLED = replace(COLD, input_settled=True)
DARK = replace(SETTLED, rail_ok=True)
GOOD = replace(DARK, arm_fb=True)


class InterlockTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.font = Matrix16()

    def setUp(self):
        self.panel = Panel(self.font)
        self.gate = Interlock(self.panel, timeout_ms=20)  # deliberately synthetic
        self.assertEqual(self.gate.outputs, OFF)

    def arm(self):
        g = self.gate
        self.assertEqual(g.update(0, COLD, command='on'), INPUT)
        self.assertEqual(g.update(1, COLD), INPUT)
        self.assertEqual(g.update(2, SETTLED), BUCK)
        self.assertEqual(g.update(4, DARK), BUCK)
        self.assertEqual(g.update(103, DARK), BUCK)
        self.assertEqual(g.update(104, DARK), ARMED_BLANK)
        self.assertFalse(self.panel.enabled)
        self.assertIsNone(g.tick())

    def run_display(self):
        self.arm()
        self.assertEqual(self.gate.update(105, GOOD), RUN)
        self.assertTrue(self.gate.tick().oe_allowed)

    def locked(self, reason):
        self.assertEqual(self.gate.outputs, OFF)
        self.assertEqual(self.gate.reason, reason)
        self.assertEqual(self.gate.state, 'fault')
        self.assertIsNone(self.gate.tick())
        self.assertIsNone(self.panel.active)
        self.assertFalse(self.panel.enabled)

    def test_only_fresh_post_request_high_starts_scan(self):
        self.arm()
        self.assertEqual(self.gate.update(104, GOOD), ARMED_BLANK)
        self.assertEqual(self.gate.update(105, DARK), ARMED_BLANK)
        self.assertEqual(self.gate.update(106, GOOD), RUN)
        self.assertEqual(self.gate.tick().index, 0)

    def test_panel_refuses_absent_feedback(self):
        args = dict(supply_ok=True, permission=True, quiet_ms=100, current_ok=True)
        self.assertEqual(self.panel.authorize(**args), 'arm_unconfirmed')
        for value in (None, False, 1):
            self.assertEqual(self.panel.authorize(**args, arm_fb=value), 'arm_unconfirmed')
            self.assertIsNone(self.panel.tick())

    def test_wait_deadlines(self):
        self.gate.update(0, COLD, command='on')
        self.gate.update(20, SETTLED)
        self.locked('input_timeout')
        self.setUp()
        self.gate.update(0, COLD, command='on')
        self.gate.update(1, SETTLED)
        self.gate.update(21, DARK)
        self.locked('ramping_timeout')
        self.setUp()
        self.arm()
        self.gate.update(124, GOOD)
        self.locked('arm_wait_timeout')

    def test_unexpected_high_and_unknown_are_faults(self):
        cc = replace(CC, reg08=0)
        self.gate.update(0, replace(COLD, first=cc, second=cc), command='on')
        self.locked('cc_invalid')
        self.setUp()
        self.gate.update(0, GOOD, command='on')
        self.locked('arm_stuck_high')
        self.setUp()
        self.arm()
        self.gate.update(105, replace(GOOD, arm_fb=None))
        self.locked('arm_unknown')

    def test_edge_latched_before_or_during_scan(self):
        for scanning in (False, True):
            self.setUp()
            self.arm()
            if scanning:
                self.gate.update(105, GOOD)
                self.gate.tick()
            self.assertEqual(self.gate.falling_edge(), OFF)
            self.assertEqual(self.gate.arm_fall_count, 1)
            self.gate.update(106, GOOD, command='on')
            self.gate.update(107, GOOD, command='reset')
            self.locked('arm_fell')
            self.gate.update(108, COLD, command='reset')
            self.locked('arm_fell')
            self.assertEqual(self.gate.update(109, replace(COLD, discharged=True),
                                              command='reset'), OFF)
            self.assertEqual(self.gate.update(110, COLD), OFF)
            self.assertEqual(self.gate.update(111, COLD, command='on'), INPUT)

    def test_poll_detects_missed_interrupt_and_spi_failure(self):
        self.run_display()
        self.gate.update(106, DARK)
        self.locked('arm_lost')
        self.setUp()
        self.run_display()
        self.assertIsNone(self.gate.tick(transfer_ok=False))
        self.locked('scan_stopped')

    def test_cc_drop_even_with_two_matching_new_samples(self):
        for change, fault in [({'reg08': 0x10}, 'cc_changed'), # 3 A -> 1.5 A
                              ({'reg08': 0}, 'cc_invalid'),     # -> Default
                              ({'reg09': 0x90}, 'cc_invalid'),  # interrupt pending
                              ({'reg09': 0xa0}, 'cc_changed'),  # orientation change
                              ({'suspended': True}, 'cc_invalid'),
                              ({'fresh': False}, 'cc_invalid')]:
            with self.subTest(change=change):
                self.setUp()
                self.run_display()
                cc = replace(CC, **change)
                self.gate.update(106, replace(GOOD, first=cc, second=cc))
                self.gate.update(107, GOOD)
                self.locked(fault)

    def test_no_bypass_at_arm_or_during_scan(self):
        for scanning, bits in product((False, True), product((False, True), repeat=6)):
            self.setUp()
            self.arm()
            if scanning:
                self.gate.update(105, GOOD)
            permission, pg, ina, current, rail, cc_valid = bits
            obs = replace(GOOD, permission=permission, pg=pg, ina_fresh=ina,
                          current_ok=current, rail_ok=rail, second=CC if cc_valid else None)
            with self.subTest(scanning=scanning, bits=bits):
                self.assertEqual(self.gate.update(106, obs), RUN if all(bits) else OFF)
                self.assertEqual(self.gate.tick() is not None, all(bits))

    def test_stop_first_blank_then_discharge_then_off(self):
        self.run_display()
        self.assertEqual(self.gate.update(106, GOOD, command='off'), INPUT)
        self.assertEqual(self.gate.falling_edge(), INPUT)
        self.assertEqual(self.gate.arm_fall_count, 0)
        self.assertIsNone(self.gate.tick())
        self.assertEqual(self.gate.update(107, DARK, command='on'), INPUT)
        self.assertEqual(self.gate.update(108, replace(COLD, discharged=True)), OFF)
        self.assertEqual(self.gate.state, 'off')

    def test_discharge_timeout_and_clock_reversal(self):
        self.run_display()
        self.gate.update(106, GOOD, command='off')
        self.gate.update(126, GOOD)
        self.locked('discharge_timeout')
        self.setUp()
        self.run_display()
        self.gate.update(102, GOOD)
        self.locked('bad_clock')

    def test_edge_record_uses_separate_event_and_sample_times(self):
        self.run_display()
        self.gate.falling_edge(108)
        self.locked('arm_fell')
        record, = self.gate.fault_history
        line = record.serial_line()
        self.assertTrue(line.startswith('!'))
        self.assertEqual(json.loads(line[1:]), {'evt': 'fault', 'data': {
            'type': 'led_power_fault', 'seq': 1, 'time_ms': 108, 'sample_ms': 105,
            'sample_arm_fb': True, 'sample_pg': True, 'sample_cc_ma': 3000,
            'prior_state': 'ready', 'reason': 'arm_fell', 'arm_fall_count': 1,
            'ledpwr': False}})
        self.gate.update(109, replace(GOOD, pg=False))
        self.gate.update(110, replace(COLD, discharged=True), command='reset')
        self.assertIsNone(self.gate.reason)
        self.assertEqual(self.gate.fault_history, (record,))

    def test_pg_low_does_not_invent_overvoltage_diagnosis(self):
        self.run_display()
        self.gate.update(106, replace(GOOD, pg=False))
        self.locked('pg_low')
        event, = self.gate.fault_history
        self.assertEqual((event.time_ms, event.sample_ms, event.sample_pg), (106,106,False))
        self.assertEqual(event.reason, 'pg_low')
        self.gate.update(107, GOOD, command='on')
        self.assertEqual(self.gate.fault_count, 1)
        self.assertEqual(self.gate.fault_history, (event,))

    def test_bounded_history_rearms_only_after_explicit_reset(self):
        for i in range(18):
            self.gate.update(2*i, replace(COLD, arm_fb=True), command='on')
            self.gate.update(2*i+1, replace(COLD, discharged=True), command='reset')
        self.assertEqual(self.gate.fault_count, 18)
        self.assertEqual([e.seq for e in self.gate.fault_history], list(range(3,19)))
        self.assertFalse(self.panel.enabled)
        self.assertEqual(Interlock(self.panel, timeout_ms=20).fault_history, ())


if __name__ == '__main__':
    unittest.main()
