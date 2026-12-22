/*
 * The small things every window of the Windows frontend uses: text
 * conversion, the UI font, DPI scaling, the file dialogs. See app.h.
 *
 * Copyright (C) 2026 FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "app.h"

#include <commdlg.h>
#include <stdlib.h>
#include <string.h>

const wchar_t *pmd_w(const char *utf8)
{
    static wchar_t bufs[4][2048];
    static int next;
    wchar_t *b = bufs[next];
    next = (next + 1) % 4;
    b[0] = 0;
    if (utf8 && !MultiByteToWideChar(CP_UTF8, 0, utf8, -1, b, 2048))
        b[2047] = 0;
    return b;
}

char *pmd_utf8(const wchar_t *w)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, w ? w : L"", -1, NULL, 0, NULL, NULL);
    char *s = malloc(n > 0 ? (size_t)n : 1);
    if (!s)
        return NULL;
    s[0] = 0;
    if (n > 0)
        WideCharToMultiByte(CP_UTF8, 0, w ? w : L"", -1, s, n, NULL, NULL);
    return s;
}

const char *pmd_base(const char *path)
{
    const char *a = strrchr(path, '/'), *b = strrchr(path, '\\');
    const char *p = a > b ? a : b;
    return p ? p + 1 : path;
}

static int g_dpi;
static HFONT g_font, g_bold;

int pmd_scale(int v)
{
    if (!g_dpi) {
        HDC dc = GetDC(NULL);
        g_dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
        if (dc) ReleaseDC(NULL, dc);
        if (g_dpi <= 0) g_dpi = 96;
    }
    return MulDiv(v, g_dpi, 96);
}

static void make_fonts(void)
{
    NONCLIENTMETRICSW ncm;
    LOGFONTW lf;
    memset(&ncm, 0, sizeof ncm);
    ncm.cbSize = sizeof ncm;
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0))
        lf = ncm.lfMessageFont;
    else
        GetObjectW(GetStockObject(DEFAULT_GUI_FONT), sizeof lf, &lf);
    g_font = CreateFontIndirectW(&lf);
    lf.lfWeight = FW_BOLD;
    g_bold = CreateFontIndirectW(&lf);
}

HFONT pmd_ui_font(void)
{
    if (!g_font) make_fonts();
    return g_font;
}

HFONT pmd_bold_font(void)
{
    if (!g_bold) make_fonts();
    return g_bold;
}

static BOOL CALLBACK set_font_child(HWND w, LPARAM f)
{
    SendMessageW(w, WM_SETFONT, (WPARAM)f, FALSE);
    return TRUE;
}

void pmd_set_font(HWND w, HFONT f)
{
    SendMessageW(w, WM_SETFONT, (WPARAM)f, FALSE);
    EnumChildWindows(w, set_font_child, (LPARAM)f);
}

/* The dialog's file and folder from start: a file is selected in its folder;
 * a folder is opened. */
static void dialog_start(const char *start, wchar_t *file, size_t filesz, wchar_t *dir, size_t dirsz)
{
    DWORD attr;
    file[0] = dir[0] = 0;
    if (!start || !*start)
        return;
    attr = GetFileAttributesW(pmd_w(start));
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
        lstrcpynW(dir, pmd_w(start), (int)dirsz);
        return;
    }
    {
        const char *base = pmd_base(start);
        lstrcpynW(file, pmd_w(base), (int)filesz);
        if (base > start) {
            lstrcpynW(dir, pmd_w(start), (int)dirsz);
            dir[base - start < (ptrdiff_t)dirsz ? base - start : (ptrdiff_t)dirsz - 1] = 0;
        }
    }
}

char *pmd_open_file(HWND owner, const wchar_t *title, const wchar_t *filter, const char *start)
{
    OPENFILENAMEW ofn;
    wchar_t file[4096], dir[2048];
    dialog_start(start, file, 4096, dir, 2048);
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = file;
    ofn.nMaxFile = 4096;
    ofn.lpstrInitialDir = dir[0] ? dir : NULL;
    ofn.lpstrTitle = title;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER | OFN_NOCHANGEDIR;
    return GetOpenFileNameW(&ofn) ? pmd_utf8(file) : NULL;
}

char *pmd_save_file(HWND owner, const wchar_t *title, const wchar_t *filter, const char *start,
                    const wchar_t *def_ext)
{
    OPENFILENAMEW ofn;
    wchar_t file[4096], dir[2048];
    dialog_start(start, file, 4096, dir, 2048);
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = file;
    ofn.nMaxFile = 4096;
    ofn.lpstrInitialDir = dir[0] ? dir : NULL;
    ofn.lpstrTitle = title;
    ofn.lpstrDefExt = def_ext;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT | OFN_EXPLORER | OFN_NOCHANGEDIR;
    return GetSaveFileNameW(&ofn) ? pmd_utf8(file) : NULL;
}
