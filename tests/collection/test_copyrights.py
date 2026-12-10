# SPDX-License-Identifier: BSD-2-Clause-Patent
import json
from pathlib import Path
import runpy
import tempfile
import unittest

collection = runpy.run_path(str(Path(__file__).resolve().parents[2] / 'tools/build-support/collection.py'))


class Copyrights(unittest.TestCase):
    def test_upstream_descriptor_of_an_imported_tree_is_not_local(self):
        with tempfile.TemporaryDirectory() as tmp:
            drivers = Path(tmp) / 'drivers'
            tree = drivers / 'soc/usb'
            (tree / 'tooling/kext').mkdir(parents=True)
            (tree / 'ORIGIN.toml').write_text('paths = ["package/Usb", "tooling/kext/Stack.json"]\n')
            bundle = {'name': 'Stack', 'bundle': 'org.example.Stack'}
            (tree / 'Stack.json').write_text(json.dumps({**bundle, 'copyright': 'Copyright 2026 Local'}))
            (tree / 'tooling/kext/Stack.json').write_text(json.dumps(bundle))
            linked = Path(tmp) / 'Stack.json'
            linked.write_text(json.dumps(bundle))
            self.assertEqual(collection['load_copyrights']([linked], drivers),
                             {'org.example.Stack': {'copyright': 'Copyright 2026 Local'}})


if __name__ == '__main__':
    unittest.main()
