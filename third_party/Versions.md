[English](#english) · [Deutsch](#deutsch)

<a name="english"></a>

# Pinned dependencies

| Component | Version | Full Git revision |
|---|---|---|
| SafetyHook | v0.6.10 | `302d409419bf6c64b142093f44a32bc274865609` |
| Zydis | v4.1.0 | `569320ad3c4856da13b9dbf1f0d9e20bda63870e` |
| Zycore | Pinned by the Zydis submodule | `74620eefd233bec20daeb66e78e744ff06e273b7` |

CMake FetchContent retrieves the pinned revisions. Local FetchContent overrides must use the same revisions. The local source cache is ignored and excluded from packages. SafetyHook uses the Boost Software License 1.0. Zydis and Zycore use MIT licenses. Each license is included separately.

Primary sources. [SafetyHook](https://github.com/cursey/safetyhook/tree/302d409419bf6c64b142093f44a32bc274865609) · [Zydis](https://github.com/zyantific/zydis/tree/569320ad3c4856da13b9dbf1f0d9e20bda63870e) · [Zycore](https://github.com/zyantific/zycore-c/tree/74620eefd233bec20daeb66e78e744ff06e273b7).

The source review covered inline hook and mid-hook creation, initially disabled hooks, enabling and disabling hooks, original bytes, the x86 register context, and Windows page protection. The [runtime contract](../docs/Architecture.md#english) describes the limits of Windows trapping. Proton compatibility requires its own tests.

---

<a name="deutsch"></a>

# Festgeschriebene Abhängigkeiten

| Komponente | Stand | Vollständige Git-Revision |
|---|---|---|
| SafetyHook | v0.6.10 | `302d409419bf6c64b142093f44a32bc274865609` |
| Zydis | v4.1.0 | `569320ad3c4856da13b9dbf1f0d9e20bda63870e` |
| Zycore | durch Zydis-Submodul festgeschrieben | `74620eefd233bec20daeb66e78e744ff06e273b7` |

Abruf mit CMake FetchContent; keine unversionierten Branches. Lokale FetchContent-Overrides müssen dieselben Revisionen haben. Der lokale Quellcache ist ignoriert und gehört nicht zum Paket. SafetyHook verwendet die Boost Software License 1.0; Zydis und Zycore verwenden MIT-Lizenzen. Alle werden separat mitgeliefert.

Primärquellen: [SafetyHook](https://github.com/cursey/safetyhook/tree/302d409419bf6c64b142093f44a32bc274865609), [Zydis](https://github.com/zyantific/zydis/tree/569320ad3c4856da13b9dbf1f0d9e20bda63870e), [Zycore](https://github.com/zyantific/zycore-c/tree/74620eefd233bec20daeb66e78e744ff06e273b7).

Gezielte Quellenprüfung: InlineHook/MidHook-Erzeugung, deaktivierter Start, Enable/Disable, Originalbytes, x86-Registerkontext und Windows-Seitenschutz. Dies ist kein vollständiger Audit der Bibliotheken. Die Einschränkungen des Windows-Trapping stehen in Architecture.md. Proton-Kompatibilität ist nicht durch die Bibliotheksbeschreibung bewiesen.
