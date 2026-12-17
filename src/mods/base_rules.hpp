#pragma once

namespace rf::workshop {
inline constexpr char base_rules[] = R"rules(
additive_mods=Mod data|Moddaten|Combine XML rule fragments|XML-Regeln kombinieren|required|||||Lets you combine compatible XML changes in the Workshop mod manager. You choose which mods to combine.|Du kannst passende XML-Änderungen im Workshop-Modmanager kombinieren. Du wählst selbst, welche Mods du zusammenstellst.
game_restart=Startup|Start|Restart on asset reload|Neustart beim Neuladen|local|||||Keep the selected profile when reloading game assets.|Behält beim Neuladen der Spieldaten das gewählte Profil bei.
local_mod_scripts=Mod data|Moddaten|Local Solo scripts|Lokale Soloskripte|local|||||Use the selected local script path in Solo games.|Nutzt im Einzelspieler den Pfad des gewählten lokalen Skripts.
local_mod_startup=Startup|Start|Restore enabled mods on startup|Aktive Mods beim Start laden|required|||||Apply saved mod selections before loading the menus.|Lädt die gespeicherte Modauswahl vor dem Hauptmenü.
mod_observation=Diagnostics|Diagnose|Track mod usage and replays|Modnutzung und Aufnahmen erfassen|local|||||Track loaded files, saved games and replays for the host.|Erfasst geladene Dateien, Spielstände und Aufnahmen für den Host.
mod_settings=Mod data|Moddaten|In-game settings editor|Einstellungseditor im Spiel|local|||||Edit declared mod settings in the game.|Erlaubt die Bearbeitung deklarierter Modoptionen im Spiel.
multiplayer_fingerprint=Multiplayer|Mehrspieler|Verify matching mods before play|Mods vor Spielbeginn abgleichen|local|||||Required for multiplayer approval. Checks shared mods and settings in the lobby.|Für die Mehrspielerfreigabe erforderlich. Prüft gemeinsame Mods und Einstellungen in der Lobby.
multiplayer_mod_acquisition=Multiplayer|Mehrspieler|Check required Workshop mods|Fehlende Workshop-Pakete prüfen|required|||||Blocks the match if the Workshop game mod selected in the lobby is missing or disabled. Install and enable it before starting.|Verhindert den Start, wenn der in der Lobby gewählte Workshop-Mod fehlt oder deaktiviert ist. Installiere und aktiviere ihn vor dem Start.
)rules";
}
