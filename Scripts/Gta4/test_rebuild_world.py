"""Offline tests for rebuild receipts and legacy slot classification."""
import json
import struct
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import RebuildWorld as rebuild
from MigrateSurfaceDecals import classify


class RebuildTests(unittest.TestCase):
    def test_mixed_shader_slots_are_not_migrated(self):
        usage = {"a": {"shared": {True}, "glass": {False}, "mixed": {True, False}},
                 "b": {"shared": {False}}}
        self.assertEqual(classify(usage), {"a": ["t_shared_blend"], "b": []})

    def test_tree_and_fence_sharing_a_mask_stay_separate(self):
        usage = {"a": {"tree": {True}, "fence": {False}, "mixed": {True, False}},
                 "b": {"tree": {False}}}
        self.assertEqual(classify(usage, "mask"), {"a": ["t_tree_mask"], "b": []})

    def test_receipts_detect_stale_inputs_and_same_length_corruption(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            content = root / "Content"
            with patch.multiple(rebuild, CONTENT=content, WORLD=root, ASSETS=content / "Gta4World"):
                source = root / "detail_1_n1_v3.glb"
                source.write_bytes(b"geometry")
                mesh = rebuild.package(source)
                mesh.parent.mkdir(parents=True)
                mesh.write_bytes(b"mesh")
                material = mesh.with_name("material.uasset")
                material.write_bytes(b"original")
                rebuild.record(source, "one")
                self.assertTrue(rebuild.ready(source, "one", deep=True))
                self.assertFalse(rebuild.ready(source, "two", deep=True))
                material.write_bytes(b"tampered")
                self.assertFalse(rebuild.ready(source, "one", deep=True))
                material.unlink()
                self.assertFalse(rebuild.ready(source, "one"))
                rebuild.receipt(source).write_text("{")
                self.assertFalse(rebuild.ready(source, "one"))

    def test_only_asphalt_uses_wetness(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "test.glb"
            data = json.dumps({"materials": [{"name": "rock"},
                {"name": "road", "extras": {"gta4WeatherSurface": "asphalt"}}]}).encode()
            header = struct.pack("<4sIII4s", b"glTF", 2, len(data) + 20, len(data), b"JSON")
            path.write_bytes(header + data)
            self.assertEqual(rebuild.weather_slots(path), ["road"])
            path.write_bytes(header)
            with self.assertRaises(ValueError):
                rebuild.weather_slots(path)


if __name__ == "__main__":
    unittest.main()
