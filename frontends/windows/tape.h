/*
 * The tape browser window -- see tape.c.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef PMD85_WIN_TAPE_H
#define PMD85_WIN_TAPE_H

#include <windows.h>

#include "pmd85session.h"

void pmd_tape_window_show(HWND owner, pmd85session *session);
/* Its keys (Delete, Alt+Up/Down, Ctrl+O/S/A, Esc, Enter) while it has the
 * focus; 1 when taken. */
int pmd_tape_pretranslate(MSG *msg);

#endif
