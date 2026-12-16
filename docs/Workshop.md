[English](#english) · [Deutsch](#deutsch)

<a name="english"></a>

# Native add-ons from Steam Workshop

Install RONModBase, sign in to Steam and subscribe to the add-on. Once Steam finishes the download, open **Start-RONModBase**. The Mod Manager lists the Workshop package beside local ZIP add-ons. Enable the version you trust. **Reload Assets** uses the approved files from the same launch. A changed package digest requires approval again.

Unsubscribe in Steam to remove the package from the next full launch. You can also disable it in the Mod Manager. If a local ZIP and Workshop subscription have the same package ID, select one source in the manager. For troubleshooting, use `-NoWorkshop` on Windows or `-no-workshop` on Proton to skip native Workshop add-ons for one launch.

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

Optional `[fixes]` entries are Boolean defaults. Each entry must belong to a feature declared by an enabled plugin in the same package. For a managed launch, Mod Manager choices take precedence over explicit settings in the selected profile, which take precedence over package defaults. RONModBase validates the declared plugin options and hook plan before starting the game. The existing network mode determines whether the loaded DLL hash and active options participate in the multiplayer fingerprint.

ZIP and Workshop deliveries match in multiplayer when their required plugins and effective settings match. A Workshop folder containing only the native manifest, plugin DLLs and license files named `*-LICENSE` or `*-LICENSE.txt` directly under `licenses/` is represented by its effective plugins. For mixed packages the ordinary data-package rules also apply.

For a new item, first publish with private visibility, subscribe and compare the downloaded files to the staged source. Exercise the consent prompt, game startup and a change to the package. The [Steamworks workshop guide](https://partner.steamgames.com/doc/features/workshop/implementation) documents the publishing and download flows.

### Exclusive feature modes

Use [native package format 4](Launcher_Rules.md) for feature claims and prerequisites in local and
Workshop packages. The two optional sections refer to features declared in the
same package's `[fixes]` section. A feature can declare one claim or one
prerequisite. The two identifiers after the equals sign are the capability
and mode.

~~~ini
[feature_claims]
new_worlds_integer_random_mapping=integer_random_mapping,mixed_multiply_high

[feature_requires]
new_worlds_whole_world=integer_random_mapping,mixed_multiply_high
~~~

Equal modes share the capability in the launcher preview. Distinct modes
require a selection. The launcher suspends a requested dependent feature
when its required mode is absent and keeps its configured preference. Runtime
validation of hook locations and active multiplayer settings still applies.

### Launcher commands

Use `--workshop-status` to list completed native subscriptions and their status without starting the game. `--workshop-approve ITEM=SHA256` records approval for a currently offered digest and `--workshop-revoke ITEM` removes the stored approval. Supply these arguments before the optional `--` separator for game arguments. The equivalent portable switches are `-WorkshopStatus`, `-WorkshopApprove`, `-WorkshopRevoke` on Windows and `-workshop-status`, `-workshop-approve`, `-workshop-revoke` on Proton.

---

<a name="deutsch"></a>

# Native Zusatzpakete aus dem Steam Workshop

Installiere RONModBase, melde dich bei Steam an und abonniere das Zusatzpaket. Sobald Steam den Download abgeschlossen hat, öffne **Start-RONModBase**. Im Mod-Manager steht das Workshop-Paket neben den lokal entpackten ZIP-Paketen. Aktiviere die Version, deren Herausgeber du vertraust. „Assets neu laden“ verwendet denselben freigegebenen Dateisatz. Eine geänderte Prüfsumme erfordert eine neue Freigabe.

Wenn du das Paket in Steam abbestellst, entfällt es beim nächsten vollständigen Start. Du kannst es auch im Manager deaktivieren. Haben ein lokal entpacktes ZIP und ein Workshop-Abo dieselbe Paket-ID, wählst du eine Quelle im Manager aus. Zur Fehlersuche kannst du native Workshop-Zusatzpakete mit `-NoWorkshop` unter Windows oder `-no-workshop` unter Proton für einen Start auslassen.

Der Starter fragt die aktuellen Abos bei Steam ab. Bei fehlender Verbindung, laufendem Download oder inkompatiblem Spielbuild beziehungsweise SDK wird das betroffene Workshop-Paket beim Start ausgelassen. Gewöhnliche XML- und BHS-Abos verwaltest du weiterhin im Mod Manager des Spiels.

## Native Pakete erstellen

Verwende das [Win32-Plugin-SDK](Mod_Packages.md#native-plugins). Das [Beispielmanifest](#author-a-native-package) zeigt Format, Paketkennung, Version, Spielbuild und SDK-ABI. Lege `ronmodbase-workshop.ini` neben `plugins/` im Paketstamm ab. Eine zusätzliche äußere Ordnerebene ist möglich. Liste jede Plugin-DLL unter `[plugins]` mit ihrer ID auf. `false` nimmt die DLL in die Inhaltsprüfung auf und lässt sie standardmäßig deaktiviert. Der Plugin-Ordner enthält bei Format 1 ausschließlich die deklarierten Win32-Plugin-DLLs.

Unter `[fixes]` kann ein Paket Standardwerte für Optionen seiner eigenen aktiven Plugins angeben. Beim verwalteten Start haben Entscheidungen im Mod-Manager Vorrang vor ausdrücklichen Werten im gewählten Profil und vor Paketstandards. RONModBase überprüft Deskriptoren und Hook-Pläne vor dem Spielstart. Für netzwerkrelevante Plugins fließen die geladenen DLL-Bytes und die aktiven Optionen in den Multiplayer-Abgleich ein.

ZIP und Workshop stimmen im Mehrspieler überein, wenn Pflichtplugins und wirksame Einstellungen übereinstimmen. Enthält der Workshop-Ordner nur das native Manifest, die Plugin-DLLs und Dateien namens `*-LICENSE` oder `*-LICENSE.txt` direkt unter `licenses/`, erfassen die wirksamen Plugins das Paket vollständig. Bei gemischten Paketen gelten zusätzlich die üblichen Regeln für Spieldatenpakete.

Teste einen neuen Workshop-Eintrag zunächst privat. Abonniere ihn selbst und vergleiche die heruntergeladenen Dateien mit deinem Paket. Prüfe danach Freigabe, Start und eine Paketaktualisierung. [Steamworks-Leitfaden](https://partner.steamgames.com/doc/features/workshop/implementation)

### Exklusive Funktionsmodi

[Format 4](Launcher_Rules.md) erlaubt in lokalen Paketen und Workshop-Paketen zwei zusätzliche
Abschnitte. Das Beispiel oben zeigt einen Anspruch auf den Mixed-Zufallsmodus
und die Voraussetzung des New-Worlds-Weltgenerators. Verwende nur
Funktions-IDs aus `[fixes]` desselben Pakets. Eine Funktion kann entweder einen
Modus beanspruchen oder einen Modus voraussetzen.

Gleiche Modi sind in der Vorschau des Mod-Managers kompatibel. Bei
unterschiedlichen Modi für dieselbe Engine-Funktion wählt der Spieler einen
davon. Fehlt der benötigte Modus, setzt der Launcher die abhängige Funktion
für den Start aus. Der gesetzte Wunschwert bleibt gespeichert. Die Prüfung
der Hook-Stellen und wirksamen Mehrspieler-Einstellungen erfolgt zur Laufzeit.

### Starter-Befehle

Unter Windows zeigt `-WorkshopStatus` die erkannten nativen Abos. `-WorkshopApprove ITEM=SHA256` gibt den aktuellen Inhaltsstand gezielt frei. `-WorkshopRevoke ITEM` löscht diese Freigabe. Unter Proton heißen die Schalter `-workshop-status`, `-workshop-approve` und `-workshop-revoke`. Die [direkten Launcher-Argumente](#launcher-commands) sind auch für automatisierte Paketprüfungen geeignet.
