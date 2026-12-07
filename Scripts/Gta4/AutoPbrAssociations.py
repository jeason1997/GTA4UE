"""Match authored GTA IV material inputs to the RTX Remix AutoPBR capture table."""
import json
from collections import defaultdict
from pathlib import PurePosixPath


def texture_name(name):
    return (name or "").casefold().removeprefix("pack:/").removesuffix(".dds")


def shader_name(name):
    return PurePosixPath((name or "").casefold().replace("\\", "/")).stem


class AutoPbrAssociations:
    def __init__(self, path):
        self.materials = defaultdict(set)
        self.shaders = defaultdict(set)
        data = json.loads(path.read_text(encoding="utf-8"))
        if data["version"] != 1:
            raise ValueError(f"Unsupported AutoPBR association format: {data['version']}")
        for item in data["associations"]:
            channel = item["spec_channel_index"]
            if channel not in (0, 1, 2):
                continue
            key = (texture_name(item["colormap_name"]), texture_name(item["normal_name"]),
                   texture_name(item["specular_name"]), item["specular_width"], item["specular_height"])
            self.materials[key].add(channel)
            self.shaders[key + (shader_name(item["shader_name"]),)].add(channel)

    def roughness_channel(self, color, normal, specular, shader):
        key = (texture_name(color), texture_name(normal), texture_name(specular["name"]),
               specular["width"], specular["height"])
        channels = self.shaders.get(key + (shader_name(shader),)) or self.materials.get(key, ())
        if len(channels) == 1:
            return next(iter(channels))
