"""Build portable RONModBase packages from a clean CMake installation."""

import argparse
import gzip
import hashlib
import io
import json
from pathlib import Path
import re
import struct
import tarfile
import zipfile


ROOT = Path(__file__).resolve().parents[1]
BUILD = "14787288"
GAME_HASH = "30478a44b577cb11ebcbbbf53d3e93ba02fd2aacf3bdefa6552c9b6449625079"


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def check_debug_paths(name, data):
    """Reject CodeView records that disclose a path from the build machine."""
    if len(data) < 64 or data[:2] != b"MZ":
        raise ValueError(f"Not a PE image: {name}")
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    optional = pe + 24
    if optional + 2 > len(data) or data[pe:pe + 4] != b"PE\0\0":
        raise ValueError(f"Invalid PE headers: {name}")
    machine, section_count = struct.unpack_from("<HH", data, pe + 4)
    optional_size = struct.unpack_from("<H", data, pe + 20)[0]
    if machine != 0x014C or struct.unpack_from("<H", data, optional)[0] != 0x010B:
        raise ValueError(f"Expected a Win32 PE image: {name}")
    if optional_size < 96 or optional + optional_size + section_count * 40 > len(data):
        raise ValueError(f"Truncated PE headers: {name}")
    count = struct.unpack_from("<I", data, optional + 92)[0]
    if count <= 6:
        return
    if optional_size < 96 + 7 * 8:
        raise ValueError(f"Truncated PE data directories: {name}")
    rva, size = struct.unpack_from("<II", data, optional + 96 + 6 * 8)
    if not rva and not size:
        return
    if not rva or not size or size % 28:
        raise ValueError(f"Invalid PE debug directory: {name}")
    debug = None
    sections = optional + optional_size
    for index in range(section_count):
        address, raw_size, file_offset = struct.unpack_from("<III", data, sections + index * 40 + 12)
        delta = rva - address
        if 0 <= delta and delta + size <= raw_size and file_offset + delta + size <= len(data):
            debug = file_offset + delta
            break
    if debug is None:
        raise ValueError(f"PE debug directory is outside its section: {name}")
    for entry in range(debug, debug + size, 28):
        kind, length, _, offset = struct.unpack_from("<IIII", data, entry + 12)
        if kind != 2:
            continue
        record = data[offset:offset + length]
        prefix = {b"RSDS": 24, b"NB10": 16}.get(record[:4])
        if offset + length > len(data) or prefix is None or b"\0" not in record[prefix:]:
            raise ValueError(f"Invalid CodeView record: {name}")
        path = record[prefix:].split(b"\0", 1)[0]
        if any(separator in path for separator in (b"/", b"\\", b":")):
            raise ValueError(f"{name} contains a PDB path. Rebuild with a filename-only /PDBALTPATH before packaging.")


def linux_executable(path):
    data = path.read_bytes()
    if len(data) < 64 or data[:6] != b"\x7fELF\x02\x01" or struct.unpack_from("<HH", data, 16) != (2, 62):
        raise ValueError("The Linux starter must be an x86-64 ELF executable")
    program_headers = struct.unpack_from("<Q", data, 32)[0]
    header_size, count = struct.unpack_from("<HH", data, 54)
    end = program_headers + count * header_size
    if header_size != 56 or end > len(data):
        raise ValueError("Invalid ELF program header table")
    segments = {
        struct.unpack_from("<I", data, offset)[0]
        for offset in range(program_headers, end, header_size)
    }
    if 1 not in segments or segments.intersection({2, 3}):
        raise ValueError("The Linux starter must be statically linked")
    return data


def release_files(install, version):
    required = ("RONModBaseLauncher.exe", "RONModBase.dll", "RONModBase.ini", "LICENSE")
    files = {name: (install / name).read_bytes() for name in required}
    for directory in ("plugins", "licenses"):
        staged = install / directory
        if not staged.is_dir():
            raise ValueError(f"Staged RONModBase directory missing: {directory}")
        files.update({path.relative_to(install).as_posix(): path.read_bytes()
                      for path in sorted(staged.rglob("*")) if path.is_file()})
    for directory in ("docs", "include", "examples", "third_party"):
        staged = install / directory
        files.update({path.relative_to(install).as_posix(): path.read_bytes()
                      for path in sorted(staged.rglob("*")) if path.is_file()})
    for name in ("AllesAus.ini", "RONModBaseMods.exe"):
        if (install / name).is_file():
            files[name] = (install / name).read_bytes()
    binaries = {name: data for name, data in files.items() if name.endswith((".dll", ".exe"))}
    for name, data in binaries.items():
        check_debug_paths(name, data)
    manifest = {
        "version": version,
        "steam_app_id": "287450",
        "steam_build_id": BUILD,
        "game_sha256": GAME_HASH,
        # INI profiles remain editable and can also be supplied by separately installed add-ons.
        "files": [{"name": name, "sha256": sha256(data), "bytes": len(data)}
                  for name, data in sorted(binaries.items())],
    }
    files["manifest.json"] = json.dumps(manifest, indent=2).replace("\n", "\r\n").encode() + b"\r\n"
    files["README.md"] = (ROOT / "docs" / "Portable_Release.md").read_bytes().replace(
        b"Linux_Steam_Proton.md", b"docs/Linux_Steam_Proton.md").replace(b"Workshop.md", b"docs/Workshop.md")
    return files


def add_windows_starters(files):
    for name in ("Start-RONModBase.cmd", "Start-RONModBase.ps1"):
        files[name] = (ROOT / "scripts" / "windows" / name).read_bytes()


def portable_zip(files):
    result = io.BytesIO()
    with zipfile.ZipFile(result, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        for name, data in sorted(files.items()):
            entry = zipfile.ZipInfo(name, (1980, 1, 1, 0, 0, 0))
            entry.create_system = 3
            mode = 0o755 if name == "Start-RONModBase" else 0o644
            entry.external_attr = (0o100000 | mode) << 16
            archive.writestr(entry, data, zipfile.ZIP_DEFLATED)
    return result.getvalue()


def add_linux_starter(files, starter, go_root):
    files["Start-RONModBase"] = linux_executable(starter)
    files["licenses/Go.txt"] = (go_root / "LICENSE").read_bytes()
    files["licenses/Go-PATENTS.txt"] = (go_root / "PATENTS").read_bytes()


def linux_tar(files, release):
    result = io.BytesIO()
    with gzip.GzipFile(fileobj=result, mode="wb", mtime=0) as compressed:
        with tarfile.open(fileobj=compressed, mode="w") as archive:
            for name, data in sorted(files.items()):
                entry = tarfile.TarInfo(f"{release}/{name}")
                entry.mode = 0o755 if name == "Start-RONModBase" else 0o644
                entry.size = len(data)
                archive.addfile(entry, io.BytesIO(data))
    return result.getvalue()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--install-directory", type=Path, required=True)
    parser.add_argument("--version", required=True)
    parser.add_argument("--linux-starter", type=Path)
    parser.add_argument("--go-root", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    if not re.fullmatch(r"[0-9]+(?:\.[0-9]+){2}", args.version):
        parser.error("--version must have three numeric components")
    if bool(args.linux_starter) != bool(args.go_root):
        parser.error("supply both --linux-starter and --go-root to build a Proton archive")
    release = f"RONModBase-{args.version}"
    output = args.output or ROOT / "out" / release
    if output.exists():
        parser.error("choose a new output directory")
    common = release_files(args.install_directory, args.version)
    windows = common.copy()
    add_windows_starters(windows)
    products = {f"{release}-Windows.zip": portable_zip(windows)}
    if args.linux_starter:
        add_linux_starter(common, args.linux_starter, args.go_root)
        products[f"{release}-Linux-Steam-Proton.tar.gz"] = linux_tar(common, release)
        add_windows_starters(common)
        products[f"{release}-Portable.zip"] = portable_zip(common)
    output.mkdir(parents=True, exist_ok=False)
    for name, data in products.items():
        (output / name).write_bytes(data)
    checksums = "".join(f"{sha256(data)}  {name}\r\n" for name, data in products.items())
    (output / "SHA256SUMS.txt").write_bytes(checksums.encode("ascii"))
    print(output)


if __name__ == "__main__":
    main()
