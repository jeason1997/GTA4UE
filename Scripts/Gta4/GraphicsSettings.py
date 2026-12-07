"""Local preferences for the GTA IV editor viewport."""
import json

DEFAULTS = {
    "mode": "software", "shadows": "raster", "ao": True, "reflections": True,
    "bloom": 0.25, "lens_flare": 0.0, "path_samples": 96, "denoise": True,
    "screen_percentage": 100, "antialiasing": 4, "view_distance": 2,
    "shadow_quality": 2, "texture_quality": 2, "effects_quality": 2,
    "gi_quality": 2, "reflection_quality": 2, "post_quality": 2,
    "motion_blur": False, "depth_of_field": True, "volumetric_fog": True,
    "vsync": False, "fps_limit": 0,
}

CHOICES = {
    "mode": ("raster", "software", "hardware", "pathtraced"),
    "shadows": ("off", "raster", "raytraced"),
    "ao": (False, True), "reflections": (False, True),
    "bloom": (0.0, 0.25, 0.5, 1.0), "lens_flare": (0.0, 0.2, 0.5, 1.0),
    "path_samples": (32, 96, 256, 512, 1024), "denoise": (False, True),
    "screen_percentage": (50, 67, 75, 85, 100, 125, 150, 200),
    "antialiasing": (0, 1, 2, 4),
    **{name: (0, 1, 2, 3, 4) for name in (
        "view_distance", "shadow_quality", "texture_quality", "effects_quality",
        "gi_quality", "reflection_quality", "post_quality")},
    "motion_blur": (False, True), "depth_of_field": (False, True),
    "volumetric_fog": (False, True), "vsync": (False, True),
    "fps_limit": (0, 30, 60, 90, 120, 144, 165, 240),
}

VIEWPORT_CVARS = {
    "screen_percentage": "r.ScreenPercentage", "antialiasing": "r.AntiAliasingMethod",
    "view_distance": "sg.ViewDistanceQuality", "shadow_quality": "sg.ShadowQuality",
    "texture_quality": "sg.TextureQuality", "effects_quality": "sg.EffectsQuality",
    "gi_quality": "sg.GlobalIlluminationQuality", "reflection_quality": "sg.ReflectionQuality",
    "post_quality": "sg.PostProcessQuality", "vsync": "r.VSyncEditor", "fps_limit": "t.MaxFPS",
}

QUALITY_KEYS = tuple(name for name in VIEWPORT_CVARS if name.endswith("_quality") or name == "view_distance")


def load(path):
    try:
        saved = json.loads(path.read_text(encoding="utf-8"))
    except (FileNotFoundError, ValueError):
        saved = {}
    if not isinstance(saved, dict):
        saved = {}
    return {name: saved[name] if name in saved and saved[name] in CHOICES[name] else default
            for name, default in DEFAULTS.items()}


def save(path, preferences):
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_suffix(".tmp")
    temporary.write_text(json.dumps(preferences, indent=2) + chr(10), encoding="utf-8")
    temporary.replace(path)
