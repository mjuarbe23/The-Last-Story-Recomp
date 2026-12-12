"""Launcher label and backward compatibility tests; no GUI display required."""
import sys, unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "launcher"))
import TheLastStoryLauncher as ui

class LauncherLabelTests(unittest.TestCase):
    def test_order_and_runtime_modes(self):
        self.assertEqual(list(ui.SSAO_MODES.items()), [("Off", "off"), ("On", "preview"), ("Scene Mask (For debugging)", "mask")])
    def test_current_labels_roundtrip(self):
        for label in ui.SSAO_MODES:
            self.assertEqual(ui.normalize_ssao_label(label), label)
    def test_legacy_labels(self):
        self.assertEqual(ui.normalize_ssao_label("SSAO preview"), "On")
        self.assertEqual(ui.normalize_ssao_label("Scene mask"), "Scene Mask (For debugging)")
    def test_invalid_labels_default_off(self):
        for value in (None, [], {}, 4, "bad"):
            self.assertEqual(ui.normalize_ssao_label(value), "Off")

if __name__ == "__main__": unittest.main()
