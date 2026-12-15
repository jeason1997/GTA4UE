"""Classify old GLB materials by tile and shader usage, then migrate them in UE."""
import json
import os
import shutil
from collections import defaultdict
from pathlib import Path


def classify(usage, suffix="blend"):
    # Old GLBs merged by diffuse hash. Never turn a shared glass/decal slot into a mask.
    return {tile: sorted("t_" + key + "_" + suffix for key, types in slots.items() if types == {True})
            for tile, slots in usage.items()}


def plan(game, world, index, assets, *, foliage=False):
    import subprocess
    import sys
    from BuildWorldTiles import Sources, groups_to_cells, is_foliage, surface_mode, texture_digest
    from RebuildWorld import save
    if not assets.is_dir():
        raise FileNotFoundError("No existing UE tiles to migrate")
    subprocess.run([sys.executable, Path(__file__).with_name("IndexWorld.py"), game, index], check=True)
    data = json.loads(index.read_text(encoding="utf-8"))
    if data["stats"]["readErrors"]:
        raise RuntimeError("Incomplete source index; cannot classify legacy slots safely")
    sources = Sources(game, data, materials_only=True)
    placements = defaultdict(set)
    for tier in ("overview", "detail"):
        for (x, y), records in groups_to_cells(data, 512, tier == "detail").items():
            tile = f"{tier}_{x}_{y}_v3".replace("-", "n")
            for record, archive in records:
                placements[archive, record["modelHash"]].add(tile)
    usage = defaultdict(lambda: defaultdict(set))
    unresolved = 0
    for (archive, model), names in sorted(placements.items()):
        try:
            meshes, shaders, embedded, source = sources.model(model, archive)
        except ValueError:
            unresolved += 1
            continue
        textures = None
        for mesh in meshes:
            shader = shaders[mesh["material"]]
            if not mesh["index_count"] or surface_mode(shader) != ("mask" if foliage else "blend") or not shader["textures"]:
                continue
            if textures is None:
                textures = sources.textures(model, source, embedded)
            texture = textures.get(shader["textures"][0].casefold())
            if texture:
                key = texture_digest(texture["type"], texture["width"], texture["height"], texture["bytes"])
                for name in names:
                    usage[name][key].add(is_foliage(shader) if foliage else "decal" in shader["preset"].casefold())
    if foliage:
        save(world / "LegacyFoliage.json", classify(usage, "mask"))
        print(f"Classified leaf slots by source shader, {unresolved} unresolved models")
        return
    result = classify(usage)
    for folder in assets.glob("*_neutral_decal_material_pilot"):
        base = folder.name.removesuffix("_neutral_decal_material_pilot") + "_v3"
        if base in result:
            result[folder.name] = result[base]
    save(world / "LegacySurfaceDecals.json", result)
    mixed = sum(len(types) > 1 for slots in usage.values() for types in slots.values())
    print(f"Skipped {mixed} mixed slots and {unresolved} unresolved models")


def migrate():
    import sys
    import unreal as ue
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
    from ImportMap import art_preview_material
    root = Path(ue.Paths.convert_relative_path_to_full(ue.Paths.project_dir()))
    world = Path(os.environ["UE_GTA4_WORLD_ROOT"])
    backup = world / "BeforeSurfaceDecals"
    graph = ue.MaterialEditingLibrary
    old = {"/Game/Gta4Source/" + name + "." + name for name in
           ("M_Gta4TranslucentPreview", "M_Gta4TranslucentVertexAlphaPreview")}
    changed = 0
    master = None
    for tile, slots in json.loads((world / "LegacySurfaceDecals.json").read_text(encoding="utf-8")).items():
        folder = root / "Content/Gta4World" / tile / "Materials"
        packages = []
        eligible = set(slots)
        for file in folder.glob("*_blend.uasset"):
            if file.stem.casefold() not in eligible:
                continue
            instance = ue.load_asset(f"/Game/Gta4World/{tile}/Materials/{file.stem}")
            if not isinstance(instance, ue.MaterialInstanceConstant):
                continue
            parent = instance.get_editor_property("parent")
            if not parent or parent.get_path_name() not in old:
                continue
            texture = graph.get_material_instance_texture_parameter_value(instance, "BaseColorTexture")
            if not texture or texture.get_name().casefold() != file.stem.casefold():
                raise RuntimeError(f"Unexpected diffuse texture on {file}")
            original = backup / tile / file.name
            original.parent.mkdir(parents=True, exist_ok=True)
            if not original.exists():
                shutil.copy2(file, original)
            if not master:
                master = art_preview_material(texture, "decal")
            graph.set_material_instance_parent(instance, master)
            graph.set_material_instance_texture_parameter_value(instance, "BaseColorTexture", texture)
            graph.update_material_instance(instance)
            if (instance.get_editor_property("parent") != master or
                    graph.get_material_instance_texture_parameter_value(instance, "BaseColorTexture") != texture):
                raise RuntimeError(f"Binding verification failed on {file}")
            packages.append(instance.get_outer())
        if packages and not ue.EditorLoadingAndSavingUtils.save_packages(packages, False):
            raise RuntimeError(f"Failed to migrate {tile}")
        changed += len(packages)
    print(f"GTA4_DECALS_MIGRATED changed={changed}")


if __name__ == "__main__":
    migrate()
