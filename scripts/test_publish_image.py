import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

from publish_image import publish_image


class ImageRetentionTest(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.source = Path(temp.name) / "packed.img"
        self.current = Path(temp.name) / "images" / "boot.img"
        self.current.parent.mkdir()
        self.history = self.current.parent / "history"

    def build(self, content):
        self.source.write_bytes(content)
        publish_image(self.source, self.current)

    def versions(self):
        older = sorted(self.history.glob("build-*.img"), reverse=True)
        return [p.read_bytes() for p in [self.current, *older]]

    def test_rotation_and_rebuilds(self):
        self.build(b"A")
        manual = self.history / "manual.img"
        manual.write_bytes(b"manual")
        for content in (b"B", b"C", b"C"):
            self.build(content)
        self.assertEqual(self.versions(), [b"C", b"B", b"A"])
        self.build(b"D")
        self.assertEqual(self.versions(), [b"D", b"C", b"B"])
        self.build(b"B")
        self.assertEqual(self.versions(), [b"B", b"D", b"C"])
        self.build(b"E")
        self.assertEqual(self.versions(), [b"E", b"B", b"D"])
        self.assertEqual(manual.read_bytes(), b"manual")

    def test_failed_build_preserves_previous_images(self):
        for content in (b"A", b"B", b"C"):
            self.build(content)
        with self.assertRaises(ValueError):
            self.build(b"")
        with patch("publish_image.shutil.copy2", side_effect=OSError("disk full")):
            with self.assertRaises(OSError):
                self.build(b"D")
        self.assertEqual(self.versions(), [b"C", b"B", b"A"])


if __name__ == "__main__":
    unittest.main()
