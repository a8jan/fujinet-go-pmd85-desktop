/*
 * What the Windows frontend's windows share: the main window's actions
 * (main.c), the UTF-8 <-> UTF-16 helpers every Win32 "W" call needs, the
 * UI font and DPI scaling.
 *
 * The app's strings are UTF-8, like the session's; the windows are the W
 * (UTF-16) kind, so text goes through pmd_w() on its way in. The manifest
 * sets the process code page to UTF-8 as well, so the session's own fopen of
 * a UTF-8 path works on Windows 10 1903 and later.
 *
 * Copyright (C) 2026 FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef PMD85_WIN_APP_H
#define PMD85_WIN_APP_H

#include <winsock2.h>
#include <windows.h>

#include "pmd85session.h"

#define PMD85_APP_NAME "FujiNet Go PMD 85"

/* ---- text ---------------------------------------------------------------- */

/* UTF-8 to UTF-16 in one of a few rotating static buffers: for an argument,
 * not to keep. */
const wchar_t *pmd_w(const char *utf8);
/* UTF-16 to UTF-8, malloc'd (free it). */
char *pmd_utf8(const wchar_t *w);
/* The file name part of a path (either slash). */
const char *pmd_base(const char *path);

/* ---- look ---------------------------------------------------------------- */

/* The system's message font (and a bold one), and v scaled from 96 dpi to
 * the screen's. */
HFONT pmd_ui_font(void);
HFONT pmd_bold_font(void);
int pmd_scale(int v);
#define S(v) pmd_scale(v)
/* Sets the UI font on a window and all its children. */
void pmd_set_font(HWND w, HFONT f);

/* ---- the main window's actions --------------------------------------------- */

pmd85session *pmd_app_session(void);
HWND pmd_app_window(void);
/* A message over the bottom of the picture for a few seconds. */
void pmd_app_toast(const char *utf8);
/* A key from any of the app's windows: the Alt hotkeys, else the PMD. 1 when
 * it was taken; 0 for the keys that stay Windows' (Alt+F4, Alt+Space), to go
 * on to DefWindowProc. */
int pmd_app_key(UINT msg, WPARAM vk, LPARAM lp);
void pmd_app_reset(void);
void pmd_app_sync_menu(void);
void pmd_app_apply_display(void);
void pmd_app_restart_session(void);
/* Asks for a ROM module image and switches to it; 1 when one was. */
int pmd_app_choose_module_file(HWND owner);

/* The tape deck, shared with the Tape window. */
void pmd_app_tape_open(HWND owner, int append);
void pmd_app_tape_save(HWND owner);
void pmd_app_tape_eject(HWND owner);
/* The previous or next file (a header block), -1 none; and seeking it
 * (0, or -1 with the session's error). */
int pmd_app_tape_file(int delta);
int pmd_app_tape_step(int delta);

/* ---- file dialogs ------------------------------------------------------------ */

/* An open (or save) dialog; filter is "Name\0*.a;*.b\0...\0" (UTF-16).
 * start is a file or folder to begin in (may be NULL). The chosen path,
 * UTF-8 malloc'd, or NULL. */
char *pmd_open_file(HWND owner, const wchar_t *title, const wchar_t *filter, const char *start);
char *pmd_save_file(HWND owner, const wchar_t *title, const wchar_t *filter, const char *start,
                    const wchar_t *def_ext);

#endif
