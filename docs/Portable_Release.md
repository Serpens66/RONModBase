[English](#english) · [Deutsch](#deutsch)

<a name="english"></a>

# Run RONModBase

Download **RONModBase-Portable.zip** and extract it into one writable folder. This archive includes both starters and one copy of the runtime. On Linux, if your extractor does not preserve the executable bit, allow execution of `Start-RONModBase` in its file properties or use the Proton tar.gz archive. Open Steam and sign in. Use `Start-RONModBase.cmd` on Windows or `Start-RONModBase` on Linux with native Steam and Proton. RONModBase finds and verifies the June 2024 game build (Steam build 14787288). In the Windows starter, pass `-Game` with the full path to a separate matching executable if necessary.

`RONModBase.ini` holds the default profile. Select another INI filename from the installation folder with `-Profile` on Windows or `-profile` on Linux. The Windows starter writes logs in `logs` beside the profile. The Linux log location is in the [Proton guide](Linux_Steam_Proton.md).

For RoNFixes, extract the add-on archive into this folder. Use the add-on's **Start-RoNFixes** shortcut to select its profile. Native add-ons are available as local archives or, when published, as [Workshop subscriptions](Workshop.md). Continue to manage ordinary Workshop subscriptions in Steam and in the game's Mod Manager. To disable the add-on, use the standard RONModBase starter. [RONModBase source and support](https://github.com/Serpens66/RONModBase).

---

<a name="deutsch"></a>

# RONModBase verwenden

Lade **RONModBase-Portable.zip** herunter und entpacke es in einen beschreibbaren Ordner. Das Archiv enthält beide Starter und eine gemeinsame Laufzeit. Falls dein Entpackprogramm unter Linux das Ausführungsrecht nicht übernimmt, erlaube die Ausführung von `Start-RONModBase` in den Dateieigenschaften oder verwende das Proton-Archiv im tar.gz-Format. Öffne Steam und melde dich an. Verwende unter Windows `Start-RONModBase.cmd`, unter Linux mit nativem Steam und Proton `Start-RONModBase`. RONModBase sucht und prüft den Spielbuild von Juni 2024 (Steam-Build 14787288). Unter Windows kannst du über `-Game` den vollständigen Pfad einer anderen passenden Spiel-EXE übergeben.

`RONModBase.ini` ist das Standardprofil. Eine andere INI aus dem Installationsordner wählst du mit `-Profile` unter Windows oder `-profile` unter Linux. Der Windows-Starter speichert Logs im Ordner `logs` neben dem Profil. Den Linux-Logpfad beschreibt die [Proton-Anleitung](Linux_Steam_Proton.md#deutsch).

Für RoNFixes entpacke das Zusatzpaket in diesen Ordner. Sein Starter **Start-RoNFixes** wählt das Profil für die Spielfixes. Native Zusatzpakete gibt es als lokale Archive und, nach Veröffentlichung, als [Workshop-Abos](Workshop.md#deutsch). Gewöhnliche Workshop-Abos verwaltest du über Steam und den Mod Manager des Spiels. Mit dem Standardstarter der Basis startest du ohne das Zusatzpaket. [RONModBase-Quellcode und Support](https://github.com/Serpens66/RONModBase).
