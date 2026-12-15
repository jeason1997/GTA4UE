import json
import math
import os
import re
from pathlib import Path

import unreal as ue


ART_SOURCE = os.environ.get("UE_ART_SOURCE")
LEVEL = "/Game/Maps/Gta4AssetPreview" if ART_SOURCE else "/Game/Maps/ImportedMap"
PROJECT = Path(ue.Paths.convert_relative_path_to_full(ue.Paths.project_dir()))
PREVIEW_FOV = 70.0
IMPORT_TAG = ue.Name("ManifestImport")


def vector(values, size, field):
    if len(values) != size or any(type(v) not in (int, float) or not math.isfinite(v) for v in values):
        raise ValueError(f"{field} must contain {size} finite numbers")
    return values


def read_manifest(path):
    data = json.loads(path.read_text(encoding="utf-8-sig"))
    if data["version"] != 1 or data["coordinates"] != "ue_cm":
        raise ValueError("Expected version 1 and Unreal coordinates in centimeters")
    camera = data["camera"]
    vector(camera["location"], 3, "camera.location")
    vector(camera["target"], 3, "camera.target")
    if camera["location"] == camera["target"]:
        raise ValueError("Camera location and target must differ")
    names = set()
    meshes = {}
    for item in data["instances"]:
        name = item["id"]
        if not re.fullmatch(r"[A-Za-z0-9_-]+", name) or name in names:
            raise ValueError(f"Invalid or duplicate instance id: {name}")
        names.add(name)
        for field in ("location", "rotation", "scale"):
            vector(item[field], 3, f"{name}.{field}")
        if min(item["scale"]) <= 0:
            raise ValueError(f"{name}.scale must be positive")
        asset_path = item["mesh"]
        if asset_path not in meshes:
            asset = ue.load_asset(asset_path)
            if not isinstance(asset, ue.StaticMesh):
                raise ValueError(f"Missing static mesh: {asset_path}")
            meshes[asset_path] = asset
        if "color" in item:
            color = vector(item["color"], 3, f"{name}.color")
            if min(color) < 0 or max(color) > 1:
                raise ValueError(f"{name}.color must be in [0, 1]")
    return data, meshes


def material(color):
    suffix = "_".join(str(round(channel * 65535)) for channel in color)
    name = f"M_{suffix}"
    folder = "/Game/Maps/PreviewMaterials"
    existing = ue.load_asset(f"{folder}/{name}") if ue.EditorAssetLibrary.does_asset_exist(f"{folder}/{name}") else None
    if existing:
        return existing
    asset = ue.AssetToolsHelpers.get_asset_tools().create_asset(name, folder, ue.Material, ue.MaterialFactoryNew())
    graph = ue.MaterialEditingLibrary
    tint = graph.create_material_expression(asset, ue.MaterialExpressionConstant3Vector, -300, 0)
    tint.set_editor_property("constant", ue.LinearColor(*color, 1.0))
    graph.connect_material_property(tint, "", ue.MaterialProperty.MP_BASE_COLOR)
    graph.recompile_material(asset)
    if not ue.EditorAssetLibrary.save_loaded_asset(asset):
        raise RuntimeError(f"Could not save {asset.get_path_name()}")
    return asset


FOLIAGE_WORLD_NORMAL = "return Parameters.TangentToWorld[2];"


def configure_surface_normals(asset, foliage=False):
    graph = ue.MaterialEditingLibrary
    asset.set_editor_property("tangent_space_normal", False)
    normal = graph.create_material_expression(asset, ue.MaterialExpressionCustom, -360, 440)
    normal.set_editor_property("inputs", [])
    normal.set_editor_property("output_type", ue.CustomMaterialOutputType.CMOT_FLOAT3)
    # World-space foliage normals are already independent of card facing.
    # MaterialTemplate only auto-flips tangent-space normals for foliage.
    normal.set_editor_property("code", FOLIAGE_WORLD_NORMAL if foliage else """
        float3 n = Parameters.TangentToWorld[2];
        #if PIXELSHADER && !IS_NANITE_PASS
        float3 p = Parameters.WorldPosition_CamRelative;
        float3 g = cross(ddx(p), ddy(p));
        float len2 = dot(g,g);
        if (len2 > 1e-16) {
            g *= rsqrt(len2);
            if (dot(g, Parameters.CameraVector) < 0) g = -g;
            // Keep smooth normals except where they run along or into the face.
            n = lerp(g, n, smoothstep(0.25, 0.55, dot(n, g)));
        }
        #endif
        return n;
    """)
    if not graph.connect_material_property(normal, "", ue.MaterialProperty.MP_NORMAL):
        raise RuntimeError("Cannot bind world normal on " + asset.get_path_name())


def configure_leaf_coverage(asset):
    # UE temporal coverage is the analogue of the original stipple pass.
    asset.set_editor_property("dither_opacity_mask", True)
    asset.set_editor_property("opacity_mask_clip_value", 0.5)


def art_preview_material(texture, mode="opaque"):
    folder = "/Game/Gta4Source"
    name = {"opaque": "M_Gta4Preview", "mask": "M_Gta4MaskedPreview",
            "decal": "M_Gta4SurfaceGrime", "foliage": "M_Gta4Foliage",
            "blend": "M_Gta4TranslucentVertexAlphaPreview"}[mode]
    path = f"{folder}/{name}"
    graph = ue.MaterialEditingLibrary
    if ue.EditorAssetLibrary.does_asset_exist(path):
        asset = ue.load_asset(path)
        configure_preview_nanite(asset)
        if mode == "foliage":
            old = graph.get_material_property_input_node(asset, ue.MaterialProperty.MP_NORMAL)
            if (asset.get_editor_property("dither_opacity_mask")
                    and not asset.get_editor_property("tangent_space_normal")
                    and isinstance(old, ue.MaterialExpressionCustom)
                    and old.get_editor_property("code").strip() == FOLIAGE_WORLD_NORMAL):
                return asset
            if old:
                graph.delete_material_expression(asset, old)
            configure_surface_normals(asset, foliage=True)
            configure_leaf_coverage(asset)
            graph.recompile_material(asset)
            if not ue.EditorAssetLibrary.save_loaded_asset(asset):
                raise RuntimeError(f"Could not upgrade leaf coverage on {path}")
        if mode == "opaque" and not graph.get_material_property_input_node(asset, ue.MaterialProperty.MP_NORMAL):
            configure_surface_normals(asset)
            graph.recompile_material(asset)
            if not ue.EditorAssetLibrary.save_loaded_asset(asset):
                raise RuntimeError(f"Could not upgrade surface normals on {path}")
        if mode == "blend":
            configure_translucent_preview_lighting(asset)
        return asset
    asset = ue.AssetToolsHelpers.get_asset_tools().create_asset(
        name, folder, ue.Material, ue.MaterialFactoryNew()
    )
    base_color = graph.create_material_expression(asset, ue.MaterialExpressionTextureSampleParameter2D, -320, 0)
    base_color.set_editor_property("parameter_name", "BaseColorTexture")
    base_color.set_editor_property("texture", texture)
    graph.connect_material_property(base_color, "RGB", ue.MaterialProperty.MP_BASE_COLOR)
    if mode == "opaque":
        configure_surface_normals(asset)
    if mode in ("mask", "foliage"):
        if mode == "foliage":
            asset.set_editor_property("shading_model", ue.MaterialShadingModel.MSM_TWO_SIDED_FOLIAGE)
            graph.connect_material_property(base_color, "RGB", ue.MaterialProperty.MP_SUBSURFACE_COLOR)
            configure_surface_normals(asset, foliage=True)
            configure_leaf_coverage(asset)
        asset.set_editor_property("blend_mode", ue.BlendMode.BLEND_MASKED)
        asset.set_editor_property("two_sided", True)
        graph.connect_material_property(base_color, "A", ue.MaterialProperty.MP_OPACITY_MASK)
    elif mode in ("blend", "decal"):
        # Surface grime must receive the same deferred shadows as its substrate.
        masked = mode == "decal"
        asset.set_editor_property("blend_mode", ue.BlendMode.BLEND_MASKED if masked else ue.BlendMode.BLEND_TRANSLUCENT)
        asset.set_editor_property("two_sided", True)
        vertex_color = graph.create_material_expression(asset, ue.MaterialExpressionVertexColor, -320, -160)
        opacity = graph.create_material_expression(asset, ue.MaterialExpressionMultiply, -100, 0)
        graph.connect_material_expressions(base_color, "A", opacity, "A")
        graph.connect_material_expressions(vertex_color, "A", opacity, "B")
        if masked:
            asset.set_editor_property("dither_opacity_mask", True)
            graph.connect_material_property(opacity, "", ue.MaterialProperty.MP_OPACITY_MASK)
        else:
            graph.connect_material_property(opacity, "", ue.MaterialProperty.MP_OPACITY)
            asset.set_editor_property("translucency_lighting_mode",
                                      ue.TranslucencyLightingMode.TLM_SURFACE_PER_PIXEL_LIGHTING)
    roughness = graph.create_material_expression(asset, ue.MaterialExpressionConstant, -320, 200)
    roughness.set_editor_property("r", 0.84)
    graph.connect_material_property(roughness, "", ue.MaterialProperty.MP_ROUGHNESS)
    configure_preview_nanite(asset, save=False)
    graph.recompile_material(asset)
    if not ue.EditorAssetLibrary.save_loaded_asset(asset):
        raise RuntimeError(f"Could not save {path}")
    return asset


def configure_preview_nanite(asset, save=True):
    graph = ue.MaterialEditingLibrary
    usage = ue.MaterialUsage.MATUSAGE_NANITE
    if not graph.has_material_usage(asset, usage):
        graph.set_material_usage(asset, usage)
        if not graph.has_material_usage(asset, usage):
            raise RuntimeError(f"Could not enable Nanite usage for {asset.get_path_name()}")
        if save and not ue.EditorAssetLibrary.save_loaded_asset(asset):
            raise RuntimeError(f"Could not save Nanite usage for {asset.get_path_name()}")


def configure_translucent_preview_lighting(asset):
    mode = ue.TranslucencyLightingMode.TLM_SURFACE_PER_PIXEL_LIGHTING
    if asset.get_editor_property("translucency_lighting_mode") != mode:
        asset.set_editor_property("translucency_lighting_mode", mode)
        ue.MaterialEditingLibrary.recompile_material(asset)
        if not ue.EditorAssetLibrary.save_loaded_asset(asset):
            raise RuntimeError(f"Could not update translucency lighting for {asset.get_path_name()}")


def load_art_preview():
    source = Path(ART_SOURCE)
    task = ue.AssetImportTask()
    task.set_editor_property("filename", str(source))
    task.set_editor_property("destination_path", "/Game/Gta4Source")
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("save", True)
    ue.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    imported = task.get_objects()
    meshes = [asset for asset in imported if isinstance(asset, ue.StaticMesh)]
    textures = [asset for asset in imported if isinstance(asset, ue.Texture2D)]
    if len(meshes) != 1:
        raise RuntimeError(f"Expected one mesh and imported textures, got {len(meshes)} and {len(textures)}")
    mesh = meshes[0]
    graph = ue.MaterialEditingLibrary
    used_textures = set()
    parent = None
    for slot in mesh.get_editor_property("static_materials"):
        material_asset = slot.material_interface
        if not isinstance(material_asset, ue.MaterialInstanceConstant):
            raise RuntimeError("Mesh slot is missing its material instance")
        texture = graph.get_material_instance_texture_parameter_value(material_asset, "BaseColorTexture")
        if not texture:
            raise RuntimeError(f"Missing base color for {material_asset.get_name()}")
        used_textures.add(texture.get_path_name())
        if not parent:
            parent = art_preview_material(texture)
        graph.set_material_instance_parent(material_asset, parent)
        graph.set_material_instance_texture_parameter_value(material_asset, "BaseColorTexture", texture)
        graph.update_material_instance(material_asset)
        if not ue.EditorAssetLibrary.save_loaded_asset(material_asset):
            raise RuntimeError(f"Could not save {material_asset.get_path_name()}")
    if not used_textures:
        raise RuntimeError("No original base color textures are bound to the mesh")
    print(f"ART_PREVIEW mesh={mesh.get_path_name()} imported_textures={len(textures)} bound_base_colors={len(used_textures)}")
    origin = mesh.get_bounds().origin
    radius = mesh.get_bounds().sphere_radius
    target = [origin.x, origin.y, origin.z]
    camera = [origin.x + radius * 2.05, origin.y - radius * 1.65, origin.z + radius * 0.75]
    path = mesh.get_path_name()
    instances = [{"id": source.stem, "mesh": path, "location": [0, 0, 0],
                  "rotation": [0, 0, 0], "scale": [1, 1, 1]}]
    return {"instances": instances, "camera": {"location": camera, "target": target}}, {path: mesh}


def main():
    path = Path(os.environ.get("UE_MAP_MANIFEST", str(PROJECT / "Maps" / "TestMap.json")))
    data, meshes = load_art_preview() if ART_SOURCE else read_manifest(path)
    materials = {tuple(i["color"]): None for i in data["instances"] if "color" in i}
    for color in materials:
        materials[color] = material(color)
    levels = ue.get_editor_subsystem(ue.LevelEditorSubsystem)
    actors = ue.get_editor_subsystem(ue.EditorActorSubsystem)
    if ue.EditorAssetLibrary.does_asset_exist(LEVEL):
        if not levels.load_level(LEVEL):
            raise RuntimeError(f"Could not load {LEVEL}")
        for actor in actors.get_all_level_actors():
            if IMPORT_TAG in actor.tags and not actors.destroy_actor(actor):
                raise RuntimeError(f"Could not replace {actor.get_actor_label()}")
    elif not levels.new_level(LEVEL):
        raise RuntimeError(f"Could not create {LEVEL}")

    def spawn(actor_type, label, location=(0, 0, 0), rotation=None, transient=False):
        actor = actors.spawn_actor_from_class(actor_type, ue.Vector(*location), rotation or ue.Rotator(), transient)
        if not actor:
            raise RuntimeError(f"Could not spawn {label}")
        actor.set_actor_label(label)
        actor.tags = [IMPORT_TAG]
        return actor

    for item in data["instances"]:
        pitch, yaw, roll = item["rotation"]
        actor = spawn(ue.StaticMeshActor, item["id"], item["location"], ue.Rotator(roll, pitch, yaw))
        actor.static_mesh_component.set_static_mesh(meshes[item["mesh"]])
        actor.set_actor_scale3d(ue.Vector(*item["scale"]))
        if "color" in item:
            actor.static_mesh_component.set_material(0, materials[tuple(item["color"])])

    sun_yaw = 137 if ART_SOURCE else 35
    sun = spawn(ue.DirectionalLight, "Sun", rotation=ue.Rotator(0, -52, sun_yaw))
    sun.light_component.set_editor_property("intensity", 12.0)
    fill = spawn(ue.DirectionalLight, "Preview Fill", rotation=ue.Rotator(0, -52, -140))
    fill.light_component.set_editor_property("intensity", 4.0)
    fill.light_component.set_editor_property("cast_shadows", False)
    spawn(ue.SkyAtmosphere, "Atmosphere")
    sky = spawn(ue.SkyLight, "Sky")
    sky.light_component.set_editor_property("real_time_capture", True)
    camera = data["camera"]
    rotation = ue.MathLibrary.find_look_at_rotation(ue.Vector(*camera["location"]), ue.Vector(*camera["target"]))
    preview_camera = spawn(ue.CameraActor, "Preview Camera", camera["location"], rotation)
    preview_camera.get_component_by_class(ue.CameraComponent).set_field_of_view(PREVIEW_FOV)
    imported_count = sum(IMPORT_TAG in actor.tags for actor in actors.get_all_level_actors())
    if imported_count != len(data["instances"]) + 5:
        raise RuntimeError(f"Unexpected imported actor count: {imported_count}")
    if not levels.save_current_level():
        raise RuntimeError(f"Could not save {LEVEL}")

    capture = spawn(ue.SceneCapture2D, "Offscreen Capture", camera["location"], rotation, True)
    component = capture.capture_component2d
    world = ue.get_editor_subsystem(ue.UnrealEditorSubsystem).get_editor_world()
    target = ue.RenderingLibrary.create_render_target2d(world, 1280, 720, ue.TextureRenderTargetFormat.RTF_RGBA8)
    component.set_editor_property("texture_target", target)
    component.set_editor_property("capture_source", ue.SceneCaptureSource.SCS_FINAL_COLOR_LDR)
    component.set_editor_property("fov_angle", PREVIEW_FOV)
    component.set_editor_property("capture_every_frame", False)
    component.set_editor_property("capture_on_movement", False)
    component.capture_scene()
    output = PROJECT / "Saved" / ("Gta4Source" if ART_SOURCE else "MapPreview")
    output.mkdir(parents=True, exist_ok=True)
    ue.RenderingLibrary.export_render_target(world, target, str(output), "MapPreview.png")
    print(f"MAP_IMPORT_COMPLETE instances={len(data['instances'])} preview={output / 'MapPreview.png'}")


if __name__ == "__main__":
    main()
