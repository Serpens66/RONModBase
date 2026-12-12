"""Temporary Steam launch option for infrastructure only, using its existing Proton."""
import importlib.util
import os
from pathlib import Path
import subprocess
import sys

package = Path(__file__).resolve().parents[1]
source = package / "scripts/proton/start.py"
spec = importlib.util.spec_from_file_location("ronfixes_proton", source)
wrapper = importlib.util.module_from_spec(spec)
spec.loader.exec_module(wrapper)

if not os.environ.get("STEAM_COMPAT_DATA_PATH"):
    raise SystemExit("Run through Steam's existing Proton command")
command = sys.argv[1:]
positions = [i for i, value in enumerate(command) if Path(value).name.lower() == "riseofnations.exe"]
if len(positions) != 1:
    raise SystemExit("Expected exactly one EE-2024 executable in Steam command")
position = positions[0]
fixture = package / "tests/RoNFixesFixture.exe"
probe = package / "tests/RoNFixesProbe.dll"
config = package / "tests/fixture.ini"
for file in (fixture, probe, config):
    if not file.is_file():
        raise SystemExit("Missing diagnostic package file: " + str(file))
command = [*command[:position], str(fixture), "space argument", 'quote"argument', "trailing\\"]
command = wrapper.transform(command, package, game_name="RoNFixesFixture.exe")
command[command.index("--dll") + 1] = str(probe)
command[command.index("--config") + 1] = str(config)
raise SystemExit(subprocess.call(command))
