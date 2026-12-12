import importlib.util
from pathlib import Path
import unittest

source = Path(__file__).resolve().parents[1]/"scripts/proton/start.py"
spec = importlib.util.spec_from_file_location("proton_start", source)
wrapper = importlib.util.module_from_spec(spec)
spec.loader.exec_module(wrapper)


class WrapperTests(unittest.TestCase):
    def test_preserves_prefix_and_arguments(self):
        command = ["/steam/reaper", "SteamLaunch", "--", "/steam/Proton/proton",
                   "waitforexitandrun", "/games/Rise of Nations/riseofnations.exe",
                   "argument with spaces", "quote\"argument", "", "-flag"]
        result = wrapper.transform(command, Path("/fixes/package"))
        self.assertEqual(result[:5], command[:5])
        self.assertEqual(result[5], str(Path("/fixes/package") / "RONModBaseLauncher.exe"))
        self.assertEqual(result[6:8], ["--game", command[5]])
        self.assertEqual(result[-4:], command[-4:])

    def test_refuses_ambiguous_or_unwrapped_command(self):
        for command in ([], ["riseofnations.exe"],
                        ["proton", "run", "riseofnations.exe", "riseofnations.exe"]):
            with self.assertRaises(ValueError):
                wrapper.transform(command, Path("/fixes"))


if __name__ == "__main__":
    unittest.main()
