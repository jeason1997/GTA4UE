"""Rebind legacy leaf materials without modifying the original geometry."""
import json
import os
import shutil
import sys
from pathlib import Path

import unreal as ue

ROOT = Path(ue.Paths.convert_relative_path_to_full(ue.Paths.project_dir()))
WORLD = Path(os.environ["UE_GTA4_WORLD_ROOT"])
sys.path.insert(0, str(ROOT / "Scripts"))
sys.path.insert(0, str(ROOT / "Scripts/Gta4"))
from ImportMap import art_preview_material


def backup(file):
    target = WORLD / "BeforeFoliage" / file.relative_to(ROOT)
    if not target.exists():
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(file, target)


def migrate_tile(tile, slots):
    folder = ROOT / "Content/Gta4World" / tile
    package = folder / "StaticMeshes" / (tile + ".uasset")
    if not package.exists() or not slots:
        return 0
    changed = []
    for file in (folder / "Materials").glob("*_mask.uasset"):
        if file.stem.casefold() not in slots:
            continue
        instance = ue.load_asset(f"/Game/Gta4World/{tile}/Materials/{file.stem}")
        if not isinstance(instance, ue.MaterialInstanceConstant):
            continue
        old = instance.get_editor_property("parent")
        if not old or old.get_path_name() != "/Game/Gta4Source/M_Gta4MaskedPreview.M_Gta4MaskedPreview":
            continue
        graph = ue.MaterialEditingLibrary
        texture = graph.get_material_instance_texture_parameter_value(instance, "BaseColorTexture")
        if not texture or texture.get_name().casefold() != file.stem.casefold():
            raise RuntimeError(f"Diffuse binding mismatch on {file}")
        backup(file)
        master = art_preview_material(texture, "foliage")
        graph.set_material_instance_parent(instance, master)
        graph.set_material_instance_texture_parameter_value(instance, "BaseColorTexture", texture)
        graph.update_material_instance(instance)
        if graph.get_material_instance_texture_parameter_value(instance, "BaseColorTexture") != texture:
            raise RuntimeError(f"Lost texture on {file}")
        changed.append(instance.get_outer())
    if changed and not ue.EditorLoadingAndSavingUtils.save_packages(changed, False):
        raise RuntimeError(f"Cannot save foliage materials for {tile}")

    return len(changed)


def migrate():
    foliage = ROOT / "Content/Gta4Source/M_Gta4Foliage.uasset"
    if foliage.exists():
        backup(foliage)
        art_preview_material(None, "foliage")
    opaque = ROOT / "Content/Gta4Source/M_Gta4Preview.uasset"
    if opaque.exists():
        backup(opaque)
        art_preview_material(None, "opaque")
    total = 0
    for tile, slots in json.loads((WORLD / "LegacyFoliage.json").read_text(encoding="utf-8")).items():
        total += migrate_tile(tile, set(slots))
        ue.collect_garbage()
    print(f"GTA4_FOLIAGE_MIGRATED materials={total}")


if __name__ == "__main__":
    migrate()
