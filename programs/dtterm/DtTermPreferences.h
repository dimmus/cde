/* SPDX-License-Identifier: LGPL-2.0-or-later */

#ifndef DTTERM_PREFERENCES_H
#define DTTERM_PREFERENCES_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct DtTermPreferences {
    char face[512];
    char bitmap[512];
    char theme[16];
    int size;
    int fontSet;
    int themeSet;
} DtTermPreferences;

/* Clears prefs first; the flags indicate which groups were read. */
void DtTermReadPreferences(DtTermPreferences *prefs);

/* Saves the font group if saveFont is nonzero, or the theme otherwise.
 * Input flags are ignored. Returns 1 on success, 0 on failure. */
int DtTermSavePreferences(const DtTermPreferences *prefs, int saveFont);

#ifdef __cplusplus
}
#endif

#endif /* DTTERM_PREFERENCES_H */
