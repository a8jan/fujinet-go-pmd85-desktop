/*
 * The FujiNet console log window -- see fujilog.c.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef PMD85_WIN_FUJILOG_H
#define PMD85_WIN_FUJILOG_H

#include <windows.h>

#include "pmd85session.h"

void pmd_fujinet_log_show(HWND owner, pmd85session *session);

#endif
