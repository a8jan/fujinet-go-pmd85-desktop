/*
 * The Win32 debugger window over the session's 8080 debugger engine
 * (pmd85debug.h).
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef PMD85_WIN_DBG_WINDOW_H
#define PMD85_WIN_DBG_WINDOW_H

#include <windows.h>

#include "pmd85session.h"

/* Shows (creating on first use) the debugger window for the session. Showing
 * it engages the engine and stops the machine, as the other frontends do;
 * closing it (or F12 / Alt+F12 inside it) releases the engine, which lets
 * the machine run on. */
void pmd85_debugger_show(HWND parent, pmd85session *session);

/* Alt+F12: show, or hide and let the machine run. */
void pmd85_debugger_toggle(HWND parent, pmd85session *session);
int  pmd85_debugger_visible(void);

/* Called from the frontend's message pump before TranslateMessage so the
 * debugger's function keys work while a child control (an edit field, say)
 * has the focus. Returns 1 when the message was consumed. */
int pmd85_debugger_pretranslate(MSG *msg);

#endif /* PMD85_WIN_DBG_WINDOW_H */
