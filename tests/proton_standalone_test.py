import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

source = Path(__file__).resolve().parents[1] / "scripts/proton/standalone.py"
spec = importlib.util.spec_from_file_location("proton_standalone", source)
starter = importlib.util.module_from_spec(spec)
spec.loader.exec_module(starter)


class StandaloneTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name).resolve()
        self.home = self.root / "home"
        self.steam = self.home / ".steam/root"
        self.library = self.root / "external Steam library"
        self.package = self.root / "RoN Fixes"
        self.state = self.root / "state"
        self.game = self.library / "steamapps/common/Rise of Nations"
        self.proton = self.steam / "steamapps/common/Proton 10.0"
        self.runtime = self.library / "steamapps/common/SteamLinuxRuntime_sniper"
        for directory in (self.game, self.package, self.proton, self.runtime):
            directory.mkdir(parents=True)
        for directory, name in ((self.proton, "proton"), (self.runtime, "_v2-entry-point")):
            file = directory / name
            file.write_bytes(b"fixture")
            file.chmod(0o755)
        self.acf = self.library / f"steamapps/appmanifest_{starter.APP_ID}.acf"
        self.write_build(starter.BUILD_ID)
        vdf = self.steam / "steamapps/libraryfolders.vdf"
        vdf.write_text(f'"libraryfolders"\n{{\n"1"\n{{\n"path" "{self.library.as_posix()}"\n}}\n}}\n')
        game = self.game / starter.GAME_EXE
        game.write_bytes(b"sample Windows executable")
        self.game_hash = hashlib.sha256(game.read_bytes()).hexdigest()
        self.addCleanup(patch.stopall)
        patch.object(starter, "GAME_SHA256", self.game_hash).start()
        entries = []
        for name in sorted(starter.PAYLOAD):
            file = self.package / name
            file.write_bytes(name.encode())
            entries.append({"name": name, "sha256": hashlib.sha256(file.read_bytes()).hexdigest()})
        self.manifest = self.package / "manifest.json"
        self.package_manifest = {"game_sha256": self.game_hash, "files": entries}
        self.write_manifest()
        self.args = argparse.Namespace(package=self.package, steam_root=None, library=None,
                                       proton=None, runtime=None, state_dir=self.state)

    def write_manifest(self):
        self.manifest.write_text(json.dumps(self.package_manifest), encoding="utf-8")

    def write_build(self, build):
        self.acf.write_text(f'"AppState"\n{{\n"appid" "287450"\n"buildid" "{build}"\n'
                            '"installdir" "Rise of Nations"\n}\n')

    def test_discovers_steam_game_and_tools_without_writes(self):
        plan = starter.prepare(self.args, self.home, {})
        self.assertEqual((plan.steam, plan.library, plan.game), (self.steam, self.library, self.game))
        self.assertEqual((plan.proton, plan.runtime), (self.proton, self.runtime))
        self.assertFalse(self.state.exists())
        self.assertFalse((self.game / "steam_appid.txt").exists())

    def test_refuses_wrong_build_and_hash(self):
        self.write_build("403412")
        with self.assertRaisesRegex(ValueError, "Build"):
            starter.prepare(self.args, self.home, {})
        self.write_build(starter.BUILD_ID)
        (self.game / starter.GAME_EXE).write_bytes(b"wrong executable")
        with self.assertRaisesRegex(ValueError, "Build"):
            starter.prepare(self.args, self.home, {})
        self.assertFalse(self.state.exists())

    def test_refuses_wrong_payload_and_unsafe_manifest_path(self):
        (self.package / "RONModBase.dll").write_bytes(b"modified")
        with self.assertRaisesRegex(ValueError, "Paketdatei"):
            starter.prepare(self.args, self.home, {})
        self.package_manifest["files"].insert(0, {"name": "../other", "sha256": "irrelevant"})
        self.write_manifest()
        with self.assertRaisesRegex(ValueError, "Paketpfad"):
            starter.prepare(self.args, self.home, {})

    def test_refuses_original_prefix_as_state_path(self):
        self.args.state_dir = self.library / "steamapps/compatdata/287450"
        with self.assertRaisesRegex(ValueError, "getrennt"):
            starter.prepare(self.args, self.home, {})
        self.assertFalse(self.args.state_dir.exists())

    def test_explicit_tools_must_form_a_pair(self):
        self.args.proton = self.proton
        with self.assertRaisesRegex(ValueError, "gemeinsam"):
            starter.prepare(self.args, self.home, {})
        self.args.runtime = self.runtime
        plan = starter.prepare(self.args, self.home, {})
        self.assertEqual((plan.proton, plan.runtime), (self.proton, self.runtime))

    def test_game_copy_reuses_private_files_without_touching_steam(self):
        original_app_id = self.game / "steam_appid.txt"
        original_app_id.write_bytes(b"original")
        original_prefix = self.library / "steamapps/compatdata/287450/pfx"
        original_prefix.mkdir(parents=True)
        prefix_file = original_prefix / "user.reg"
        prefix_file.write_bytes(b"original state")
        self.state.mkdir()
        plan = starter.prepare(self.args, self.home, {})
        game = starter.game_copy(plan)
        self.assertEqual(game, self.state / "game")
        self.assertEqual((game / "steam_appid.txt").read_text().strip(), starter.APP_ID)
        self.assertEqual(original_app_id.read_bytes(), b"original")
        self.assertEqual(prefix_file.read_bytes(), b"original state")
        (game / "settings.txt").write_text("private")
        self.assertEqual(starter.game_copy(plan), game)
        self.assertEqual((game / "settings.txt").read_text(), "private")
        self.assertFalse((self.game / "settings.txt").exists())

    def test_partial_game_copy_is_not_published(self):
        self.state.mkdir()
        plan = starter.prepare(self.args, self.home, {})
        with patch.object(starter.shutil, "copytree", side_effect=OSError("test I/O failure")):
            with self.assertRaisesRegex(OSError, "test I/O"):
                starter.game_copy(plan)
        self.assertEqual(list(self.state.iterdir()), [])
        self.assertEqual(starter.game_copy(plan), self.state / "game")

    def test_builds_argument_array_and_private_environment(self):
        plan = starter.prepare(self.args, self.home, {})
        game = self.state / "game"
        log = self.state / "logs with spaces/RONModBase.log"
        arguments = ["spaces here", 'embedded"quote', "", "-argument"]
        command = starter.launch_command(plan, game, log, arguments)
        self.assertEqual(command[:6], [str(self.runtime / "_v2-entry-point"),
                                      "--verb=waitforexitandrun", "--",
                                      str(self.proton / "proton"), "waitforexitandrun",
                                      str(self.package / "RONModBaseLauncher.exe")])
        self.assertEqual(command[6:8], ["--game", str(game / starter.GAME_EXE)])
        self.assertEqual(command[-5:], ["--", *arguments])
        original = {"WINEPREFIX": "original prefix", "STEAM_COMPAT_DATA_PATH": "original",
                    "STEAM_COMPAT_CONFIG": "original options", "DISPLAY": ":1"}
        env = starter.launch_environment(plan, game, original)
        self.assertEqual(env["STEAM_COMPAT_INSTALL_PATH"], str(game))
        self.assertEqual(env["STEAM_COMPAT_DATA_PATH"], str(self.state / "compatdata"))
        self.assertEqual(env["STEAM_COMPAT_CLIENT_INSTALL_PATH"], str(self.steam))
        self.assertEqual(env["SteamAppId"], "287450")
        self.assertEqual(env["SteamGameId"], "287450")
        self.assertEqual(env["DISPLAY"], ":1")
        self.assertNotIn("WINEPREFIX", env)
        self.assertNotIn("STEAM_COMPAT_CONFIG", env)
        self.assertEqual(original["STEAM_COMPAT_DATA_PATH"], "original")


    def test_only_logged_normal_game_exit_is_normalized(self):
        log = self.root / "RONModBase.log"
        self.assertEqual(starter.exit_status(72, log), 72)
        log.write_text("INITIALIZATION_STATUS=0\nAPPLICATION_EXIT=8008\n", encoding="utf-8")
        self.assertEqual(starter.exit_status(72, log), 0)
        self.assertEqual(starter.exit_status(125, log), 125)
        self.assertEqual(starter.exit_status(0, log), 0)

if __name__ == "__main__":
    unittest.main()
