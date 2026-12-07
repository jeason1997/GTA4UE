"""Validate generated GLB geometry and normalize invalid source UV values."""
import argparse
import json
import math
import mmap
import struct
from pathlib import Path


def validate_tile(path):
    changed = 0
    with path.open("r+b") as stream, mmap.mmap(stream.fileno(), 0) as data:
        magic, version, declared_length, json_size, json_type = struct.unpack_from("<4sIII4s", data)
        if (magic, version, declared_length, json_type) != (b"glTF", 2, len(data), b"JSON"):
            raise ValueError(f"Invalid GLB header: {path}")
        model = json.loads(data[20:20 + json_size])
        binary_base = 28 + json_size
        for mesh in model["meshes"]:
            for part in mesh["primitives"]:
                accessor = model["accessors"][part["attributes"]["TEXCOORD_0"]]
                view = model["bufferViews"][accessor["bufferView"]]
                if accessor["componentType"] != 5126 or accessor["type"] != "VEC2":
                    raise ValueError(f"Unexpected UV format: {path}")
                start = binary_base + view.get("byteOffset", 0) + accessor.get("byteOffset", 0)
                size = accessor["count"] * 8
                if start + size > len(data):
                    raise ValueError(f"UV buffer outside file: {path}")
                values = data[start:start + size]
                for index, (value,) in enumerate(struct.iter_unpack("<f", values)):
                    if not math.isfinite(value):
                        struct.pack_into("<f", data, start + index * 4, 0.0)
                        changed += 1
        if changed:
            data.flush()
    return changed


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    args = parser.parse_args()
    files = sorted(args.root.rglob("*.glb")) if args.root.is_dir() else [args.root]
    total = 0
    count = 0
    for candidate in files:
        if candidate.name.startswith("WaterSurface"):
            continue
        repaired = validate_tile(candidate)
        count += 1
        if repaired:
            print(f"{candidate}: repaired {repaired} non-finite UV components")
        total += repaired
    print(f"Validated {count} GLB tiles; normalized {total} invalid UV components")


if __name__ == "__main__":
    main()
