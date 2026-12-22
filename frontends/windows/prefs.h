/*
 * The Preferences window -- see prefs.c.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef PMD85_WIN_PREFS_H
#define PMD85_WIN_PREFS_H

#include <windows.h>

#include "pmd85session.h"

void pmd_prefs_show(HWND owner, pmd85session *session);
/* Tab between its controls, Esc closes; 1 when taken. */
int pmd_prefs_pretranslate(MSG *msg);

#endif
