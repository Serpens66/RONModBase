#ifndef RONMODBASE_GAME_LANGUAGE_H
#define RONMODBASE_GAME_LANGUAGE_H

#define RONMODBASE_GET_GAME_LANGUAGE_V1_EXPORT "RoNModBaseGetGameLanguageV1"

/* Query the running game's interface language. Returns a borrowed static
   language code (de, en, es, fr, it), or NULL before localization is available.
   Safe to query from any thread. Requery after a game language change. */
typedef const char* (__stdcall *RoNModBaseGetGameLanguageV1Fn)(void);

#endif
