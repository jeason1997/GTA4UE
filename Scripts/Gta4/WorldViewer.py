"""Prepare streamed mesh assets and display the original world in the UE editor."""
import json
import math
import os
import struct
import sys
import time
from pathlib import Path
from contextlib import contextmanager

import unreal as ue

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from ImportMap import art_preview_material, configure_preview_nanite, configure_translucent_preview_lighting, material
from ReuseWorldTextures import rewrite_for_reuse
import GraphicsSettings
from PreparedTileReceipt import matches_prepared_detail
from Timecycle import read_timecycle


PROJECT = Path(ue.Paths.convert_relative_path_to_full(ue.Paths.project_dir()))
CACHE_ROOT = "/Game/Gta4World"
VIEWER_TAG = ue.Name("Gta4WorldViewer")
GRAPHICS_PATH = PROJECT / "Saved" / "Config" / "Gta4Graphics.json"
SESSION = None
PERSISTENT_ACTORS = False
REBUILD_WORLD = os.environ.get("UE_GTA4_REBUILD_WORLD") == "1"
REGIONAL_VIEWS = {
    "street": ((190, 615, 102), (103, 648, 37), "ManhattanStreet.png"),
    "east": ((914, -525, 107), (844, -446, 19), "EastStreet.png"),
    "jersey": ((-1390, 451, 115), (-1451, 536, 24), "JerseyStreet.png"),
}
GROUND_VIEWS = {
    "jerseyground": ((-1420, 520, 16.4), (-1455, 518, 19.0), "JerseyStreetLevel.png"),
    "jerseyshore": ((-1175, 560, 95), (-1060, 530, 7), "JerseyShore.png"),
}



def ue_location(position):
    x, y, z = position
    return ue.Vector(x * 100, -y * 100, z * 100)


def load_tiles(root):
    tiles = {}
    tile_size = None
    for tier in ("overview", "detail"):
        manifest = root / tier / f"{tier}.json"
        if manifest.is_file():
            data = json.loads(manifest.read_text(encoding="utf-8"))
        elif tier == "detail" and tile_size:
            entries = []
            for receipt in (root / tier).glob("detail_*_v[23].json"):
                try:
                    entries.append(json.loads(receipt.read_text(encoding="utf-8"))["tile"])
                except json.JSONDecodeError:
                    continue
            data = {"tileSize": tile_size, "tiles": entries}
        else:
            continue
        if tile_size is not None and tile_size != data["tileSize"]:
            raise ValueError("Overview and detail tile sizes differ")
        tile_size = data["tileSize"]
        for tile in data["tiles"]:
            if tile["file"]:
                entry = dict(tile, path=root / tier / tile["file"])
                tiles.setdefault(tuple(tile["cell"]), {})[tier] = entry
    if not tiles:
        raise ValueError(f"No prepared world tiles under {root}")
    return tiles, tile_size


def mesh_package(name):
    return f"{CACHE_ROOT}/{name}/StaticMeshes/{name}"


@contextmanager
def detail_import_settings(enabled):
    # The free-flight viewer uses detailed meshes without collision or Nanite.
    # The engine pipeline asset is changed only in memory for this import.
    modified = []
    try:
        if enabled:
            try:
                pipeline = ue.load_asset("/Interchange/Pipelines/DefaultGLTFAssetsPipeline")
                if pipeline:
                    mesh = pipeline.get_editor_property("mesh_pipeline")
                    common = pipeline.get_editor_property("common_meshes_properties")
                    for obj, name, value in (
                        (mesh, "build_nanite", False),
                        (mesh, "collision", False),
                        (common, "recompute_normals", False),
                    ):
                        old = obj.get_editor_property(name)
                        obj.set_editor_property(name, value)
                        modified.append((obj, name, old))
                    print("GTA4_DETAIL_IMPORT_SETTINGS collision=off nanite=off source_normals=on")
            except (AttributeError, RuntimeError, TypeError, ValueError) as error:
                ue.log_warning(f"GTA IV preview is using the default import settings: {error}")
        yield
    finally:
        for obj, name, old in reversed(modified):
            obj.set_editor_property(name, old)


def source_mesh_summary(path):
    with path.open("rb") as stream:
        header = stream.read(20)
        magic, version, _, length, kind = struct.unpack("<4sIII4s", header)
        if (magic, version, kind) != (b"glTF", 2, b"JSON"):
            raise ValueError(f"Unexpected GLB mesh format: {path}")
        document = json.loads(stream.read(length))
    sections = [primitive for obj in document["meshes"] for primitive in obj["primitives"]]
    triangles = sum(document["accessors"][part["indices"]]["count"] // 3 for part in sections)
    alpha_modes = {material["name"].casefold(): material["alphaMode"].casefold()
                   for material in document["materials"] if material.get("alphaMode") in ("MASK", "BLEND")}
    vertex_alpha = {document["materials"][part["material"]]["name"].casefold()
                    for part in sections if part.get("extras", {}).get("gta4VertexAlpha")}
    mapped_materials = {}
    for definition in document["materials"]:
        pbr = definition["pbrMetallicRoughness"]
        layers = (
            ("BaseColorTexture", pbr.get("baseColorTexture")),
            ("NormalTexture", definition.get("normalTexture")),
            ("MetallicRoughnessTexture", pbr.get("metallicRoughnessTexture")),
        )
        if any(texture is not None for _, texture in layers[1:]):
            mapped_materials[definition["name"].casefold()] = {
                parameter: document["images"][document["textures"][texture["index"]]["source"]]["name"].casefold()
                for parameter, texture in layers if texture is not None
            }
    return len(sections), triangles, alpha_modes, vertex_alpha, mapped_materials


def reusable_detail_textures(tile, source):
    if not tile["name"].startswith("detail_"):
        return {}
    root = source.parent.parent
    catalog_path = root / "DetailTextureIdentity.json"
    if not catalog_path.is_file():
        return {}
    catalog = json.loads(catalog_path.read_text(encoding="utf-8"))
    requested = catalog.get(tile["name"], {})
    found = {}
    for receipt in sorted((root / "Prepared").glob("detail_*.json")):
        previous = receipt.stem
        if previous == tile["name"]:
            continue
        known = catalog.get(previous, {})
        if not known:
            continue
        previous_source = source.with_name(f"{previous}.glb")
        previous_asset = PROJECT / "Content" / f"{mesh_package(previous).removeprefix('/Game/')}.uasset"
        if not matches_prepared_detail(previous_source, previous_asset, receipt):
            continue
        directory = PROJECT / "Content/Gta4World" / previous / "Textures"
        if not directory.is_dir():
            continue
        for alias, digest in known.items():
            if alias in found or requested.get(alias) != digest:
                continue
            asset_path = directory / ("T" + alias[1:] + ".uasset")
            if asset_path.is_file():
                found[alias] = f"{CACHE_ROOT}/{previous}/Textures/{asset_path.stem}"
    return found


def import_mesh_source(name, source):
    task = ue.AssetImportTask()
    task.set_editor_property("filename", str(source))
    task.set_editor_property("destination_path", CACHE_ROOT)
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("save", False)
    with detail_import_settings(name.startswith("detail_")):
        ue.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    assets = task.get_objects()
    meshes = [asset for asset in assets if isinstance(asset, ue.StaticMesh)]
    if len(meshes) != 1:
        raise RuntimeError(f"Expected one static mesh from {source}; got {len(meshes)}")
    return meshes[0], assets


def bind_pilot_vertex_alpha(mesh, expected):
    graph = ue.MaterialEditingLibrary
    updated = set()
    for slot in mesh.get_editor_property("static_materials"):
        instance = slot.material_interface
        name = instance.get_name().casefold()
        if name not in expected:
            continue
        texture = graph.get_material_instance_texture_parameter_value(instance, "BaseColorTexture")
        if texture is None:
            raise RuntimeError(f"Missing base texture for vertex-alpha material {name}")
        # The exporter writes gta4VertexAlpha only for surface decals.
        graph.set_material_instance_parent(instance, art_preview_material(texture, "decal"))
        graph.set_material_instance_texture_parameter_value(instance, "BaseColorTexture", texture)
        graph.update_material_instance(instance)
        if not ue.EditorAssetLibrary.save_loaded_asset(instance):
            raise RuntimeError(f"Could not save vertex-alpha material {name}")
        updated.add(name)
    if updated != expected:
        raise RuntimeError(f"Missing vertex-alpha material slots: {sorted(expected - updated)}")
    print(f"GTA4_VERTEX_ALPHA_MATERIALS count={len(updated)}")


def detail_receipt_matches(tile):
    name = tile["name"]
    source = tile["path"]
    package = PROJECT / "Content" / f"{mesh_package(name).removeprefix('/Game/')}.uasset"
    root = source.parent.parent
    if (not source.is_file() and name.endswith("_v3")
            and root.name in ("Gta4JerseyMaterialPilot", "Gta4AutoPbrPilot")):
        # These pilots share the already prepared base blocks and replace only one block.
        source = root.with_name("Gta4WorldV3") / "detail" / source.name
    receipt = root / "Prepared" / f"{name}.json"
    return matches_prepared_detail(source, package, receipt)


def prepare_mesh(tile):
    name = tile["name"]
    package = mesh_package(name)
    source = tile["path"]
    force_import = REBUILD_WORLD and name in os.environ.get("UE_GTA4_PREPARE_NAMES", "").split(",")
    if name.startswith("WaterSurface") and os.environ.get("UE_GTA4_FORCE_WATER") == "1":
        force_import = True
    if not force_import and ue.EditorAssetLibrary.does_asset_exist(package) and (
            not name.startswith("detail_") or detail_receipt_matches(tile)):
        if name.endswith("_decal_material_pilot"):
            bind_pilot_vertex_alpha(ue.load_asset(package), source_mesh_summary(source)[3])
        return package
    if not source.is_file():
        raise FileNotFoundError(source)
    source_sections, source_triangles, expected_alpha, vertex_alpha, mapped_materials = source_mesh_summary(source)
    shared = reusable_detail_textures(tile, source)
    reduced_source = PROJECT / "Saved/Temp/Gta4Glb" / source.name
    shared = rewrite_for_reuse(source, reduced_source, shared) if shared else {}
    try:
        mesh, assets = import_mesh_source(name, reduced_source if shared else source)
    finally:
        if shared:
            reduced_source.unlink(missing_ok=True)
    slots = mesh.get_editor_property("static_materials")
    if name.endswith("_material_pilot"):
        packages = list({asset.get_outer() for asset in assets})
        if not ue.EditorLoadingAndSavingUtils.save_packages(packages, False):
            raise RuntimeError(f"Could not save material pilot for {source}")
        if vertex_alpha:
            bind_pilot_vertex_alpha(mesh, vertex_alpha)
        return mesh.get_path_name().split(".", 1)[0]
    shared_textures = {}
    if shared:
        slot_names = {slot.material_interface.get_name().casefold() for slot in slots
                      if isinstance(slot.material_interface, ue.MaterialInstanceConstant)}
        if set(shared) <= slot_names:
            for alias, path in shared.items():
                texture = ue.load_asset(path)
                if isinstance(texture, ue.Texture2D):
                    shared_textures[alias] = texture
        if len(shared_textures) != len(shared):
            ue.log_warning(f"Texture reuse mappings could not be applied to {name}; importing original GLB")
            shared_textures.clear()
            mesh, assets = import_mesh_source(name, source)
            slots = mesh.get_editor_property("static_materials")
        else:
            print(f"GTA4_DETAIL_REUSED_TEXTURES {name} count={len(shared_textures)}")
    graph = ue.MaterialEditingLibrary
    parents = {}
    legacy_map = source.parent.parent / "LegacySurfaceDecals.json"
    foliage_map = source.parent.parent / "LegacyFoliage.json"
    legacy_foliage = set()
    if foliage_map.is_file():
        legacy_foliage.update(json.loads(foliage_map.read_text(encoding="utf-8")).get(name, []))
    legacy_decals = set()
    if legacy_map.is_file():
        legacy_decals.update(json.loads(legacy_map.read_text(encoding="utf-8")).get(name, []))
    fallback = None
    bound_alpha = {}
    bound_mapped = set()
    for index, slot in enumerate(slots):
        instance = slot.material_interface
        texture = None
        if isinstance(instance, ue.MaterialInstanceConstant):
            texture = shared_textures.get(instance.get_name().casefold())
            if not texture:
                texture = graph.get_material_instance_texture_parameter_value(instance, "BaseColorTexture")
        if texture and texture.get_path_name().startswith(CACHE_ROOT):
            slot_name = instance.get_name().casefold()
            if slot_name in mapped_materials:
                for parameter, alias in mapped_materials[slot_name].items():
                    imported = graph.get_material_instance_texture_parameter_value(instance, parameter)
                    if not imported or not imported.get_path_name().startswith(CACHE_ROOT) or imported.get_name().casefold() != alias:
                        raise RuntimeError(f"Missing original {parameter} for {name}/{slot_name}: expected {alias}")
                bound_mapped.add(slot_name)
                if slot_name in expected_alpha:
                    bound_alpha[slot_name] = expected_alpha[slot_name]
                continue
            suffix = texture.get_name().casefold().rsplit("_", 1)[-1]
            mode = suffix if suffix in ("mask", "blend") else "opaque"
            # Preserve the GLB alpha contract for validation. Only the UE
            # lighting path changes for surface overlays.
            is_decal = slot_name.endswith("_decal_blend") or slot_name in legacy_decals
            parent_mode = "decal" if mode == "blend" and is_decal else mode
            if mode == "mask" and (slot_name.endswith("_foliage_mask") or slot_name in legacy_foliage):
                parent_mode = "foliage"
            if parent_mode not in parents:
                parents[parent_mode] = art_preview_material(texture, parent_mode)
            graph.set_material_instance_parent(instance, parents[parent_mode])
            graph.set_material_instance_texture_parameter_value(instance, "BaseColorTexture", texture)
            graph.update_material_instance(instance)
            if mode != "opaque":
                slot_name = instance.get_name().casefold()
                if name.endswith("_v3") and texture.get_name().casefold() != slot_name:
                    raise RuntimeError(f"Wrong alpha texture for {name}/{slot_name}: {texture.get_name()}")
                bound_alpha[slot_name] = mode
        else:
            if not fallback:
                fallback_color = (0.023, 0.072, 0.12) if name.startswith("WaterSurface") else (0.26, 0.26, 0.26)
                fallback = material(fallback_color)
                if mesh.get_editor_property("nanite_settings").enabled and not name.startswith("WaterSurface"):
                    configure_preview_nanite(fallback)
            if isinstance(instance, ue.MaterialInstanceConstant):
                graph.set_material_instance_parent(instance, fallback)
                graph.update_material_instance(instance)
            else:
                mesh.set_material(index, fallback)
    if name.endswith("_v3") and expected_alpha != bound_alpha:
        missing = sorted(expected_alpha.items() - bound_alpha.items())
        unexpected = sorted(bound_alpha.items() - expected_alpha.items())
        raise RuntimeError(f"Incorrect alpha texture bindings for {name}: missing={missing[:5]}, unexpected={unexpected[:5]}")
    if bound_mapped != mapped_materials.keys():
        raise RuntimeError(f"Missing mapped materials for {name}: {sorted(mapped_materials.keys() - bound_mapped)[:5]}")
    packages = list({asset.get_outer() for asset in assets})
    if not ue.EditorLoadingAndSavingUtils.save_packages(packages, False):
        raise RuntimeError(f"Could not save packages for {source}")
    rendered_sections = mesh.get_num_sections(0)
    rendered_triangles = mesh.get_num_triangles(0)
    if not rendered_sections or not rendered_triangles:
        raise RuntimeError(f"Imported tile has no rendered geometry: {name}")
    print(f"GTA4_TILE_READY {name} sections={rendered_sections}/{source_sections} "
          f"triangles={rendered_triangles}/{source_triangles} alphaMaterials={len(bound_alpha)} "
          f"mappedMaterials={len(bound_mapped)}")
    return mesh.get_path_name().split(".", 1)[0]


def spawn(actor_type, label, position=None, rotation=None):
    subsystem = ue.get_editor_subsystem(ue.EditorActorSubsystem)
    actor = subsystem.spawn_actor_from_class(actor_type, position or ue.Vector(), rotation or ue.Rotator(), not PERSISTENT_ACTORS)
    if not actor:
        raise RuntimeError(f"Could not spawn {label}")
    actor.set_actor_label(label)
    actor.tags = [VIEWER_TAG]
    return actor


def water_material():
    path = f"{CACHE_ROOT}/M_WaterPreviewLitExposure"
    if ue.EditorAssetLibrary.does_asset_exist(path):
        return ue.load_asset(path)
    asset = ue.AssetToolsHelpers.get_asset_tools().create_asset(
        "M_WaterPreviewLitExposure", CACHE_ROOT, ue.Material, ue.MaterialFactoryNew()
    )
    asset.set_editor_property("shading_model", ue.MaterialShadingModel.MSM_UNLIT)
    graph = ue.MaterialEditingLibrary
    color = graph.create_material_expression(asset, ue.MaterialExpressionConstant3Vector, -260, 0)
    color.set_editor_property("constant", ue.LinearColor(0.32, 0.96, 1.55, 1.0))
    graph.connect_material_property(color, "", ue.MaterialProperty.MP_EMISSIVE_COLOR)
    graph.recompile_material(asset)
    if not ue.EditorAssetLibrary.save_loaded_asset(asset):
        raise RuntimeError("Could not save water preview material")
    return asset


def shoreline_material(mode):
    path_traced = mode == "pathtraced"
    name = "M_Gta4ShoreSingleLayerWaterHarbor" if path_traced else "M_Gta4ShoreSingleLayerWaterRealtime"
    path = f"{CACHE_ROOT}/{name}"
    if ue.EditorAssetLibrary.does_asset_exist(path):
        return ue.load_asset(path)
    asset = ue.AssetToolsHelpers.get_asset_tools().create_asset(name, CACHE_ROOT, ue.Material, ue.MaterialFactoryNew())
    asset.set_editor_property("shading_model", ue.MaterialShadingModel.MSM_SINGLE_LAYER_WATER)
    asset.set_editor_property("tangent_space_normal", False)
    graph = ue.MaterialEditingLibrary
    output = graph.create_material_expression(asset, ue.MaterialExpressionSingleLayerWaterMaterialOutput, 120, 230)
    scattering = (0.00025, 0.00050, 0.00045) if path_traced else (0.00075, 0.00115, 0.00125)
    absorption = (0.0015, 0.00085, 0.0010) if path_traced else (0.00135, 0.00060, 0.00060)
    coefficients = (("ScatteringCoefficients", scattering), ("AbsorptionCoefficients", absorption))
    for row, (pin, rgb) in enumerate(coefficients):
        value = graph.create_material_expression(asset, ue.MaterialExpressionConstant3Vector, -250, 200 + 120 * row)
        value.set_editor_property("constant", ue.LinearColor(*rgb, 1.0))
        if not graph.connect_material_expressions(value, "", output, pin):
            raise RuntimeError(f"Could not connect water input {pin}")
    for row, (value, target) in enumerate(((0.19, ue.MaterialProperty.MP_ROUGHNESS),
                                            (0.35, ue.MaterialProperty.MP_SPECULAR),
                                            (0.18, ue.MaterialProperty.MP_OPACITY))):
        scalar = graph.create_material_expression(asset, ue.MaterialExpressionConstant, -250, 450 + 75 * row)
        scalar.set_editor_property("r", value)
        graph.connect_material_property(scalar, "", target)
    position = graph.create_material_expression(asset, ue.MaterialExpressionWorldPosition, -600, -150)
    waves = graph.create_material_expression(asset, ue.MaterialExpressionCustom, -280, -150)
    position_input = ue.CustomInput()
    position_input.set_editor_property("input_name", "Position")
    waves.set_editor_property("inputs", [position_input])
    waves.set_editor_property("output_type", ue.CustomMaterialOutputType.CMOT_FLOAT3)
    waves.set_editor_property("code", """
        float2 p = Position.xy * 0.01;
        p += float2(sin(dot(p, float2(0.19, 0.13))), sin(dot(p, float2(-0.11, 0.26)))) * 0.85;
        float2 slope = float2(0, 0);
        [unroll] for (int i = 0; i < 7; ++i)
        {
            float angle = 0.37 + float(i) * 1.618;
            float2 direction = float2(cos(angle), sin(angle));
            float waveNumber = 1.3 * pow(1.45, float(i));
            float amplitude = 0.065 * pow(0.82, float(i));
            slope += direction * amplitude * cos(dot(p, direction) * waveNumber + float(i) * 2.31);
        }
        return normalize(float3(-slope, 1));
    """)
    if not graph.connect_material_expressions(position, "", waves, "Position"):
        raise RuntimeError("Could not attach world-space water waves")
    graph.connect_material_property(waves, "", ue.MaterialProperty.MP_NORMAL)
    graph.recompile_material(asset)
    if not ue.EditorAssetLibrary.save_loaded_asset(asset):
        raise RuntimeError("Could not save the shoreline material")
    return asset


def keep_surface_coverage(desired, tiles, packages, dependencies):
    # A coarse parent remains visible if switching its cell would hide the
    # source road before the linked child cell is ready at the same detail tier.
    changed = True
    while changed:
        changed = False
        for parent, child in dependencies:
            parent_tile = desired.get(parent)
            child_tile = desired.get(child)
            if not parent_tile or not parent_tile["name"].startswith("detail_"):
                continue
            if child_tile and child_tile["name"].startswith("detail_"):
                continue
            fallback = tiles[parent].get("overview")
            if fallback and fallback["name"] in packages:
                desired[parent] = fallback
                changed = True


def transition_groups(changed, dependencies):
    edges = {cell: set() for cell in changed}
    for parent, child in dependencies:
        if parent in edges and child in edges:
            edges[parent].add(child)
            edges[child].add(parent)
    seen = set()
    for cell in sorted(changed):
        if cell in seen:
            continue
        group = []
        pending = [cell]
        seen.add(cell)
        while pending:
            current = pending.pop()
            group.append(current)
            for other in sorted(edges[current] - seen):
                seen.add(other)
                pending.append(other)
        yield group


class EditorWorldViewer:
    def __init__(self, root):
        self.tiles, self.tile_size = load_tiles(root)
        self.water_path = root / "WaterSurface_v3.glb"
        self.water = None
        self.packages = {}
        self.visible = {}
        self.pending_meshes = {}
        dependency_path = root / "WorldSurfaceLod.json"
        self.surface_dependencies = []
        if dependency_path.is_file():
            data = json.loads(dependency_path.read_text(encoding="utf-8"))
            if data["tileSize"] != self.tile_size:
                raise ValueError("Surface LOD dependencies use a different tile size")
            self.surface_dependencies = data["edges"]
        self.elapsed = 0.0
        self.callback = None
        self.actors = ue.get_editor_subsystem(ue.EditorActorSubsystem)
        self.world = ue.get_editor_subsystem(ue.UnrealEditorSubsystem).get_editor_world()
        self.render_volume = None
        self.view_distance = 2
        self.previous_render_cvars = {}
        self.lights = [
            spawn(ue.DirectionalLight, "GTA IV Sun", rotation=ue.Rotator(0, -53, -30)),
            spawn(ue.DirectionalLight, "GTA IV Fill", rotation=ue.Rotator(0, -48, 150)),
        ]
        self.lights[0].light_component.set_editor_property("intensity", 10.0)
        self.lights[1].light_component.set_editor_property("intensity", 4.0)
        self.lights[1].light_component.set_editor_property("cast_shadows", False)

    def prepare_water(self, cached_only=False):
        package = mesh_package(self.water_path.stem)
        if self.water_path.is_file() and not self.water:
            if cached_only and not ue.EditorAssetLibrary.does_asset_exist(package):
                return
            if not cached_only:
                package = prepare_mesh({"name": self.water_path.stem, "path": self.water_path})
            self.water = spawn(ue.StaticMeshActor, "Original Water Surface")
            mesh = ue.load_asset(package)
            nanite = mesh.get_editor_property("nanite_settings")
            if nanite.enabled:
                nanite.enabled = False
                mesh.set_editor_property("nanite_settings", nanite)
                if not ue.EditorAssetLibrary.save_loaded_asset(mesh, False):
                    raise RuntimeError("Could not save water mesh with exact geometry")
            self.water.static_mesh_component.set_static_mesh(mesh)
            self.water.static_mesh_component.set_editor_property("cast_shadow", False)
            self.water.static_mesh_component.set_material(0, water_material())

    def bind_existing(self):
        self.prepare_water(cached_only=True)
        for variants in self.tiles.values():
            for tier, tile in variants.items():
                name = tile["name"]
                package = mesh_package(name)
                if tier == "detail" and not detail_receipt_matches(tile):
                    continue
                if ue.EditorAssetLibrary.does_asset_exist(package):
                    self.packages[name] = package

    def prepare(self, tiers=None, names=None):
        self.prepare_water()
        for variants in self.tiles.values():
            for tier, tile in variants.items():
                if (tiers is None or tier in tiers) and (names is None or tile["name"] in names):
                    self.packages[tile["name"]] = prepare_mesh(tile)

    def prepare_near(self, camera):
        for tile in self.select(camera).values():
            if tile["name"] not in self.packages:
                self.packages[tile["name"]] = prepare_mesh(tile)

    def select(self, camera, overview=False, available_only=False, radius=None):
        desired = {}
        visible_radius = 3 + self.view_distance if radius is None else radius
        view_x, view_y = camera.x / 100, -camera.y / 100
        for cell, variants in self.tiles.items():
            sample = next(iter(variants.values()))
            dx = view_x - sample["origin"][0]
            dy = view_y - sample["origin"][1]
            distance = math.hypot(dx, dy)
            current = self.visible.get(cell)
            limit = self.tile_size * (1.9 if current and current[0].startswith("detail_") else 1.5)
            if not overview and distance > self.tile_size * visible_radius:
                continue
            detail = variants.get("detail")
            base = variants.get("overview")
            if not overview and distance < limit and detail and (
                    not available_only or detail["name"] in self.packages):
                desired[cell] = detail
            elif base and (not available_only or base["name"] in self.packages):
                desired[cell] = base
        if available_only and not overview:
            keep_surface_coverage(desired, self.tiles, self.packages, self.near_surface_links(camera))
        return desired

    def near_surface_links(self, camera):
        x, y = camera.x / 100, -camera.y / 100
        radius = self.tile_size * 0.65
        return {((px, py), (cx, cy)) for px, py, cx, cy, road_x, road_y in self.surface_dependencies
                if (road_x - x)**2 + (road_y - y)**2 < radius**2}

    def refresh(self, camera, overview=False, limit=2, radius=None):
        desired = self.select(camera, overview, available_only=True, radius=radius)
        changed = {cell for cell in self.visible.keys() | desired.keys()
                   if self.visible.get(cell, (None,))[0] != desired.get(cell, {}).get("name")}
        needed = {desired[cell]["name"] for cell in changed if cell in desired}
        self.pending_meshes = {name: mesh for name, mesh in self.pending_meshes.items() if name in needed}
        links = set() if overview else self.near_surface_links(camera)
        groups = list(transition_groups(changed, links))

        def priority(group):
            return min((ue.MathLibrary.vector_distance(camera, ue_location(desired[cell]["origin"]))
                        for cell in group if cell in desired), default=0)

        for group in sorted(groups, key=priority):
            targets = [desired[cell] for cell in group if cell in desired]
            for tile in targets:
                name = tile["name"]
                if name not in self.pending_meshes and limit > 0:
                    mesh = ue.load_asset(self.packages[name])
                    if not mesh:
                        raise RuntimeError(f"Could not load streamed tile {name}")
                    self.pending_meshes[name] = mesh
                    limit -= 1
            if any(tile["name"] not in self.pending_meshes for tile in targets):
                continue
            replacements = {}
            for cell in group:
                tile = desired.get(cell)
                if tile:
                    name = tile["name"]
                    actor = spawn(ue.StaticMeshActor, name, ue_location(tile["origin"]))
                    actor.static_mesh_component.set_static_mesh(self.pending_meshes.pop(name))
                    replacements[cell] = name, actor
            for cell in group:
                previous = self.visible.pop(cell, None)
                if previous:
                    self.actors.destroy_actor(previous[1])
            self.visible.update(replacements)

    def apply_graphics_preferences(self, preferences):
        controls = {name: preferences[name] for name in (
            "mode", "shadows", "ao", "reflections", "bloom", "lens_flare", "path_samples", "denoise")}
        volume = self.set_rendering(**controls)
        self.view_distance = preferences["view_distance"]
        viewport = {cvar: preferences[name] for name, cvar in GraphicsSettings.VIEWPORT_CVARS.items()}
        # Scalability groups apply defaults first, then explicit overrides.
        viewport = dict(sorted(viewport.items(), key=lambda item: not item[0].startswith("sg.")))
        for name in ("r.MotionBlurQuality", "r.DepthOfFieldQuality", "r.VolumetricFog"):
            viewport[name] = int(preferences[{"r.MotionBlurQuality": "motion_blur",
                                              "r.DepthOfFieldQuality": "depth_of_field",
                                              "r.VolumetricFog": "volumetric_fog"}[name]])
        viewport.update({
            "r.Editor.Viewport.ScreenPercentageMode.RealTime": 0,
            "r.Editor.Viewport.ScreenPercentageMode.NonRealTime": 0,
            "r.Editor.Viewport.ScreenPercentageMode.PathTracer": 0,
            "r.Editor.Viewport.ScreenPercentage": preferences["screen_percentage"],
        })
        self.apply_render_cvars(viewport)
        return volume

    def set_rendering(self, mode="software", shadows="raster", ao=True, reflections=True,
                      bloom=0.25, lens_flare=0.0, path_samples=96, denoise=True):
        if mode not in ("raster", "software", "hardware", "pathtraced"):
            raise ValueError("Use raster, software, hardware, or pathtraced")
        if not 1 <= path_samples <= 65536:
            raise ValueError("Path tracing samples must be between 1 and 65536")
        if mode == "pathtraced" and not ue.SystemLibrary.get_console_variable_int_value("r.PathTracing"):
            raise RuntimeError("Path tracing is disabled in this UE session")
        if (mode in ("hardware", "pathtraced") or shadows == "raytraced") and not (
                ue.SystemLibrary.get_console_variable_int_value("r.RayTracing")):
            raise RuntimeError("Restart UE with ray tracing enabled to use this setting")
        if shadows not in ("off", "raster", "raytraced"):
            raise ValueError("Use off, raster, or raytraced shadows")
        if self.render_volume is None:
            self.render_volume = spawn(ue.PostProcessVolume, "GTA IV Rendering Settings")
            self.render_volume.set_editor_property("unbound", True)
        settings = self.render_volume.get_editor_property("settings")
        gi = ue.DynamicGlobalIlluminationMethod
        reflection = ue.ReflectionMethod
        overrides = {
            "dynamic_global_illumination_method": gi.NONE if mode == "raster" else gi.LUMEN,
            "reflection_method": (reflection.NONE if not reflections else
                                  reflection.SCREEN_SPACE if mode == "raster" else reflection.LUMEN),
            "ambient_occlusion_intensity": 0.5 if ao else 0.0,
            "bloom_intensity": bloom,
            "lens_flare_intensity": lens_flare,
            "path_tracing_samples_per_pixel": path_samples,
            "path_tracing_enable_denoiser": denoise,
        }
        for name, value in overrides.items():
            settings.set_editor_property(f"override_{name}", True)
            settings.set_editor_property(name, value)
        self.render_volume.set_editor_property("settings", settings)
        self.lights[0].light_component.set_editor_property("cast_shadows", shadows != "off")
        cvars = {"r.Lumen.HardwareRayTracing": int(mode == "hardware"),
                 "r.RayTracing.Shadows": int(shadows == "raytraced"),
                 "r.Lumen.ScreenProbeGather.ShortRangeAO": int(ao)}
        if mode == "pathtraced" or "ShowFlag.PathTracing" in self.previous_render_cvars:
            cvars["ShowFlag.PathTracing"] = int(mode == "pathtraced")
        self.apply_render_cvars(cvars)
        return self.render_volume

    def apply_render_cvars(self, cvars):
        for name in cvars:
            if name not in self.previous_render_cvars:
                self.previous_render_cvars[name] = ue.SystemLibrary.get_console_variable_float_value(name)
        for name, value in cvars.items():
            ue.SystemLibrary.execute_console_command(self.world, f"{name} {value:g}")

    def restore_render_cvars(self):
        for name, value in sorted(self.previous_render_cvars.items(), key=lambda item: not item[0].startswith("sg.")):
            ue.SystemLibrary.execute_console_command(ue.get_editor_subsystem(ue.UnrealEditorSubsystem).get_editor_world(),
                                                     f"{name} {value:g}")
        self.previous_render_cvars.clear()

    def tick(self, delta):
        editor = ue.get_editor_subsystem(ue.UnrealEditorSubsystem)
        if editor.get_editor_world() != self.world:
            self.restore_render_cvars()
            ue.unregister_slate_post_tick_callback(self.callback)
            self.callback = None
            self.visible.clear()
            self.pending_meshes.clear()
            return
        self.elapsed += delta
        if self.elapsed < 0.2:
            return
        self.elapsed = 0.0
        location, _ = editor.get_level_viewport_camera_info()
        self.refresh(location)

    def close(self):
        self.restore_render_cvars()
        if self.callback is not None:
            ue.unregister_slate_post_tick_callback(self.callback)
            self.callback = None
        for _, actor in self.visible.values():
            if ue.SystemLibrary.is_valid(actor):
                self.actors.destroy_actor(actor)
        if self.render_volume and ue.SystemLibrary.is_valid(self.render_volume):
            self.actors.destroy_actor(self.render_volume)
            self.render_volume = None
        for light in self.lights:
            if ue.SystemLibrary.is_valid(light):
                self.actors.destroy_actor(light)
        if self.water and ue.SystemLibrary.is_valid(self.water):
            self.actors.destroy_actor(self.water)
            self.water = None
        self.visible.clear()
        self.pending_meshes.clear()


def start(root=None):
    global SESSION
    if SESSION:
        SESSION.close()
    if root is None:
        corrected = PROJECT / "Saved/Gta4WorldV3"
        root = corrected if (corrected / "TraversalAudit.json").is_file() else PROJECT / "Saved/Gta4World"
    SESSION = EditorWorldViewer(Path(root))
    SESSION.bind_existing()
    if not SESSION.packages:
        SESSION.close()
        SESSION = None
        raise RuntimeError("No world tile packages have been prepared in the background")
    editor = ue.get_editor_subsystem(ue.UnrealEditorSubsystem)
    position = ue_location((135, 646, 150))
    rotation = ue.MathLibrary.find_look_at_rotation(position, ue_location((104, 647, 32)))
    editor.set_level_viewport_camera_info(position, rotation)
    SESSION.refresh(position)
    try:
        SESSION.apply_graphics_preferences(GraphicsSettings.load(GRAPHICS_PATH))
    except RuntimeError as error:
        ue.log_warning(f"{error}. Saved settings retained. Running the default preset for this session.")
        SESSION.apply_graphics_preferences(GraphicsSettings.DEFAULTS)
    SESSION.callback = ue.register_slate_post_tick_callback(SESSION.tick)
    return SESSION


def configure_quality_pilot(viewer, mode):
    sun = viewer.lights[0].light_component
    sun.set_mobility(ue.ComponentMobility.MOVABLE)
    sun.set_editor_property("forward_shading_priority", 1)
    sun.set_intensity(12.0)
    sun.set_atmosphere_sun_light(True)
    sun.set_light_source_angle(0.5357)
    # Keep a lightly tinted fill while the headless capture initializes the skylight.
    fill = viewer.lights[1].light_component
    fill.set_mobility(ue.ComponentMobility.MOVABLE)
    fill.set_atmosphere_sun_light(False)
    fill.set_intensity(3.5)
    fill.set_light_color(ue.LinearColor(0.74, 0.84, 1.0, 1.0), False)
    atmosphere = spawn(ue.SkyAtmosphere, "Pilot Sky Atmosphere").get_component_by_class(ue.SkyAtmosphereComponent)
    sky = spawn(ue.SkyLight, "Pilot Sky Light").get_component_by_class(ue.SkyLightComponent)
    sky.set_mobility(ue.ComponentMobility.MOVABLE)
    sky.set_editor_property("source_type", ue.SkyLightSourceType.SLS_SPECIFIED_CUBEMAP)
    daylight = ue.load_asset("/Engine/MapTemplates/Sky/DaylightAmbientCubemap")
    if not isinstance(daylight, ue.TextureCube):
        raise RuntimeError("The UE daylight cubemap was not available")
    sky.set_cubemap(daylight)
    if mode != "pathtraced":
        sky.set_intensity(2.5)
    # A commandlet does not tick the editor world to process queued sky captures.
    ue.SystemLibrary.execute_console_command(viewer.world, "r.SkylightRecapture")
    fog = spawn(ue.ExponentialHeightFog, "Pilot Volumetric Fog").get_component_by_class(ue.ExponentialHeightFogComponent)
    fog.set_fog_density(0.008)
    fog.set_fog_height_falloff(0.15)
    fog.set_volumetric_fog(True)
    fog.set_volumetric_fog_distance(120000.0)
    ue.SystemLibrary.execute_console_command(viewer.world, "r.VolumetricFog.GridPixelSize 4")
    return sky, fog, atmosphere


def apply_quality_post_process(settings):
    values = {"auto_exposure_method": ue.AutoExposureMethod.AEM_MANUAL,
              "auto_exposure_apply_physical_camera_exposure": False,
              "auto_exposure_bias": 0.0, "bloom_intensity": 0.25,
              "lumen_scene_lighting_quality": 2.0, "lumen_final_gather_quality": 2.0,
              "lumen_reflection_quality": 2.0,
              "path_tracing_enable_reference_atmosphere": True}
    for name, value in values.items():
        settings.set_editor_property(f"override_{name}", True)
        settings.set_editor_property(name, value)


def capture(camera, target, output, mode="default", quality=False):
    rotation = ue.MathLibrary.find_look_at_rotation(camera, target)
    actor = spawn(ue.SceneCapture2D, "GTA IV Offscreen Camera", camera, rotation)
    component = actor.capture_component2d
    world = ue.get_editor_subsystem(ue.UnrealEditorSubsystem).get_editor_world()
    width, height = (3200, 1800) if quality and mode in ("lumen", "lumenhardware", "raytraced") else (1600, 900)
    render_target = ue.RenderingLibrary.create_render_target2d(world, width, height, ue.TextureRenderTargetFormat.RTF_RGBA8)
    component.set_editor_property("texture_target", render_target)
    component.set_editor_property("capture_source", ue.SceneCaptureSource.SCS_FINAL_COLOR_LDR)
    component.set_editor_property("fov_angle", 70.0)
    component.set_editor_property("capture_every_frame", False)
    component.set_editor_property("capture_on_movement", False)
    if mode != "default":
        automation = ue.load_class(None, "/Script/FunctionalTesting.AutomationBlueprintFunctionLibrary")
        try:
            ue.get_default_object(automation).call_method("FinishLoadingBeforeScreenshot")
        except (AttributeError, TypeError, RuntimeError):
            for name in ("M_Gta4Preview", "M_Gta4MaskedPreview", "M_Gta4Foliage", "M_Gta4TranslucentPreview"):
                material_path = f"/Game/Gta4Source/{name}"
                if ue.EditorAssetLibrary.does_asset_exist(material_path):
                    ue.MaterialEditingLibrary.get_statistics(ue.load_asset(material_path))
        component.set_editor_property("always_persist_rendering_state", True)
        hardware = mode in ("lumenhardware", "raytraced", "pathtraced")
        component.set_editor_property("use_ray_tracing_if_enabled", hardware)
        ue.SystemLibrary.execute_console_command(world, f"r.Lumen.HardwareRayTracing {int(hardware)}")
        if mode == "raytraced":
            ue.SystemLibrary.execute_console_command(world, "r.RayTracing.Shadows 1")
            if quality:
                ue.SystemLibrary.execute_console_command(world, "r.RayTracing.Shadows.SamplesPerPixel 16")
        elif mode == "lumenhardware":
            ue.SystemLibrary.execute_console_command(world, "r.RayTracing.Shadows 0")
        settings = component.get_editor_property("post_process_settings")
        samples = 512 if quality else 32
        show_flags = []
        if quality:
            show_flags.append(ue.EngineShowFlagsSetting("EyeAdaptation", True))
            apply_quality_post_process(settings)
        if mode == "pathtraced":
            show_flags.append(ue.EngineShowFlagsSetting("PathTracing", True))
            ue.SystemLibrary.execute_console_command(world, f"r.PathTracing.SamplesPerPixel {samples}")
        else:
            settings.set_editor_property("override_dynamic_global_illumination_method", True)
            settings.set_editor_property("dynamic_global_illumination_method", ue.DynamicGlobalIlluminationMethod.LUMEN)
            settings.set_editor_property("override_reflection_method", True)
            settings.set_editor_property("reflection_method", ue.ReflectionMethod.LUMEN)
        component.set_editor_property("post_process_settings", settings)
        if show_flags:
            component.set_editor_property("show_flag_settings", show_flags)
        for _ in range(samples if mode == "pathtraced" else 16 if quality else 12):
            component.capture_scene()
            ue.RenderingLibrary.read_render_target_raw_pixel(world, render_target, width // 2, height // 2)
    ue.GameplayStatics.flush_level_streaming(world)
    for _ in range(3):
        component.capture_scene()
        pixels = ue.RenderingLibrary.read_render_target_raw_pixel_area(world, render_target, width * 5 // 16, height // 4, width * 11 // 16, height * 29 // 36)
        count = len(pixels)
        bright = sum(max(pixels[i].r, pixels[i].g, pixels[i].b) > 30.6 for i in range(0, count, 32))
        colored = sum(max(pixels[i].r, pixels[i].g, pixels[i].b) -
                      min(pixels[i].r, pixels[i].g, pixels[i].b) > 10.2 for i in range(0, count, 32))
        clipped = sum(min(pixels[i].r, pixels[i].g, pixels[i].b) > 244.8 for i in range(0, count, 32))
        if quality and count:
            values = [max(pixels[i].r, pixels[i].g, pixels[i].b) for i in range(0, count, 32)]
            print(f"GTA4_PILOT_EXPOSURE mode={mode} average={sum(values) / len(values):.3f} "
                  f"bright={bright} colored={colored} clipped={clipped} samples={len(values)}")
        if (count and bright > count / 3200 and (mode == "default" or colored > count / 3200)
                and (not quality or clipped < count / 64)):
            break
    else:
        raise RuntimeError(f"Offscreen capture has no visible scene: {output.name}")
    ue.RenderingLibrary.export_render_target(world, render_target, str(output.parent), output.name)


def save_jersey_catalog(viewer, position):
    name = "JerseyViewerStreamCatalog"
    folder = "/Game/Maps"
    path = f"{folder}/{name}"
    if ue.EditorAssetLibrary.does_asset_exist(path):
        asset = ue.load_asset(path)
    else:
        factory = ue.DataAssetFactory()
        factory.set_editor_property("data_asset_class", ue.Gta4StreamCatalog)
        asset = ue.AssetToolsHelpers.get_asset_tools().create_asset(name, folder, ue.Gta4StreamCatalog, factory)
    cells = []
    selected = set()
    for cell, variants in viewer.tiles.items():
        origin = ue_location(next(iter(variants.values()))["origin"])
        if not REBUILD_WORLD and math.hypot(origin.x - position.x, origin.y - position.y) > viewer.tile_size * 280:
            continue
        data = ue.Gta4StreamCell()
        data.set_editor_property("cell", ue.IntPoint(*cell))
        data.set_editor_property("origin", origin)
        available = False
        for tier, tile in variants.items():
            package = viewer.packages.get(tile["name"])
            if package:
                object_path = f"{package}.{package.rsplit('/', 1)[-1]}"
                data.set_editor_property(tier, ue.SoftObjectPath(object_path))
                available = True
        if available:
            selected.add(cell)
            cells.append(data)

    links = []
    for px, py, cx, cy, road_x, road_y in viewer.surface_dependencies:
        if (px, py) not in selected:
            continue
        link = ue.Gta4SurfaceLink()
        link.set_editor_property("parent", ue.IntPoint(px, py))
        link.set_editor_property("child", ue.IntPoint(cx, cy))
        link.set_editor_property("anchor", ue_location((road_x, road_y, 0)))
        links.append(link)

    for name in ("M_Gta4Preview", "M_Gta4MaskedPreview", "M_Gta4Foliage", "M_Gta4TranslucentVertexAlphaPreview", "M_Gta4SurfaceGrime"):
        package = f"/Game/Gta4Source/{name}"
        if ue.EditorAssetLibrary.does_asset_exist(package):
            configure_preview_nanite(ue.load_asset(package))
    configure_preview_nanite(material((0.26, 0.26, 0.26)))

    asset.set_editor_property("cell_size", viewer.tile_size * 100)
    if REBUILD_WORLD and selected != set(viewer.tiles):
        raise RuntimeError("Incomplete streaming catalog")
    asset.set_editor_property("cells", cells)
    asset.set_editor_property("surface_links", links)
    if not ue.EditorAssetLibrary.save_loaded_asset(asset):
        raise RuntimeError("Could not save the Jersey runtime streaming catalog")
    print(f"GTA4_RUNTIME_CATALOG cells={len(cells)} surface_links={len(links)}")
    return asset


def rain_streak_material():
    name = "M_Gta4WeatherRainStreak"
    package = f"{CACHE_ROOT}/{name}"
    graph = ue.MaterialEditingLibrary
    code = """
        float edge = saturate(1 - abs(UV.x * 2 - 1));
        return edge * smoothstep(0, 0.2, UV.y) * smoothstep(0, 0.35, 1 - UV.y) * 0.74;
    """
    if ue.EditorAssetLibrary.does_asset_exist(package):
        asset = ue.load_asset(package)
        opacity = graph.get_material_property_input_node(asset, ue.MaterialProperty.MP_OPACITY)
        if opacity.get_editor_property("code") != code:
            opacity.set_editor_property("code", code)
            graph.recompile_material(asset)
            if not ue.EditorAssetLibrary.save_loaded_asset(asset):
                raise RuntimeError("Could not update rain streak opacity")
        return asset
    material_asset = ue.AssetToolsHelpers.get_asset_tools().create_asset(name, CACHE_ROOT, ue.Material, ue.MaterialFactoryNew())
    material_asset.set_editor_property("blend_mode", ue.BlendMode.BLEND_TRANSLUCENT)
    material_asset.set_editor_property("shading_model", ue.MaterialShadingModel.MSM_UNLIT)
    material_asset.set_editor_property("two_sided", True)
    material_asset.set_editor_property("used_with_instanced_static_meshes", True)
    uv = graph.create_material_expression(material_asset, ue.MaterialExpressionTextureCoordinate, -470, 150)
    opacity = graph.create_material_expression(material_asset, ue.MaterialExpressionCustom, -260, 150)
    slot = ue.CustomInput()
    slot.set_editor_property("input_name", "UV")
    opacity.set_editor_property("inputs", [slot])
    opacity.set_editor_property("output_type", ue.CustomMaterialOutputType.CMOT_FLOAT1)
    opacity.set_editor_property("code", code)
    graph.connect_material_expressions(uv, "", opacity, "UV")
    graph.connect_material_property(opacity, "", ue.MaterialProperty.MP_OPACITY)
    color = graph.create_material_expression(material_asset, ue.MaterialExpressionConstant3Vector, -270, -45)
    color.set_editor_property("constant", ue.LinearColor(0.45, 0.51, 0.61, 1))
    graph.connect_material_property(color, "", ue.MaterialProperty.MP_EMISSIVE_COLOR)
    graph.recompile_material(material_asset)
    if not ue.EditorAssetLibrary.save_loaded_asset(material_asset):
        raise RuntimeError("Could not save rain streak material")
    return material_asset


def rain_cloud_material():
    name = "M_Gta4RainCloud"
    package = f"{CACHE_ROOT}/{name}"
    graph = ue.MaterialEditingLibrary
    if ue.EditorAssetLibrary.does_asset_exist(package):
        asset = ue.load_asset(package)
        if asset.get_editor_property("is_sky"):
            return asset
        graph.delete_all_material_expressions(asset)
    else:
        asset = ue.AssetToolsHelpers.get_asset_tools().create_asset(name, CACHE_ROOT, ue.Material, ue.MaterialFactoryNew())
    asset.set_editor_property("material_domain", ue.MaterialDomain.MD_SURFACE)
    asset.set_editor_property("blend_mode", ue.BlendMode.BLEND_OPAQUE)
    asset.set_editor_property("shading_model", ue.MaterialShadingModel.MSM_UNLIT)
    asset.set_editor_property("two_sided", True)
    asset.set_editor_property("is_sky", True)
    direction = graph.create_material_expression(asset, ue.MaterialExpressionCameraVectorWS, -560, 0)
    clouds = graph.create_material_expression(asset, ue.MaterialExpressionCustom, -270, 0)
    ray = ue.CustomInput()
    ray.set_editor_property("input_name", "ViewDirection")
    clouds.set_editor_property("inputs", [ray])
    clouds.set_editor_property("output_type", ue.CustomMaterialOutputType.CMOT_FLOAT3)
    clouds.set_editor_property("code", """
        struct FCloudNoise {
            float Hash(float2 p) { return frac(sin(dot(p, float2(127.1, 311.7))) * 43758.5453); }
            float Noise(float2 p) {
                float2 i = floor(p), f = frac(p);
                float2 t = f * f * (3.0 - 2.0 * f);
                return lerp(lerp(Hash(i), Hash(i + float2(1,0)), t.x),
                            lerp(Hash(i + float2(0,1)), Hash(i + 1), t.x), t.y);
            }
        } Cloud;
        float3 d = -normalize(ViewDirection);
        float elevation = max(0.0, d.z);
        float2 p = d.xy * (3.9 / (0.32 + elevation));
        float density = Cloud.Noise(p) * 0.58 + Cloud.Noise(p * 2.13 + 2.1) * 0.27
                      + Cloud.Noise(p * 4.41 + 7.9) * 0.11 + Cloud.Noise(p * 9.07) * 0.04;
        float tone = lerp(0.115, 0.255, smoothstep(0.2, 0.8, density));
        tone = lerp(0.26, tone, smoothstep(0.0, 0.32, elevation));
        return tone * float3(0.91, 0.96, 1.0);
    """)
    graph.connect_material_expressions(direction, "", clouds, "ViewDirection")
    graph.connect_material_property(clouds, "", ue.MaterialProperty.MP_EMISSIVE_COLOR)
    graph.recompile_material(asset)
    if not ue.EditorAssetLibrary.save_loaded_asset(asset):
        raise RuntimeError("Could not save rain cloud material")
    return asset


def bind_weather_surfaces(viewer, root):
    metadata = root / "WeatherSurfaces.json"
    if not metadata.is_file():
        return None
    collection_name = "MPC_Gta4WeatherSurfaces"
    material_name = "M_Gta4WeatherAsphalt"
    tools = ue.AssetToolsHelpers.get_asset_tools()
    graph = ue.MaterialEditingLibrary
    collection_package = f"{CACHE_ROOT}/{collection_name}"
    collection = ue.load_asset(collection_package) if ue.EditorAssetLibrary.does_asset_exist(collection_package) else None
    if not collection:
        collection = tools.create_asset(collection_name, CACHE_ROOT, ue.MaterialParameterCollection,
                                        ue.MaterialParameterCollectionFactoryNew())
        scalar = ue.CollectionScalarParameter()
        scalar.set_editor_property("parameter_name", "Wetness")
        collection.set_editor_property("scalar_parameters", [scalar])
        if not ue.EditorAssetLibrary.save_loaded_asset(collection):
            raise RuntimeError("Could not save weather surface parameters")

    package = f"{CACHE_ROOT}/{material_name}"
    master = ue.load_asset(package) if ue.EditorAssetLibrary.does_asset_exist(package) else None
    texture_pins = (
        ("BaseColorTexture", ue.MaterialSamplerType.SAMPLERTYPE_COLOR),
        ("NormalTexture", ue.MaterialSamplerType.SAMPLERTYPE_NORMAL),
        ("MetallicRoughnessTexture", ue.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR),
    )
    bound = 0
    for tile, slots in json.loads(metadata.read_text(encoding="utf-8")).items():
        # Full rebuilds bind wetness in each import process to bound peak memory.
        if not slots or (REBUILD_WORLD and tile not in viewer.packages):
            continue
        mesh = ue.load_asset(viewer.packages[tile])
        instances = {slot.material_interface.get_name().casefold(): slot.material_interface
                     for slot in mesh.get_editor_property("static_materials") if slot.material_interface}
        for slot in slots:
            instance = instances[slot.casefold()]
            textures = {name: graph.get_material_instance_texture_parameter_value(instance, name)
                        for name, _ in texture_pins}
            if not all(textures.values()):
                raise RuntimeError(f"Missing original asphalt texture in {slot}")
            if not master:
                master = tools.create_asset(material_name, CACHE_ROOT, ue.Material, ue.MaterialFactoryNew())
                master.set_editor_property("used_with_instanced_static_meshes", True)
                nodes = {}
                for row, (name, sampler) in enumerate(texture_pins):
                    node = graph.create_material_expression(master, ue.MaterialExpressionTextureSampleParameter2D,
                                                            -600, 230 * row)
                    node.set_editor_property("parameter_name", name)
                    node.set_editor_property("texture", textures[name])
                    node.set_editor_property("sampler_type", sampler)
                    nodes[name] = node
                wetness = graph.create_material_expression(master, ue.MaterialExpressionCollectionParameter, -600, -240)
                wetness.set_editor_property("collection", collection)
                wetness.set_editor_property("parameter_name", "Wetness")
                base = nodes["BaseColorTexture"]
                wet_base = graph.create_material_expression(master, ue.MaterialExpressionMultiply, -280, 120)
                wet_base.set_editor_property("const_b", 0.76)
                graph.connect_material_expressions(base, "RGB", wet_base, "A")
                for row, (dry, output, wet, value, prop) in enumerate((
                    (base, "RGB", wet_base, 0.0, ue.MaterialProperty.MP_BASE_COLOR),
                    (nodes["MetallicRoughnessTexture"], "G", None, 0.20, ue.MaterialProperty.MP_ROUGHNESS),
                )):
                    lerp = graph.create_material_expression(master, ue.MaterialExpressionLinearInterpolate, 20, row * 320)
                    lerp.set_editor_property("const_b", value)
                    graph.connect_material_expressions(dry, output, lerp, "A")
                    if wet:
                        graph.connect_material_expressions(wet, "", lerp, "B")
                    graph.connect_material_expressions(wetness, "", lerp, "Alpha")
                    graph.connect_material_property(lerp, "", prop)
                graph.connect_material_property(nodes["NormalTexture"], "RGB", ue.MaterialProperty.MP_NORMAL)
                graph.recompile_material(master)
                if not ue.EditorAssetLibrary.save_loaded_asset(master):
                    raise RuntimeError("Could not save weather asphalt material")
            if instance.get_editor_property("parent") != master:
                graph.set_material_instance_parent(instance, master)
                for name, texture in textures.items():
                    graph.set_material_instance_texture_parameter_value(instance, name, texture)
                if not ue.EditorAssetLibrary.save_loaded_asset(instance):
                    raise RuntimeError(f"Could not save weather asphalt instance {slot}")
            bound += 1
    print(f"GTA4_WEATHER_ASPHALT_SLOTS {bound}")
    return collection


def add_timecycle_environment(viewer, sky, fog, atmosphere, surface_parameters=None):
    game = Path(os.environ.get("UE_GTA4_GAME_ROOT",
                               "D:/SteamLibrary/steamapps/common/Grand Theft Auto IV/GTAIV"))
    source = game / "pc/data/timecyc.dat"
    keyframes = []
    for (weather, hour), (ambient, sun, horizon, far_clip, fog_start) in read_timecycle(source).items():
        key = ue.Gta4TimecycleKey()
        for name, color in (("ambient", ambient), ("sun_color", sun), ("horizon", horizon)):
            key.set_editor_property(name, ue.LinearColor(*(value / 255.0 for value in color), 1.0))
        for name, value in (("weather", weather), ("hour", hour), ("far_clip", far_clip), ("fog_start", fog_start)):
            key.set_editor_property(name, value)
        keyframes.append(key)

    rig = spawn(ue.Gta4Environment, "GTA IV Timecycle")
    for name, value in (("sun", viewer.lights[0]), ("fill", viewer.lights[1]), ("sky", sky), ("fog", fog),
                        ("atmosphere", atmosphere), ("keyframes", keyframes)):
        rig.set_editor_property(name, value)
    rig.set_editor_property("rain_mesh", ue.load_asset("/Engine/BasicShapes/Plane"))
    rig.set_editor_property("rain_material", rain_streak_material())
    cloud_actor = spawn(ue.StaticMeshActor, "Overcast rain sky")
    cloud_actor.set_actor_enable_collision(False)
    cloud_actor.set_actor_scale3d(ue.Vector(16000, 16000, 16000))
    cloud = cloud_actor.static_mesh_component
    cloud.set_editor_property("visible", False)
    cloud.set_editor_property("cast_shadow", False)
    cloud.set_editor_property("use_as_occluder", False)
    cloud.set_editor_property("affect_dynamic_indirect_lighting", False)
    cloud.set_editor_property("affect_distance_field_lighting", False)
    cloud.set_editor_property("visible_in_ray_tracing", False)
    cloud.set_material(0, rain_cloud_material())
    cloud.set_static_mesh(ue.load_asset("/Engine/BasicShapes/Sphere"))
    cloud.set_collision_enabled(ue.CollisionEnabled.NO_COLLISION)
    rig.set_editor_property("rain_cloud", cloud)
    if surface_parameters:
        rig.set_editor_property("surface_parameters", surface_parameters)
    print(f"GTA4_TIMECYCLE_KEYFRAMES {len(keyframes)}")


def export_jersey_level(root, streaming=False):
    global PERSISTENT_ACTORS
    destination = "/Game/Maps/JerseyStreamingPilot" if streaming else "/Game/Maps/JerseyViewerPilot"
    camera, focus, _ = GROUND_VIEWS["jerseyground"]
    if streaming and REBUILD_WORLD:
        # Match the Funland street start in the runtime map.
        camera = (1037.875, -566.04767, 16.77074)
        focus = (1042.054, -575.132, 17.9455)
    position, target = ue_location(camera), ue_location(focus)
    ue.EditorLoadingAndSavingUtils.new_blank_map(False)
    PERSISTENT_ACTORS = True
    try:
        viewer = EditorWorldViewer(root)
        viewer.bind_existing()
        if REBUILD_WORLD:
            if (root / "sample.flag").exists():
                # The sample deliberately omits links to cells outside its footprint.
                viewer.surface_dependencies = [edge for edge in viewer.surface_dependencies
                                               if tuple(edge[2:4]) in viewer.tiles]
            missing = {tile["name"] for variants in viewer.tiles.values() for tile in variants.values()} - viewer.packages.keys()
            if missing or not viewer.water:
                raise RuntimeError(f"Missing prepared tiles or water: {sorted(missing)}")
        focus_cell = tuple(math.floor(value / viewer.tile_size) for value in focus[:2])
        if streaming:
            near_tile = (viewer.tiles.get(focus_cell, {}).get("detail") if REBUILD_WORLD else
                         viewer.select(position, available_only=True, radius=1.8).get(focus_cell))
            if not near_tile or not near_tile["name"].startswith("detail_"):
                raise RuntimeError("The Jersey streaming catalog is missing the street detail mesh")
            streamer = spawn(ue.Gta4WorldStream, "Jersey runtime streaming")
            streamer.set_editor_property("catalog", save_jersey_catalog(viewer, position))
            streamer.set_editor_property("visible_cell_radius", 2.4)
        else:
            # The fixed map only needs the Jersey street. Loading an entire
            # neighbourhood of high-detail meshes can exhaust commandlet memory.
            if REBUILD_WORLD:
                tile = viewer.tiles[focus_cell]["detail"]
                mesh = ue.load_asset(viewer.packages[tile["name"]])
                actor = spawn(ue.StaticMeshActor, tile["name"], ue_location(tile["origin"]))
                actor.static_mesh_component.set_static_mesh(mesh)
                viewer.visible[focus_cell] = tile["name"], actor
            else:
                viewer.refresh(position, limit=len(viewer.tiles), radius=1.8)
            if not viewer.visible.get(focus_cell, ("",))[0].startswith("detail_"):
                raise RuntimeError("The repaired Jersey detail mesh is missing")
            for _, actor in viewer.visible.values():
                actor.set_actor_enable_collision(False)
        sky, fog, atmosphere = configure_quality_pilot(viewer, "lumenhardware")
        if viewer.water:
            viewer.water.static_mesh_component.set_material(0, shoreline_material("lumenhardware"))
            if streaming:
                ue.Gta4ViewerGameMode.hide_actor_in_editor_at_startup(viewer.water)
        viewer.lights[0].light_component.set_intensity(8.0)
        if REBUILD_WORLD:
            weather = ue.load_asset(f"{CACHE_ROOT}/MPC_Gta4WeatherSurfaces")
            if not weather:
                raise RuntimeError("Missing weather collection")
        else:
            weather = bind_weather_surfaces(viewer, root)
        add_timecycle_environment(viewer, sky, fog, atmosphere, weather)
        post = spawn(ue.PostProcessVolume, "Jersey daylight exposure")
        post.set_editor_property("unbound", True)
        settings = post.get_editor_property("settings")
        apply_quality_post_process(settings)
        post.set_editor_property("settings", settings)
        start_rotation = ue.MathLibrary.find_look_at_rotation(position, target)
        player_start = spawn(ue.PlayerStart, "Jersey street start", position, start_rotation)
        player_start.set_editor_property("player_start_tag", ue.Name("Gta4StreetStart"))
        if ue.MathLibrary.vector_distance(player_start.get_actor_location(), position) > 1.0:
            raise RuntimeError("The Jersey player start was moved from the street camera")
        editor_camera = position + ue.Vector(1800, 400, 3000)
        editor_rotation = ue.MathLibrary.find_look_at_rotation(editor_camera, target)
        ue.Gta4ViewerGameMode.configure_level(viewer.world, editor_camera, editor_rotation)
        if not ue.EditorLoadingAndSavingUtils.save_map(viewer.world, destination):
            raise RuntimeError(f"Could not save {destination}")
        expected = len(viewer.visible) + int(viewer.water is not None) + 1  # Overcast sky mesh.
    finally:
        PERSISTENT_ACTORS = False

    if not ue.EditorLoadingAndSavingUtils.load_map(destination):
        raise RuntimeError(f"Could not reopen {destination}")
    actors = ue.get_editor_subsystem(ue.EditorActorSubsystem).get_all_level_actors()
    meshes = [actor for actor in actors if isinstance(actor, ue.StaticMeshActor) and actor.actor_has_tag(VIEWER_TAG)]
    if streaming and not any(isinstance(actor, ue.Gta4WorldStream) for actor in actors):
        raise RuntimeError("The saved Jersey level lost its streaming actor")
    if len(meshes) != expected or not any(isinstance(actor, ue.PlayerStart) for actor in actors):
        raise RuntimeError(f"Incomplete Jersey level reload: {len(meshes)}/{expected} meshes")
    exposure = next((actor for actor in actors if isinstance(actor, ue.PostProcessVolume)
                     and actor.get_actor_label() == "Jersey daylight exposure"), None)
    if not exposure or not exposure.get_editor_property("settings").get_editor_property("override_auto_exposure_method"):
        raise RuntimeError("The saved Jersey level lost its fixed exposure")
    print(f"GTA4_JERSEY_LEVEL_SAVED meshes={len(meshes)} player_start=verified exposure=verified")


def render_test(root, view, cached_only=False, lod_probe=False):
    ue.EditorLoadingAndSavingUtils.new_blank_map(False)
    viewer = EditorWorldViewer(root)
    translucent_path = "/Game/Gta4Source/M_Gta4TranslucentPreview"
    if ue.EditorAssetLibrary.does_asset_exist(translucent_path):
        configure_translucent_preview_lighting(ue.load_asset(translucent_path))
    ue.SystemLibrary.execute_console_command(viewer.world, "Editor.AsyncStaticMeshCompilation 0")
    ue.SystemLibrary.execute_console_command(viewer.world, "Editor.AsyncTextureCompilation 0")
    if cached_only:
        viewer.bind_existing()
    else:
        viewer.prepare({"overview"})
    moving = view == "jerseymove"
    if moving:
        view = "jerseyground"
    if view in REGIONAL_VIEWS or view in GROUND_VIEWS:
        camera, focus, filename = (REGIONAL_VIEWS | GROUND_VIEWS)[view]
        position, target = ue_location(camera), ue_location(focus)
        target_cell = tuple(math.floor(value / viewer.tile_size) for value in focus[:2])
        if lod_probe:
            focus_tile = viewer.tiles[target_cell]["detail"]["name"]
            viewer.packages = {name: package for name, package in viewer.packages.items()
                               if not name.startswith("detail_") or name == focus_tile}
            original_edges = viewer.surface_dependencies
            viewer.surface_dependencies = []
            unprotected = viewer.select(position, available_only=True).get(target_cell)
            viewer.surface_dependencies = original_edges
            if not unprotected or unprotected["name"] != focus_tile:
                raise RuntimeError(f"Could not reproduce the one-detail-tile scene at {view}")
        elif not cached_only:
            viewer.prepare_near(position)
        viewer.refresh(position, limit=len(viewer.tiles))
        actual = viewer.visible.get(target_cell)
        if lod_probe:
            if not actual or not actual[0].startswith("overview_"):
                raise RuntimeError(f"Coarse source coverage was not retained at {view}")
            print(f"GTA4_LOD_GUARD view={view} blocked={focus_tile} retained={actual[0]}")
        elif (root / "detail/detail.json").is_file() and (
                not actual or not actual[0].startswith("detail_")):
            raise RuntimeError(f"Detail tile is unavailable at the {view} focus cell")
    else:
        extents = [variants["overview"]["origin"] for variants in viewer.tiles.values() if "overview" in variants]
        x = (min(p[0] for p in extents) + max(p[0] for p in extents)) * 0.5
        y = (min(p[1] for p in extents) + max(p[1] for p in extents)) * 0.5
        extent = max(max(abs(p[0] - x), abs(p[1] - y)) for p in extents) + viewer.tile_size * 0.5
        target = ue_location((x, y, 0))
        position = ue_location((x + extent * 0.55, y - extent * 1.15, extent * 1.6))
        viewer.refresh(position, overview=True, limit=len(viewer.tiles))
        filename = "WorldOverview.png"
    if not viewer.visible:
        raise RuntimeError("No world tiles loaded")
    for name, actor in viewer.visible.values():
        if name.endswith("_material_pilot"):
            mesh = actor.static_mesh_component.get_editor_property("static_mesh")
            slots = mesh.get_editor_property("static_materials")
            graph = ue.MaterialEditingLibrary
            for parameter, prefix in (("NormalTexture", "n_"), ("MetallicRoughnessTexture", "r_")):
                textures = [graph.get_material_instance_texture_parameter_value(slot.material_interface, parameter)
                            for slot in slots if isinstance(slot.material_interface, ue.MaterialInstanceConstant)]
                bound = [texture.get_name().casefold() for texture in textures
                         if texture is not None and texture.get_name().casefold().startswith(prefix)]
                if not bound:
                    raise RuntimeError(f"Material pilot has no {parameter} bindings")
                print(f"GTA4_PILOT_MATERIALS {parameter}={len(bound)}")
                if "_autopbr_" in name and parameter == "MetallicRoughnessTexture":
                    matched = sum("_autopbr_" in texture for texture in bound)
                    if not matched:
                        raise RuntimeError("AutoPBR pilot has no matched roughness bindings")
                    print(f"GTA4_AUTOPBR_MATCHED_MATERIALS {matched}")
    mode = os.environ.get("UE_GTA4_RENDER_MODE", "default")
    if mode != "default":
        filename = f"{Path(filename).stem}-{mode}.png"
    elif lod_probe:
        filename = f"{Path(filename).stem}LodGuard.png"
    elif cached_only:
        filename = f"{Path(filename).stem}Preview.png"
    quality = os.environ.get("UE_GTA4_QUALITY_PILOT") == "1"
    if quality:
        filename = f"{Path(filename).stem}-quality.png"
        configure_quality_pilot(viewer, mode)
        if view == "jerseyshore":
            viewer.water.static_mesh_component.set_material(0, shoreline_material(mode))
            ue.SystemLibrary.execute_console_command(viewer.world, "r.Water.SingleLayer.Reflection 1")
            ue.SystemLibrary.execute_console_command(viewer.world, "r.Water.SingleLayer.Reflection.Denoising 1")
    capture(position, target, root / filename, mode, quality)
    if moving:
        for distance in (8, 16, 24):
            offset = ue_location((-distance, 0, distance * 0.09))
            frame_position = position + offset
            viewer.refresh(frame_position, limit=len(viewer.tiles))
            frame_tile = viewer.visible.get(target_cell)
            if not frame_tile or not frame_tile[0].startswith("detail_"):
                raise RuntimeError(f"Street lost its detail tile after moving {distance} m")
            output = root / f"{Path(filename).stem}-Move{distance:02d}.png"
            capture(frame_position, target + offset, output, mode, quality)
            print(f"GTA4_MOVING_FRAME distance={distance} tile={frame_tile[0]} visible={len(viewer.visible)}")
    detail_count = sum(name.startswith("detail_") for name, _ in viewer.visible.values())
    tile_count = len(viewer.visible)
    viewer.refresh(ue_location((4200, 4200, 300)), limit=len(viewer.tiles))
    if viewer.visible:
        raise RuntimeError("Streaming failed to unload tiles outside the viewing radius")
    print(f"GTA4_WORLD_RENDERED view={view} tiles={tile_count} detail={detail_count} unload=verified")


def verify_package_dependencies(packages):
    registry = ue.AssetRegistryHelpers.get_asset_registry()
    options = ue.AssetRegistryDependencyOptions()
    options.set_editor_property("include_hard_package_references", True)
    options.set_editor_property("include_soft_package_references", False)
    options.set_editor_property("include_searchable_names", False)
    options.set_editor_property("include_soft_management_references", False)
    options.set_editor_property("include_hard_management_references", False)
    pending = list(packages)
    seen = set()
    missing = []
    while pending:
        package = str(pending.pop())
        if package in seen or not package.startswith("/Game/"):
            continue
        seen.add(package)
        if not registry.get_assets_by_package_name(package, True):
            missing.append(package)
            continue
        pending.extend(registry.get_dependencies(package, options) or [])
    if missing:
        raise RuntimeError(f"{len(missing)} project package dependencies are missing: {missing[:8]}")
    return len(seen)


def verify_traversal(root, only_region=None, pilot=False):
    """Check the saved assets and drive the same bounded refresh used by the viewport."""
    if not (root / "detail/detail.json").is_file():
        raise RuntimeError("The complete detail manifest is required for traversal verification")
    ue.EditorLoadingAndSavingUtils.new_blank_map(False)
    viewer = EditorWorldViewer(root)
    viewer.bind_existing()
    missing = sorted(tile["name"] for variants in viewer.tiles.values()
                     for tile in variants.values() if tile["name"] not in viewer.packages)
    if missing and not pilot:
        raise RuntimeError(f"Missing Unreal packages for {len(missing)} world tiles: {missing[:8]}")

    if pilot and not only_region:
        raise ValueError("A pilot traversal needs one camera region")
    if pilot:
        origin = ue_location(REGIONAL_VIEWS[only_region][0])
        needed = viewer.select(origin)
        unprepared = sorted(tile["name"] for tile in needed.values() if tile["name"] not in viewer.packages)
        if unprepared:
            raise RuntimeError(f"Pilot camera needs an unprepared tile: {unprepared[:8]}")
        overview_packages = {viewer.packages[tile["name"]] for variants in viewer.tiles.values()
                             if (tile := variants.get("overview")) and tile["name"] in viewer.packages}
        tested_packages = overview_packages | {viewer.packages[tile["name"]] for tile in needed.values()}
        viewer.packages = {name: package for name, package in viewer.packages.items()
                           if package in tested_packages}
    else:
        tested_packages = viewer.packages.values()
    dependencies = verify_package_dependencies(tested_packages)
    far = ue_location((4200, 4200, 300))
    visits = []
    views = {only_region: REGIONAL_VIEWS[only_region]} if only_region else REGIONAL_VIEWS
    for region, (camera, focus, _) in views.items():
        location = ue_location(camera)
        target_cell = tuple(math.floor(value / viewer.tile_size) for value in focus[:2])
        desired = viewer.select(location, available_only=True)
        expected = desired.get(target_cell)
        if not expected or not expected["name"].startswith("detail_"):
            raise RuntimeError(f"{region} focus cell has no detail tile: {target_cell}")
        started = time.monotonic()
        for _ in range(math.ceil(len(desired) / 2)):
            viewer.refresh(location)
        actual = viewer.visible.get(target_cell)
        expected_names = {cell: tile["name"] for cell, tile in desired.items()}
        visible_names = {cell: value[0] for cell, value in viewer.visible.items()}
        if not actual or visible_names != expected_names:
            raise RuntimeError(f"Viewport refresh did not reach its expected tile state in {region}")
        for name, actor in viewer.visible.values():
            mesh = actor.static_mesh_component.get_editor_property("static_mesh")
            if not mesh or mesh.get_path_name().split(".", 1)[0] != viewer.packages[name]:
                raise RuntimeError(f"Viewport actor does not reference the expected mesh for {name}")
        elapsed = round(time.monotonic() - started, 2)
        detail_name = actual[0]
        base_tile = viewer.tiles[target_cell].get("overview")
        if not base_tile:
            raise RuntimeError(f"{region} focus cell has no overview fallback: {target_cell}")

        x, y, z = base_tile["origin"]
        within_band = ue_location((x + viewer.tile_size * 1.7, y, z + 100))
        viewer.refresh(within_band)
        if viewer.visible.get(target_cell) != actual:
            raise RuntimeError(f"{region} detail tile did not remain stable in the LOD hysteresis band")

        beyond_band = ue_location((x + viewer.tile_size * 2.2, y, z + 100))
        for _ in range(math.ceil(len(viewer.select(beyond_band, available_only=True)) / 2)):
            viewer.refresh(beyond_band)
        fallback = viewer.visible.get(target_cell)
        if not fallback or fallback[0] != base_tile["name"]:
            raise RuntimeError(f"{region} focus cell did not switch back to overview at distance")

        visits.append({"region": region, "focusCell": target_cell, "focusTile": detail_name,
                       "fallbackTile": fallback[0], "hysteresis": True,
                       "visibleTilesAtFocus": len(visible_names), "loadSeconds": elapsed})
        del actual, fallback
        viewer.refresh(far)
        if viewer.visible or viewer.pending_meshes or any(
                isinstance(actor, ue.StaticMeshActor) and actor.actor_has_tag(VIEWER_TAG) and actor != viewer.water
                for actor in viewer.actors.get_all_level_actors()):
            raise RuntimeError(f"Tile actors remained loaded while leaving {region}")
        ue.SystemLibrary.collect_garbage()
    result = {"preparedPackages": len(viewer.packages), "verifiedProjectDependencies": dependencies,
              "visits": visits, "unload": True}
    filename = (f"TraversalAudit-{only_region}Preview.json" if pilot else
                f"TraversalAudit-{only_region}.json" if only_region else "TraversalAudit.json")
    (root / filename).write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(f"GTA4_WORLD_TRAVERSED {json.dumps(result)}")

if __name__ == "__main__":
    root = Path(os.environ["UE_GTA4_WORLD_ROOT"])
    requested = os.environ.get("UE_GTA4_PREPARE_NAMES")
    if requested:
        names = set(requested.split(","))
        ue.EditorLoadingAndSavingUtils.new_blank_map(False)
        viewer = EditorWorldViewer(root)
        viewer.prepare(names=names)
        if REBUILD_WORLD:
            bind_weather_surfaces(viewer, root)
        if names != set(viewer.packages):
            raise RuntimeError(f"Unknown requested tiles: {sorted(names - set(viewer.packages))}")
        print(f"GTA4_WORLD_PREPARED tiles={len(names)}")
    else:
        view = os.environ.get("UE_GTA4_WORLD_VIEW", "overview")
        if view in ("jerseylevel", "jerseystream"):
            export_jersey_level(root, streaming=view == "jerseystream")
        elif view == "traverse":
            verify_traversal(root, os.environ.get("UE_GTA4_TRAVERSAL_REGION"),
                             pilot=os.environ.get("UE_GTA4_CACHED_ONLY") == "1")
        else:
            lod_probe = os.environ.get("UE_GTA4_LOD_PROBE") == "1"
            render_test(root, view, lod_probe or os.environ.get("UE_GTA4_CACHED_ONLY") == "1", lod_probe)
