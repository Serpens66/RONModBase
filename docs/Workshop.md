[English](#english) · [Deutsch](#deutsch)

<a name="english"></a>

# Native add-ons from Steam Workshop

Install a Workshop-enabled RONModBase build, sign in to Steam and subscribe to the add-on. After Steam finishes the download, open **Start-RONModBase**. The starter shows a prompt for the package version and its content digest. Approve the version if you trust its publisher. The same approved files are used through **Reload Assets**. A new digest requires another approval.

Unsubscribe in Steam to remove the add-on from the next full launch. To start temporarily with Workshop DLLs disabled, pass `-NoWorkshop` to the Windows starter or `-no-workshop` to the Proton starter. A locally installed ZIP add-on continues to use its own profile. Select the base profile to use a Workshop edition of the same add-on. A duplicate active plugin ID is reported in the launcher log.

The starter checks current subscriptions through Steam. An unavailable Steam connection, incomplete download or incompatible game build or SDK excludes the affected Workshop package from startup. Regular XML and BHS Workshop content continues to use the game's Mod Manager.

## Author a native package

Use the [native plugin SDK](Mod_Packages.md#start-a-native-plugin) and target the supported Win32 game build. Stage an ASCII manifest named `ronmodbase-workshop.ini` and the DLLs in `plugins/` at the item root. One wrapping folder inside the item is also supported for RoN packaging. Give the package a stable ID and use SemVer.

~~~ini
[package]
format=1
id=example.native-addon
version=1.0.0
game_build=14787288
sdk_abi=1

[plugins]
example_plugin=true
~~~

Name the DLL `plugins/example_plugin.dll` and export the same ID in its V1 descriptor. List every DLL in `[plugins]`. A `false` entry includes the file for content verification and leaves that plugin disabled by default. Keep other files outside `plugins/`. Each plugin should link its own non-system dependencies and use the standard host interface. Format 1 accepts only declared plugin DLLs in that directory.

Optional `[fixes]` entries are Boolean defaults. Each entry must belong to a feature declared by an enabled plugin in the same package. Explicit settings in the player's local profile take precedence. RONModBase validates the declared plugin options and hook plan before starting the game. The existing network mode determines whether the loaded DLL hash and active options participate in the multiplayer fingerprint.

For a new item, first publish with private visibility, subscribe and compare the downloaded files to the staged source. Exercise the consent prompt, game startup and a change to the package. The [Steamworks workshop guide](https://partner.steamgames.com/doc/features/workshop/implementation) documents the publishing and download flows.

### Launcher commands

Use `--workshop-status` to list completed native subscriptions and their status without starting the game. `--workshop-approve ITEM=SHA256` records approval for a currently offered digest and `--workshop-revoke ITEM` removes the stored approval. Supply these arguments before the optional `--` separator for game arguments. The equivalent portable switches are `-WorkshopStatus`, `-WorkshopApprove`, `-WorkshopRevoke` on Windows and `-workshop-status`, `-workshop-approve`, `-workshop-revoke` on Proton.

---

<a name="deutsch"></a>

# Native Zusatzpakete aus dem Steam Workshop

Installiere eine Workshop-fähige RONModBase-Version, melde dich bei Steam an und abonniere das Zusatzpaket. Sobald Steam den Download abgeschlossen hat, öffne **Start-RONModBase**. Der Starter zeigt Paketversion und Inhaltsprüfsumme an. Gib die Version frei, wenn du dem Herausgeber vertraust. „Assets neu laden“ verwendet denselben freigegebenen Dateisatz. Bei einer geänderten Prüfsumme fragt der Starter erneut.

Wenn du das Paket in Steam abbestellst, entfällt es beim nächsten vollständigen Start. Mit `-NoWorkshop` unter Windows oder `-no-workshop` unter Proton kannst du die Workshop-DLLs für einen Start auslassen. Ein lokal installiertes ZIP-Zusatzpaket behält sein eigenes Profil. Verwende das Basisprofil, wenn du stattdessen dessen Workshop-Ausgabe starten willst. Der Starter meldet doppelt ausgewählte Plugin-IDs im Log.

Der Starter fragt die aktuellen Abos bei Steam ab. Bei fehlender Verbindung, laufendem Download oder inkompatiblem Spielbuild beziehungsweise SDK wird das betroffene Workshop-Paket beim Start ausgelassen. Gewöhnliche XML- und BHS-Abos verwaltest du weiterhin im Mod Manager des Spiels.

## Native Pakete erstellen

Verwende das [Win32-Plugin-SDK](Mod_Packages.md#native-plugins). Das [Beispielmanifest](#author-a-native-package) zeigt Format, Paketkennung, Version, Spielbuild und SDK-ABI. Lege `ronmodbase-workshop.ini` neben `plugins/` im Paketstamm ab. Eine zusätzliche äußere Ordnerebene ist möglich. Liste jede Plugin-DLL unter `[plugins]` mit ihrer ID auf. `false` nimmt die DLL in die Inhaltsprüfung auf und lässt sie standardmäßig deaktiviert. Der Plugin-Ordner enthält bei Format 1 ausschließlich die deklarierten Win32-Plugin-DLLs.

Unter `[fixes]` kann ein Paket Standardwerte für Optionen seiner eigenen aktiven Plugins angeben. Ein ausdrücklicher Wert im gewählten lokalen Profil hat Vorrang. RONModBase überprüft Deskriptoren und Hook-Pläne vor dem Spielstart. Für netzwerkrelevante Plugins fließen die geladenen DLL-Bytes und die aktiven Optionen in den Multiplayer-Abgleich ein.

Teste einen neuen Workshop-Eintrag zunächst privat. Abonniere ihn selbst und vergleiche die heruntergeladenen Dateien mit deinem Paket. Prüfe danach Freigabe, Start und eine Paketaktualisierung. [Steamworks-Leitfaden](https://partner.steamgames.com/doc/features/workshop/implementation)

### Starter-Befehle

Unter Windows zeigt `-WorkshopStatus` die erkannten nativen Abos. `-WorkshopApprove ITEM=SHA256` gibt den aktuellen Inhaltsstand gezielt frei. `-WorkshopRevoke ITEM` löscht diese Freigabe. Unter Proton heißen die Schalter `-workshop-status`, `-workshop-approve` und `-workshop-revoke`. Die [direkten Launcher-Argumente](#launcher-commands) sind auch für automatisierte Paketprüfungen geeignet.
