"""Asset integrity tests; no TensorFlow, training, network or FPGA access."""
import importlib.util
from pathlib import Path
import shutil
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("mnist_assets", ROOT / "tools/mnist_assets.py")
assets = importlib.util.module_from_spec(spec)
spec.loader.exec_module(assets)


class PretrainedAssets(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.workspace = tempfile.TemporaryDirectory(prefix="mnist-asset-test-")
        cls.original = assets.MODEL
        assets.MODEL = Path(cls.workspace.name) / "model"
        shutil.copytree(cls.original, assets.MODEL)

    @classmethod
    def tearDownClass(cls):
        assets.MODEL = cls.original
        cls.workspace.cleanup()

    def test_pinned_inventory_and_examples(self):
        manifest = assets.check_import()
        self.assertEqual(manifest["commit"], assets.COMMIT)
        self.assertEqual(len(assets.check_examples()), 10)
        self.assertEqual(assets.check_input_mapping(), 256)

    def test_parameter_tampering_fails_closed(self):
        path = assets.MODEL / "upstream/weights_mem/conv1_weights.mem"
        original = path.read_bytes()
        try:
            path.write_bytes((b"01" if original[:2] != b"01" else b"02") + original[2:])
            with self.assertRaisesRegex(ValueError, "Changed asset"):
                assets.check_import()
        finally:
            path.write_bytes(original)

    def test_unlisted_asset_fails_closed(self):
        path = assets.MODEL / "upstream/weights_mem/extra.mem"
        try:
            path.write_text("00\n")
            with self.assertRaisesRegex(ValueError, "Unlisted or missing"):
                assets.check_import()
        finally:
            path.unlink()

    def test_official_test_data_requires_pinned_checksum(self):
        directory = Path(self.workspace.name) / "bad-idx"
        directory.mkdir()
        (directory / "t10k-images-idx3-ubyte.gz").write_bytes(b"not official MNIST")
        with self.assertRaisesRegex(ValueError, "Official MNIST checksum mismatch"):
            assets.check_official(directory, [])


if __name__ == "__main__":
    unittest.main()
