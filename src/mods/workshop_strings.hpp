#pragma once
#include "game_language.hpp"

namespace rf::workshop_strings {

struct Text {
    const wchar_t* en;
    const wchar_t* de;
    const wchar_t* fr;
    const wchar_t* it;
    const wchar_t* es;

    const wchar_t* for_language(std::string_view language) const noexcept {
        if (language == "de") return de;
        if (language == "fr") return fr;
        if (language == "it") return it;
        if (language == "es") return es;
        return en;
    }
};

inline constexpr auto combination_button = L"btn-ronfixes-combination";
inline constexpr auto details_button = L"btn-ronfixes-details";
inline constexpr auto settings_button = L"btn-ronmodbase-settings";
inline constexpr auto plugins_button = L"btn-ronmodbase-plugin-settings";
inline constexpr Text combination_label{L"Create combination", L"Kombination erstellen", L"Créer une combinaison",
                                         L"Crea combinazione", L"Crear combinación"};
inline constexpr Text details_label{L"Mod details", L"Mod-Details", L"Détails du mod",
                                     L"Dettagli mod", L"Detalles del mod"};
inline constexpr Text settings_label{L"Mod settings", L"Mod-Einstellungen", L"Réglages du mod",
                                      L"Impostazioni mod", L"Ajustes del mod"};
inline constexpr Text plugins_label{L"Plugin settings", L"Plugin-Einstellungen", L"Réglages des extensions",
                                     L"Impostazioni plugin", L"Ajustes de plugins"};

struct Caption {
    const wchar_t* id;
    Text label;
};

inline constexpr Caption captions[] = {
    {L"btn-priorityup", {L"Priority Up", L"Priorität erhöhen", L"Priorité +", L"Aumenta priorità", L"Subir prioridad"}},
    {L"btn-prioritydown", {L"Priority Down", L"Priorität senken", L"Priorité −", L"Riduci priorità", L"Bajar prioridad"}},
    {L"btn-unsubscribe", {L"Unsubscribe", L"Abo beenden", L"Se désabonner", L"Annulla iscrizione", L"Cancelar suscripción"}},
    {L"btn-publishmod", {L"Publish Mod", L"Mod veröffentlichen", L"Publier le mod", L"Pubblica mod", L"Publicar mod"}},
    {L"btn-opendirectory", {L"Open Directory", L"Ordner öffnen", L"Ouvrir le dossier", L"Apri cartella", L"Abrir carpeta"}},
    {L"btn-reloadassets", {L"Reload Assets", L"Assets neu laden", L"Recharger les actifs", L"Ricarica risorse", L"Recargar activos"}},
};

struct Help {
    const wchar_t* category;
    const wchar_t* id;
    Text text;
    Text disabled{};
};

inline constexpr Help help[] = {
    {L"LISTBOX", L"LISTBOX-INSTALLEDMODS", {
        L"Select an installed mod. Yellow entries are selected separately when setting up a game.",
        L"Wähle eine installierte Mod. Gelbe Einträge kannst du beim Einrichten einer Partie separat auswählen.",
        L"Sélectionnez un mod installé. Les entrées jaunes se choisissent séparément lors de la préparation d’une partie.",
        L"Seleziona un mod installato. Le voci gialle si scelgono separatamente durante la preparazione di una partita.",
        L"Selecciona un mod instalado. Las entradas amarillas se eligen por separado al preparar una partida."}},
    {L"LISTBOX", L"LISTBOX-FILELIST", {
        L"Files in the selected mod.", L"Dateien der ausgewählten Mod.", L"Fichiers du mod sélectionné.",
        L"File del mod selezionato.", L"Archivos del mod seleccionado."}},
    {L"LISTBOX", L"LISTBOX-TAGLIST", {
        L"Workshop tags for the selected mod.", L"Workshop-Tags der ausgewählten Mod.", L"Tags Workshop du mod sélectionné.",
        L"Tag Workshop del mod selezionato.", L"Etiquetas de Workshop del mod seleccionado."}},
    {L"BUTTON", L"BTN-BACK", {
        L"Return to the main menu.", L"Zum Hauptmenü zurückkehren.", L"Revenir au menu principal.",
        L"Torna al menu principale.", L"Volver al menú principal."}},
    {L"BUTTON", L"BTN-ENABLETOGGLE", {
        L"Enable or disable the selected mod.", L"Ausgewählte Mod aktivieren oder deaktivieren.",
        L"Activer ou désactiver le mod sélectionné.", L"Attiva o disattiva il mod selezionato.",
        L"Activa o desactiva el mod seleccionado."}},
    {L"BUTTON", L"BTN-PRIORITYUP", {
        L"Move this mod up so its files take precedence over mods below it.",
        L"Verschiebe die Mod nach oben. Ihre Dateien haben Vorrang vor den Mods darunter.",
        L"Remonter ce mod pour que ses fichiers aient priorité sur ceux des mods en dessous.",
        L"Sposta il mod verso l’alto per dare priorità ai suoi file rispetto ai mod sottostanti.",
        L"Sube el mod para dar prioridad a sus archivos sobre los de los mods inferiores."}},
    {L"BUTTON", L"BTN-PRIORITYDOWN", {
        L"Move this mod down so mods above it can override its files.",
        L"Verschiebe die Mod nach unten. Die Dateien der Mods darüber haben Vorrang.",
        L"Descendre ce mod pour donner priorité aux fichiers des mods au-dessus.",
        L"Sposta il mod verso il basso per dare priorità ai file dei mod sovrastanti.",
        L"Baja el mod para dar prioridad a los archivos de los mods superiores."}},
    {L"BUTTON", L"BTN-UNSUBSCRIBE", {
        L"Unsubscribe from the selected Workshop mod.", L"Workshop-Abo der ausgewählten Mod beenden.",
        L"Se désabonner du mod Workshop sélectionné.", L"Annulla l’iscrizione al mod Workshop selezionato.",
        L"Cancela la suscripción al mod de Workshop seleccionado."}},
    {L"BUTTON", L"BTN-PUBLISHMOD", {
        L"Open the publishing screen for the selected local mod.", L"Die Veröffentlichung der ausgewählten lokalen Mod vorbereiten.",
        L"Ouvrir l’écran de publication du mod local sélectionné.", L"Apri la schermata di pubblicazione del mod locale selezionato.",
        L"Abre la pantalla de publicación del mod local seleccionado."}},
    {L"BUTTON", L"BTN-OPENDIRECTORY", {
        L"Open the selected mod’s folder.", L"Ordner der ausgewählten Mod öffnen.", L"Ouvrir le dossier du mod sélectionné.",
        L"Apri la cartella del mod selezionato.", L"Abre la carpeta del mod seleccionado."}},
    {L"BUTTON", L"BTN-RELOADASSETS", {
        L"Restart the game to apply changes and find new local packages.",
        L"Starte das Spiel neu, um Änderungen zu übernehmen und neue lokale Pakete zu finden.",
        L"Redémarrer le jeu pour appliquer les changements et détecter les nouveaux paquets locaux.",
        L"Riavvia il gioco per applicare le modifiche e rilevare i nuovi pacchetti locali.",
        L"Reinicia el juego para aplicar los cambios y detectar nuevos paquetes locales."}},
    {L"SPOT", L"MOD MANAGER", {
        L"Manage installed mods and their priority.", L"Installierte Mods und ihre Priorität verwalten.",
        L"Gérer les mods installés et leur priorité.", L"Gestisci i mod installati e le loro priorità.",
        L"Gestiona los mods instalados y su prioridad."}},
    {L"BUTTON", L"BTN-RONFIXES-COMBINATION", {
        L"Combine XML changes from two or more enabled mods.",
        L"Kombiniere XML-Änderungen aus mindestens zwei aktivierten Mods.",
        L"Combiner les modifications XML d’au moins deux mods activés.",
        L"Combina le modifiche XML di almeno due mod attivi.",
        L"Combina los cambios XML de dos o más mods activados."}, {
        L"Fewer than two compatible mods are enabled.",
        L"Weniger als zwei geeignete Mods sind aktiviert.",
        L"Moins de deux mods compatibles sont activés.",
        L"Sono attivi meno di due mod compatibili.",
        L"Hay menos de dos mods compatibles activados."}},
    {L"BUTTON", L"BTN-RONFIXES-DETAILS", {
        L"Read the description supplied by the selected mod.",
        L"Lies die Beschreibung der ausgewählten Mod.",
        L"Lire la description fournie par le mod sélectionné.",
        L"Leggi la descrizione fornita dal mod selezionato.",
        L"Lee la descripción del mod seleccionado."}, {
        L"No description is available for this selection.",
        L"Für diese Auswahl gibt es keine Beschreibung.",
        L"Aucune description n’est disponible pour cette sélection.",
        L"Nessuna descrizione disponibile per questa selezione.",
        L"No hay una descripción disponible para esta selección."}},
    {L"BUTTON", L"BTN-RONMODBASE-SETTINGS", {
        L"Edit the options offered by the selected mod.", L"Ändere die Einstellungen der ausgewählten Mod.",
        L"Modifier les réglages du mod sélectionné.", L"Modifica le impostazioni del mod selezionato.",
        L"Cambia los ajustes del mod seleccionado."}, {
        L"No mod settings are available for this selection.",
        L"Für diese Auswahl gibt es keine Mod-Einstellungen.",
        L"Aucun réglage de mod pour cette sélection.",
        L"Nessuna impostazione del mod per questa selezione.",
        L"No hay ajustes de mod disponibles para esta selección."}},
    {L"BUTTON", L"BTN-RONMODBASE-PLUGIN-SETTINGS", {
        L"Edit the options offered by loaded plugins.", L"Ändere die Einstellungen geladener Plugins.",
        L"Modifier les réglages des extensions chargées.", L"Modifica le impostazioni dei plugin caricati.",
        L"Cambia los ajustes de los plugins cargados."}, {
        L"No loaded plugin provides settings.",
        L"Keines der geladenen Plugins bietet Einstellungen.",
        L"Aucune extension chargée ne propose de réglages.",
        L"Nessun plugin caricato offre impostazioni.",
        L"Ningún plugin cargado ofrece ajustes."}},
};

}
