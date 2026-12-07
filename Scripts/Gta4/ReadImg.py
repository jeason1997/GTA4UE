"""Read selected entries from a local GTA IV Complete Edition IMG v3 archive."""
import argparse
import hashlib
import struct
from pathlib import Path

from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes


HEADER = struct.Struct("<4I2H")
ENTRY = struct.Struct("<3I2H")
MAGIC = 0xA94E2A52
SECTOR_SIZE = 2048
COMPLETE_EDITION_KEY_OFFSETS = (0xC5B73C, 0xC5B33C)
KEY_DIGEST = "dea375ef1e6ef2223a1221c2c575c47bf17efa5e"


def game_cipher(executable):
    with executable.open("rb") as stream:
        for offset in COMPLETE_EDITION_KEY_OFFSETS:
            stream.seek(offset)
            key = stream.read(32)
            if hashlib.sha1(key).hexdigest() == KEY_DIGEST:
                return Cipher(algorithms.AES(key), modes.ECB())
    raise ValueError(f"Unsupported GTAIV.exe build: {executable}")


def decode_index_block(data, cipher):
    end = len(data) - len(data) % 16
    decoded = data[:end]
    for _ in range(16):
        decryptor = cipher.decryptor()
        decoded = decryptor.update(decoded) + decryptor.finalize()
    return decoded + data[end:]


class ImgArchive:
    def __init__(self, archive, executable):
        self.path = archive
        self.entries = {}
        size = archive.stat().st_size
        with archive.open("rb") as stream:
            header = stream.read(HEADER.size)
            if len(header) != HEADER.size:
                raise ValueError(f"Truncated IMG header: {archive}")
            cipher = None
            if int.from_bytes(header[:4], "little") != MAGIC:
                cipher = game_cipher(executable)
                header = decode_index_block(header, cipher)
            magic, version, count, index_size, entry_size, _ = HEADER.unpack(header)
            if (magic, version, entry_size) != (MAGIC, 3, ENTRY.size):
                raise ValueError(f"Unsupported IMG header: {archive}")
            records_size = count * ENTRY.size
            if not records_size <= index_size <= size - HEADER.size:
                raise ValueError(f"Invalid IMG index length: {archive}")
            index = stream.read(index_size)
        if cipher is not None:
            index = decode_index_block(index, cipher)
        names = index[records_size:].split(b"\0")
        if len(names) <= count or not all(names[:count]):
            raise ValueError(f"Invalid IMG name table: {archive}")
        for raw_name, record in zip(names, ENTRY.iter_unpack(index[:records_size])):
            name = raw_name.decode("ascii").casefold()
            flags, _, sector, used_sectors, padding_flags = record
            offset = sector * SECTOR_SIZE
            length = (used_sectors * SECTOR_SIZE - (padding_flags & 0x7ff)
                      if flags & 0xc0000000 else flags)
            if not 0 <= length <= size - offset:
                raise ValueError(f"Entry outside archive: {name}")
            if name in self.entries:
                raise ValueError(f"Duplicate IMG entry: {name}")
            self.entries[name] = offset, length

    def read(self, name):
        offset, length = self.entries[name.casefold()]
        with self.path.open("rb") as stream:
            stream.seek(offset)
            data = stream.read(length)
        if len(data) != length:
            raise ValueError(f"Truncated IMG entry: {name}")
        return data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("game_root", type=Path)
    parser.add_argument("archive", type=Path, help="IMG path relative to game root")
    parser.add_argument("output", type=Path)
    parser.add_argument("entries", nargs="+")
    args = parser.parse_args()
    archive = ImgArchive(args.game_root / args.archive, args.game_root / "GTAIV.exe")
    args.output.mkdir(parents=True, exist_ok=True)
    for name in args.entries:
        if Path(name).name != name or name in (".", ".."):
            parser.error(f"Expected a file name: {name}")
        data = archive.read(name)
        (args.output / name).write_bytes(data)
        print(f"{args.archive} :: {name} ({len(data)} bytes, {hashlib.sha256(data).hexdigest()})")


if __name__ == "__main__":
    main()
