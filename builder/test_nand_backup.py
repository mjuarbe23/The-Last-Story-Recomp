"""First-launch NAND regression tests; no game assets or GPU required."""
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'launcher'))
import tls_nand_backup as n


class NandBackupTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.nand = self.root / 'nand'
        self.nand.mkdir()
        self.backups = self.root / 'backups' / 'auto-nand'
        self.save = self.nand / n.SAVE_REL

    def create_save(self, payload=b'original save'):
        self.save.parent.mkdir(parents=True, exist_ok=True)
        self.save.write_bytes(payload)

    def test_fresh_nand_and_retry_before_first_save(self):
        first = n.backup(self.nand, self.backups)
        self.assertFalse(self.save.exists())
        self.assertFalse((first / n.SAVE_REL).exists())
        self.assertIn('not created yet', (first / 'BACKUP_INFO.txt').read_text())
        self.save.parent.mkdir(parents=True)
        (self.nand / 'tmp').mkdir()
        second = n.backup(self.nand, self.backups)
        self.assertTrue((second / n.SAVE_REL.parent).is_dir())
        self.assertFalse(self.save.exists())

    def test_existing_save_backed_up_then_missing_blocked(self):
        self.create_save()
        target = n.backup(self.nand, self.backups)
        self.assertEqual((target / n.SAVE_REL).read_bytes(), self.save.read_bytes())
        self.assertIn(n.sha256(self.save), (target / 'BACKUP_INFO.txt').read_text())
        self.save.unlink()
        with self.assertRaisesRegex(OSError, 'previous backup'):
            n.backup(self.nand, self.backups)
        self.assertFalse(self.save.exists())
        self.assertEqual((target / n.SAVE_REL).read_bytes(), b'original save')

    def test_previous_save_record_remains_evidence(self):
        self.create_save()
        target = n.backup(self.nand, self.backups)
        (target / n.SAVE_REL).unlink()
        self.save.unlink()
        with self.assertRaisesRegex(OSError, 'previous backup'):
            n.backup(self.nand, self.backups)

    def test_independent_backend_first_launch(self):
        self.create_save()
        n.backup(self.nand, self.backups)
        vk = self.root / 'vk-nand'
        vk.mkdir()
        target = n.backup(vk, self.root / 'backups' / 'auto-nand-vulkan-r2')
        self.assertFalse((target / n.SAVE_REL).exists())
        self.assertEqual(self.save.read_bytes(), b'original save')

    def test_directory_at_save_path_rejected(self):
        self.save.mkdir(parents=True)
        with self.assertRaisesRegex(OSError, 'not a regular file'):
            n.backup(self.nand, self.backups)

    def test_hash_failure_preserves_live_save(self):
        self.create_save()
        with patch.object(n, 'sha256', side_effect=['one', 'two']):
            with self.assertRaisesRegex(OSError, 'SHA-256 mismatch'):
                n.backup(self.nand, self.backups)
        self.assertEqual(self.save.read_bytes(), b'original save')
        self.assertEqual(list(self.backups.iterdir()), [])

    def test_copy_failure_blocks_first_launch(self):
        with patch.object(n.shutil, 'copytree', side_effect=OSError('disk full')):
            with self.assertRaisesRegex(OSError, 'disk full'):
                n.backup(self.nand, self.backups)
        self.assertFalse(self.save.exists())
        self.assertEqual(list(self.backups.iterdir()), [])

    def test_overlap_rejected(self):
        for path in (self.nand, self.nand / 'backups', self.root):
            with self.assertRaises(ValueError):
                n.backup(self.nand, path)

    def test_missing_nand_rejected(self):
        with self.assertRaisesRegex(OSError, 'directory missing'):
            n.backup(self.root / 'missing', self.backups)


if __name__ == '__main__':
    unittest.main(verbosity=2)
