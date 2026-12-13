"""Integration checks on owned fixture processes; never starts the game."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile


def check_snapshot_tools(exe, root):
    def run(*args, expected=0, message=""):
        result = subprocess.run([str(exe), *map(str, args)], capture_output=True, text=True, timeout=15)
        assert result.returncode == expected and message in result.stdout + result.stderr, (
            args, result.returncode, result.stdout, result.stderr)

    artifact = root / "match.svx"
    artifact.write_bytes(b"finished artifact")
    host, same, mismatch = (root / f"{name}.ronmods" for name in ("host", "same", "mismatch"))
    run("capture", host, "--context", "multiplayer", "--setting", "speed", "normal", "--artifact", artifact)
    run("capture", same, "--context", "multiplayer", "--setting", "speed", "normal")
    run("capture", mismatch, "--context", "multiplayer", "--setting", "speed", "fast")
    run("compare", host, same, same, message="Peer 2")
    run("compare", host, same, mismatch, expected=2, message="speed")
    run("verify-artifact", host, artifact)
    artifact.write_bytes(b"overwritten artifact")
    run("verify-artifact", host, artifact, expected=2)

    with artifact.open("r+b"):
        # A concurrent write-capable handle is incompatible with the
        # stable reader's FILE_SHARE_READ mode.
        run("verify-artifact", host, artifact, expected=1, message="Cannot open a stable file")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bin", type=Path, required=True)
    parser.add_argument("--fixture-dir", type=Path)
    parser.add_argument("--plugin", type=Path)
    parser.add_argument("--hook-plugin", type=Path)
    parser.add_argument("--context-plugin", type=Path, nargs=2)
    args = parser.parse_args()
    binary = args.bin.resolve()
    fixtures = args.fixture_dir.resolve() if args.fixture_dir else binary
    fixture = fixtures / "RoNFixesFixture.exe"
    probe = fixtures / "RoNFixesProbe.dll"
    production = binary / "RONModBase.dll"
    launcher = binary / "RONModBaseLauncher.exe"
    with tempfile.TemporaryDirectory(prefix="RoNFixes-tests-") as temporary:
        root = Path(temporary)
        good = root / "fixture.ini"
        bad = root / "invalid.ini"
        good.write_bytes((Path(__file__).parent / "fixture.ini").read_bytes())
        bad.write_bytes(b"[fixes]\r\nsetupwin_save_load=perhaps\r\n")
        missing = root / "duplicate-option.ini"
        missing.write_bytes(b"[fixes]\r\ngame_restart=false\r\ngame_restart=true\r\n")
        cases = [("success-1", probe, good, 0), ("success-2", probe, good, 0),
                 ("unknown-build", production, good, 11),
                 ("invalid-config", probe, bad, 12), ("duplicate-option", probe, missing, 12)]
        for name, dll, config, expected in cases:
            log = root / (name + ".log")
            result = subprocess.run([str(launcher), "--game", str(fixture),
                                     "--dll", str(dll), "--config", str(config),
                                     "--log", str(log), "--", "space argument",
                                     'quote"argument', "trailing\\"],
                                    capture_output=True, text=True, timeout=40)
            evidence = log.read_text(encoding="utf-8")
            assert result.returncode == expected, (name, result.returncode, result.stdout, result.stderr, evidence)
            assert f"INITIALIZATION_STATUS={expected}" in evidence
            assert ("APPLICATION_RELEASED" in evidence) == (expected == 0)
            if expected == 0:
                assert "hooked result=77" in result.stdout
                assert "APPLICATION_EXIT=0" in evidence
            print(f"PASS {name}: status={expected}; entry released={expected == 0}")

        if args.plugin:
            plugins = root / "plugins"
            plugins.mkdir()
            shutil.copyfile(args.plugin, plugins / "fixture_plugin.dll")
            for name, plugin, zoom, expected, message in (
                ("plugin", "fixture_plugin", "false", 0, "Plugin active: fixture_plugin 1.0.0 NetworkMode=1"),
                ("plugin-claim", "fixture_plugin", "true", 16, "exclusive capability already owned"),
                ("plugin-missing", "nonexistent", "false", 16, "cannot load plugin"),
            ):
                config = root / (name + ".ini")
                defaults = f"[fixes]\nfarther_zoom={zoom}\nfixture_option=true\n"
                config.write_text(f"{defaults}[plugins]\n{plugin}=true\n", encoding="ascii")
                log = root / (name + ".log")
                result = subprocess.run([str(launcher), "--game", str(fixture), "--dll", str(probe),
                                         "--config", str(config), "--log", str(log), "--",
                                         "space argument", 'quote"argument', "trailing\\", "--native-plugin"],
                                        capture_output=True, text=True, timeout=40)
                evidence = log.read_text(encoding="utf-8")
                assert result.returncode == expected and message in evidence, (name, result.returncode, evidence)
                assert ("APPLICATION_RELEASED" in evidence) == (expected == 0)
                print(f"PASS {name}: status={expected}; entry released={expected == 0}")
            check_snapshot_tools(binary / "RONModBaseMods.exe", root)

        if args.context_plugin:
            plugins = root / "plugins"
            plugins.mkdir(exist_ok=True)
            for plugin in args.context_plugin:
                shutil.copyfile(plugin, plugins / plugin.name)
            profile = root / "context-fixture.ini"
            profile.write_text("[fixes]\nfarther_zoom=true\nmod_observation=true\n"
                               "[plugins]\nfixture_context_b=true\nfixture_context_a=true\n", encoding="ascii")
            log = root / "context-fixture.log"
            result = subprocess.run([str(launcher), "--game", str(fixture), "--dll", str(probe),
                                     "--config", str(profile), "--log", str(log), "--",
                                     "space argument", 'quote"argument', "trailing\\", "--context-plugins"],
                                    capture_output=True, text=True, timeout=40)
            evidence = log.read_text(encoding="utf-8")
            assert result.returncode == 0 and "APPLICATION_RELEASED" in evidence, (result.returncode, evidence)
            assert "READY hooks=1" in evidence
            assert "Plugin active: fixture_context_a 1.0.0 NetworkMode=0" in evidence
            assert "Plugin active: fixture_context_b 1.0.0 NetworkMode=0" in evidence

        if args.hook_plugin:
            plugins = root / "plugins"
            plugins.mkdir(exist_ok=True)
            shutil.copyfile(args.hook_plugin, plugins / "fixture_hook.dll")
            for name, defaults, expected, message in (
                ("plugin-hook", False, 0, "Plugin active: fixture_hook"),
                ("plugin-overlap", True, 16, "Overlapping requested hook contracts"),
                ("plugin-bytes", False, 16, "Instruction bytes differ"),
                ("plugin-rollback", False, 16, "hook and trampoline restored before abort callback"),
            ):
                config = root / (name + ".ini")
                host = f"[fixes]\nfarther_zoom={str(defaults).lower()}\n"
                config.write_text(host + "[plugins]\nfixture_hook=true\n", encoding="ascii")
                log = root / (name + ".log")
                result = subprocess.run([str(launcher), "--game", str(fixture), "--dll", str(probe),
                                         "--config", str(config), "--log", str(log), "--",
                                         "space argument", 'quote"argument', "trailing\\", "--native-hook-plugin"],
                                        capture_output=True, text=True, timeout=40)
                evidence = log.read_text(encoding="utf-8")
                assert result.returncode == expected and message in evidence, (name, result.returncode, evidence)
                assert ("APPLICATION_RELEASED" in evidence) == (expected == 0), (name, evidence)
                if expected:
                    assert "Plugin active:" not in evidence and "fixture_hook" in evidence, (name, evidence)
                print(f"PASS {name}: status={expected}; entry released={expected == 0}")

if __name__ == "__main__":
    main()
