"""Index original base-game map placements and their local drawable sources."""
import argparse
import json
import math
import re
import struct
import zlib
from collections import Counter
from pathlib import Path

from ReadImg import ImgArchive
from DecodeRsc import DRAWABLE, Resource, dictionary_drawables


WPL_HEADER_SIZE = 68
WPL_INSTANCE = struct.Struct("<7fIiiif")



def model_hash(name):
    value = 0
    for char in name.lower().encode("ascii"):
        value = (value + char) & 0xffffffff
        value = (value + (value << 10)) & 0xffffffff
        value ^= value >> 6
    value = (value + (value << 3)) & 0xffffffff
    value ^= value >> 11
    return (value + (value << 15)) & 0xffffffff


def parse_wpl(data):
    version, count = struct.unpack_from("<II", data)
    end = WPL_HEADER_SIZE + count * WPL_INSTANCE.size
    if version != 3 or end > len(data):
        raise ValueError(f"Invalid WPL instances: version={version}, count={count}")
    records = []
    for record in WPL_INSTANCE.iter_unpack(data[WPL_HEADER_SIZE:end]):
        x, y, z, qx, qy, qz, qw, hash_value, flags, lod, _, _ = record
        if not all(map(math.isfinite, record[:7])):
            raise ValueError("Non-finite WPL transform")
        records.append({"modelHash": f"{hash_value:08x}", "position": [x, y, z],
                        "rotation": [qx, qy, qz, qw], "lod": lod, "flags": flags})
    return records


def read_definitions(game):
    paths = sorted((game / "pc/data/maps").rglob("*.ide"))
    paths.extend(sorted((game / "common/data").glob("*.ide")))
    definitions, parents, interiors = {}, {}, {}
    for path in paths:
        section = None
        interior = None
        for line in path.read_text(encoding="latin-1").splitlines():
            fields = [field.strip().casefold() for field in line.split("#", 1)[0].split(",")]
            if len(fields) == 1:
                marker = fields[0]
                if section in ("mlo", "mlo_rooms") and marker == "mloend":
                    section, interior = "mlo", None
                elif section == "mlo" and marker in ("mloroomstart", "mloportalstart"):
                    section = "mlo_rooms"
                elif marker and section != "mlo_rooms":
                    section = marker
            elif section in ("objs", "tobj") and len(fields) >= 4:
                try:
                    distance = float(fields[2])
                    hash_value = model_hash(fields[0])
                    sphere = [float(v) for v in fields[11:15]]
                except (ValueError, UnicodeError):
                    continue
                definitions[f"{hash_value:08x}"] = {
                    "name": fields[0], "dictionary": fields[1], "drawDistance": distance,
                    "sphere": sphere, "source": path.relative_to(game).as_posix()
                }
            elif section == "txdp" and len(fields) == 2 and all(fields):
                parents[fields[0]] = fields[1]
            elif section == "mlo":
                values = fields[:-1] if not fields[-1] else fields
                try:
                    if interior is None and len(values) == 8:
                        key = f"{model_hash(values[0]):08x}"
                        interior = {"name": values[0], "source": path.relative_to(game).as_posix(),
                                    "children": []}
                        interiors[key] = interior
                    elif interior is not None and len(values) == 10:
                        transform = [float(value) for value in values[1:8]]
                        if all(map(math.isfinite, transform)):
                            interior["children"].append({
                                "modelHash": f"{model_hash(values[0]):08x}", "position": transform[:3],
                                "rotation": transform[3:], "level": int(values[8]), "flags": int(values[9])
                            })
                except (ValueError, UnicodeError):
                    continue
    return definitions, parents, interiors


def read_base_map(game):
    def relative(path):
        return path.relative_to(game).as_posix()

    archives = set((game / "pc/data/maps").rglob("*.img"))
    for line in (game / "common/data/images.txt").read_text(encoding="latin-1").splitlines():
        tokens = line.split()
        if not tokens or ":" not in tokens[0] or tokens[0].startswith("#"):
            continue
        mount, loc = tokens[0].lower().split(":", 1)
        if mount in ("platformimg", "commonimg"):
            path = game / ("pc" if mount == "platformimg" else "common") / (loc.lstrip("/") + ".img")
            if path.is_file():
                archives.add(path)
    models = {}
    dictionaries = {}
    groups = {}
    failures = {}
    for path in sorted((game / "pc/data/maps").rglob("*.wpl")):
        try:
            records = parse_wpl(path.read_bytes())
            if records:
                groups[path.name.casefold()] = {"source": relative(path), "instances": records}
        except (ValueError, struct.error) as exc:
            failures[relative(path)] = str(exc)
    for path in sorted(archives):
        source = relative(path)
        try:
            archive = ImgArchive(path, game / "GTAIV.exe")
        except (ValueError, OSError, UnicodeError, struct.error) as exc:
            failures[source] = str(exc)
            continue
        for entry in archive.entries:
            extension = Path(entry).suffix
            if extension in (".wdr", ".wft"):
                key = f"{model_hash(Path(entry).stem):08x}"
                models.setdefault(key, []).append({"archive": source, "entry": entry})
            elif extension == ".wdd":
                try:
                    archive_resource = Resource(archive.read(entry), DRAWABLE)
                    for hash_value in dictionary_drawables(archive_resource):
                        key = f"{hash_value:08x}"
                        models.setdefault(key, []).append({"archive": source, "entry": entry})
                except (ValueError, KeyError, struct.error, zlib.error) as exc:
                    failures[f"{source}:{entry}"] = str(exc)
            elif extension == ".wtd":
                dictionaries.setdefault(Path(entry).stem, []).append({"archive": source, "entry": entry})
            elif extension == ".wpl" and entry not in groups:
                try:
                    records = parse_wpl(archive.read(entry))
                    if records:
                        groups[entry] = {"source": source, "entry": entry, "instances": records}
                except (ValueError, struct.error) as exc:
                    failures[f"{source}:{entry}"] = str(exc)
    for name, group in groups.items():
        base = re.sub(r"_(?:stream|strbig)\d+\.wpl$", ".wpl", name)
        if base != name and base in groups:
            group["lodBaseCandidate"] = base
    placements = Counter(item["modelHash"] for group in groups.values() for item in group["instances"])
    stats = {"archives": len(archives), "placementGroups": len(groups),
             "placements": sum(placements.values()), "uniquePlacedHashes": len(placements),
             "matchedPlacements": sum(n for key, n in placements.items() if key in models),
             "unresolvedPlacedHashes": len(placements.keys() - models.keys()),
             "lodLinks": sum(item["lod"] != -1 for group in groups.values() for item in group["instances"]),
             "readErrors": len(failures)}
    definitions, parents, interiors = read_definitions(game)
    stats["interiorLayouts"] = len(interiors)
    renderable_layouts = {
        key for key, layout in interiors.items()
        if any(child["modelHash"] in models for child in layout["children"])
    }
    stats["interiorPlacements"] = sum(placements[key] for key in renderable_layouts)
    stats["placementsWithoutDrawableOrInterior"] = sum(
        placements[key] for key in placements.keys() - models.keys() - renderable_layouts
    )
    return {"coordinateSystem": "GTA_IV_native", "stats": stats, "models": models,
            "groups": groups, "unresolved": {k: placements[k] for k in placements.keys() - models.keys()},
            "readErrors": failures, "definitions": definitions, "textureParents": parents, "dictionaries": dictionaries,
            "interiors": interiors}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("game_root", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    result = read_base_map(args.game_root)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, separators=(",", ":")), encoding="utf-8")
    print(json.dumps(result["stats"], indent=2))


if __name__ == "__main__":
    main()
