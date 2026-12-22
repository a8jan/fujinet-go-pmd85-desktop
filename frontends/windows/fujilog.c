/*
 * The FujiNet console log: the runtime's captured output, appended to as
 * FujiNet writes (the Atari 800 app's scheme, as the GNOME app's fujilog.c).
 * The text is never replaced, so the reader's scroll position and selection
 * stay where they are, and only a reader already at the bottom follows new
 * text. A restart of FujiNet (a new log) clears it. Checked ten times a
 * second while the window is open.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "fujilog.h"

#include <stdlib.h>
#include <string.h>

#include "app.h"

#define IDT_LOG 1
/* a long session keeps the last LOG_KEEP characters, whole lines */
#define LOG_KEEP (256 * 1024)

static HWND g_win, g_edit;
static pmd85session *g_session;
static pmd85_log_cursor g_cursor;
static int g_placeholder;
static HFONT g_mono;

/* LF to CRLF, as the edit control wants */
static wchar_t *crlf(const char *utf8)
{
    const wchar_t *w = pmd_w(utf8);
    size_t n = 0, i, j = 0;
    wchar_t *out;
    for (i = 0; w[i]; i++)
        n += w[i] == L'\n' ? 2 : 1;
    out = malloc((n + 1) * sizeof *out);
    if (!out) return NULL;
    for (i = 0; w[i]; i++) {
        if (w[i] == L'\n' && (i == 0 || w[i - 1] != L'\r'))
            out[j++] = L'\r';
        out[j++] = w[i];
    }
    out[j] = 0;
    return out;
}

static int at_bottom(void)
{
    SCROLLINFO si = { sizeof si, SIF_ALL, 0, 0, 0, 0, 0 };
    if (!GetScrollInfo(g_edit, SB_VERT, &si) || si.nMax <= 0)
        return 1;
    return si.nPos + (int)si.nPage >= si.nMax - 1;
}

static void refresh(void)
{
    /* pmd_w's buffers hold 2048 characters: read in pieces that fit */
    static char buf[1800];
    for (int rounds = 0; rounds < 64; rounds++) {
        int reset = 0, follow;
        const int n = pmd85session_fujinet_read_log(g_session, &g_cursor, buf, sizeof buf, &reset);
        wchar_t *text;
        DWORD s0, s1;
        int len;
        if (n <= 0 && !reset)
            break;
        follow = at_bottom();
        if (reset || g_placeholder) {
            SetWindowTextW(g_edit, L"");
            g_placeholder = 0;
            follow = 1;
        }
        text = crlf(buf);
        if (!text)
            break;
        SendMessageW(g_edit, EM_GETSEL, (WPARAM)&s0, (LPARAM)&s1);
        len = GetWindowTextLengthW(g_edit);
        if (len > LOG_KEEP) {   /* trim the oldest quarter, whole lines */
            int cut = (int)SendMessageW(g_edit, EM_LINEFROMCHAR, (WPARAM)(len - LOG_KEEP * 3 / 4), 0);
            int at = (int)SendMessageW(g_edit, EM_LINEINDEX, (WPARAM)(cut + 1), 0);
            SendMessageW(g_edit, EM_SETSEL, 0, (LPARAM)at);
            SendMessageW(g_edit, EM_REPLACESEL, FALSE, (LPARAM)L"");
            len = GetWindowTextLengthW(g_edit);
            s0 = s1 = (DWORD)len;
        }
        SendMessageW(g_edit, EM_SETSEL, (WPARAM)len, (LPARAM)len);
        SendMessageW(g_edit, EM_REPLACESEL, FALSE, (LPARAM)text);
        free(text);
        if (follow) {
            len = GetWindowTextLengthW(g_edit);
            SendMessageW(g_edit, EM_SETSEL, (WPARAM)len, (LPARAM)len);
            SendMessageW(g_edit, EM_SCROLLCARET, 0, 0);
        } else {
            SendMessageW(g_edit, EM_SETSEL, s0, s1);
        }
        if (n < (int)sizeof buf - 1)
            break;
    }
}

static LRESULT CALLBACK log_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_SIZE:
        MoveWindow(g_edit, 0, 0, LOWORD(lp), HIWORD(lp), TRUE);
        return 0;
    case WM_TIMER:
        refresh();
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) {
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    case WM_DESTROY:
        KillTimer(hwnd, IDT_LOG);
        g_win = g_edit = NULL;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void pmd_fujinet_log_show(HWND owner, pmd85session *session)
{
    static int registered;
    HINSTANCE inst = GetModuleHandleW(NULL);
    if (g_win) {
        ShowWindow(g_win, SW_SHOWNORMAL);
        SetForegroundWindow(g_win);
        return;
    }
    if (!registered) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof wc);
        wc.lpfnWndProc = log_proc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
        wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(101));
        wc.lpszClassName = L"Pmd85LogWindow";
        RegisterClassW(&wc);
        registered = 1;
    }
    if (!g_mono)
        g_mono = CreateFontW(-S(13), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY,
                             FIXED_PITCH | FF_MODERN, L"Consolas");
    g_session = session;
    memset(&g_cursor, 0, sizeof g_cursor);
    g_win = CreateWindowExW(0, L"Pmd85LogWindow", L"FujiNet Console Log", WS_OVERLAPPEDWINDOW,
                            CW_USEDEFAULT, CW_USEDEFAULT, S(820), S(560), owner, NULL, inst, NULL);
    g_edit = CreateWindowExW(0, L"EDIT", L"(no FujiNet output yet)",
                             WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                             0, 0, 0, 0, g_win, NULL, inst, NULL);
    SendMessageW(g_edit, EM_SETLIMITTEXT, 0, 0);
    SendMessageW(g_edit, WM_SETFONT, (WPARAM)g_mono, TRUE);
    g_placeholder = 1;
    {
        RECT rc;
        GetClientRect(g_win, &rc);
        MoveWindow(g_edit, 0, 0, rc.right, rc.bottom, TRUE);
    }
    refresh();
    SetTimer(g_win, IDT_LOG, 100, NULL);
    ShowWindow(g_win, SW_SHOW);
}
