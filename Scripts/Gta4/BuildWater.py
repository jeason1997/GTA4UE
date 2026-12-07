"""Write the original PC water surface topology as a preview mesh."""
import argparse
from bisect import bisect_left
import math
from pathlib import Path

from MakeGlb import write_glb


def build_water(source, output):
    planes = []
    for line in source.read_text(encoding="ascii").splitlines():
        tokens = line.split()
        if not tokens or tokens[0].startswith(("#", ";", "//")):
            continue
        if len(tokens) != 30:
            raise ValueError(f"Unexpected water record with {len(tokens)} fields")
        first, opposite = (tuple(float(v) for v in tokens[i:i + 3]) for i in (0, 21))
        if not all(math.isfinite(v) for v in (*first, *opposite)):
            raise ValueError("Non-finite water surface")
        left, right = sorted(round(p[0] * 1000) for p in (first, opposite))
        bottom, top = sorted(round(p[1] * 1000) for p in (first, opposite))
        if left < right and bottom < top:
            planes.append((left, right, bottom, top, round(first[2] * 100)))
    vertices, indices = [], []
    corner_indices = {}

    def corner(x, y, height):
        key = x, y, height
        if key not in corner_indices:
            corner_indices[key] = len(vertices)
            point = x * 0.001, y * 0.001, height * 0.01
            vertices.append({"position": point, "normal": (0, 0, 1), "uv": point[:2]})
        return corner_indices[key]

    for height in sorted({plane[4] for plane in planes}):
        layer = [plane[:4] for plane in planes if plane[4] == height]
        rows = sorted({edge for _, _, y0, y1 in layer for edge in (y0, y1)})
        columns = sorted({edge for x0, x1, _, _ in layer for edge in (x0, x1)})
        for bottom, top in zip(rows, rows[1:]):
            intervals = sorted((x0, x1) for x0, x1, y0, y1 in layer if y0 <= bottom and y1 >= top)
            merged = []
            for left, right in intervals:
                if merged and left <= merged[-1][1]:
                    merged[-1] = merged[-1][0], max(merged[-1][1], right)
                else:
                    merged.append((left, right))
            for left, right in merged:
                start = bisect_left(columns, left)
                end = bisect_left(columns, right)
                for i in range(start, end):
                    x0, x1 = columns[i:i+2]
                    a, b = corner(x0, bottom, height), corner(x1, bottom, height)
                    c, d = corner(x0, top, height), corner(x1, top, height)
                    indices.extend((a, b, c, b, d, c))
    mesh = {"material": 0, "primitive": "TriangleList", "vertices": vertices, "indices": indices}
    output.parent.mkdir(parents=True, exist_ok=True)
    write_glb({"modelName": output.name, "meshes": [mesh],
               "textures": [], "materials": [{"shader": "Water", "textures": []}]}, output)
    print(f"Original water topology: {len(indices) // 6} quads")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    build_water(args.source, args.output)
