[English](#english) · [Deutsch](#deutsch)

<a name="english"></a>

# Build and package RONModBase

Install MSVC with the x86 C++ tools and Windows SDK, CMake 3.28 or newer, Git and Python. From the repository directory, configure, build, test and stage the Win32 runtime. CMake fetches the [pinned dependencies](../third_party/Versions.md). Use a clean staging directory when packaging. For a release, use the same version in CMake, the packaging command and the GitHub release tag.

~~~powershell
cmake --preset windows-x86
cmake --build --preset windows-x86
ctest --preset windows-x86 --parallel 1
cmake --install build/windows-x86 --config RelWithDebInfo --prefix out/base
python scripts/package_release.py --install-directory out/base --version 0.3.0
~~~

To build the common Portable ZIP and the Proton archive, use Go 1.24 or newer in a separate PowerShell session. Build the static starter, then run the packaging command below instead of the Windows-only packaging command above.

~~~powershell
$env:GOOS = 'linux'
$env:GOARCH = 'amd64'
$env:CGO_ENABLED = '0'
go -C scripts/proton build -trimpath -buildvcs=false -o ../../out/Start-RONModBase .
python scripts/package_release.py --install-directory out/base --version 0.3.0 --linux-starter out/Start-RONModBase --go-root (go env GOROOT)
~~~

The launcher takes `--game` with the full path to the matching game executable. Optional `--dll`, `--config` and `--log` select the host DLL, profile and output log. By default the launcher looks beside itself for `RONModBase.dll` and `RONModBase.ini`. The [portable starters](Portable_Release.md) also discover the game in Steam libraries.

---

<a name="deutsch"></a>

# RONModBase bauen und paketieren

Installiere MSVC mit x86-C++-Werkzeugen und Windows SDK sowie CMake ab 3.28, Git und Python. Konfiguriere, baue und teste die Win32-Basis vom Repository-Ordner aus. CMake holt die [festgeschriebenen Abhängigkeiten](../third_party/Versions.md#deutsch). Verwende zum Verpacken ein frisches Ausgabeverzeichnis. Nutze für einen Release dieselbe Version in CMake, beim Verpacken und im GitHub-Release-Tag.

~~~powershell
cmake --preset windows-x86
cmake --build --preset windows-x86
ctest --preset windows-x86 --parallel 1
cmake --install build/windows-x86 --config RelWithDebInfo --prefix out/base
python scripts/package_release.py --install-directory out/base --version 0.3.0
~~~

Für das gemeinsame Portable-ZIP und das Proton-Archiv brauchst du Go ab 1.24. Baue den statischen Linux-Starter in einer separaten PowerShell-Sitzung und verwende dafür den folgenden Paketbefehl anstelle des Befehls für das reine Windows-Paket.

~~~powershell
$env:GOOS = 'linux'
$env:GOARCH = 'amd64'
$env:CGO_ENABLED = '0'
go -C scripts/proton build -trimpath -buildvcs=false -o ../../out/Start-RONModBase .
python scripts/package_release.py --install-directory out/base --version 0.3.0 --linux-starter out/Start-RONModBase --go-root (go env GOROOT)
~~~

Der Launcher akzeptiert über `--game` den vollständigen Pfad zur passenden Spiel-EXE. Mit `--dll`, `--config` und `--log` lassen sich Host-DLL, Profil und Logdatei wählen. Standardmäßig sucht der Launcher `RONModBase.dll` und `RONModBase.ini` im eigenen Ordner. Die [portablen Starter](Portable_Release.md#deutsch) finden das Spiel auch in Steam-Bibliotheken.
