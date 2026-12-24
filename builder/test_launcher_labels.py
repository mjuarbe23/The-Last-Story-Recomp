"""Launcher label and backward compatibility tests; no GUI display required."""
import sys, unittest, json, tempfile
from unittest.mock import patch
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "launcher"))
import TheLastStoryLauncher as ui

class LauncherLabelTests(unittest.TestCase):
    def test_installed_release(self):
        with tempfile.TemporaryDirectory() as t:
            root=Path(t);project=root/"pc-thelaststory";early=project/"build/unified-graphics-r2"
            early.mkdir(parents=True)
            self.assertEqual(ui.installed_release(project),"0.1.0")
            receipt=early/"Early-Integration.json"
            d={"optimization_candidate":ui.RELEASE_CANDIDATE,"source_manifest_sha256":ui.RELEASE_SOURCE_SHA256,"release_version":"0.1.1-rc1"}
            receipt.write_text(json.dumps(d))
            from types import SimpleNamespace
            with patch.object(ui.graphics_launch,"resolve_runtime",return_value=SimpleNamespace(executable=early/"wiiboot.exe")):
                self.assertEqual(ui.installed_release(project),"0.1.1")
                d.pop("release_version");receipt.write_text(json.dumps(d))
                self.assertEqual(ui.installed_release(project),"unknown")
                (root/"BUILD-COMPLETED-NOT-HARDWARE-VERIFIED.txt").write_text("v0.1.1 RC1 source build completed; test")
                self.assertEqual(ui.installed_release(project),"0.1.1")
                d["source_manifest_sha256"]="bad";receipt.write_text(json.dumps(d))
                self.assertEqual(ui.installed_release(project),"unknown")
                receipt.write_text("{}")
                self.assertEqual(ui.installed_release(project),"0.1.0")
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
