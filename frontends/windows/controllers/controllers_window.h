/*
 * The Controllers window -- see controllers_window.c.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef PMD85_WIN_CONTROLLERS_WINDOW_H
#define PMD85_WIN_CONTROLLERS_WINDOW_H

#include <windows.h>

#include "pmd85session.h"

/* Shows the one Controllers window (made on first use), or hides it. */
void pmd_controllers_toggle(HWND owner, pmd85session *session);
/* Shows it, or brings it to the front (Preferences' Open Controllers). */
void pmd_controllers_show(HWND owner, pmd85session *session);
/* The session restarted, the model or the pads changed: let go, repaint. */
void pmd_controllers_refresh(void);
/* Its keys, whichever of its controls has the focus: Map mode's, else the
 * main window's (pmd_app_key). 1 when taken. */
int pmd_controllers_pretranslate(MSG *msg);

#endif
