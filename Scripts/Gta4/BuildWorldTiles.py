"""Convert the local original GTA IV world to spatial preview tiles."""
import argparse
import hashlib
import json
import math
import re
import struct
import zlib
from collections import Counter, defaultdict
from functools import lru_cache
from pathlib import Path

from AutoPbrAssociations import AutoPbrAssociations
from DecodeRsc import TEXTURE_DICTIONARY, Resource, drawable, texture_entries
from MakeGlb import write_glb
from ReadImg import ImgArchive
from Transforms import multiply, rotate, wpl_rotation


class Sources:
    def __init__(self, root, index, *, materials_only=False):
        self.root = root
        self.index = index
        self.materials_only = materials_only

    @lru_cache(maxsize=48)
    def archive(self, path):
        return ImgArchive(self.root / path, self.root / "GTAIV.exe")

    @lru_cache(maxsize=20)
    def dictionary(self, archive, entry):
        data = self.archive(archive).read(entry)
        return {t["name"].casefold(): t for t in texture_entries(Resource(data, TEXTURE_DICTIONARY))}

    @lru_cache(maxsize=256)
    def model(self, hash_value, preferred_archive):
        refs = self.index["models"].get(hash_value, [])
        ordered = sorted(refs, key=lambda ref: ref["archive"] != preferred_archive)
        errors = []
        for ref in ordered:
            try:
                source = self.archive(ref["archive"]).read(ref["entry"])
                meshes, materials, embedded = drawable(source, Path(ref["entry"]).suffix, int(hash_value, 16),
                                                      materials_only=self.materials_only)
                if not any(m["index_count" if self.materials_only else "indices"] for m in meshes):
                    raise ValueError("Drawable has no indexed triangles")
                return meshes, materials, embedded, ref["archive"]
            except (ValueError, KeyError, IndexError, struct.error, zlib.error) as exc:
                errors.append(str(exc))
        raise ValueError(errors[0] if errors else "No drawable source for placement hash")

    def textures(self, hash_value, model_archive, embedded):
        found = {t["name"].casefold(): t for t in embedded}
        definition = self.index["definitions"].get(hash_value, {})
        dictionary = definition.get("dictionary")
        seen = set()
        while dictionary and dictionary not in seen and dictionary != "null":
            seen.add(dictionary)
            refs = self.index["dictionaries"].get(dictionary, [])
            for ref in sorted(refs, key=lambda r: r["archive"] != model_archive)[:1]:
                try:
                    for name, texture in self.dictionary(ref["archive"], ref["entry"]).items():
                        found.setdefault(name, texture)
                except (ValueError, IndexError, struct.error, zlib.error):
                    continue
            dictionary = self.index["textureParents"].get(dictionary)
        return found


def lod_links(index):
    groups = index["groups"]
    definitions = index["definitions"]

    def sphere(item):
        shape = definitions.get(item["modelHash"], {}).get("sphere", [])
        if len(shape) != 4:
            return item["position"], 0
        relative = rotate(shape[:3], wpl_rotation(item["rotation"]))
        return tuple(a + b for a, b in zip(item["position"], relative)), shape[3]

    def valid(child, parent):
        if not index["models"].get(child["modelHash"]) or not index["models"].get(parent["modelHash"]):
            return False
        name = definitions.get(parent["modelHash"], {}).get("name", "")
        if "lod" not in name:
            return False
        child_pos, child_radius = sphere(child)
        parent_pos, parent_radius = sphere(parent)
        return math.dist(child_pos, parent_pos) <= child_radius + parent_radius + 0.1

    links = {}
    for name, group in groups.items():
        instances = group["instances"]
        base = group.get("lodBaseCandidate")
        for i, child in enumerate(instances):
            slot = child["lod"]
            if slot < 0:
                continue
            for candidate in (base, name) if base else (name,):
                parents = groups[candidate]["instances"]
                if slot < len(parents) and (name, i) != (candidate, slot) and valid(child, parents[slot]):
                    links[(name, i)] = (candidate, slot)
                    break
    return links


def groups_to_cells(index, tile_size, detail):
    cells = defaultdict(list)
    links = lod_links(index)
    targets = set(links.values())
    identical = set()
    layouts = index.get("interiors", {})
    for group_name, group in index["groups"].items():
        streamed = re.search(r"_(?:stream|strbig)\d+\.wpl$", group_name)
        for i, instance in enumerate(group["instances"]):
            layout = layouts.get(instance["modelHash"])
            if not detail and streamed and not layout:
                continue
            key = (group_name, i)
            if detail and key in targets:
                continue
            if not detail and key in links:
                parent = links[key][0]
                if not re.search(r"_(?:stream|strbig)\d+\.wpl$", parent):
                    continue
            records = [(instance, group["source"])]
            if layout and layout["children"]:
                children = layout["children"]
                available = {child["level"] for child in children if child["modelHash"] in index["models"]}
                if available and (detail or max(available) > 0):
                    level = min(available) if detail else max(available)
                    parent_rotation = wpl_rotation(instance["rotation"])
                    archive = Path(layout["source"]).with_suffix(".img").as_posix()
                    records = []
                    for child in children:
                        if child["level"] != level:
                            continue
                        offset = rotate(child["position"], parent_rotation)
                        rotation = multiply(parent_rotation, wpl_rotation(child["rotation"]))
                        records.append((dict(child, lod=-1, interior=instance["modelHash"],
                                             position=[a + b for a, b in zip(instance["position"], offset)],
                                             rotation=wpl_rotation(rotation)), archive))
                elif not detail:
                    continue
            for record, archive in records:
                identity = (record["modelHash"], *record["position"], *record["rotation"])
                if identity in identical:
                    continue
                identical.add(identity)
                x, y, _ = record["position"]
                cell = math.floor(x / tile_size), math.floor(y / tile_size)
                cells[cell].append((record, archive))
    return cells


def is_foliage(shader):
    return Path(shader["preset"].casefold()).stem in {"gta_trees", "gta_foliage"}


def surface_mode(shader):
    preset = Path(shader["preset"].casefold()).stem
    if any(token in preset for token in ("alphatest", "cutout", "foliage", "tree", "grass", "leaf")):
        return "mask"
    if "decal" in preset or (preset.endswith("_alpha") and "emissive" not in preset):
        return "blend"
    return "opaque"


@lru_cache(maxsize=256)
def texture_digest(kind, width, height, payload):
    digest = hashlib.sha256(f"{kind}:{width}:{height}:".encode("ascii"))
    digest.update(payload.encode("ascii"))
    return digest.hexdigest()[:20]


def cell_geometry(name, records, origin, sources, max_texture_size, errors, material_preview=False,
                  autopbr=None):
    materials = []
    texture_variants = {}
    batches = {}
    counts = Counter()
    for instance, preferred_archive in records:
        hash_value = instance["modelHash"]
        try:
            meshes, shaders, embedded, model_archive = sources.model(hash_value, preferred_archive)
        except ValueError as exc:
            counts["missingModels"] += 1
            errors[str(exc)] += 1
            continue
        textures = sources.textures(hash_value, model_archive, embedded)
        rotation = wpl_rotation(instance["rotation"])
        translation = tuple(pos - base for pos, base in zip(instance["position"], origin))
        counts["placed"] += 1
        if "interior" in instance:
            counts["interiorChildren"] += 1
        for mesh in meshes:
            if not mesh["indices"]:
                continue
            shader = shaders[mesh["material"]]
            candidates = shader["textures"]
            texture = textures.get(candidates[0].casefold()) if candidates else None
            mode = surface_mode(shader)
            # Separate shader families even when they share diffuse pixels.
            decal = mode == "blend" and "decal" in shader.get("preset", "").casefold()
            key = None
            if texture:
                digest = texture_digest(texture["type"], texture["width"], texture["height"], texture["bytes"])
                variant = "foliage_mask" if is_foliage(shader) else ("decal_blend" if decal else mode)
                key = (digest, variant)
                alias = f"T_{digest}" + (f"_{variant}" if mode != "opaque" else "")
                if key not in texture_variants:
                    texture_variants[key] = dict(texture, name=alias, alpha=mode != "opaque")
                counts["texturedParts"] += 1
            else:
                counts["untexturedParts"] += 1
            additional_maps = {}
            if material_preview and texture and mode != "blend":
                for source_field, output_field, prefix in (("normalTexture", "normalMap", "N"),
                                                            ("specularTexture", "roughnessMap", "R")):
                    source_name = shader.get(source_field)
                    layer = textures.get(source_name.casefold()) if source_name else None
                    if layer:
                        layer_digest = texture_digest(layer["type"], layer["width"], layer["height"], layer["bytes"])
                        layer_alias = f"{prefix}_{layer_digest}"
                        options = {"specular_to_roughness": prefix == "R"}
                        if prefix == "R" and autopbr:
                            channel = autopbr.roughness_channel(candidates[0], shader.get("normalTexture"),
                                                               layer, shader["shader"])
                            if channel is not None:
                                layer_alias += f"_autopbr_{'RGB'[channel]}"
                                options = {"autopbr_roughness_channel": channel}
                                counts[f"autopbr_{'RGB'[channel]}_parts"] += 1
                        texture_variants.setdefault(layer_alias, dict(layer, name=layer_alias, **options))
                        additional_maps[output_field] = layer_alias
                        counts[output_field + "Parts"] += 1
                key += (additional_maps.get("normalMap"), additional_maps.get("roughnessMap"))
            if key not in batches:
                batches[key] = {"material": len(materials), "primitive": "TriangleList",
                                "vertices": [], "indices": []}
                materials.append({"shader": "Untextured", "textures": [alias] if texture else [],
                                  "alphaMode": mode.upper() if texture else "OPAQUE", **additional_maps})
                if additional_maps:
                    materials[-1]["name"] = f"{alias}_{len(materials)}"
            batch = batches[key]
            if mode == "opaque" and {"normalMap", "roughnessMap"} <= additional_maps.keys():
                diffuse_name = candidates[0].casefold()
                if "asphalt" in diffuse_name or re.search(r"(?:^|_)road(?:\d|_|$)", diffuse_name):
                    materials[batch["material"]]["weatherSurface"] = "asphalt"
            offset = len(batch["vertices"])
            for vertex in mesh["vertices"]:
                position = rotate(vertex["position"], rotation)
                batch["vertices"].append({"position": tuple(a + b for a, b in zip(position, translation)),
                                           "normal": rotate(vertex["normal"], rotation), "uv": vertex["uv"],
                                           "decal_alpha": vertex.get("decal_alpha", 255) if decal else 255})
            batch["indices"].extend(i + offset for i in mesh["indices"])
    return {"modelName": name, "meshes": list(batches.values()), "materials": materials,
            "textures": list(texture_variants.values()), "maxTextureSize": max_texture_size}, counts


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("game_root", type=Path)
    parser.add_argument("world_index", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--tile-size", type=int, default=512)
    parser.add_argument("--detail", action="store_true")
    parser.add_argument("--cell", type=int, nargs=2, action="append")
    parser.add_argument("--source-revision", help="Invalidate cached tiles when original files or converter change")
    parser.add_argument("--autopbr-associations", type=Path)
    args = parser.parse_args()
    if args.autopbr_associations and not args.detail:
        parser.error("--autopbr-associations requires --detail")
    autopbr = AutoPbrAssociations(args.autopbr_associations) if args.autopbr_associations else None
    autopbr_hash = hashlib.sha256(args.autopbr_associations.read_bytes()).hexdigest() if autopbr else None
    data = json.loads(args.world_index.read_text(encoding="utf-8"))
    args.output.mkdir(parents=True, exist_ok=True)
    sources = Sources(args.game_root, data)
    cells = groups_to_cells(data, args.tile_size, args.detail)
    if args.cell:
        cells = {tuple(cell): cells[tuple(cell)] for cell in args.cell}
    tier = "detail" if args.detail else "overview"
    report = {"tier": tier, "tileSize": args.tile_size, "validatedLodLinks": len(lod_links(data)), "tiles": []}
    errors = Counter()
    for (x, y), placements in sorted(cells.items()):
        origin = ((x + 0.5) * args.tile_size, (y + 0.5) * args.tile_size, 0.0)
        name = f"{tier}_{x}_{y}_v3".replace("-", "n")
        receipt = args.output / f"{name}.json"
        interior_checksum = None
        if any("interior" in placement for placement, _ in placements):
            serialized = json.dumps(placements, separators=(",", ":"), sort_keys=True)
            interior_checksum = hashlib.sha256(serialized.encode("utf-8")).hexdigest()
        if receipt.is_file():
            try:
                previous = json.loads(receipt.read_text(encoding="utf-8"))
                tile = previous["tile"]
            except (ValueError, KeyError, TypeError):
                tile = {}
            if (tile.get("separateSurfaceDecals") and tile.get("separateFoliage")
                    and tile.get("records") == len(placements) and tile.get("origin") == list(origin)
                    and (not args.source_revision or tile.get("sourceRevision") == args.source_revision)
                    and (not args.detail or tile.get("materialMaps") is True)
                    and tile.get("autoPbrAssociationsSha256") == autopbr_hash
                    and tile.get("interiorChecksum") == interior_checksum
                    and (tile["file"] is None or ((args.output / tile["file"]).is_file()
                         and (args.output / tile["file"]).stat().st_size == tile.get("bytes")))):
                report["tiles"].append(tile)
                errors.update(previous["errors"])
                continue
        tile_errors = Counter()
        model, counts = cell_geometry(name, placements, origin, sources, 512 if args.detail else 256, tile_errors,
                                      material_preview=args.detail, autopbr=autopbr)
        if model["meshes"]:
            filename = name + ".glb"
            temporary = args.output / (filename + ".tmp")
            write_glb(model, temporary)
            temporary.replace(args.output / filename)
        else:
            filename = None
        tile = {"name": name, "file": filename, "origin": origin, "separateSurfaceDecals": True,
                "separateFoliage": True, "cell": [x, y], "records": len(placements), "coverage": dict(counts)}
        if args.detail:
            tile["materialMaps"] = True
        if filename:
            tile["bytes"] = (args.output / filename).stat().st_size
        if args.source_revision:
            tile["sourceRevision"] = args.source_revision
        if autopbr_hash:
            tile["autoPbrAssociationsSha256"] = autopbr_hash
        if interior_checksum:
            tile["interiorChecksum"] = interior_checksum
        pending = receipt.with_suffix(".json.tmp")
        pending.write_text(json.dumps({"tile": tile, "errors": tile_errors}), encoding="utf-8")
        pending.replace(receipt)
        report["tiles"].append(tile)
        errors.update(tile_errors)
        print(f"{name}: {dict(counts)}", flush=True)
    report["modelErrors"] = errors
    path = args.output / f"{tier}.json"
    temporary = path.with_suffix(".json.tmp")
    temporary.write_text(json.dumps(report, indent=2), encoding="utf-8")
    temporary.replace(path)



if __name__ == "__main__":
    main()
