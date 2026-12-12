"""Check the real host ABI using the non-game fixture process."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("launcher", "probe", "game", "plugin", "profile", "manifest"):
        parser.add_argument("--" + name, type=Path, required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="RONModBase-settings-") as work:
        root = Path(work)
        profile = root / "profile.ini"
        profile.write_bytes(args.profile.read_bytes() + b"\r\n[plugins]\r\nsettings_example=true\r\n")
        plugins = root / "plugins"
        plugins.mkdir()
        shutil.copyfile(args.plugin, plugins / "settings_example.dll")
        definition = root / "settings" / "plugins" / "settings_example"
        definition.mkdir(parents=True)
        shutil.copyfile(args.manifest, definition / "ronmodbase-settings.xml")
        presets = root / "settings" / "presets" / "native" / "settings_example"
        presets.mkdir(parents=True)
        for value in (10, 23):
            if value != 10:
                preset = presets / "package-example.startup-settings.ini"
                preset.write_bytes(b"RONMODBASE-SETTINGS-1\r\nstartup_value=23\r\n")
            log = root / f"case-{value}.log"
            result = subprocess.run(
                [str(args.launcher), "--game", str(args.game), "--dll", str(args.probe),
                 "--config", str(profile), "--log", str(log), "--", "space argument",
                 'quote"argument', "trailing\\", "--native-settings"],
                capture_output=True, text=True, timeout=30
            )
            trace = log.read_text(encoding="utf-8")
            assert result.returncode == 0, (result.stderr, trace)
            assert f"SETTINGS_EXAMPLE startup_value={value}" in trace
            assert "Plugin startup settings accepted: settings_example" in trace
            assert "APPLICATION_EXIT=0" in trace


if __name__ == "__main__":
    main()
