# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Wi-Fi is the built-in en0 from the boot on.

Sm8750Wifi carries the Wi-Fi function's built-in identity and registers at its start, at every level; the controller matches
it, so the interface (and TimeSync's clock identifier, and login behind it) never waits for the firmware or the radio.
"""
import json
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[2]


class WifiEn0(unittest.TestCase):
    def test_controller_matches_the_wifi_function_without_a_gate(self):
        spec = json.loads((ROOT / 'drivers/soc/wifi/Sm8750WifiEthernet.json').read_text())
        self.assertEqual(set(spec['personalities']), {'Sm8750WifiEthernet', 'Sm8750Wifi80211'})
        for name, props in spec['personalities'].items():
            with self.subTest(name):
                self.assertEqual(props['IOProviderClass'], 'Sm8750Wifi')
                self.assertNotIn('IOResourceMatch', props)


if __name__ == '__main__':
    unittest.main()
