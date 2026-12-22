/*
 * PMD85_GRAB: each window saved as a picture (development) -- devgrab.c.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef PMD85_WIN_DEVGRAB_H
#define PMD85_WIN_DEVGRAB_H

#include <windows.h>

#include "pmd85session.h"

/* With PMD85_GRAB set: opens, saves and closes; else nothing. */
void pmd_devgrab_run(HWND main, pmd85session *session);

#endif
