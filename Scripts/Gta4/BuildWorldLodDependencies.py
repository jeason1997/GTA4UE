"""Export road and terrain LOD dependencies crossing native placement cells."""
import argparse
import json
import math
import re
from pathlib import Path

from BuildWorldTiles import lod_links


SURFACE = re.compile(r"road|ground|terrain|bridge|pulask|highway|street|sidewalk|rail|track", re.I)


def surface_dependencies(index, tile_size):
    result = set()
    for child, parent in lod_links(index).items():
        child_data = index["groups"][child[0]]["instances"][child[1]]
        parent_data = index["groups"][parent[0]]["instances"][parent[1]]
        labels = [index["definitions"].get(item["modelHash"], {}).get("name", "")
                  for item in (child_data, parent_data)]
        if not any(SURFACE.search(label) for label in labels):
            continue
        child_xy = child_data["position"][:2]
        parent_cell = tuple(math.floor(v / tile_size) for v in parent_data["position"][:2])
        child_cell = tuple(math.floor(v / tile_size) for v in child_xy)
        if child_cell != parent_cell:
            result.add((*parent_cell, *child_cell, *child_xy))
    return {"tileSize": tile_size, "edges": sorted(result)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("index", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--tile-size", type=int, default=512)
    args = parser.parse_args()
    index = json.loads(args.index.read_text(encoding="utf-8"))
    data = surface_dependencies(index, args.tile_size)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    temporary = args.output.with_suffix(".json.tmp")
    temporary.write_text(json.dumps(data, separators=(",", ":")), encoding="utf-8")
    temporary.replace(args.output)
    print(f"Preserved {len(data['edges'])} cross-cell road and terrain LOD dependencies")


if __name__ == "__main__":
    main()
