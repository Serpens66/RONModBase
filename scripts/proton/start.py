"""Steam launch option: python3 /absolute/package/scripts/proton/start.py %command%.

Python accepts the project's CRLF files on Linux. No shell, system Wine, new
prefix or reconstructed Steam environment is used.
"""
import argparse
import os
from pathlib import Path
import subprocess
import sys


def transform(command, package, game_name="riseofnations.exe"):
    candidates = [i for i, arg in enumerate(command)
                  if Path(arg).name.lower() == game_name.lower()]
    if len(candidates) != 1:
        raise ValueError("Expected exactly one game executable in Steam's command")
    position = candidates[0]
    game = command[position]
    if position == 0:
        raise ValueError("Expected Steam's Proton command before the Windows executable")
    launcher = str(package / "RONModBaseLauncher.exe")
    return [*command[:position], launcher, "--game", game,
            "--dll", str(package / "RONModBase.dll"),
            "--config", str(package / "RONModBase.ini"),
            "--", *command[position + 1:]]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--package", type=Path,
                        default=Path(__file__).resolve().parents[2])
    parser.add_argument("command", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    if not os.environ.get("STEAM_COMPAT_DATA_PATH"):
        parser.error("Run from Steam with its existing Proton environment")
    package = args.package.resolve()
    for name in ("RONModBaseLauncher.exe", "RONModBase.dll", "RONModBase.ini"):
        if not (package / name).is_file():
            parser.error("Missing package file: " + name)
    try:
        transformed = transform(args.command, package)
    except ValueError as error:
        parser.error(str(error))
    return subprocess.call(transformed)


if __name__ == "__main__":
    sys.exit(main())
