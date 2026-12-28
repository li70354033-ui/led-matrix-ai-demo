"""Offline NVS-boundary tests of the production D1 store, display and policy.

The mock supplies known SHA-256 test vectors and can fail reads, staging or
commit. It does not exercise a real flash chip, radio or PSA implementation.
"""
import hashlib
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

from .render import FONT_PATH
from .test_d1_power import build


class StoreTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory(prefix='d1-store-')
        cls.addClassCleanup(temp.cleanup)
        cls.root = Path(temp.name)
        for name in ['esp_crc.h', 'nvs.h', 'psa/crypto.h']:
            header = cls.root / name
            header.parent.mkdir(exist_ok=True)
            header.touch()
        vectors = []
        for i, token in enumerate(['0123456789abcdef' * 2, 'fedcba9876543210' * 2,
                                   '0123456789abcdef' * 2 + '0']):
            raw = token[-32:] if i == 2 else token
            digest = ','.join(map(str, hashlib.sha256(raw.encode('ascii')).digest()))
            vectors.append(f'#define TOKEN{i} "{raw}"\nstatic const uint8_t sha{i}[] = {{{digest}}};')
        (cls.root / 'vectors.h').write_text('\n'.join(vectors) + '\n', encoding='ascii')
        src = Path(__file__).resolve().parents[1] / 'main' / 'd1_network.c'
        validator = src.read_text(encoding='utf8').split('typedef struct {', 1)[0]
        assert 'bool d1_network_config_valid(' in validator
        (cls.root / 'network_validator.inc').write_text(validator, encoding='utf8')
        shutil.copyfile(FONT_PATH, cls.root / 'font.bin')
        build(cls.root, 'store_hal.c')

    def check_case(self, case):
        subprocess.run([self.root / 'closed.exe', case], cwd=self.root, check=True, timeout=10)

    def test_phone_first_uid_two_commits_and_power_interrupt(self):
        self.check_case('phone_first')

    def test_phone_replace_exact_account_and_preserve_wired_token(self):
        self.check_case('phone_replace')

    def test_phone_wifi_only_preserves_existing_uid_across_reboot(self):
        self.check_case('phone_wifi')

    def test_phone_cancel_revokes_both_stages_without_disabling_wired_trial(self):
        self.check_case('phone_cancel')

    def test_phone_storage_failure_each_phase_and_pairing_rotation(self):
        self.check_case('phone_failure')

    def test_preferences_without_text_keep_greeting_until_first_cloud_message(self):
        self.check_case('play_blank')

    def test_v2_max_text_to_v3_preferences_origin_dedup_and_binding_isolation(self):
        self.check_case('play_migration')

    def test_scene_power_guard_staging_interruption_and_atomic_failures(self):
        self.check_case('play_failure')

    def test_invalid_scene_checksum_length_utf8_and_settings_fall_back(self):
        self.check_case('play_invalid')

    def test_scene_rejects_invalid_and_unnormalized_input_before_flash(self):
        self.check_case('play_guard')

    def test_unavailable_nvs_and_invalid_records(self):
        self.check_case('invalid')

    def test_cloud_text_limits_local_exclusion_dedup_and_dark_restore(self):
        self.check_case('inbox')

    def test_v1_144_crc_migration_v2_1024_utf8_dedup_and_failure_recovery(self):
        self.check_case('migration')

    def test_normalized_text_restores_exactly_and_deduplicates(self):
        self.check_case('replacement')

    def test_off_only_write_faults_and_last_good_on_full_nvs_or_commit_failure(self):
        self.check_case('writes')

    def test_snake_record_isolated_guarded_and_validated(self):
        self.check_case("snake")

    def test_game_record_limits_dedup_and_legacy_snake_abi(self):
        self.check_case('arcade')

    def test_game_record_crc_length_range_and_cross_game_isolation(self):
        self.check_case('arcade_invalid')

    def test_game_record_power_guard_and_write_failure_recovery(self):
        self.check_case('arcade_guard')

    def test_pairing_token_validation_and_crypto_failures(self):
        self.check_case('pair')

    def test_trial_save_failure_last_good_and_repair(self):
        self.check_case('trial')

    def test_usb_profile_has_no_ap_rights_and_keeps_later_pairing(self):
        self.check_case('usb')

    def test_invalid_binding_survives_cloud_restore_and_rotation_cancels_trial(self):
        self.check_case('repair')


if __name__ == '__main__':
    unittest.main()
