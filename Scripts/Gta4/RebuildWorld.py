"""Build and verify local GTA IV assets with the matching Windows editor."""
import argparse
import hashlib
import json
import os
import shutil
import tempfile
import struct
import subprocess
import sys
from datetime import datetime, timezone
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
PROJECT = ROOT / "GTA4UE.uproject"
WORLD = ROOT / "Saved/Gta4WorldV3"
CONTENT = ROOT / "Content"
ASSETS = CONTENT / "Gta4World"
INDEX = ROOT / "Saved/Gta4Source/WorldIndex.json"
MODULE = "Gta4RuntimeViewer"
BIN = ROOT / "Plugins" / MODULE / "Binaries/Win64"
# Funland rides are in (2,-2), but their ground mesh belongs to (1,-2).
SAMPLE = ["--cell", "-3", "1", "--cell", "1", "-2", "--cell", "2", "-2"]
OPTIONAL_PLUGINS = "-DisablePlugins=DLSS,StreamlineDLSSG,StreamlineCore,StreamlineNGXCommon,StreamlineReflex"


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def save(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(".tmp")
    tmp.write_text(json.dumps(value, ensure_ascii=False, sort_keys=True), encoding="utf-8")
    tmp.replace(path)


def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def revision(game):
    # Include IMG payload changes as well as layout/definition changes.
    h = hashlib.sha256()
    for name in ("IndexWorld", "BuildWorldTiles", "MakeGlb", "DecodeRsc", "ReadImg", "Transforms"):
        h.update((HERE / (name + ".py")).read_bytes())
    for path in sorted(game.rglob("*")):
        if path.suffix.lower() in {".img", ".ide", ".wpl", ".dat", ".wdd", ".wdr", ".wtd"} and path.is_file():
            st = path.stat()
            h.update(f"{path.relative_to(game)}:{st.st_size}:{st.st_mtime_ns}\n".encode())
    return h.hexdigest()


def build_plugin(engine):
    build = engine / "Engine/Build/BatchFiles/Build.bat"
    dll = f"UnrealEditor-{MODULE}.dll"

    def compile_viewer(project):
        subprocess.run([str(build), "UnrealEditor", "Win64", "Development", f"-Project={project}",
                        f"-Module={MODULE}", "-NoHotReloadFromIDE", "-MaxParallelActions=4"], check=True, cwd=ROOT)

    if (ROOT / "Plugins/NVIDIA").exists() and (engine / "Engine/Plugins/Runtime/Nvidia/StreamlineDeepDVC").exists():
        # NvRTX's engine plugins cannot depend on the project's duplicate NVIDIA modules.
        # Build only the viewer in isolation. Its NVIDIA integration uses reflection.
        with tempfile.TemporaryDirectory(dir=ROOT / "Saved") as folder:
            project = Path(folder) / PROJECT.name
            plugin = project.parent / "Plugins" / MODULE
            plugin.mkdir(parents=True)
            shutil.copy2(PROJECT, project)
            shutil.copy2(ROOT / "Plugins" / MODULE / (MODULE + ".uplugin"), plugin)
            shutil.copytree(ROOT / "Plugins" / MODULE / "Source", plugin / "Source")
            compile_viewer(project)
            BIN.mkdir(parents=True, exist_ok=True)
            for binary in (dll, Path(dll).with_suffix(".pdb").name):
                source = plugin / "Binaries/Win64" / binary
                if binary == dll or source.exists():
                    shutil.copy2(source, BIN / binary)
    else:
        compile_viewer(PROJECT)
    # Module-only builds do not publish the target manifest.
    if not (BIN / dll).is_file():
        raise FileNotFoundError(BIN / dll)
    build_id = read(engine / "Engine/Binaries/Win64/UnrealEditor.modules")["BuildId"]
    save(BIN / "UnrealEditor.modules", {"BuildId": build_id, "Modules": {MODULE: dll}})


def editor(engine, game, label, marker, script="WorldViewer.py", **variables):
    exe = engine / "Engine/Binaries/Win64/UnrealEditor-Cmd.exe"
    logs = ROOT / "Saved/RebuildLogs"
    logs.mkdir(parents=True, exist_ok=True)
    log = logs / (label + ".log")
    env = {k: v for k, v in os.environ.items() if not k.startswith("UE_GTA4_")}
    env.update(UE_GTA4_WORLD_ROOT=str(WORLD), UE_GTA4_GAME_ROOT=str(game), UE_GTA4_REBUILD_WORLD="1", **variables)
    print(f"UE {label} -> {log}", flush=True)
    result = subprocess.run([exe, PROJECT, "-run=pythonscript", f"-script={HERE / script}",
                             "-unattended", "-nop4", "-nosplash", "-nocrashreports", "-NullRHI",
                             OPTIONAL_PLUGINS,
                             f"-abslog={log}"], env=env, cwd=ROOT, stdout=subprocess.DEVNULL)
    if result.returncode or not log.exists() or marker not in log.read_text(encoding="utf-8", errors="replace"):
        raise RuntimeError(f"{label} failed: {log}")


def test_runtime(engine):
    logs = ROOT / "Saved/RebuildLogs"
    logs.mkdir(parents=True, exist_ok=True)
    settings = logs / "Gta4GraphicsTest.ini"
    settings.write_text("[GTAIV.Graphics]\nMode=4\nShadows=2\nWindow=1\nDLSS=0\nScale=67\n", encoding="ascii")
    log = logs / "RealtimeFlight.log"
    result = subprocess.run([engine / "Engine/Binaries/Win64/UnrealEditor.exe", PROJECT,
        "/Game/Maps/JerseyStreamingPilot", "-game", "-RenderOffscreen", "-unattended",
        "-nosplash", "-NoCrashDialog", "-windowed", "-ResX=1280", "-ResY=720", OPTIONAL_PLUGINS,
        f"-Gta4GraphicsTestIni={settings}", "-Gta4TestRealtimePathTracing", f"-abslog={log}",
        "-ExecCmds=DisableAllScreenMessages,Automation RunTests GTA4.Runtime.StreamingFlight",
        "-TestExit=Automation Test Queue Empty"], cwd=ROOT, timeout=300)
    text = log.read_text(encoding="utf-8", errors="replace")
    if result.returncode or "GTA4 ReSTIR PT flight:" not in text or "Result={Success}" not in text:
        raise RuntimeError(f"Realtime flight test failed: {log}")
    print("Flight test passed:", log)


def convert(game, sample):
    def run(name, *args):
        subprocess.run([sys.executable, HERE / (name + ".py"), *args], cwd=ROOT, check=True)

    rev = revision(game)
    run("IndexWorld", game, INDEX)
    if read(INDEX)["stats"]["readErrors"]:
        raise RuntimeError("Game archive read errors. See " + str(INDEX))
    run("BuildWorldLodDependencies", INDEX, WORLD / "WorldSurfaceLod.json")
    water = WORLD / "WaterSurface_v3.glb"
    key = digest(game / "common/data/water.dat") + digest(HERE / "BuildWater.py") + digest(HERE / "MakeGlb.py")
    stamp = WORLD / "WaterSource.json"
    if not water.exists() or not stamp.exists() or read(stamp) != [key, digest(water)]:
        run("BuildWater", game / "common/data/water.dat", water)
        save(stamp, [key, digest(water)])
    for tier in ("overview", "detail"):
        options = ["--detail"] if tier == "detail" else []
        run("BuildWorldTiles", game, INDEX, WORLD / tier, "--source-revision", rev,
            *options, *(SAMPLE if sample else []))


def tiles():
    for tier in ("overview", "detail"):
        for tile in read(WORLD / tier / (tier + ".json"))["tiles"]:
            if tile["file"]:
                yield WORLD / tier / tile["file"]


def weather_slots(path):
    with path.open("rb") as f:
        magic, version, size, length, kind = struct.unpack("<4sIII4s", f.read(20))
        if (magic, version, size, kind) != (b"glTF", 2, path.stat().st_size, b"JSON"):
            raise ValueError(f"Invalid GLB: {path}")
        doc = json.loads(f.read(length))
    return [m["name"] for m in doc["materials"] if m.get("extras", {}).get("gta4WeatherSurface") == "asphalt"]


def inventory(folder):
    return {str(p.relative_to(CONTENT)): [p.stat().st_size, digest(p)] for p in folder.rglob("*.uasset")}


def valid_file(key, signature, deep):
    path = CONTENT / key
    return (isinstance(signature, list) and len(signature) == 2
            and path.is_file() and path.stat().st_size == signature[0] > 0
            and (not deep or digest(path) == signature[1]))


def package(path):
    return ASSETS / path.stem / "StaticMeshes" / (path.stem + ".uasset")


def receipt(path):
    return WORLD / "Prepared" / (path.stem + ".json")


def ready(path, importer, deep=False):
    from PreparedTileReceipt import matches_prepared_detail
    if not matches_prepared_detail(path, package(path), receipt(path)):
        return False
    info = read(receipt(path))
    return (info.get("importer") == importer and isinstance(info.get("files"), dict) and bool(info["files"])
            and (not deep or digest(path) == info.get("sourceHash"))
            and all(valid_file(k, v, deep) for k, v in info["files"].items()))


def record(path, importer):
    stat = path.stat()
    files = inventory(ASSETS / path.stem)
    if not files or not all(size for size, _ in files.values()):
        raise RuntimeError(f"Empty package in {path.stem}")
    save(receipt(path), dict(name=path.stem, sourceBytes=stat.st_size, sourceHash=digest(path),
         sourceWriteUtc=datetime.fromtimestamp(stat.st_mtime, timezone.utc).isoformat(),
         packageBytes=package(path).stat().st_size, files=files, importer=importer))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", type=Path, required=True)
    parser.add_argument("--game", type=Path, required=True)
    parser.add_argument("--sample", action="store_true", help="Only Jersey and Funland in a separate clean checkout")
    parser.add_argument("--check", action="store_true", help="Read-only integrity check")
    migration = parser.add_mutually_exclusive_group()
    migration.add_argument("--migrate-foliage", action="store_true", help="Upgrade cached foliage materials and opaque normals")
    migration.add_argument("--migrate", action="store_true", help="Rebind unambiguous decals in older caches")
    parser.add_argument("--test-rt", action="store_true", help="Run the offscreen NvRTX flight test after rebuilding")
    args = parser.parse_args()
    engine, game = args.engine.resolve(), args.game.resolve()
    for file in (game / "GTAIV.exe", game / "pc/data/timecyc.dat", game / "common/data/water.dat",
                 engine / "Engine/Binaries/Win64/UnrealEditor-Cmd.exe"):
        if not file.is_file():
            raise FileNotFoundError(file)
    if args.check and args.test_rt:
        parser.error("--check is read-only; run --test-rt separately")
    migrating = args.migrate or args.migrate_foliage
    if migrating and (args.check or args.sample or args.test_rt):
        parser.error("--migrate must run separately")
    if args.sample and not (WORLD / "sample.flag").exists() and (WORLD.exists() or ASSETS.exists()):
        parser.error("--sample requires a clean checkout")
    if not args.sample and (WORLD / "sample.flag").exists() and not migrating:
        parser.error("This is a sample checkout. Use --sample or a separate full checkout.")
    if not args.check:
        if not migrating and (WORLD / "HoldBatchImport").exists():
            raise RuntimeError("Existing HoldBatchImport. Use a clean checkout for the full rebuild.")
        import msvcrt
        (ROOT / "Saved").mkdir(exist_ok=True)
        lock = (ROOT / "Saved/MapImport.lock").open("a+b")
        msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
        build_plugin(engine)
        if migrating:
            from MigrateSurfaceDecals import plan
            plan(game, WORLD, WORLD / "MigrationIndex.json", ASSETS, foliage=args.migrate_foliage)
            if args.migrate_foliage:
                editor(engine, game, "Foliage", "GTA4_FOLIAGE_MIGRATED", "MigrateFoliage.py")
                return
            editor(engine, game, "Migrate", "GTA4_DECALS_MIGRATED", "MigrateSurfaceDecals.py")
            return
        WORLD.mkdir(parents=True, exist_ok=True)
        if args.sample:
            (WORLD / "sample.flag").touch()
        convert(game, args.sample)
    paths = list(tiles())
    if not paths:
        raise RuntimeError("No world tiles")
    importer = digest(HERE / "WorldViewer.py") + digest(HERE.parent / "ImportMap.py")
    build_id = read(engine / "Engine/Binaries/Win64/UnrealEditor.modules")["BuildId"]
    module = read(BIN / "UnrealEditor.modules")
    if module["BuildId"] != build_id or not (BIN / module["Modules"][MODULE]).is_file():
        raise RuntimeError("Viewer plugin is missing or belongs to another engine build")
    importer += build_id
    report = WORLD / "CompletedBuild.json"
    water = digest(WORLD / "WaterSurface_v3.glb")
    if not args.check:
        previous = read(report) if report.is_file() else {}
        force_water = (previous.get("water") != water or not package(WORLD / "WaterSurface_v3.glb").exists())
        repair_shared = any(not valid_file(key, value, True) for key, value in previous.get("shared", {}).items())
        slots = {p.stem: weather_slots(p) for p in paths if p.parent.name == "detail"}
        save(WORLD / "WeatherSurfaces.json", {k: v for k, v in slots.items() if v})
        for path in paths:
            if force_water or repair_shared or not ready(path, importer, deep=True):
                editor(engine, game, path.stem, "GTA4_WORLD_PREPARED", UE_GTA4_PREPARE_NAMES=path.stem,
                       UE_GTA4_FORCE_WATER=str(int(force_water)))
                record(path, importer)
                force_water = False
        for view in ("jerseylevel", "jerseystream"):
            editor(engine, game, view, "GTA4_JERSEY_LEVEL_SAVED", UE_GTA4_WORLD_VIEW=view)
    missing = [p.stem for p in paths if not ready(p, importer, args.check)]
    for item in ("Maps/JerseyStreamingPilot.umap", "Maps/JerseyViewerPilot.umap", "Maps/JerseyViewerStreamCatalog.uasset",
                 "Gta4World/MPC_Gta4WeatherSurfaces.uasset", "Gta4Source/M_Gta4SurfaceGrime.uasset",
                 "Gta4World/WaterSurface_v3/StaticMeshes/WaterSurface_v3.uasset"):
        if not (CONTENT / item).is_file() or not (CONTENT / item).stat().st_size:
            missing.append(item)
    if missing:
        raise RuntimeError(f"Missing or stale generated assets: {missing}")
    shared = inventory(CONTENT / "Gta4Source") | inventory(ASSETS / "WaterSurface_v3")
    shared.update(inventory(CONTENT / "Maps/PreviewMaterials"))
    for asset in ASSETS.glob("*.uasset"):
        shared[str(asset.relative_to(CONTENT))] = [asset.stat().st_size, digest(asset)]
    summary = {"sample": args.sample, "tiles": sorted(p.stem for p in paths),
               "shared": shared,
               "maps": {p.name: digest(p) for p in (CONTENT / "Maps").glob("Jersey*")
                        if p.suffix in (".uasset", ".umap")},
               "water": water,
               "weather": digest(WORLD / "WeatherSurfaces.json"),
               "lod": digest(WORLD / "WorldSurfaceLod.json")}
    if args.check:
        if read(report) != summary:
            raise RuntimeError("Shared assets or level manifests differ from the completed build")
        rev = revision(game)
        if any(tile.get("sourceRevision") != rev for tier in ("overview", "detail")
               for tile in read(WORLD / tier / (tier + ".json"))["tiles"]):
            raise RuntimeError("Source game files or converter changed since export")
    else:
        save(report, summary)
    print(f"Verified {len(paths)} tiles, water, weather and both levels")
    if args.test_rt:
        test_runtime(engine)


if __name__ == "__main__":
    main()
