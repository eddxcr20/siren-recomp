import argparse
import csv
import fnmatch
import struct
import sys
from dataclasses import dataclass
from pathlib import Path

SECTOR = 2048


@dataclass
class IsoFile:
    path: str
    lba: int
    size: int


@dataclass
class TblEntry:
    index: int
    lba: int
    size: int
    name_offset: int
    name: str


def read_sectors(f, lba: int, count: int) -> bytes:
    f.seek(lba * SECTOR)
    return f.read(count * SECTOR)


def parse_directory(f, lba: int, size: int, prefix: str, out: list[IsoFile]) -> None:
    data = read_sectors(f, lba, (size + SECTOR - 1) // SECTOR)
    pos = 0
    while pos < size:
        length = data[pos]
        if length == 0:
            pos = (pos // SECTOR + 1) * SECTOR
            continue
        record = data[pos:pos + length]
        extent = struct.unpack_from("<I", record, 2)[0]
        data_len = struct.unpack_from("<I", record, 10)[0]
        flags = record[25]
        name_len = record[32]
        raw_name = record[33:33 + name_len]
        pos += length
        if raw_name in (b"\x00", b"\x01"):
            continue
        name = raw_name.decode("ascii", "replace").split(";")[0]
        path = f"{prefix}/{name}"
        if flags & 0x02:
            parse_directory(f, extent, data_len, path, out)
            continue
        out.append(IsoFile(path, extent, data_len))


def list_iso(iso: Path) -> tuple[list[IsoFile], int]:
    with iso.open("rb") as f:
        pvd = read_sectors(f, 16, 1)
        if pvd[1:6] != b"CD001":
            sys.exit(f"{iso}: no ISO9660 PVD at sector 16")
        volume_sectors = struct.unpack_from("<I", pvd, 80)[0]
        root = pvd[156:156 + 34]
        root_lba = struct.unpack_from("<I", root, 2)[0]
        root_size = struct.unpack_from("<I", root, 10)[0]
        files: list[IsoFile] = []
        parse_directory(f, root_lba, root_size, "", files)
    return sorted(files, key=lambda e: e.lba), volume_sectors


def read_cstring(buf: bytes, offset: int) -> str:
    end = buf.find(b"\x00", offset)
    if end < 0:
        end = len(buf)
    return buf[offset:end].decode("ascii", "replace")


def decode_tbl(raw: bytes) -> tuple[dict, list[TblEntry]]:
    data = bytes(b ^ 0xFF for b in raw)
    magic = data[0:4]
    count, total, unk0, entries_off, names_off = struct.unpack_from("<5I", data, 4)
    header = {
        "magic": magic,
        "count": count,
        "total_size": total,
        "unk_0x0c": unk0,
        "entries_offset": entries_off,
        "names_offset": names_off,
        "file_len": len(data),
    }
    entry_size = (names_off - entries_off) // count if count else 0
    header["entry_size"] = entry_size
    entries: list[TblEntry] = []
    for i in range(count):
        base = entries_off + i * entry_size
        lba, size, name_off = struct.unpack_from("<3I", data, base)
        name = read_cstring(data, names_off + name_off)
        entries.append(TblEntry(i, lba, size, name_off, name))
    return header, entries


def find_container(files: list[IsoFile], lba: int) -> str:
    for f in files:
        sectors = (f.size + SECTOR - 1) // SECTOR
        if f.lba <= lba < f.lba + max(sectors, 1):
            return f.path
    return "?"


def cmd_ls(args) -> None:
    files, volume = list_iso(Path(args.iso))
    print(f"volume_sectors={volume} ({volume * SECTOR} bytes)")
    for f in files:
        end = f.lba + (f.size + SECTOR - 1) // SECTOR
        print(f"{f.lba:>9} {end:>9} {f.size:>12}  {f.path}")


def load_tbl(iso: Path) -> tuple[list[IsoFile], dict, list[TblEntry]]:
    files, _ = list_iso(iso)
    tbl = next((f for f in files if f.path.upper().endswith("SIREN.TBL")), None)
    if tbl is None:
        sys.exit("SIREN.TBL not found")
    with iso.open("rb") as f:
        f.seek(tbl.lba * SECTOR)
        raw = f.read(tbl.size)
    header, entries = decode_tbl(raw)
    return files, header, entries


class IsoSource:
    def __init__(self, iso: Path) -> None:
        self.iso = iso
        self.files, self.header, self.entries = load_tbl(iso)
        self.by_name = {e.name: e for e in self.entries}
        self.tbl_file = next(f for f in self.files if f.path.upper().endswith("SIREN.TBL"))
        self.sectors = (iso.stat().st_size + SECTOR - 1) // SECTOR

    def offset(self, name: str) -> int:
        return self.by_name[name].lba * SECTOR

    def read(self, name: str) -> bytes:
        e = self.by_name[name]
        with self.iso.open("rb") as f:
            f.seek(e.lba * SECTOR)
            return f.read(e.size)

    def raw_tbl(self) -> bytes:
        with self.iso.open("rb") as f:
            f.seek(self.tbl_file.lba * SECTOR)
            return f.read(self.tbl_file.size)


def cmd_extract(args) -> None:
    iso = Path(args.iso)
    _, _, entries = load_tbl(iso)
    out_dir = Path(args.out)
    selected = [e for e in entries if fnmatch.fnmatch(e.name.replace("\\", "/"), args.pattern)]
    with iso.open("rb") as f:
        for e in selected:
            dest = out_dir / e.name.replace("\\", "/")
            dest.parent.mkdir(parents=True, exist_ok=True)
            f.seek(e.lba * SECTOR)
            dest.write_bytes(f.read(e.size))
    print(f"extracted {len(selected)} files to {out_dir}")


def cmd_tbl(args) -> None:
    files, header, entries = load_tbl(Path(args.iso))
    for k, v in header.items():
        print(f"# {k} = {v if isinstance(v, bytes) else hex(v)}", file=sys.stderr)
    writer = csv.writer(sys.stdout)
    writer.writerow(["index", "lba", "size", "name_off", "container", "name"])
    for e in entries:
        writer.writerow([e.index, e.lba, e.size, e.name_offset, find_container(files, e.lba), e.name])


def main() -> None:
    parser = argparse.ArgumentParser()
    sub = parser.add_subparsers(required=True)
    p_ls = sub.add_parser("ls")
    p_ls.add_argument("iso")
    p_ls.set_defaults(func=cmd_ls)
    p_tbl = sub.add_parser("tbl")
    p_tbl.add_argument("iso")
    p_tbl.set_defaults(func=cmd_tbl)
    p_ex = sub.add_parser("extract")
    p_ex.add_argument("iso")
    p_ex.add_argument("pattern")
    p_ex.add_argument("out")
    p_ex.set_defaults(func=cmd_extract)
    args = parser.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
