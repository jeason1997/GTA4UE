"""Split a successful versioned iOS Cook/Stage and assemble an unsigned IPA."""

import argparse
import os
from pathlib import Path
import plistlib
import re
import shutil
import struct
import subprocess
import zipfile


ROOT = Path(__file__).resolve().parents[1]
APP = "Payload/GTA4UE.app/"
MAP_VERSION = 2
PACK = f"gta4-map-v{MAP_VERSION}"
MAP_DIR = f"GTA4-Map-v{MAP_VERSION}"
EXTENSIONS = (".pak", ".utoc", ".ucas")
PAKS = Path("cookeddata/gta4ue/content/paks")
MAP_CONTENT = re.compile(r'"\.\./\.\./\.\./GTA4UE/Content/(?:Gta4World|Gta4Source|Maps)/', re.I)


def write_lines(path, lines):
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def split_containers(args, work):
    cook = ROOT / "Saved/Cooked/IOS"
    stage_log = ROOT / "Saved/Logs/StageIOS-Versioned.log"
    assert "BUILD SUCCESSFUL" in stage_log.read_text(encoding="utf-8-sig", errors="replace")
    responses = args.engine / "Programs/AutomationTool/Saved/ResponseFiles"
    pak = args.engine / "Binaries/Win64/UnrealPak.exe"
    project = ROOT / "GTA4UE.uproject"
    store = f"-ProjectStore={cook / 'ue.projectstore'}"
    crypto = f"-cryptokeys={cook / 'GTA4UE/Metadata/Crypto.json'}"
    common = [str(pak), str(project), store, crypto, "-platform=IOS", "-unattended",
              "-compressionformats=Oodle", "-compresslevel=4", "-compressmethod=Mermaid",
              "-AlignForMemoryMapping=16"]
    base = work / "base"
    mobile_map = work / MAP_DIR
    base.mkdir(exist_ok=True)
    mobile_map.mkdir(exist_ok=True)

    def split(name):
        lines = (responses / name).read_text(encoding="utf-8-sig").splitlines()
        return ([line for line in lines if not MAP_CONTENT.search(line)],
                [line for line in lines if MAP_CONTENT.search(line)])

    base_io, map_io = split("PakListIoStore_gta4ue-ios.txt")
    assert any("/Engine/Content/Maps/Entry.umap" in line for line in base_io)
    assert any("/Maps/JerseyStreamingPilot.umap" in line for line in map_io)
    base_pak, map_pak = split("PakList_gta4ue-ios.txt")
    for name in ("IOSEngine.ini", "IOSInput.ini"):
        destination = f"../../../GTA4UE/Config/IOS/{name}"
        base_pak = [line for line in base_pak if f'"{destination}"' not in line]
        base_pak.append(f'"{ROOT / "Config/IOS" / name}" "{destination}" -compress')
    # FPakPlatformFile mounts the .utoc alongside a matching .pak.
    marker = work / "MapPackVersion.txt"
    marker.write_text(f"{MAP_VERSION}\n", encoding="ascii")
    map_pak.append(f'"{marker}" "../../../GTA4UE/Content/GTA4MapPackVersion.txt"')
    base_stem = base / "gta4ue-ios"
    map_stem = mobile_map / PACK
    for stem in (base_stem, map_stem, base / "global"):
        for extension in EXTENSIONS:
            stem.with_suffix(extension).unlink(missing_ok=True)
    commands = []
    for stem, lines in ((base_stem, base_pak), (map_stem, map_pak)):
        response = work / f"{stem.name}-pak.txt"
        write_lines(response, lines)
        commands.append(f'"{stem.with_suffix(".pak")}" -create="{response}"')
    pak_commands = work / "PakCommands.txt"
    write_lines(pak_commands, commands)
    subprocess.run([*common, f"-CreateMultiple={pak_commands}"], check=True)

    commands = []
    for stem, lines in ((base_stem, base_io), (map_stem, map_io)):
        response = work / f"{stem.name}-io.txt"
        write_lines(response, lines)
        commands.append(f'-Output="{stem.with_suffix(".utoc")}" -ContainerName={stem.name} -ResponseFile="{response}"')
    io_commands = work / "IoStoreCommands.txt"
    write_lines(io_commands, commands)
    subprocess.run([*common, f"-CreateGlobalContainer={base / 'global.utoc'}",
                    f"-CookedDirectory={cook}", f"-Commands={io_commands}",
                    "-compressionMinBytesSaved=1024", "-compressionMinPercentSaved=5",
                    "-WriteBackMetadataToAssetRegistry=Disabled"], check=True)
    sizes = [str(map_stem.with_suffix(ext).stat().st_size) for ext in EXTENSIONS]
    assert all(int(size) > 0 for size in sizes)
    write_lines(map_stem.with_suffix(".sizes"), sizes)


def assemble(args, work):
    base = work / "base"
    stage = ROOT / "Saved/StagedBuilds/IOS"
    out = ROOT / "Builds/GTA4UE-iOS"
    out.mkdir(parents=True, exist_ok=True)
    target = out / "GTA4UE.ipa"
    part = work / "GTA4UE.ipa.partial"
    with zipfile.ZipFile(args.native) as native, zipfile.ZipFile(part, "w") as archive:
        for item in native.infolist():
            name = item.filename
            if "/_CodeSignature/" in name or name.endswith("/embedded.mobileprovision"):
                continue
            if name.startswith(APP + "cookeddata/"):
                continue
            data = native.read(item)
            if name == APP + "Info.plist":
                info = plistlib.loads(data)
                info.update(UIFileSharingEnabled=True, LSSupportsOpeningDocumentsInPlace=True)
                data = plistlib.dumps(info)
            archive.writestr(item, data)
        existing = set(archive.namelist())
        for file in stage.rglob("*"):
            relative = file.relative_to(stage)
            if not file.is_file() or file.name.startswith("Manifest_") or relative.is_relative_to(PAKS):
                continue
            entry = APP + relative.as_posix()
            if entry not in existing:
                archive.write(file, entry)
        for name in ("global.utoc", "global.ucas", "gta4ue-ios.pak", "gta4ue-ios.utoc", "gta4ue-ios.ucas"):
            archive.write(base / name, APP + (PAKS / name).as_posix())

    with zipfile.ZipFile(part) as archive:
        info = plistlib.loads(archive.read(APP + "Info.plist"))
        assert info["DTPlatformName"] == "iphoneos" and info["UIFileSharingEnabled"]
        with archive.open(APP + info["CFBundleExecutable"]) as binary:
            assert struct.unpack("<II", binary.read(8)) == (0xFEEDFACF, 0x0100000C)
        assert not any(PACK in name for name in archive.namelist())
        assert archive.testzip() is None
    destination = out / MAP_DIR
    destination.mkdir(exist_ok=True)
    source = work / MAP_DIR
    if not (source / (PACK + ".sizes")).is_file():
        source = destination
    sizes = (source / (PACK + ".sizes")).read_text(encoding="ascii").splitlines()
    assert len(sizes) == len(EXTENSIONS)
    assert all((source / (PACK + ext)).stat().st_size == int(size) > 0
               for ext, size in zip(EXTENSIONS, sizes))
    for extension in (*EXTENSIONS, ".sizes"):
        name = PACK + extension
        if source != destination:
            os.replace(source / name, destination / name)
    part.replace(target)
    print(f"{target}: {target.stat().st_size:,} bytes")
    print(f"{destination}: {sum(file.stat().st_size for file in destination.iterdir()):,} bytes")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", type=Path, required=True, help="Unreal Engine directory")
    parser.add_argument("--native", type=Path, help="Fresh unsigned native app ZIP, with Payload/GTA4UE.app")
    parser.add_argument("--reuse-containers", action="store_true")
    options = parser.parse_args()
    work_directory = ROOT / "Saved/Temp/iOSSplit"
    work_directory.mkdir(parents=True, exist_ok=True)
    if not options.reuse_containers:
        split_containers(options, work_directory)
    if options.native:
        assemble(options, work_directory)
