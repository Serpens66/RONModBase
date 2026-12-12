"""Start RONModBase with native Steam, using a separate game copy and Proton prefix."""

import argparse
from dataclasses import dataclass
from datetime import datetime
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys
import tempfile

APP_ID = "287450"
BUILD_ID = "14787288"
GAME_SHA256 = "30478a44b577cb11ebcbbbf53d3e93ba02fd2aacf3bdefa6552c9b6449625079"
GAME_EXE = "riseofnations.exe"
PAYLOAD = {"RONModBaseLauncher.exe", "RONModBase.dll", "RONModBase.ini"}
VERB = "waitforexitandrun"


@dataclass(frozen=True)
class Launch:
    package: Path
    steam: Path
    library: Path
    game: Path
    proton: Path
    runtime: Path
    state: Path


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def verify_package(package):
    manifest = json.loads((package / "manifest.json").read_text(encoding="utf-8-sig"))
    if not isinstance(manifest, dict) or manifest.get("game_sha256") != GAME_SHA256:
        raise ValueError(f"Das Paket muss Steam-Build {BUILD_ID} erwarten.")
    entries = manifest.get("files")
    if not isinstance(entries, list):
        raise ValueError("Im Paketmanifest fehlt die Dateiliste.")
    seen = set()
    for entry in entries:
        name = entry.get("name") if isinstance(entry, dict) else None
        if not isinstance(name, str) or not name or "\\" in name or ":" in name:
            raise ValueError("Ungültiger Dateiname im Paketmanifest.")
        relative = Path(name)
        if relative.is_absolute() or ".." in relative.parts or relative.as_posix() != name:
            raise ValueError(f"Ungültiger relativer Paketpfad {name!r}.")
        file = package / relative
        if name in seen or not file.resolve().is_relative_to(package):
            raise ValueError(f"Ungültiger oder wiederholter Paketpfad {name!r}.")
        seen.add(name)
        if sha256(file) != entry.get("sha256"):
            raise ValueError(f"Paketdatei entspricht dem Manifest nicht. {name}")
    if not PAYLOAD.issubset(seen):
        raise ValueError("Paketmanifest ohne Launcher, DLL oder RONModBase.ini.")


def vdf_values(file, key):
    # These two Steam files store the needed fields as quoted string pairs.
    pattern = rf'(?im)^\s*"{re.escape(key)}"[ \t]+"((?:\\.|[^"\\])*)"'
    raw = file.read_text(encoding="utf-8-sig")
    return [re.sub(r'\\([\\"])', r'\1', value) for value in re.findall(pattern, raw)]


def vdf_value(file, key):
    values = vdf_values(file, key)
    if len(values) != 1:
        raise ValueError(f"Das Steam-Manifest {file} enthält kein eindeutiges Feld {key}.")
    return values[0]


def native_steam_root(explicit, home):
    roots = [explicit] if explicit else [home / ".steam/root", home / ".steam/steam",
                                         home / ".local/share/Steam"]
    for root in roots:
        root = root.expanduser().resolve()
        if "com.valvesoftware.Steam" in root.parts or root.is_relative_to(home / "snap"):
            raise ValueError("Dieser Starter setzt eine native Steam-Installation voraus.")
        if (root / "steamapps").is_dir():
            return root
    raise ValueError("Keine native Steam-Installation gefunden. Bei Bedarf --steam-root angeben.")


def steam_libraries(steam):
    vdf = steam / "steamapps/libraryfolders.vdf"
    roots = [steam]
    if vdf.is_file():
        roots.extend(Path(value).resolve() for value in vdf_values(vdf, "path")
                     if Path(value).is_absolute())
    return list(dict.fromkeys(roots))


def game_installation(libraries):
    manifests = [folder / f"steamapps/appmanifest_{APP_ID}.acf" for folder in libraries]
    manifests = [file for file in manifests if file.is_file()]
    if len(manifests) != 1:
        raise ValueError(f"Steam muss genau eine Installation von {APP_ID} finden. "
                         "Bei mehreren Bibliotheken --library angeben.")
    file = manifests[0]
    if vdf_value(file, "appid") != APP_ID or vdf_value(file, "buildid") != BUILD_ID:
        raise ValueError(f"Die Steam-Installation muss Build {BUILD_ID} verwenden.")
    folder = vdf_value(file, "installdir")
    if not folder or Path(folder).name != folder or folder in (".", "..") or "\\" in folder:
        raise ValueError("Ungültiger Spielordner im Steam-Manifest.")
    common = file.parent / "common"
    game = (common / folder).resolve()
    if not game.is_relative_to(common.resolve()) or sha256(game / GAME_EXE) != GAME_SHA256:
        raise ValueError(f"Die installierte {GAME_EXE} entspricht nicht Build {BUILD_ID}.")
    return file.parent.parent, game


def installed_tool(libraries, folder, executable):
    matches = [library / "steamapps/common" / folder for library in libraries
               if (library / "steamapps/common" / folder / executable).is_file()]
    if len(matches) != 1:
        raise ValueError(f"Steam-Tool nicht eindeutig gefunden. {folder}. "
                         "Bitte über Steam installieren oder --proton und --runtime angeben.")
    return matches[0].resolve()


def overlaps(left, right):
    return left.is_relative_to(right) or right.is_relative_to(left)


def prepare(args, home, environ):
    package = args.package.expanduser().resolve()
    verify_package(package)
    steam = native_steam_root(args.steam_root, home)
    libraries = steam_libraries(steam)
    search = [args.library.expanduser().resolve()] if args.library else libraries
    library, game = game_installation(search)
    libraries = list(dict.fromkeys([*libraries, library]))
    if bool(args.proton) != bool(args.runtime):
        raise ValueError("--proton und --runtime müssen gemeinsam angegeben werden.")
    proton = (args.proton.expanduser().resolve() if args.proton else
              installed_tool(libraries, "Proton 10.0", "proton"))
    runtime = (args.runtime.expanduser().resolve() if args.runtime else
               installed_tool(libraries, "SteamLinuxRuntime_sniper", "_v2-entry-point"))
    for entry in (proton / "proton", runtime / "_v2-entry-point"):
        if not entry.is_file() or (sys.platform == "linux" and not os.access(entry, os.X_OK)):
            raise ValueError(f"Steam-Tool fehlt oder ist nicht ausführbar. {entry}")
    default_state = Path(environ.get("XDG_STATE_HOME") or home / ".local/state")
    if not default_state.is_absolute():
        default_state = home / ".local/state"
    state = (args.state_dir or default_state / "ronmodbase" / BUILD_ID).expanduser().resolve()
    reserved = [steam, package, proton, runtime, game, *(root / "steamapps" for root in libraries)]
    if any(overlaps(state, path.resolve()) for path in reserved):
        raise ValueError("Das RONModBase-Datenverzeichnis muss getrennt von Steam, Spiel und Paket liegen.")
    return Launch(package, steam, library, game, proton, runtime, state)


def ensure_plain_tree(root):
    # Avoid loading linked game files from the original directory into the new run.
    if root.is_symlink():
        raise ValueError(f"Symbolisches Linkziel im RoN-Spielordner. {root}")
    for parent, directories, files in os.walk(root, followlinks=False):
        for name in [*directories, *files]:
            file = Path(parent) / name
            mode = file.lstat().st_mode
            if not (stat.S_ISDIR(mode) or stat.S_ISREG(mode)):
                raise ValueError(f"Dateityp im RoN-Spielordner nicht unterstützt. {file}")


def game_copy(plan):
    target = plan.state / "game"
    marker = ".ronmodbase-source.txt"
    source = f"{plan.game}\n{GAME_SHA256}\n"
    if target.exists() or target.is_symlink():
        ensure_plain_tree(target)
        identity = target / marker
        if not identity.is_file() or identity.read_text(encoding="utf-8") != source:
            raise ValueError("Vorhandene Spielkopie stammt aus einer anderen Installation.")
    else:
        ensure_plain_tree(plan.game)
        with tempfile.TemporaryDirectory(prefix="copy-", dir=plan.state) as staging:
            copied = Path(staging) / "game"
            print("RONModBase legt eine eigene Kopie der Steam-Spielinstallation an.", flush=True)
            shutil.copytree(plan.game, copied, copy_function=shutil.copyfile)
            if sha256(copied / GAME_EXE) != GAME_SHA256:
                raise ValueError("Die kopierte Spiel-EXE hat sich beim Kopieren geändert.")
            game_installation([plan.library])
            with (copied / marker).open("x", encoding="utf-8") as identity:
                identity.write(source)
            copied.rename(target)
    if sha256(target / GAME_EXE) != GAME_SHA256:
        raise ValueError("Die EXE in der RONModBase-Spielkopie entspricht nicht dem Zielbuild.")
    hint = target / "steam_appid.txt"
    if not hint.is_file() or hint.read_text(encoding="utf-8-sig").strip() != APP_ID:
        with tempfile.NamedTemporaryFile(mode="w", encoding="ascii", dir=target, delete=False) as file:
            file.write(APP_ID + "\n")
        Path(file.name).replace(hint)
    return target

def launch_command(plan, game, log, args):
    return [str(plan.runtime / "_v2-entry-point"), "--verb=" + VERB, "--",
            str(plan.proton / "proton"), VERB, str(plan.package / "RONModBaseLauncher.exe"),
            "--game", str(game / GAME_EXE), "--dll", str(plan.package / "RONModBase.dll"),
            "--config", str(plan.package / "RONModBase.ini"), "--log", str(log), "--", *args]


def launch_environment(plan, game, environ):
    child = dict(environ)
    for name in ("WINEPREFIX", "STEAM_COMPAT_CONFIG", "STEAM_COMPAT_MOUNTS",
                 "STEAM_COMPAT_LIBRARY_PATHS", "STEAM_COMPAT_MEDIA_PATH",
                 "STEAM_COMPAT_TRANSCODED_MEDIA_PATH", "SteamOverlayGameId",
                 "PRESSURE_VESSEL_FILESYSTEMS_RO", "PRESSURE_VESSEL_FILESYSTEMS_RW"):
        child.pop(name, None)
    if sys.platform == "linux" and any(":" in str(path) for path in (plan.package, plan.state, plan.proton, plan.runtime)):
        raise ValueError("Proton-Dateipfade mit Doppelpunkt werden nicht unterstützt.")
    child.update(
        SteamAppId=APP_ID, SteamGameId=APP_ID, STEAM_COMPAT_APP_ID=APP_ID,
        STEAM_COMPAT_CLIENT_INSTALL_PATH=str(plan.steam),
        STEAM_COMPAT_INSTALL_PATH=str(game),
        STEAM_COMPAT_DATA_PATH=str(plan.state / "compatdata"),
        STEAM_COMPAT_SHADER_PATH=str(plan.state / "shadercache"),
        STEAM_COMPAT_TOOL_PATHS=f"{plan.proton}:{plan.runtime}",
        PROTON_LOG_DIR=str(plan.state / "logs"),
        PRESSURE_VESSEL_FILESYSTEMS_RO=str(plan.package),
        PRESSURE_VESSEL_FILESYSTEMS_RW=str(plan.state),
    )
    return child


def steam_running():
    for comm in Path("/proc").glob("[0-9]*/comm"):
        try:
            if comm.stat().st_uid == os.getuid() and comm.read_text().strip() == "steam":
                if not (comm.parent / "root/.flatpak-info").exists():
                    return True
        except (OSError, UnicodeError):
            continue
    return False


def exit_status(status, log):
    if status == 8008 % 256 and log.is_file():
        if "APPLICATION_EXIT=8008" in log.read_text(encoding="utf-8", errors="replace").splitlines():
            return 0
    return status


def launch(plan, args):
    import fcntl

    env = launch_environment(plan, plan.state / "game", os.environ)
    plan.state.mkdir(mode=0o700, parents=True, exist_ok=True)
    info = plan.state.stat()
    if info.st_uid != os.getuid() or info.st_mode & 0o022:
        raise ValueError("Das RONModBase-Datenverzeichnis muss dem aktuellen Benutzer gehören und privat beschreibbar sein.")
    fd = os.open(plan.state / "launch.lock", os.O_RDWR | os.O_CREAT | os.O_NOFOLLOW, 0o600)
    with os.fdopen(fd, "r+b") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError as error:
            raise ValueError("RONModBase läuft bereits mit diesem Datenverzeichnis.") from error
        for name in ("compatdata", "shadercache", "logs"):
            directory = plan.state / name
            if directory.is_symlink():
                raise ValueError(f"RONModBase-Datenordner ist ein symbolischer Link. {directory}")
            directory.mkdir(exist_ok=True)
        game = game_copy(plan)
        if (plan.state / "compatdata/pfx").is_symlink():
            raise ValueError("Der RONModBase-Prefix darf kein symbolischer Link sein.")
        stamp = datetime.now().strftime("%Y%m%d-%H%M%S-%f")
        log = plan.state / "logs" / f"RONModBase-{stamp}.log"
        output = log.with_name(f"RONModBase-{stamp}-Proton.txt")
        print(f"Spiel und Proton starten. Protokolle unter {log.parent}", flush=True)
        with output.open("xb") as transcript:
            result = subprocess.call(launch_command(plan, game, log, args), cwd=game, env=env,
                                     stdout=transcript, stderr=subprocess.STDOUT)
        status = exit_status(result, log)
        if status != 0:
            print(f"Proton-Endecode {status}. Ausgabe: {output}", file=sys.stderr)
        return status


def package_default():
    script = Path(__file__).resolve()
    if script.parent.name == "proton" and script.parent.parent.name == "scripts":
        return script.parents[2]
    return script.parent


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--package", type=Path, default=package_default())
    parser.add_argument("--steam-root", type=Path)
    parser.add_argument("--library", type=Path)
    parser.add_argument("--proton", type=Path)
    parser.add_argument("--runtime", type=Path)
    parser.add_argument("--state-dir", type=Path)
    parser.add_argument("--check-only", action="store_true")
    parser.add_argument("game_args", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    try:
        if sys.platform != "linux" or Path("/.flatpak-info").exists() or os.environ.get("SNAP"):
            raise ValueError("Dieser Starter setzt Linux mit nativ installiertem Steam voraus.")
        plan = prepare(args, Path.home(), os.environ)
        if args.check_only:
            launch_environment(plan, plan.state / "game", os.environ)
            print(f"Paket, Steam-Build {BUILD_ID}, Proton und Steam Runtime geprüft.")
            print(f"Steam-Spiel: {plan.game}\nProton: {plan.proton}\nRONModBase-Daten: {plan.state}")
            return 0
        if not steam_running():
            raise ValueError("Bitte zuerst den nativen Steam-Client im selben Benutzerkonto anmelden.")
        game_args = args.game_args[1:] if args.game_args[:1] == ["--"] else args.game_args
        return launch(plan, game_args)
    except (OSError, ValueError) as error:
        print(f"RONModBase: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
