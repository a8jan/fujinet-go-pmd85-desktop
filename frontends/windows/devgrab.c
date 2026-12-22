/*
 * PMD85_GRAB=<folder>: a look at every window without anyone at the screen
 * (development, CI). A few seconds after start the main window, the
 * Controllers window (with its keyboard), the Tape window and each page of
 * Preferences are opened, brought to the front and saved there as .bmp from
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
    PostMessageW(main, WM_CLOSE, 0, 0);
}
