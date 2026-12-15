"""Regression test for shared source textures used by different shader families."""
import json
import struct
import tempfile
import unittest
from collections import Counter
from pathlib import Path

from BuildWorldTiles import cell_geometry
from MakeGlb import write_glb


class SurfaceMaterials(unittest.TestCase):
    def test_shared_diffuse_keeps_separate_lighting_and_vertex_alpha(self):
        class Sources:
            def model(self, *_):
                vertex = dict(position=(0, 0, 0), normal=(0, 0, 1), uv=(0, 0), decal_alpha=72)
                presets = ["gta_decal_glue", "gta_alpha", "gta_decal", "gta_alphatest", "gta_default", "gta_trees"]
                meshes = [dict(material=i, vertices=[vertex] * 3, indices=[0, 1, 2]) for i in range(len(presets))]
                shaders = [dict(preset=p + ".sps", textures=["shared"]) for p in presets]
                return meshes, shaders, [], ""

            def textures(self, *_):
                return {"shared": dict(type="L8", width=1, height=1, bytes="AA==")}

        record = dict(modelHash="test", rotation=(0, 0, 0, 1), position=(0, 0, 0))
        raw, _ = cell_geometry("test", [(record, "")], (0, 0, 0), Sources(), 512, Counter())
        self.assertEqual(len(raw["textures"]), 5)
        materials = raw["materials"]
        self.assertEqual([m["alphaMode"] for m in materials], ["BLEND", "BLEND", "MASK", "OPAQUE", "MASK"])
        self.assertTrue(materials[4]["textures"][0].endswith("_foliage_mask"))
        self.assertNotEqual(materials[2]["textures"], materials[4]["textures"])
        self.assertTrue(materials[0]["textures"][0].endswith("_decal_blend"))
        self.assertNotEqual(materials[0]["textures"], materials[1]["textures"])
        self.assertEqual([v["decal_alpha"] for v in raw["meshes"][0]["vertices"]], [72] * 6)
        self.assertEqual(raw["meshes"][1]["vertices"][0]["decal_alpha"], 255)

        with tempfile.TemporaryDirectory() as output:
            path = Path(output) / "shared.glb"
            write_glb(raw, path)
            data = path.read_bytes()
        length, = struct.unpack_from("<I", data, 12)
        document = json.loads(data[20:20 + length])
        self.assertEqual([item["name"] for item in document["materials"]],
                         [m["textures"][0] for m in materials])
        primitives = document["meshes"][0]["primitives"]
        self.assertTrue(primitives[0]["extras"]["gta4VertexAlpha"])
        self.assertFalse(primitives[1].get("extras", {}).get("gta4VertexAlpha"))


if __name__ == "__main__":
    unittest.main()
