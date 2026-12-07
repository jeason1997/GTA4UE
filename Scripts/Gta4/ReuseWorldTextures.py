"""Index identical GLB image payloads and prepare texture-only reuse imports."""
import argparse
import hashlib
import json
import shutil
import struct
from pathlib import Path


def read_glb_header(stream):
    magic, version, total_size, json_length, kind = struct.unpack("<4sIII4s", stream.read(20))
    if (magic, version, kind) != (b"glTF", 2, b"JSON"):
        raise ValueError("Not a GTA IV preview GLB")
    document = json.loads(stream.read(json_length))
    return document, total_size - 20 - json_length


def index_tile(path):
    with path.open("rb") as stream:
        document, _ = read_glb_header(stream)
        data_length, kind = struct.unpack("<I4s", stream.read(8))
        if kind != b"BIN\0":
            raise ValueError(f"Missing GLB binary data: {path}")
        base = stream.tell()
        hashes = {}
        for image in document.get("images", ()):
            view = document["bufferViews"][image["bufferView"]]
            offset, length = view["byteOffset"], view["byteLength"]
            if view.get("buffer") != 0 or not 0 <= offset <= data_length - length:
                raise ValueError(f"Invalid image payload: {path}")
            stream.seek(base + offset)
            payload = stream.read(length)
            if len(payload) != length:
                raise ValueError(f"Truncated image payload: {path}")
            hashes[image["name"].casefold()] = hashlib.sha256(payload).hexdigest()
        return hashes


def rewrite_for_reuse(source, output, reusable):
    """Remove reused images from the import description while preserving original vertex data."""
    with source.open("rb") as stream:
        doc, tail_length = read_glb_header(stream)
        if doc.get("extensionsUsed"):
            return {}
        protected_images = set()
        reusable_colors = set()
        material_channels = []
        for material in doc["materials"]:
            pbr = material["pbrMetallicRoughness"]
            channels = [(pbr, name, pbr[name]["index"]) for name in ("baseColorTexture", "metallicRoughnessTexture")
                        if name in pbr]
            channels += [(material, name, material[name]["index"])
                         for name in ("normalTexture", "occlusionTexture", "emissiveTexture") if name in material]
            material_channels.append(channels)
            for _, name, index in channels:
                image = doc["textures"][index]["source"]
                alias = doc["images"][image]["name"].casefold()
                if len(channels) == 1 and name == "baseColorTexture" and alias == material["name"].casefold():
                    reusable_colors.add(image)
                else:
                    protected_images.add(image)
        retained_images = []
        image_remap = {}
        reused = {}
        for old, image in enumerate(doc["images"]):
            name = image["name"].casefold()
            if name in reusable and old in reusable_colors and old not in protected_images:
                reused[old] = name
            else:
                image_remap[old] = len(retained_images)
                retained_images.append(image)
        kept_textures = []
        texture_remap = {}
        for old, texture in enumerate(doc["textures"]):
            image = texture["source"]
            if image in image_remap:
                texture_remap[old] = len(kept_textures)
                kept_textures.append({**texture, "source": image_remap[image]})
        reused_materials = {}
        for channels in material_channels:
            for container, name, old in channels:
                if old in texture_remap:
                    container[name]["index"] = texture_remap[old]
                else:
                    alias = reused[doc["textures"][old]["source"]]
                    reused_materials[alias] = reusable[alias]
                    del container[name]
        if not reused_materials:
            return {}
        if retained_images:
            doc["images"], doc["textures"] = retained_images, kept_textures
        else:
            del doc["images"], doc["textures"]
        content = json.dumps(doc, separators=(",", ":"), allow_nan=False).encode("utf-8")
        content += b" " * (-len(content) % 4)
        output.parent.mkdir(parents=True, exist_ok=True)
        with output.open("wb") as target:
            target.write(struct.pack("<4sIII4s", b"glTF", 2, 20 + len(content) + tail_length, len(content), b"JSON"))
            target.write(content)
            shutil.copyfileobj(stream, target, length=1024*1024)
        return reused_materials


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("world", type=Path)
    parser.add_argument("--staged", action="store_true", help="Index tiles already published during conversion")
    args = parser.parse_args()
    folder = args.world / "detail"
    if args.staged:
        tiles = [json.loads(path.read_text(encoding="utf-8"))["tile"]
                 for path in sorted(folder.glob("detail_*_v?.json"))]
    else:
        tiles = json.loads((folder / "detail.json").read_text(encoding="utf-8"))["tiles"]
    hashes = {}
    for tile in tiles:
        if tile["file"]:
            hashes[tile["name"]] = index_tile(folder / tile["file"])
    output = args.world / "DetailTextureIdentity.json"
    temporary = output.with_suffix(".json.tmp")
    temporary.write_text(json.dumps(hashes, separators=(",", ":")), encoding="utf-8")
    temporary.replace(output)
    print(f"Verified encoded PNG identities for {sum(map(len, hashes.values()))} detail texture references")


if __name__ == "__main__":
    main()
