[English](#english) · [Deutsch](#deutsch)

<a name="english"></a>

# RONModBase on Linux with Steam

This preview package targets x86‑64 Linux with a native Steam installation. It uses **Rise of Nations Extended Edition**, Steam app **287450**, build **14787288**, and the Proton environment provided by Steam. The game must already run normally in that Steam client.

1. Extract the `.tar.gz` archive in your file manager.
2. Open Steam and sign in. If Rise of Nations is running, close it normally.
3. Double-click `Start-RONModBase` in the extracted folder. Choose **Run** if your file manager prompts you.

The launcher includes its own runtime. It finds Proton and the matching Steam Linux Runtime in your Steam libraries. If Steam still needs to download a compatibility tool, the launcher opens the Steam dialog. Open `Start-RONModBase` again after the download. [Valve Steam Runtime](https://github.com/ValveSoftware/steam-runtime) · [Valve Proton](https://github.com/ValveSoftware/Proton/blob/proton_11.0/docs/DEBUGGING-LINUX.md#L293-L305)

On first launch, the launcher creates a separate copy of the game. It uses a dedicated Proton prefix and stores logs under `$XDG_STATE_HOME/ronmodbase/14787288` or `~/.local/state/ronmodbase/14787288`. To start the unpatched game, close RONModBase and click **Play** in Steam.

Use the same RONModBase starter for add-ons. The [portable guide](Portable_Release.md) shows how to install and enable them. The launcher logic passed offline tests. The full sequence from double-clicking the launcher to reaching the multiplayer lobby on Linux with Steam and Proton remains untested. This launcher supports native Steam. Flatpak and Snap installations are outside its supported configuration.

---

<a name="deutsch"></a>

# RONModBase unter Linux mit Steam

Dieses Vorschaupaket ist für Linux x86‑64 mit nativ installiertem Steam vorgesehen. Es verwendet **Rise of Nations Extended Edition**, Steam-App **287450**, Build **14787288**, und die Proton-Umgebung aus der Steam-Installation. Voraussetzung ist, dass das Spiel in diesem Steam-Client normal spielbar ist.

1. Das `.tar.gz`-Archiv mit dem Dateimanager entpacken.
2. Steam öffnen und anmelden. Ein laufendes Rise of Nations regulär beenden.
3. Im entpackten Ordner `Start-RONModBase` doppelklicken. Falls der Dateimanager fragt, **Ausführen** wählen.

Der Starter enthält seine eigene Laufzeit. Er findet Proton und die passende Steam Linux Runtime in den Steam-Bibliotheken. Falls Steam ein Kompatibilitätswerkzeug noch herunterladen muss, öffnet der Starter den Steam-Dialog. Nach dem Download kannst du `Start-RONModBase` erneut öffnen. [Valve Steam Runtime](https://github.com/ValveSoftware/steam-runtime) · [Valve Proton](https://github.com/ValveSoftware/Proton/blob/proton_11.0/docs/DEBUGGING-LINUX.md#L293-L305)

Beim ersten Start wird eine private Kopie des Spiels angelegt. Der Starter verwendet einen eigenen Proton-Prefix und speichert Protokolle unter `$XDG_STATE_HOME/ronmodbase/14787288` beziehungsweise `~/.local/state/ronmodbase/14787288`. Für den normalen ungepatchten Start beende RONModBase und klicke in Steam auf **Spielen**.

Verwende für Zusatzpakete denselben RONModBase-Starter. Der [Leitfaden](Portable_Release.md#deutsch) beschreibt die Installation und Auswahl. Die Startlogik wurde offline geprüft. Der vollständige Ablauf vom Doppelklick bis zur Multiplayer-Lobby auf einem Linux-Rechner mit Steam und Proton steht noch aus. Steam als Flatpak oder Snap ist für diesen Starter nicht freigegeben.
