"""Decode PC RSC5 drawables and texture dictionaries for the UE preview importer."""
import argparse
import base64
import json
import struct
import zlib
from pathlib import Path

from ReadImg import ImgArchive
from Transforms import multiply, rotate


DRAWABLE = 0x6E
TEXTURE_DICTIONARY = 8
FRAGMENT = 0x70
TEXTURE_FORMATS = {0x15: "A8R8G8B8", 0x32: "L8",
                   **{int.from_bytes(s.encode(), "little"): s for s in ("DXT1", "DXT3", "DXT5")}}
VERTEX_ELEMENT_SIZES = (2, 4, 6, 8, 4, 8, 12, 16, 4, 4, 4)


class Resource:
    def __init__(self, data, kind):
        magic, actual_kind, flags = struct.unpack_from("<4sII", data)
        if magic != b"RSC\x05" or actual_kind != kind:
            raise ValueError(f"Unexpected RSC5 resource: {magic!r}, type {actual_kind}")
        system_size = (flags & 0x7ff) << (8 + ((flags >> 11) & 15))
        graphics_size = ((flags >> 15) & 0x7ff) << (8 + ((flags >> 26) & 15))
        expanded = zlib.decompress(data[12:])
        if len(expanded) != system_size + graphics_size:
            raise ValueError("RSC5 expanded size differs from its header")
        self.system = expanded[:system_size]
        self.graphics = expanded[system_size:]

    def fields(self, offset, fmt):
        return struct.unpack_from("<" + fmt, self.system, offset)

    def pointer(self, offset, segment=5):
        value, = self.fields(offset, "I")
        if value == 0:
            return None
        if value >> 28 != segment:
            raise ValueError(f"Invalid RSC5 segment {value >> 28} at {offset:#x}")
        return value & 0x0fffffff

    def collection(self, offset):
        table = self.pointer(offset)
        count, capacity = self.fields(offset + 4, "HH")
        if count > capacity or (count and table is None):
            raise ValueError("Invalid RSC5 pointer collection")
        return [self.pointer(table + 4 * i) for i in range(count)]

    def string(self, offset):
        end = self.system.index(0, offset)
        return self.system[offset:end].decode("ascii")

    def graphics_slice(self, offset, count):
        if offset is None or offset + count > len(self.graphics):
            raise ValueError("Missing or truncated graphics data")
        return self.graphics[offset:offset + count]


BASE_COLOR_PARAM = 0x2B5170FD
NORMAL_PARAM = 0x46B7C64F
SPECULAR_PARAM = 0x608799C6


def material_info(resource, offset):
    count, = resource.fields(offset + 28, "I")
    pointers = resource.pointer(offset + 20)
    kinds = resource.pointer(offset + 36)
    parameter_names = resource.pointer(offset + 52)
    textures = {}
    for i in range(count):
        if resource.system[kinds + i] != 0:
            continue
        texture = resource.pointer(pointers + 4 * i)
        if texture is None:
            continue
        name = resource.pointer(texture + 20)
        if name is not None:
            key, = resource.fields(parameter_names + 4 * i, "I")
            textures[key] = resource.string(name)
    base_color = textures.get(BASE_COLOR_PARAM)
    if not base_color:
        base_color = next((name for key, name in textures.items()
                           if key not in (NORMAL_PARAM, SPECULAR_PARAM)), None)
    shader = resource.string(resource.pointer(offset + 68))
    try:
        preset_ptr = resource.pointer(offset + 72)
        preset = resource.string(preset_ptr) if preset_ptr is not None else shader
    except (ValueError, struct.error):
        # Older drawable dictionaries can carry an invalid optional preset label.
        # The shader name and texture bindings still describe a usable material.
        preset = shader
    return {"shader": shader, "preset": preset,
            "textures": [base_color] if base_color else [],
            "normalTexture": textures.get(NORMAL_PARAM),
            "specularTexture": textures.get(SPECULAR_PARAM)}


def mesh_info(resource, offset, material):
    vertex_buffer = resource.pointer(offset + 12)
    index_buffer = resource.pointer(offset + 28)
    index_count, _, vertex_count, primitive = resource.fields(offset + 44, "IIHH")
    if primitive != 3 or index_count % 3:
        raise ValueError(f"Unsupported drawable primitive {primitive} at {offset:#x}")
    if getattr(resource, "materials_only", False):
        return {"material": material, "index_count": index_count, "vertices": []}
    stride, = resource.fields(vertex_buffer + 12, "I")
    declaration = resource.pointer(vertex_buffer + 16)
    usage, _, _, _, types = resource.fields(declaration, "IHBBQ")
    layout = {}
    position = 0
    for semantic in range(16):
        if usage & (1 << semantic):
            kind = (types >> (semantic * 4)) & 15
            if kind >= len(VERTEX_ELEMENT_SIZES):
                raise ValueError(f"Unsupported vertex element type {kind}")
            layout[semantic] = (position, kind)
            position += VERTEX_ELEMENT_SIZES[kind]
    if position > stride:
        raise ValueError("Vertex declaration exceeds stride")

    vertex_data = resource.graphics_slice(resource.pointer(vertex_buffer + 8, 6), vertex_count * stride)
    index_data = resource.graphics_slice(resource.pointer(index_buffer + 8, 6), index_count * 2)

    def attribute(vertex, semantic, fmt, kind, default=None):
        if semantic not in layout and default is not None:
            return default
        offset, actual_kind = layout[semantic]
        if actual_kind != kind:
            raise ValueError(f"Unsupported encoding {actual_kind} for attribute {semantic}")
        return struct.unpack_from(fmt, vertex_data, vertex * stride + offset)

    vertices = [{
        "position": attribute(i, 0, "<3f", 6),
        "normal": attribute(i, 3, "<3f", 6, (0, 0, 1)),
        "uv": attribute(i, 6, "<2f", 5, (0, 0)),
        "decal_alpha": vertex_data[i * stride + layout[4][0] + 3] if layout.get(4, (0, -1))[1] == 9 else 255,
    } for i in range(vertex_count)]
    indices = [i for (i,) in struct.iter_unpack("<H", index_data)]
    if indices and max(indices) >= vertex_count:
        raise ValueError("Index outside vertex buffer")
    return {"material": material, "primitive": "TriangleList", "vertices": vertices, "indices": indices}


def decode_meshes(resource, root, material_count):
    lod = next((address for i in range(4)
                if (address := resource.pointer(root + 64 + 4 * i)) is not None), None)
    if lod is None:
        return []
    meshes = []
    for model in resource.collection(lod):
        mappings = resource.pointer(model + 16)
        for i, geometry in enumerate(resource.collection(model + 4)):
            material, = resource.fields(mappings + 2 * i, "H")
            if material >= material_count:
                raise ValueError("Unknown drawable material index")
            meshes.append(mesh_info(resource, geometry, material))
    return meshes


def decode_drawable(resource, root):
    shaders = resource.pointer(root + 8)
    if shaders is None:
        return [], [], []
    materials = [material_info(resource, s) for s in resource.collection(shaders + 8)]
    embedded = resource.pointer(shaders + 4)
    return (decode_meshes(resource, root, len(materials)), materials,
            texture_entries(resource, embedded) if embedded is not None else [])


def rest_pose(resource, root):
    skeleton = resource.pointer(root + 12)
    if skeleton is None:
        return {}
    table = resource.pointer(skeleton)
    count, = resource.fields(skeleton + 20, "H")
    if table is None or not count:
        return {}
    offsets = [table + 224 * i for i in range(count)]
    parents = {offset: resource.pointer(offset + 16) for offset in offsets}
    resolved = {}
    visiting = set()

    def joint(offset):
        if offset in resolved:
            return resolved[offset]
        if offset in visiting or offset not in parents:
            raise ValueError("Invalid fragment bone hierarchy")
        visiting.add(offset)
        position = resource.fields(offset + 32, "3f")
        rotation = resource.fields(offset + 64, "4f")
        parent = parents[offset]
        if parent is not None:
            parent_position, parent_rotation = joint(parent)
            position = tuple(a + b for a, b in zip(parent_position, rotate(position, parent_rotation)))
            rotation = multiply(parent_rotation, rotation)
        visiting.remove(offset)
        resolved[offset] = (position, rotation)
        return resolved[offset]

    return {resource.fields(offset + 20, "h")[0]: joint(offset) for offset in offsets}


def apply_rest_transform(mesh, transform):
    translation, rotation = transform
    for vertex in mesh["vertices"]:
        vertex["position"] = tuple(a + b for a, b in zip(rotate(vertex["position"], rotation), translation))
        vertex["normal"] = rotate(vertex["normal"], rotation)


def fragment_drawable(resource, root):
    meshes, materials, embedded = decode_drawable(resource, root)
    count, = resource.fields(0x1f3, "B")
    child_table = resource.pointer(0xd4)
    if not count or child_table is None:
        return meshes, materials, embedded
    transforms = rest_pose(resource, root)
    for i in range(count):
        child = resource.pointer(child_table + 4 * i)
        if child is None:
            continue
        child_root = resource.pointer(child + 0x90)
        if child_root is None:
            continue
        bone, = resource.fields(child + 0xe, "h")
        for mesh in decode_meshes(resource, child_root, len(materials)):
            if bone in transforms:
                apply_rest_transform(mesh, transforms[bone])
            meshes.append(mesh)
    return meshes, materials, embedded


def dictionary_drawables(resource):
    table = resource.pointer(16)
    count, = resource.fields(20, "H")
    entries = resource.collection(24)
    if count != len(entries) or (count and table is None):
        raise ValueError("Drawable dictionary hash and pointer counts differ")
    return {resource.fields(table + 4 * i, "I")[0]: entry for i, entry in enumerate(entries)}


def drawable(data, extension=".wdr", hash_value=None, *, materials_only=False):
    resource = Resource(data, FRAGMENT if extension == ".wft" else DRAWABLE)
    resource.materials_only = materials_only
    if extension == ".wdr":
        root = 0
    elif extension == ".wft":
        root = resource.pointer(0xb4)
    elif extension == ".wdd":
        root = dictionary_drawables(resource).get(hash_value)
    else:
        raise ValueError(f"Unsupported drawable extension: {extension}")
    if root is None:
        raise ValueError("No primary geometry for drawable")
    if extension == ".wft":
        return fragment_drawable(resource, root)
    return decode_drawable(resource, root)


def texture_entries(resource, offset=0):
    textures = []
    for info in resource.collection(offset + 24):
        width, height, code = resource.fields(info + 28, "HHI")
        if code not in TEXTURE_FORMATS:
            continue
        kind = TEXTURE_FORMATS[code]
        if kind.startswith("DXT"):
            size = ((width + 3) // 4) * ((height + 3) // 4) * (8 if kind == "DXT1" else 16)
        else:
            size = width * height * (4 if kind == "A8R8G8B8" else 1)
        name = resource.string(resource.pointer(info + 20)).removeprefix("pack:/").removesuffix(".dds")
        pixels = resource.graphics_slice(resource.pointer(info + 72, 6), size)
        textures.append({"name": name, "type": kind, "width": width, "height": height,
                         "bytes": base64.b64encode(pixels).decode("ascii")})
    return textures


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("game_root", type=Path)
    parser.add_argument("archive", type=Path)
    parser.add_argument("model")
    parser.add_argument("output", type=Path)
    parser.add_argument("dictionaries", nargs="*")
    args = parser.parse_args()
    archive = ImgArchive(args.game_root / args.archive, args.game_root / "GTAIV.exe")
    meshes, materials, textures = drawable(archive.read(args.model))
    for name in args.dictionaries:
        textures.extend(texture_entries(Resource(archive.read(name), TEXTURE_DICTIONARY)))
    args.output.write_text(json.dumps({"modelName": args.model, "meshes": meshes,
                                      "materials": materials, "textures": textures},
                                     separators=(",", ":"), allow_nan=False), encoding="utf-8")
    print(f"{args.archive} :: {args.model}: {len(meshes)} parts, {len(materials)} materials")


if __name__ == "__main__":
    main()
