/*
 * PMD85_GRAB=<folder>: a look at every window without anyone at the screen
 * (development, CI). A few seconds after start the main window, the
 * Controllers window (with its keyboard), the Tape window, each page of
 * Preferences and each tab of the debugger are opened, brought to the front and saved there as .bmp from
 * the screen, and the app quits. Windows appear on the screen meanwhile.
 *
 * Copyright (C) 2026 FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "devgrab.h"

#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "controllers/art_d2d.h"
#include "controllers/controllers_window.h"
#include "debugger/dbg_window.h"
#include "prefs.h"
#include "tape.h"

static void save_bmp(HWND w, const char *dir, const char *name)
{
    RECT r;
    HDC screen, mem;
    HBITMAP bmp;
    BITMAPINFOHEADER bi;
    int width, height;
    char path[1024];
    void *bits;
    FILE *f;

    if (!w || !GetWindowRect(w, &r))
        return;
    width = r.right - r.left;
    height = r.bottom - r.top;
    screen = GetDC(NULL);
    mem = CreateCompatibleDC(screen);
    memset(&bi, 0, sizeof bi);
    bi.biSize = sizeof bi;
    bi.biWidth = width;
    bi.biHeight = -height;
    bi.biPlanes = 1;
    bi.biBitCount = 32;
    bi.biCompression = BI_RGB;
    bmp = CreateDIBSection(mem, (BITMAPINFO *)&bi, DIB_RGB_COLORS, &bits, NULL, 0);
    SelectObject(mem, bmp);
    /* from the screen, the window brought to the front: what is shown,
     * Direct3D and Direct2D included (PrintWindow only gets what a window
     * paints for WM_PRINT, which Wine asks of none of these) */
    SetForegroundWindow(w);
    RedrawWindow(w, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    Sleep(300);
    BitBlt(mem, 0, 0, width, height, screen, r.left, r.top, SRCCOPY | CAPTUREBLT);
    GdiFlush();
    snprintf(path, sizeof path, "%s\\%s.bmp", dir, name);
    f = fopen(path, "wb");
    if (f) {
        BITMAPFILEHEADER fh;
        const DWORD size = (DWORD)width * (DWORD)height * 4;
        memset(&fh, 0, sizeof fh);
        fh.bfType = 0x4D42;
        fh.bfOffBits = sizeof fh + sizeof bi;
        fh.bfSize = fh.bfOffBits + size;
        fwrite(&fh, sizeof fh, 1, f);
        fwrite(&bi, sizeof bi, 1, f);
        fwrite(bits, size, 1, f);
        fclose(f);
    }
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(NULL, screen);
}

/* A scene of the Controllers window painted straight into a bitmap (what
 * art_d2d.cpp draws, without the screen). */
static void save_art(pmd85session *session, int scene, const char *dir, const char *name)
{
    static pmd85_art art[PMD85_ART_MAX];
    pmd85_controls_state st;
    pmd85_controls_view view;
    float fw, fh;
    int width, height, n;
    HDC screen = GetDC(NULL), mem = CreateCompatibleDC(screen);
    BITMAPINFOHEADER bi;
    HBITMAP bmp;
    void *bits;
    RECT rc;
    char path[1024];
    FILE *f;

    memset(&view, 0, sizeof view);
    pmd85session_controls_state(session, &st);
    pmd85_controls_size(scene, st.model, &fw, &fh);
    width = (int)(fw * PMD85_ART_SCALE) + 1;
    height = (int)(fh * PMD85_ART_SCALE) + 1;
    n = pmd85_controls_art(scene, &st, &view, art, PMD85_ART_MAX);
    memset(&bi, 0, sizeof bi);
    bi.biSize = sizeof bi;
    bi.biWidth = width;
    bi.biHeight = -height;
    bi.biPlanes = 1;
    bi.biBitCount = 32;
    bi.biCompression = BI_RGB;
    bmp = CreateDIBSection(mem, (BITMAPINFO *)&bi, DIB_RGB_COLORS, &bits, NULL, 0);
    SelectObject(mem, bmp);
    SetRect(&rc, 0, 0, width, height);
    pmd_art_paint(mem, &rc, art, n, PMD85_ART_SCALE, RGB(0xF0, 0xF0, 0xF0), RGB(0, 0, 0));
    GdiFlush();
    snprintf(path, sizeof path, "%s\\%s.bmp", dir, name);
    if ((f = fopen(path, "wb")) != NULL) {
        BITMAPFILEHEADER fh2;
        const DWORD size = (DWORD)width * (DWORD)height * 4;
        memset(&fh2, 0, sizeof fh2);
        fh2.bfType = 0x4D42;
        fh2.bfOffBits = sizeof fh2 + sizeof bi;
        fh2.bfSize = fh2.bfOffBits + size;
        fwrite(&fh2, sizeof fh2, 1, f);
        fwrite(&bi, sizeof bi, 1, f);
        fwrite(bits, size, 1, f);
        fclose(f);
    }
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(NULL, screen);
}

/* A window and its children drawn into dc, each through WM_PRINT, parents
 * first and siblings bottom to top: a GDI window's picture without the
 * screen (which Wine on Wayland cannot read back), for windows of plain
 * controls such as the debugger. */
static void print_tree(HWND w, HDC dc, HWND top)
{
    POINT o = { 0, 0 };
    HWND c;
    MapWindowPoints(w, top, &o, 1);
    SetViewportOrgEx(dc, o.x, o.y, NULL);
    SendMessageW(w, WM_PRINT, (WPARAM)dc, PRF_CLIENT | PRF_ERASEBKGND | (w == top ? 0 : PRF_NONCLIENT));
    {   /* Wine asks no client paint of a window with a scroll bar: ask it */
        POINT c0 = { 0, 0 };
        ClientToScreen(w, &c0);
        ScreenToClient(top, &c0);
        if (GetWindowLongW(w, GWL_STYLE) & WS_VSCROLL) {
            SetViewportOrgEx(dc, c0.x, c0.y, NULL);
            SendMessageW(w, WM_PRINTCLIENT, (WPARAM)dc, PRF_CLIENT);
        }
    }
    c = GetWindow(w, GW_CHILD);
    if (!c) return;
    for (c = GetWindow(c, GW_HWNDLAST); c; c = GetWindow(c, GW_HWNDPREV))
        if (IsWindowVisible(c)) print_tree(c, dc, top);
}

static void save_printed(HWND w, const char *dir, const char *name)
{
    RECT r;
    HDC screen, mem;
    HBITMAP bmp;
    BITMAPINFOHEADER bi;
    char path[1024];
    void *bits;
    FILE *f;
    if (!w || !GetClientRect(w, &r) || r.right <= 0 || r.bottom <= 0) return;
    screen = GetDC(NULL);
    mem = CreateCompatibleDC(screen);
    memset(&bi, 0, sizeof bi);
    bi.biSize = sizeof bi;
    bi.biWidth = r.right;
    bi.biHeight = -r.bottom;
    bi.biPlanes = 1;
    bi.biBitCount = 32;
    bi.biCompression = BI_RGB;
    bmp = CreateDIBSection(mem, (BITMAPINFO *)&bi, DIB_RGB_COLORS, &bits, NULL, 0);
    SelectObject(mem, bmp);
    print_tree(w, mem, w);
    GdiFlush();
    snprintf(path, sizeof path, "%s\\%s.bmp", dir, name);
    f = fopen(path, "wb");
    if (f) {
        BITMAPFILEHEADER fh;
        const DWORD size = (DWORD)r.right * (DWORD)r.bottom * 4;
        memset(&fh, 0, sizeof fh);
        fh.bfType = 0x4D42;
        fh.bfOffBits = sizeof fh + sizeof bi;
        fh.bfSize = fh.bfOffBits + size;
        fwrite(&fh, sizeof fh, 1, f);
        fwrite(&bi, sizeof bi, 1, f);
        fwrite(bits, size, 1, f);
        fclose(f);
    }
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(NULL, screen);
}

/* Every visible control of a window, a line each: its class, its rectangle in
 * the window's client coordinates and its text (UTF-8), for a look at a
 * layout the screen cannot show. */
static void dump_tree(HWND w, FILE *f, HWND top, int depth)
{
    HWND c;
    for (c = GetWindow(w, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
        wchar_t cls[64], text[96];
        char ucls[128], utext[300];
        RECT r;
        if (!IsWindowVisible(c)) continue;
        GetClassNameW(c, cls, 64);
        text[0] = 0;
        GetWindowTextW(c, text, 96);
        GetWindowRect(c, &r);
        MapWindowPoints(NULL, top, (POINT *)&r, 2);
        WideCharToMultiByte(CP_UTF8, 0, cls, -1, ucls, sizeof ucls, NULL, NULL);
        WideCharToMultiByte(CP_UTF8, 0, text, -1, utext, sizeof utext, NULL, NULL);
        for (char *q = utext; *q; q++)
            if (*q == '\r' || *q == '\n' || *q == '\t') *q = ' ';
        fprintf(f, "%d\t%s\t%ld\t%ld\t%ld\t%ld\t%.60s\n", depth, ucls, r.left, r.top, r.right, r.bottom, utext);
        dump_tree(c, f, top, depth + 1);
    }
}

static void save_tree(HWND w, const char *dir, const char *name)
{
    char path[1024];
    FILE *f;
    RECT r;
    snprintf(path, sizeof path, "%s\\%s.txt", dir, name);
    if (!w || !(f = fopen(path, "w"))) return;
    GetClientRect(w, &r);
    fprintf(f, "client\t%ld\t%ld\n", r.right, r.bottom);
    dump_tree(w, f, w, 0);
    fclose(f);
}

static HWND top_window(const wchar_t *title_start)
{
    HWND w = NULL;
    while ((w = FindWindowExW(NULL, w, NULL, NULL)) != NULL) {
        wchar_t t[128];
        DWORD pid;
        GetWindowThreadProcessId(w, &pid);
        if (pid != GetCurrentProcessId() || !IsWindowVisible(w))
            continue;
        GetWindowTextW(w, t, 128);
        if (!wcsncmp(t, title_start, wcslen(title_start)))
            return w;
    }
    return NULL;
}

static void pump(int ms)
{
    const DWORD until = GetTickCount() + (DWORD)ms;
    MSG m;
    while ((int)(until - GetTickCount()) > 0) {
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        Sleep(10);
    }
}

void pmd_devgrab_run(HWND main, pmd85session *session)
{
    const char *dir = getenv("PMD85_GRAB");
    static const char *const pages[] = { "prefs-machine", "prefs-video", "prefs-audio", "prefs-input",
                                         "prefs-fujinet" };
    HWND w;
    if (!dir || !*dir)
        return;
    pump(4000);
    save_art(session, PMD85_SCENE_JOYSTICKS, dir, "art-joysticks");
    save_art(session, PMD85_SCENE_KEYBOARD, dir, "art-keyboard");
    save_bmp(main, dir, "main");
    pmd85session_set_int(session, "controllers_keyboard", 1);
    pmd_controllers_toggle(main, session);
    pump(800);
    save_bmp(top_window(L"Controllers"), dir, "controllers");
    pmd_tape_window_show(main, session);
    pump(800);
    save_bmp(top_window(L"Tape"), dir, "tape");
    pmd_prefs_show(main, session);
    pump(800);
    w = top_window(L"Preferences");
    if (w) {
        HWND tabs = FindWindowExW(w, NULL, WC_TABCONTROLW, NULL);
        for (int i = 0; i < 5; i++) {
            NMHDR nm = { tabs, 900, TCN_SELCHANGE };
            SendMessageW(tabs, TCM_SETCURSEL, (WPARAM)i, 0);
            SendMessageW(w, WM_NOTIFY, 900, (LPARAM)&nm);
            pump(400);
            save_bmp(w, dir, pages[i]);
        }
    }
    /* the debugger, each of its nine tabs */
    pmd85_debugger_show(main, session);
    pump(1000);
    w = top_window(L"PMD 85 Debugger");
    if (w) {
        HWND tabs = FindWindowExW(w, NULL, WC_TABCONTROLW, NULL);
        for (int i = 0; i < 9; i++) {
            char name[32];
            NMHDR nm = { tabs, (UINT_PTR)GetDlgCtrlID(tabs), TCN_SELCHANGE };
            SendMessageW(tabs, TCM_SETCURSEL, (WPARAM)i, 0);
            SendMessageW(w, WM_NOTIFY, nm.idFrom, (LPARAM)&nm);
            pump(500);
            snprintf(name, sizeof name, "debugger-%d", i);
            save_bmp(w, dir, name);
            snprintf(name, sizeof name, "debugger-%d-printed", i);
            save_printed(w, dir, name);
            snprintf(name, sizeof name, "debugger-%d", i);
            save_tree(w, dir, name);
            if (i == 2) {   /* the dump alone: in the whole window Wine prints it blank */
                HWND page = NULL, mv = NULL;
                while ((page = FindWindowExW(w, page, L"Pmd85DbgPage", NULL)) != NULL)
                    if (IsWindowVisible(page)) mv = FindWindowExW(page, NULL, L"Pmd85DbgMem", NULL);
                save_printed(mv, dir, "debugger-memory-view");
            }
        }
    }
    PostMessageW(main, WM_CLOSE, 0, 0);
}
