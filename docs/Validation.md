[English](#english) · [Deutsch](#deutsch)

<a name="english"></a>

# RONModBase testing

Build and run CTest through the [Win32 preset](Build_and_Packaging.md). Optional tests use an explicit local copy of EE Steam build 14787288. Set `RONMODBASE_GAME_DIR` to that directory at configure time. The portable starter has a check-only mode (`-CheckOnly` on Windows, `-check-only` on Linux) to verify the package and game path without starting the game.

`core` checks hook byte guards, ownership, activation and rollback on Win32 fixtures. `context_dispatch` covers paired callbacks and a typed return replacement through a synthetic hook. With Python configured, `bootstrap_contracts` starts two independent callback plugins against the same fixture hook and checks the public ownership exports and late groups.

For an in-game check, run the base alone and confirm **Reload Assets** starts a successor with the original profile. Install RoNFixes into the same directory and repeat with its profile. Keep the game test, offline fixture tests and platform-specific packaging checks separate in the test report.

---

<a name="deutsch"></a>

# RONModBase prüfen

Baue und teste mit dem [Win32-Preset](Build_and_Packaging.md#deutsch). Optionale Tests mit Spielbinärdateien verwenden einen ausdrücklich angegebenen lokalen Ordner mit EE Steam-Build 14787288. Setze bei der Konfiguration `RONMODBASE_GAME_DIR` auf diesen Ordner. Der Starter prüft das Paket und den Spielpfad ohne Spielstart mit `-CheckOnly` unter Windows oder `-check-only` unter Linux.

`core` prüft Bytewachen, Ownership, Aktivierung und Rücknahme mit Win32-Fixtures. `context_dispatch` prüft gepaarte Callbacks und eine typisierte Rückgabewert-Ersetzung an einem synthetischen Hook. Bei konfiguriertem Python startet `bootstrap_contracts` zwei unabhängige Callback-Plugins am selben Fixture-Hook und prüft die öffentlichen Ownership-Exporte sowie späte Gruppen.

Starte für die Spielprüfung zunächst die Basis allein. Prüfe, ob „Assets neu laden“ den Folgeprozess mit demselben Profil startet. Installiere RoNFixes in denselben Ordner und wiederhole den Versuch mit dessen Profil. Melde den Spieltest, die Offline-Tests und die plattformspezifischen Paketprüfungen einzeln.
