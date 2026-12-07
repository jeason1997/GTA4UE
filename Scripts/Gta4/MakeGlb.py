import base64
import io
import json
import math
import struct
import sys
from pathlib import Path

from PIL import Image


def texture_png(texture, max_size=None, alpha=False):
    width, height = texture["width"], texture["height"]
    data = base64.b64decode(texture["bytes"])
    kind = texture["type"]
    if kind in ("DXT1", "DXT3", "DXT5"):
        fourcc = int.from_bytes(kind.encode("ascii"), "little")
        fields = [124, 0x81007, height, width, len(data), 0, 0, *([0] * 11),
                  32, 4, fourcc, *([0] * 5), 0x1000, 0, 0, 0, 0]
        image = Image.open(io.BytesIO(b"DDS " + struct.pack("<31I", *fields) + data))
    elif kind == "A8R8G8B8":
        image = Image.frombytes("RGBA", (width, height), data[:4 * width * height], "raw", "BGRA")
    elif kind == "L8":
        image = Image.frombytes("L", (width, height), data[:width * height])
    else:
        raise ValueError(f"Unsupported texture format {kind}")
    output = io.BytesIO()
    image = image.convert("RGBA" if alpha else "RGB")
    if max_size:
        image.thumbnail((max_size, max_size), Image.Resampling.LANCZOS)
    if texture.get("specular_to_roughness"):
        # GTA IV specular intensity is not an authored roughness map. Fit a dry-surface preview.
        roughness = image.convert("L").point(lambda value: round(215 - value * 0.60))
        image = Image.merge("RGB", (Image.new("L", image.size, 255), roughness,
                                    Image.new("L", image.size, 0)))
    elif "autopbr_roughness_channel" in texture:
        source = image.getchannel("RGB"[texture["autopbr_roughness_channel"]])
        roughness = source.point(lambda value: min(255, round(255 - value + 0.1275)))
        image = Image.merge("RGB", (Image.new("L", image.size, 255), roughness,
                                    Image.new("L", image.size, 0)))
    image.save(output, format="PNG")
    return output.getvalue()


def convert(source, destination):
    raw = json.loads(source.read_text(encoding="utf-8"))
    write_glb(raw, destination)


def write_glb(raw, destination):
    name = Path(raw["modelName"]).stem
    gltf = {"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}],
            "nodes": [{"mesh": 0, "name": name}], "meshes": [], "buffers": [],
            "bufferViews": [], "accessors": [], "images": [], "textures": [], "materials": []}
    binary = bytearray()

    def view(data, target=None):
        binary.extend(b"\0" * (-len(binary) % 4))
        entry = {"buffer": 0, "byteOffset": len(binary), "byteLength": len(data)}
        if target is not None:
            entry["target"] = target
        gltf["bufferViews"].append(entry)
        binary.extend(data)
        return len(gltf["bufferViews"]) - 1

    def accessor(values, component, shape, fmt, target, bounds=False):
        payload = b"".join(struct.pack(fmt, *row) for row in values)
        entry = {"bufferView": view(payload, target), "componentType": component,
                 "count": len(values), "type": shape}
        if bounds:
            entry["min"] = list(map(min, zip(*values)))
            entry["max"] = list(map(max, zip(*values)))
        gltf["accessors"].append(entry)
        return len(gltf["accessors"]) - 1

    textures = {texture["name"].casefold(): texture for texture in raw["textures"]}
    imported = {}

    def texture_index(name):
        key = name.casefold()
        if key not in imported:
            texture = textures[key]
            imported[key] = len(gltf["textures"])
            gltf["images"].append({"name": texture["name"], "mimeType": "image/png",
                                   "bufferView": view(texture_png(texture, raw.get("maxTextureSize"), texture.get("alpha", False)))})
            gltf["textures"].append({"source": len(gltf["images"]) - 1})
        return imported[key]

    for material in raw["materials"]:
        names = material["textures"]
        key = names[0].casefold() if names else ""
        pbr = {"metallicFactor": 0.0, "roughnessFactor": 0.84}
        if key in textures:
            pbr["baseColorTexture"] = {"index": texture_index(key)}
        elif names:
            raise ValueError(f"Base color texture missing: {names[0]}")

        definition = {"name": material.get("name", names[0] if names else material["shader"]), "pbrMetallicRoughness": pbr}
        if material.get("normalMap"):
            definition["normalTexture"] = {"index": texture_index(material["normalMap"])}
        if material.get("roughnessMap"):
            pbr["metallicRoughnessTexture"] = {"index": texture_index(material["roughnessMap"])}
            pbr["roughnessFactor"] = 1.0
        if material.get("weatherSurface"):
            definition["extras"] = {"gta4WeatherSurface": material["weatherSurface"]}
        if material.get("alphaMask"):
            definition.update(alphaMode="MASK", alphaCutoff=0.5, doubleSided=True)
        elif material.get("alphaMode") == "MASK":
            definition.update(alphaMode="MASK", alphaCutoff=0.5, doubleSided=True)
        elif material.get("alphaMode") == "BLEND":
            definition.update(alphaMode="BLEND", doubleSided=True)
        gltf["materials"].append(definition)

    primitives = []
    has_decal_alpha = any(vertex.get("decal_alpha", 255) != 255
                          for mesh in raw["meshes"] for vertex in mesh["vertices"])
    for mesh in raw["meshes"]:
        if mesh["primitive"] != "TriangleList" or len(mesh["indices"]) % 3:
            raise ValueError(f"Unsupported mesh primitive {mesh['primitive']}")
        positions, normals, uvs = [], [], []
        for vertex in mesh["vertices"]:
            x, y, z = vertex["position"]
            positions.append((x, z, -y))
            x, y, z = vertex["normal"]
            length = (x*x + y*y + z*z)**0.5
            normals.append((x/length, z/length, -y/length) if length else (0, 1, 0))
            uvs.append(tuple(value if math.isfinite(value) else 0.0 for value in vertex["uv"]))
        primitives.append({"material": mesh["material"], "indices":
                           accessor([(i,) for i in mesh["indices"]], 5125, "SCALAR", "<I", 34963),
                           "attributes": {"POSITION": accessor(positions, 5126, "VEC3", "<3f", 34962, True),
                                          "NORMAL": accessor(normals, 5126, "VEC3", "<3f", 34962),
                                          "TEXCOORD_0": accessor(uvs, 5126, "VEC2", "<2f", 34962)}})

        if has_decal_alpha:
            # UE 5.8 fills omitted colors on mixed primitives with FVector4f(1), which is red.
            colors = [(255, 255, 255, vertex.get("decal_alpha", 255)) for vertex in mesh["vertices"]]
            color_index = accessor(colors, 5121, "VEC4", "<4B", 34962)
            gltf["accessors"][color_index]["normalized"] = True
            primitives[-1]["attributes"]["COLOR_0"] = color_index
            if any(color[3] != 255 for color in colors):
                primitives[-1]["extras"] = {"gta4VertexAlpha": True}

    gltf["meshes"].append({"name": name, "primitives": primitives})
    binary.extend(b"\0" * (-len(binary) % 4))
    gltf["buffers"].append({"byteLength": len(binary)})
    document = json.dumps(gltf, separators=(",", ":"), allow_nan=False).encode("utf-8")
    document += b" " * (-len(document) % 4)
    with destination.open("wb") as output:
        output.write(struct.pack("<4sII", b"glTF", 2, 28 + len(document) + len(binary)))
        output.write(struct.pack("<I4s", len(document), b"JSON"))
        output.write(document)
        output.write(struct.pack("<I4s", len(binary), b"BIN\0"))
        output.write(binary)
    print(f"{name}: {len(primitives)} textured sections, {len(imported)} base color textures")


if __name__ == "__main__":
    convert(Path(sys.argv[1]), Path(sys.argv[2]))
