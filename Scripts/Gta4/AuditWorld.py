"""Summarize original placements, converted cells and saved Unreal mesh packages."""
import argparse
import json
from collections import Counter, defaultdict
from pathlib import Path

from BuildWorldTiles import groups_to_cells
from ReuseWorldTextures import read_glb_header
from PreparedTileReceipt import matches_prepared_detail


def load(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def count_alpha_materials(path):
    counts = Counter()
    with path.open("rb") as stream:
        document, _ = read_glb_header(stream)
        payload = stream.tell() + 8
        for material in document["materials"]:
            mode = material.get("alphaMode")
            if mode not in ("MASK", "BLEND"):
                continue
            texture = material["pbrMetallicRoughness"]["baseColorTexture"]["index"]
            image = document["images"][document["textures"][texture]["source"]]
            view = document["bufferViews"][image["bufferView"]]
            stream.seek(payload + view["byteOffset"])
            header = stream.read(26)
            if header[:8] != b"\x89PNG\r\n\x1a\n" or header[25:26] != b"\x06":
                raise ValueError(f"Alpha material lacks an RGBA source image in {path.name}: {material['name']}")
            counts[{"MASK": "maskedMaterials", "BLEND": "blendedMaterials"}[mode]] += 1
    return counts


def staged_tiles(folder, tier):
    manifest = folder / f"{tier}.json"
    if manifest.is_file():
        return load(manifest)["tiles"], True
    tiles = []
    for path in sorted(folder.glob(f"{tier}_*_v[23].json")):
        try:
            tiles.append(load(path)["tile"])
        except json.JSONDecodeError:
            continue
    return tiles, False


def audit_tier(root, content, tier):
    folder = root / tier
    tiles, finished = staged_tiles(folder, tier)
    seen = set()
    coverage = Counter()
    pending = []
    for tile in tiles:
        name = tile["name"]
        if name in seen:
            raise ValueError(f"Duplicate tile in {tier}: {name}")
        seen.add(name)
        counts = tile["coverage"]
        if counts.get("placed", 0) + counts.get("missingModels", 0) != tile["records"]:
            raise ValueError(f"Placement accounting differs for {name}")
        coverage.update(counts)
        coverage["inputRecords"] += tile["records"]
        if not tile["file"]:
            coverage["emptyTiles"] += 1
            continue
        source = folder / tile["file"]
        if not source.is_file():
            raise FileNotFoundError(source)
        coverage["convertedMeshes"] += 1
        coverage.update(count_alpha_materials(source))
        asset = content / name / "StaticMeshes" / (name + ".uasset")
        confirmed = False
        if asset.is_file():
            coverage["savedUnrealMeshes"] += 1
            receipt_path = root / "Prepared" / (name + ".json")
            if tier == "detail" and matches_prepared_detail(source, asset, receipt_path):
                confirmed = True
                coverage["confirmedUnrealMeshes"] += 1
        if (tier == "detail" and not confirmed) or (tier == "overview" and not asset.is_file()):
            pending.append(name)
    return {"manifestPublished": finished, "tiles": len(seen), **coverage, "unconfirmedTiles": sorted(pending)}


def audit_source_regions(index, cells):
    regions = defaultdict(Counter)
    for records in cells.values():
        for placement, archive in records:
            parts = archive.split("/")
            region = {"manhat": "Manhattan", "east": "East", "jersey": "Jersey"}.get(parts[3], "Shared")
            counts = regions[region]
            counts["selectedDetailRecords"] += 1
            if "interior" in placement:
                counts["selectedInteriorChildren"] += 1
            if not index["models"].get(placement["modelHash"]):
                counts["recordsWithoutSourceDrawable"] += 1
    return dict(sorted(regions.items()))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--project", type=Path, default=Path(__file__).resolve().parents[2])
    parser.add_argument("--world-root", type=Path)
    args = parser.parse_args()
    project = args.project
    root = args.world_root or project / "Saved/Gta4World"
    content = project / "Content/Gta4World"
    index = load(project / "Saved/Gta4Source/WorldIndex.json")
    detail = audit_tier(root, content, "detail")
    settings = load(root / "overview/overview.json")
    expected = groups_to_cells(index, settings["tileSize"], detail=True)
    detail["expectedTiles"] = len(expected)
    detail["expectedInputRecords"] = sum(map(len, expected.values()))
    if detail["manifestPublished"] and (detail["tiles"] != detail["expectedTiles"]
            or detail["inputRecords"] != detail["expectedInputRecords"]):
        raise ValueError("Published detail manifest does not account for all selected source placements")
    print(json.dumps({"source": index["stats"],
                      "overview": audit_tier(root, content, "overview"),
                      "detail": detail,
                      "detailSourceRegions": audit_source_regions(index, expected)}, indent=2))


if __name__ == "__main__":
    main()
