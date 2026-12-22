/*
 * The tape browser: GPMD85Emulator's tape dialog (gui/TapeDialog.cpp) as the
 * GNOME app has it (frontends/gnome/tape.c), for Win32. The tape's files in a
 * list view -- the position (where Play starts, a play mark while playing)
 * and the STOP marker beside them -- with Load, Play/Stop, Rewind,
 * previous/next file and the progress over it, and Flash load and Tape sound
 * as check boxes.
 * Double-click (or Enter) on a file moves the position there; the context
 * menu also sets the marker, deletes and moves files. The menu button has
 * Append, Save As, Eject, where playing stops and hex/dec.
 *
 * The transport's symbols and the list's marks are drawn (icons()), not
 * characters: the fonts that have the media symbols are not on every system
 * (Wine's have none).
 *
 * The deck is the emulator thread's: everything here goes through the
 * session, and the view follows the deck's published state (100 ms).
 *
 * Copyright (C) 2026 FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "tape.h"

#include <commctrl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"

enum {
    IDC_LOAD = 100, IDC_PLAY, IDC_REWIND, IDC_PREV, IDC_NEXT, IDC_FLASH, IDC_SOUND, IDC_MENU,
    IDC_LIST, IDC_EMPTY_LOAD,
    IDM_T_APPEND = 200, IDM_T_SAVE, IDM_T_EJECT, IDM_T_STOP_HEADER, IDM_T_STOP_MARKER,
    IDM_T_STOP_END, IDM_T_HEX, IDM_T_SEEK, IDM_T_MARK, IDM_T_UNMARK, IDM_T_UP, IDM_T_DOWN,
    IDM_T_DELETE, IDM_T_SELECT_ALL, IDM_T_LOAD,
};
#define IDT_TAPE 1
#define IDT_SAY  2

static HWND g_win, g_list, g_progress, g_progress_text, g_message, g_empty, g_empty_text, g_empty_load;
static HWND g_btn[8];   /* indexed by id - IDC_LOAD */
static pmd85session *g_session;
static pmd85session_tape_info g_info;
static int g_have_list, g_hex = 1, g_menu_row = -1;

static HWND btn(int id) { return g_btn[id - IDC_LOAD]; }

/* ---- the drawn symbols ----------------------------------------------------------- */

enum { ICON_PLAY, ICON_STOP, ICON_REWIND, ICON_PREV, ICON_NEXT, ICON_MENU, ICON_POSITION, ICON_BAD,
       ICON_COUNT };
static HICON g_icons[ICON_COUNT];
static HIMAGELIST g_marks;   /* the list's: position, playing, STOP, bad */
enum { MARK_POSITION, MARK_PLAYING, MARK_STOP, MARK_BAD };

/* A symbol on a 16-unit grid: polygons in fg (the bad block's triangle in
 * amber with a dark bar), drawn 4x over and averaged into the alpha, so its
 * edges are smooth at any size. */
static HICON make_icon(int kind, int size, COLORREF fg)
{
    const int k = 4, big = size * k;
    const double u = big / 16.0;
    BITMAPINFO bi;
    void *bits = NULL, *out = NULL;
    HDC dc = CreateCompatibleDC(NULL);
    HBITMAP hb, ho, mask;
    HICON icon;
    ICONINFO ii;
    int pass;

    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    bi.bmiHeader.biWidth = size;
    bi.bmiHeader.biHeight = -size;
    ho = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &out, NULL, 0);
    memset(out, 0, (size_t)size * size * 4);

    /* pass 0: the shape's coverage; pass 1 (the bad block): its bar */
    for (pass = 0; pass < (kind == ICON_BAD ? 2 : 1); pass++) {
        static const struct { int n; double pts[12]; } shapes[ICON_COUNT][3] = {
            [ICON_PLAY]     = { { 3, { 4, 2.5, 13.5, 8, 4, 13.5 } } },
            [ICON_STOP]     = { { 4, { 3.5, 3.5, 12.5, 3.5, 12.5, 12.5, 3.5, 12.5 } } },
            [ICON_REWIND]   = { { 3, { 8, 3, 8, 13, 1, 8 } }, { 3, { 15, 3, 15, 13, 8, 8 } } },
            [ICON_PREV]     = { { 4, { 2, 3, 4.5, 3, 4.5, 13, 2, 13 } }, { 3, { 14, 3, 14, 13, 5, 8 } } },
            [ICON_NEXT]     = { { 3, { 2, 3, 2, 13, 11, 8 } }, { 4, { 11.5, 3, 14, 3, 14, 13, 11.5, 13 } } },
            [ICON_MENU]     = { { 4, { 2, 3, 14, 3, 14, 5, 2, 5 } }, { 4, { 2, 7, 14, 7, 14, 9, 2, 9 } },
                                { 4, { 2, 11, 14, 11, 14, 13, 2, 13 } } },
            [ICON_POSITION] = { { 3, { 5, 4, 12, 8, 5, 12 } } },
            [ICON_BAD]      = { { 3, { 8, 1.5, 15.5, 14.5, 0.5, 14.5 } } },
        };
        static const struct { int n; double pts[8]; } bar = { 4, { 7, 5.5, 9, 5.5, 9, 13, 7, 13 } };
        uint32_t *px;
        HBITMAP prev;
        bi.bmiHeader.biWidth = big;
        bi.bmiHeader.biHeight = -big;
        hb = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
        prev = SelectObject(dc, hb);
        SelectObject(dc, GetStockObject(WHITE_BRUSH));
        SelectObject(dc, GetStockObject(NULL_PEN));
        if (pass == 0) {
            for (int sh = 0; sh < 3 && shapes[kind][sh].n; sh++) {
                POINT p[6];
                for (int i = 0; i < shapes[kind][sh].n; i++) {
                    p[i].x = (LONG)(shapes[kind][sh].pts[2 * i] * u + 0.5);
                    p[i].y = (LONG)(shapes[kind][sh].pts[2 * i + 1] * u + 0.5);
                }
                Polygon(dc, p, shapes[kind][sh].n);
            }
        } else {
            POINT p[4];
            for (int i = 0; i < 4; i++) {
                p[i].x = (LONG)(bar.pts[2 * i] * u + 0.5);
                p[i].y = (LONG)(bar.pts[2 * i + 1] * u + 0.5);
            }
            Polygon(dc, p, 4);
        }
        GdiFlush();
        px = bits;
        for (int y = 0; y < size; y++)
            for (int x = 0; x < size; x++) {
                int cover = 0;
                for (int dy = 0; dy < k; dy++)
                    for (int dx = 0; dx < k; dx++)
                        cover += (px[(y * k + dy) * big + x * k + dx] & 0xFF) != 0;
                if (cover) {
                    uint32_t *o = (uint32_t *)out + y * size + x;
                    const COLORREF c = kind == ICON_BAD ? (pass ? RGB(0x30, 0x30, 0x30) : RGB(0xE5, 0xA5, 0x0A)) : fg;
                    const unsigned a = (unsigned)(cover * 255 / (k * k));
                    if (pass == 0 || a > (*o >> 24) / 2)   /* the bar over the triangle */
                        *o = (pass ? 0xFF000000u : (uint32_t)a << 24) | (uint32_t)GetRValue(c) << 16 |
                             (uint32_t)GetGValue(c) << 8 | GetBValue(c);
                }
            }
        SelectObject(dc, prev);
        DeleteObject(hb);
    }
    mask = CreateBitmap(size, size, 1, 1, NULL);
    memset(&ii, 0, sizeof ii);
    ii.fIcon = TRUE;
    ii.hbmColor = ho;
    ii.hbmMask = mask;
    icon = CreateIconIndirect(&ii);
    DeleteObject(ho);
    DeleteObject(mask);
    DeleteDC(dc);
    return icon;
}

static void icons(void)
{
    const int size = S(16);
    const COLORREF fg = GetSysColor(COLOR_BTNTEXT);
    if (g_icons[0])
        return;
    for (int i = 0; i < ICON_COUNT; i++)
        g_icons[i] = make_icon(i, size, i == ICON_POSITION || i == ICON_PLAY ? RGB(0x55, 0x79, 0x92) : fg);
    g_marks = ImageList_Create(size, size, ILC_COLOR32, 4, 0);
    ImageList_AddIcon(g_marks, g_icons[ICON_POSITION]);
    ImageList_AddIcon(g_marks, g_icons[ICON_PLAY]);
    ImageList_AddIcon(g_marks, make_icon(ICON_STOP, size, RGB(0xC0, 0x1C, 0x28)));
    ImageList_AddIcon(g_marks, g_icons[ICON_BAD]);
    /* the buttons' Play in the button text's colour, not the list's blue */
    DestroyIcon(g_icons[ICON_PLAY]);
    g_icons[ICON_PLAY] = make_icon(ICON_PLAY, size, fg);
}

static void set_image(int row, int col, int image)
{
    LVITEMW it;
    memset(&it, 0, sizeof it);
    it.mask = LVIF_IMAGE;
    it.iItem = row;
    it.iSubItem = col;
    it.iImage = image;
    SendMessageW(g_list, LVM_SETITEMW, 0, (LPARAM)&it);
}

static void say(const char *text)
{
    SetWindowTextW(g_message, pmd_w(text));
    ShowWindow(g_message, SW_SHOW);
    SetTimer(g_win, IDT_SAY, 3000, NULL);
}

static void refresh(void);

static void result(int rc)
{
    if (rc != 0)
        say(pmd85session_last_error(g_session));
    refresh();
}

static void fmt(char *dst, size_t sz, int v, int start)
{
    if (start && v < 0)
        dst[0] = 0;
    else if (g_hex)
        snprintf(dst, sz, "%04X", v);
    else
        snprintf(dst, sz, "%d", v);
}

static int nrows(void) { return (int)SendMessageW(g_list, LVM_GETITEMCOUNT, 0, 0); }

/* the selected rows, ascending; *n of them (free it) */
static int *selected_rows(int *n)
{
    const int count = (int)SendMessageW(g_list, LVM_GETSELECTEDCOUNT, 0, 0);
    int *rows = malloc(sizeof(int) * (size_t)(count > 0 ? count : 1)), k = 0, i = -1;
    while (rows && k < count && (i = (int)SendMessageW(g_list, LVM_GETNEXTITEM, (WPARAM)i, LVNI_SELECTED)) >= 0)
        rows[k++] = i;
    *n = k;
    return rows;
}

static void set_selected(int row, int on)
{
    LVITEMW it;
    memset(&it, 0, sizeof it);
    it.stateMask = LVIS_SELECTED | (on ? LVIS_FOCUSED : 0);
    it.state = on ? (LVIS_SELECTED | LVIS_FOCUSED) : 0;
    SendMessageW(g_list, LVM_SETITEMSTATE, (WPARAM)row, (LPARAM)&it);
}

static void select_range(int first, int last)
{
    set_selected(-1, 0);
    if (first < 0 || last < first || last >= nrows())
        return;
    for (int i = first; i <= last; i++)
        set_selected(i, 1);
    SendMessageW(g_list, LVM_ENSUREVISIBLE, (WPARAM)first, FALSE);
}

/* the row the position/marker items are for */
static int target_row(void)
{
    int n, r;
    int *sel;
    if (g_menu_row >= 0 && g_menu_row < nrows())
        return g_menu_row;
    r = (int)SendMessageW(g_list, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_FOCUSED | LVNI_SELECTED);
    if (r >= 0)
        return r;
    sel = selected_rows(&n);
    r = n > 0 ? sel[0] : -1;
    free(sel);
    return r;
}

static void set_cell(int row, int col, const char *text)
{
    LVITEMW it;
    memset(&it, 0, sizeof it);
    it.iSubItem = col;
    it.pszText = (LPWSTR)pmd_w(text);
    SendMessageW(g_list, LVM_SETITEMTEXTW, (WPARAM)row, (LPARAM)&it);
}

/* The rows anew from the deck's list; the selection stays when the list
 * kept its length (an edit that moved blocks re-selects them itself). */
static void rebuild(void)
{
    int n = pmd85session_tape_blocks(g_session, NULL, 0, NULL), sel_n = 0;
    pmd85session_tape_block *b = calloc((size_t)(n > 0 ? n : 1), sizeof *b);
    int *sel = selected_rows(&sel_n);
    const int old = nrows();
    if (!b) {
        free(sel);
        return;
    }
    n = pmd85session_tape_blocks(g_session, b, n, NULL);
    SendMessageW(g_list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(g_list, LVM_DELETEALLITEMS, 0, 0);
    for (int i = 0; i < n; i++) {
        LVITEMW it;
        char s[16];
        memset(&it, 0, sizeof it);
        it.mask = LVIF_TEXT | LVIF_IMAGE | LVIF_PARAM;
        it.iItem = i;
        it.pszText = L"";
        it.iImage = I_IMAGENONE;
        it.lParam = -1;   /* the mark shown (refresh) */
        SendMessageW(g_list, LVM_INSERTITEMW, 0, (LPARAM)&it);
        set_cell(i, 1, b[i].name);
        fmt(s, sizeof s, b[i].start, 1);
        set_cell(i, 2, s);
        fmt(s, sizeof s, b[i].length, 0);
        set_cell(i, 3, s);
        set_image(i, 4, b[i].bad ? MARK_BAD : I_IMAGENONE);
    }
    if (n == old)
        for (int i = 0; i < sel_n; i++)
            set_selected(sel[i], 1);
    SendMessageW(g_list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_list, NULL, TRUE);
    free(sel);
    free(b);
    g_have_list = 1;
}

static void sync_options(void)
{
    SendMessageW(btn(IDC_FLASH), BM_SETCHECK,
                 pmd85session_get_int(g_session, "tape_flash", 1) ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(btn(IDC_SOUND), BM_SETCHECK,
                 pmd85session_get_int(g_session, "tape_sound", 0) ? BST_CHECKED : BST_UNCHECKED, 0);
}

static void update_buttons(void)
{
    const int have = g_info.blocks > 0;
    EnableWindow(btn(IDC_PLAY), have);
    EnableWindow(btn(IDC_REWIND), have);
    EnableWindow(btn(IDC_PREV), pmd_app_tape_file(-1) >= 0);
    EnableWindow(btn(IDC_NEXT), pmd_app_tape_file(1) >= 0);
}

static void refresh(void)
{
    pmd85session_tape_info t;
    char title[400], text[160];
    const char *name;

    pmd85session_tape_get_info(g_session, &t);
    if (!g_have_list || t.list_serial != g_info.list_serial)
        rebuild();
    g_info = t;

    for (int i = 0; i < nrows(); i++) {
        const int mark = i == t.current ? (t.playing ? MARK_PLAYING : MARK_POSITION)
                         : i == t.marker ? MARK_STOP : I_IMAGENONE;
        LVITEMW it;
        memset(&it, 0, sizeof it);
        it.mask = LVIF_PARAM;
        it.iItem = i;
        SendMessageW(g_list, LVM_GETITEMW, 0, (LPARAM)&it);
        if (it.lParam != mark) {
            it.mask = LVIF_PARAM | LVIF_IMAGE;
            it.lParam = mark;
            it.iImage = mark;
            SendMessageW(g_list, LVM_SETITEMW, 0, (LPARAM)&it);
        }
    }
    ShowWindow(g_list, t.blocks > 0 ? SW_SHOW : SW_HIDE);
    ShowWindow(g_empty, t.blocks > 0 ? SW_HIDE : SW_SHOW);

    name = pmd_base(t.path);
    snprintf(title, sizeof title, "Tape \xe2\x80\x94 %s%s",
             t.blocks == 0 ? "No tape" : *name ? name : "New tape",
             t.recorded ? " \xe2\x80\xa2 not saved" : "");
    SetWindowTextW(g_win, pmd_w(title));

    if ((GetWindowLongPtrW(btn(IDC_PLAY), GWLP_USERDATA) != 0) != (t.playing != 0)) {
        SetWindowLongPtrW(btn(IDC_PLAY), GWLP_USERDATA, t.playing != 0);
        SetWindowTextW(btn(IDC_PLAY), t.playing ? L"Stop" : L"Play");
        SendMessageW(btn(IDC_PLAY), BM_SETIMAGE, IMAGE_ICON,
                     (LPARAM)g_icons[t.playing ? ICON_STOP : ICON_PLAY]);
    }
    if (t.playing && t.progress_max > 0) {
        SendMessageW(g_progress, PBM_SETPOS, (WPARAM)(1000LL * t.progress / t.progress_max), 0);
        if (g_hex)
            snprintf(text, sizeof text, "%s  %04X / %04X", t.block, t.progress, t.progress_max);
        else
            snprintf(text, sizeof text, "%s  %d / %d", t.block, t.progress, t.progress_max);
    } else {
        SendMessageW(g_progress, PBM_SETPOS, 0, 0);
        if (t.blocks > 0)
            snprintf(text, sizeof text, "%s  (%d of %d)", t.block, t.current + 1, t.blocks);
        else
            text[0] = 0;
    }
    {
        wchar_t cur[200];
        GetWindowTextW(g_progress_text, cur, 200);
        if (wcscmp(cur, pmd_w(text)) != 0)
            SetWindowTextW(g_progress_text, pmd_w(text));
    }
    sync_options();
    update_buttons();
}

/* ---- edits ---------------------------------------------------------------------- */

static void delete_rows(void)
{
    int n, rc;
    int *sel = selected_rows(&n);
    const int row = target_row();
    if (!sel) return;
    rc = pmd85session_tape_delete(g_session, row, sel, n);
    set_selected(-1, 0);
    result(rc);
    if (rc == 0) {
        const int at = n > 0 ? sel[0] : row, rows = nrows();
        if (rows > 0)
            select_range(at < rows ? at : rows - 1, at < rows ? at : rows - 1);
    }
    free(sel);
}

static void move_rows(int up)
{
    int n, rc, first, last;
    int *sel = selected_rows(&n);
    const int row = target_row();
    if (!sel) return;
    first = n > 0 ? sel[0] : row;
    last = n > 0 ? sel[n - 1] : row;
    rc = pmd85session_tape_move(g_session, up, row, sel, n);
    result(rc);
    if (rc == 0) {
        const int d = up ? -1 : 1;
        select_range(first + d, last + d);
        g_menu_row = -1;
    }
    free(sel);
}

static void set_hex(int hex)
{
    g_hex = hex;
    pmd85session_set_int(g_session, "tape_hex", hex);
    g_have_list = 0;
    refresh();
}

static void option(int flash, int on)
{
    int f = pmd85session_get_int(g_session, "tape_flash", 1);
    int s = pmd85session_get_int(g_session, "tape_sound", 0);
    if (flash) f = on; else s = on;
    pmd85session_set_tape_options(g_session, f, s);
}

/* What can be done to the rows now, for both menus and the keys. */
static void row_state(int *idle, int *row, int *first, int *last, int *run, int *nsel)
{
    int n;
    int *sel = selected_rows(&n);
    *idle = g_info.blocks > 0 && !g_info.playing;
    *row = target_row();
    *first = n > 0 && sel ? sel[0] : *row;
    *last = n > 0 && sel ? sel[n - 1] : *row;
    *run = n == 0 || *last - *first + 1 == n;
    *nsel = n;
    free(sel);
}

static void context_menu(int x, int y)
{
    HMENU m = CreatePopupMenu();
    int idle, row, first, last, run, n;
    row_state(&idle, &row, &first, &last, &run, &n);
#define ITEM(id, text, on) AppendMenuW(m, MF_STRING | ((on) ? 0 : MF_GRAYED), id, text)
    ITEM(IDM_T_SEEK, L"Set Tape Position\tEnter", idle && row >= 0 && row != g_info.current);
    ITEM(IDM_T_MARK, L"Set STOP Marker", idle && row > g_info.current && row != g_info.marker);
    ITEM(IDM_T_UNMARK, L"Clear STOP Marker", idle && g_info.marker >= 0);
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    ITEM(IDM_T_UP, L"Move Up\tAlt+Up", idle && run && first > 0);
    ITEM(IDM_T_DOWN, L"Move Down\tAlt+Down", idle && run && last >= 0 && last < g_info.blocks - 1);
    ITEM(IDM_T_DELETE, L"Delete\tDel", idle && (n > 0 || row >= 0));
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    ITEM(IDM_T_SELECT_ALL, L"Select All\tCtrl+A", g_info.blocks > 0);
#undef ITEM
    TrackPopupMenu(m, TPM_RIGHTBUTTON, x, y, 0, g_win, NULL);
    DestroyMenu(m);
}

static void header_menu(void)
{
    HMENU m = CreatePopupMenu(), stop = CreatePopupMenu();
    const int mode = pmd85session_tape_autostop(g_session);
    const int have = g_info.blocks > 0;
    RECT r;
    AppendMenuW(m, MF_STRING, IDM_T_LOAD, L"Load Tape\u2026\tCtrl+O");
    AppendMenuW(m, MF_STRING, IDM_T_APPEND, L"Append Tape\u2026");
    AppendMenuW(m, MF_STRING | (have ? 0 : MF_GRAYED), IDM_T_SAVE, L"Save Tape As\u2026\tCtrl+S");
    AppendMenuW(m, MF_STRING | (have ? 0 : MF_GRAYED), IDM_T_EJECT, L"Eject");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(stop, MF_STRING, IDM_T_STOP_HEADER, L"At the Next File");
    AppendMenuW(stop, MF_STRING, IDM_T_STOP_MARKER, L"At the STOP Marker");
    AppendMenuW(stop, MF_STRING, IDM_T_STOP_END, L"At the Tape's End");
    CheckMenuRadioItem(stop, IDM_T_STOP_HEADER, IDM_T_STOP_END,
                       mode == PMD85SESSION_TAPE_STOP_MARKER ? IDM_T_STOP_MARKER
                       : mode == PMD85SESSION_TAPE_STOP_END ? IDM_T_STOP_END : IDM_T_STOP_HEADER,
                       MF_BYCOMMAND);
    AppendMenuW(m, MF_POPUP, (UINT_PTR)stop, L"Playing Stops");
    AppendMenuW(m, MF_STRING | (g_hex ? MF_CHECKED : 0), IDM_T_HEX, L"Hexadecimal Numbers");
    GetWindowRect(btn(IDC_MENU), &r);
    TrackPopupMenu(m, TPM_RIGHTALIGN, r.right, r.bottom, 0, g_win, NULL);
    DestroyMenu(m);
}

static void do_command(int id)
{
    int idle, row, first, last, run, n;
    switch (id) {
    case IDC_LOAD: case IDC_EMPTY_LOAD: case IDM_T_LOAD:
        pmd_app_tape_open(g_win, 0);
        break;
    case IDM_T_APPEND: pmd_app_tape_open(g_win, 1); break;
    case IDM_T_SAVE:
        if (g_info.blocks > 0) pmd_app_tape_save(g_win);
        break;
    case IDM_T_EJECT:  pmd_app_tape_eject(g_win); break;
    case IDC_PLAY:
        result(g_info.playing ? pmd85session_tape_stop(g_session) : pmd85session_tape_play(g_session));
        return;
    case IDC_REWIND:   result(pmd85session_tape_rewind(g_session)); return;
    case IDC_PREV:     result(pmd_app_tape_step(-1)); return;
    case IDC_NEXT:     result(pmd_app_tape_step(1)); return;
    case IDC_FLASH:
        option(1, SendMessageW(btn(IDC_FLASH), BM_GETCHECK, 0, 0) == BST_CHECKED);
        break;
    case IDC_SOUND:
        option(0, SendMessageW(btn(IDC_SOUND), BM_GETCHECK, 0, 0) == BST_CHECKED);
        break;
    case IDC_MENU:     header_menu(); return;
    case IDM_T_STOP_HEADER: pmd85session_set_tape_autostop(g_session, PMD85SESSION_TAPE_STOP_HEADER); break;
    case IDM_T_STOP_MARKER: pmd85session_set_tape_autostop(g_session, PMD85SESSION_TAPE_STOP_MARKER); break;
    case IDM_T_STOP_END:    pmd85session_set_tape_autostop(g_session, PMD85SESSION_TAPE_STOP_END); break;
    case IDM_T_HEX:    set_hex(!g_hex); return;
    case IDM_T_SEEK:
        row_state(&idle, &row, &first, &last, &run, &n);
        if (row >= 0) {
            if (g_info.playing)
                pmd85session_tape_stop(g_session);
            result(pmd85session_tape_seek(g_session, row));
        }
        return;
    case IDM_T_MARK:   result(pmd85session_tape_mark(g_session, target_row())); return;
    case IDM_T_UNMARK: result(pmd85session_tape_mark(g_session, -1)); return;
    case IDM_T_UP:
    case IDM_T_DOWN:
        row_state(&idle, &row, &first, &last, &run, &n);
        if (idle && run && (id == IDM_T_UP ? first > 0 : last >= 0 && last < g_info.blocks - 1))
            move_rows(id == IDM_T_UP);
        return;
    case IDM_T_DELETE:
        row_state(&idle, &row, &first, &last, &run, &n);
        if (idle && (n > 0 || row >= 0))
            delete_rows();
        return;
    case IDM_T_SELECT_ALL:
        for (int i = 0; i < nrows(); i++)
            set_selected(i, 1);
        return;
    }
    refresh();
}

/* ---- layout ------------------------------------------------------------------- */

static void layout(int w, int h)
{
    const int m = S(8), bh = S(28), y = m;
    int x = m;
    const int msg_h = IsWindowVisible(g_message) ? S(22) : 0;
    const struct { int id, w; } row[] = {
        { IDC_LOAD, S(64) }, { IDC_PLAY, S(78) }, { IDC_REWIND, S(34) }, { IDC_PREV, S(34) },
        { IDC_NEXT, S(34) },
    };
    for (size_t i = 0; i < sizeof row / sizeof row[0]; i++) {
        MoveWindow(btn(row[i].id), x, y, row[i].w, bh, TRUE);
        x += row[i].w + (i == 0 ? S(10) : S(2));
    }
    x += S(8);
    {
        const int right = w - m - S(34) - S(6) - S(62) - S(6) - S(62) - S(8);
        MoveWindow(g_progress, x, y + S(2), right - x > S(40) ? right - x : S(40), S(10), TRUE);
        MoveWindow(g_progress_text, x, y + S(13), right - x > S(40) ? right - x : S(40), S(16), TRUE);
        x = right + S(8);
    }
    MoveWindow(btn(IDC_FLASH), x, y, S(62), bh, TRUE);
    MoveWindow(btn(IDC_SOUND), x + S(68), y, S(62), bh, TRUE);
    MoveWindow(btn(IDC_MENU), w - m - S(34), y, S(34), bh, TRUE);
    MoveWindow(g_list, 0, y + bh + m, w, h - (y + bh + m) - msg_h, TRUE);
    MoveWindow(g_empty, 0, y + bh + m, w, h - (y + bh + m) - msg_h, TRUE);
    MoveWindow(g_message, m, h - msg_h, w - 2 * m, msg_h, TRUE);
    {   /* the empty page: its text and button centred */
        RECT r;
        const int ew = w, eh = h - (y + bh + m) - msg_h;
        GetClientRect(g_empty, &r);
        MoveWindow(g_empty_text, S(16), eh / 2 - S(50), ew - S(32), S(60), TRUE);
        MoveWindow(g_empty_load, ew / 2 - S(60), eh / 2 + S(16), S(120), S(30), TRUE);
    }
}

static LRESULT CALLBACK empty_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_COMMAND) {
        do_command(LOWORD(wp));
        return 0;
    }
    if (msg == WM_CTLCOLORSTATIC) {
        SetBkMode((HDC)wp, TRANSPARENT);
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static LRESULT CALLBACK tape_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_SIZE:
        layout(LOWORD(lp), HIWORD(lp));
        return 0;
    case WM_TIMER:
        if (wp == IDT_SAY) {
            KillTimer(hwnd, IDT_SAY);
            ShowWindow(g_message, SW_HIDE);
            {
                RECT r;
                GetClientRect(hwnd, &r);
                layout(r.right, r.bottom);
            }
        } else {
            refresh();
        }
        return 0;
    case WM_COMMAND:
        do_command(LOWORD(wp));
        return 0;
    case WM_NOTIFY: {
        const NMHDR *nm = (const NMHDR *)lp;
        if (nm->hwndFrom == g_list) {
            if (nm->code == NM_DBLCLK) {
                const NMITEMACTIVATE *ia = (const NMITEMACTIVATE *)lp;
                if (ia->iItem >= 0) {
                    if (g_info.playing)
                        pmd85session_tape_stop(g_session);
                    result(pmd85session_tape_seek(g_session, ia->iItem));
                }
            } else if (nm->code == NM_RCLICK) {
                const NMITEMACTIVATE *ia = (const NMITEMACTIVATE *)lp;
                POINT pt = ia->ptAction;
                if (ia->iItem >= 0) {
                    const int sel = (int)SendMessageW(g_list, LVM_GETITEMSTATE, (WPARAM)ia->iItem, LVIS_SELECTED);
                    if (!sel) {
                        set_selected(-1, 0);
                        set_selected(ia->iItem, 1);
                    }
                    g_menu_row = ia->iItem;
                    ClientToScreen(g_list, &pt);
                    context_menu(pt.x, pt.y);
                    g_menu_row = -1;
                }
            }
        }
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, IDT_TAPE);
        KillTimer(hwnd, IDT_SAY);
        g_win = NULL;
        g_have_list = 0;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int pmd_tape_pretranslate(MSG *msg)
{
    const int ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const int alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    int cmd = 0;
    if (!g_win || (msg->message != WM_KEYDOWN && msg->message != WM_SYSKEYDOWN) ||
        (msg->hwnd != g_win && !IsChild(g_win, msg->hwnd)))
        return 0;
    switch (msg->wParam) {
    case VK_ESCAPE: DestroyWindow(g_win); return 1;
    case VK_DELETE: cmd = IDM_T_DELETE; break;
    case VK_RETURN: if (msg->hwnd == g_list) cmd = IDM_T_SEEK; break;
    case VK_UP:     if (alt) cmd = IDM_T_UP; break;
    case VK_DOWN:   if (alt) cmd = IDM_T_DOWN; break;
    case 'O':       if (ctrl) cmd = IDM_T_LOAD; break;
    case 'S':       if (ctrl) cmd = IDM_T_SAVE; break;
    case 'A':       if (ctrl) cmd = IDM_T_SELECT_ALL; break;
    }
    if (!cmd)
        return 0;
    do_command(cmd);
    return 1;
}

static HWND button(const wchar_t *text, int id, DWORD style, const wchar_t *tip, HWND tips)
{
    HWND b = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | style, 0, 0, 1, 1,
                             g_win, (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
    TOOLINFOW ti;
    memset(&ti, 0, sizeof ti);
    ti.cbSize = sizeof ti;
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = g_win;
    ti.uId = (UINT_PTR)b;
    ti.lpszText = (LPWSTR)tip;
    SendMessageW(tips, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    g_btn[id - IDC_LOAD] = b;
    return b;
}

void pmd_tape_window_show(HWND owner, pmd85session *session)
{
    static int registered;
    HINSTANCE inst = GetModuleHandleW(NULL);
    HWND tips;
    if (g_win) {
        ShowWindow(g_win, SW_SHOWNORMAL);
        SetForegroundWindow(g_win);
        return;
    }
    if (!registered) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof wc);
        wc.lpfnWndProc = tape_proc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(101));
        wc.lpszClassName = L"Pmd85TapeWindow";
        RegisterClassW(&wc);
        wc.lpfnWndProc = empty_proc;
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.hIcon = NULL;
        wc.lpszClassName = L"Pmd85TapeEmpty";
        RegisterClassW(&wc);
        registered = 1;
    }
    g_session = session;
    g_hex = pmd85session_get_int(session, "tape_hex", 1) != 0;   /* as the monitor */
    g_have_list = 0;
    g_menu_row = -1;
    g_win = CreateWindowExW(0, L"Pmd85TapeWindow", L"Tape", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                            CW_USEDEFAULT, CW_USEDEFAULT, S(560), S(560), owner, NULL, inst, NULL);
    tips = CreateWindowExW(0, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_ALWAYSTIP, 0, 0, 0, 0, g_win, NULL, inst, NULL);

    button(L"Load\u2026", IDC_LOAD, BS_PUSHBUTTON, L"Load Tape\u2026 (Ctrl+O)", tips);
    icons();
    button(L"Play", IDC_PLAY, BS_PUSHBUTTON, L"Play / Stop", tips);
    button(L"", IDC_REWIND, BS_PUSHBUTTON | BS_ICON, L"Rewind to the first file", tips);
    button(L"", IDC_PREV, BS_PUSHBUTTON | BS_ICON, L"Previous file (data blocks passed over)", tips);
    button(L"", IDC_NEXT, BS_PUSHBUTTON | BS_ICON, L"Next file (data blocks passed over)", tips);
    button(L"Flash", IDC_FLASH, BS_AUTOCHECKBOX,
           L"Flash load: a file's body goes into memory at once (its header still plays in real time)", tips);
    button(L"Sound", IDC_SOUND, BS_AUTOCHECKBOX, L"Tape sound: the tape's signal on the speaker while it plays",
           tips);
    button(L"", IDC_MENU, BS_PUSHBUTTON | BS_ICON, L"Append, Save As, Eject, where playing stops, hex", tips);
    SendMessageW(btn(IDC_PLAY), BM_SETIMAGE, IMAGE_ICON, (LPARAM)g_icons[ICON_PLAY]);
    SendMessageW(btn(IDC_REWIND), BM_SETIMAGE, IMAGE_ICON, (LPARAM)g_icons[ICON_REWIND]);
    SendMessageW(btn(IDC_PREV), BM_SETIMAGE, IMAGE_ICON, (LPARAM)g_icons[ICON_PREV]);
    SendMessageW(btn(IDC_NEXT), BM_SETIMAGE, IMAGE_ICON, (LPARAM)g_icons[ICON_NEXT]);
    SendMessageW(btn(IDC_MENU), BM_SETIMAGE, IMAGE_ICON, (LPARAM)g_icons[ICON_MENU]);
    g_progress = CreateWindowExW(0, PROGRESS_CLASSW, NULL, WS_CHILD | WS_VISIBLE, 0, 0, 1, 1, g_win, NULL, inst,
                                 NULL);
    SendMessageW(g_progress, PBM_SETRANGE32, 0, 1000);
    g_progress_text = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX |
                                      SS_ENDELLIPSIS, 0, 0, 1, 1, g_win, NULL, inst, NULL);

    g_list = CreateWindowExW(0, WC_LISTVIEWW, NULL,
                             WS_CHILD | WS_TABSTOP | LVS_REPORT | LVS_SHOWSELALWAYS, 0, 0, 1, 1, g_win,
                             (HMENU)(INT_PTR)IDC_LIST, inst, NULL);
    SendMessageW(g_list, LVM_SETEXTENDEDLISTVIEWSTYLE, 0,
                 LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_SUBITEMIMAGES);
    SendMessageW(g_list, LVM_SETIMAGELIST, LVSIL_SMALL, (LPARAM)g_marks);
    {
        static const struct { const wchar_t *title; int w, fmt; } cols[] = {
            { L"", 26, LVCFMT_CENTER }, { L"File", 220, LVCFMT_LEFT }, { L"Start", 70, LVCFMT_RIGHT },
            { L"Length", 70, LVCFMT_RIGHT }, { L"", 28, LVCFMT_CENTER },
        };
        for (int i = 0; i < 5; i++) {
            LVCOLUMNW c;
            memset(&c, 0, sizeof c);
            c.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT | LVCF_SUBITEM;
            c.pszText = (LPWSTR)cols[i].title;
            c.cx = S(cols[i].w);
            c.fmt = cols[i].fmt;
            c.iSubItem = i;
            SendMessageW(g_list, LVM_INSERTCOLUMNW, (WPARAM)i, (LPARAM)&c);
        }
    }
    g_empty = CreateWindowExW(0, L"Pmd85TapeEmpty", NULL, WS_CHILD, 0, 0, 1, 1, g_win, NULL, inst, NULL);
    g_empty_text = CreateWindowExW(0, L"STATIC",
                                   L"No Tape\n\nLoad a .ptp or .pmd tape, or save to tape on the PMD (MGSV) to record one.",
                                   WS_CHILD | WS_VISIBLE | SS_CENTER | SS_NOPREFIX, 0, 0, 1, 1, g_empty, NULL,
                                   inst, NULL);
    g_empty_load = CreateWindowExW(0, L"BUTTON", L"Load Tape\u2026", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0,
                                   1, 1, g_empty, (HMENU)(INT_PTR)IDC_EMPTY_LOAD, inst, NULL);
    g_message = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS, 0, 0, 1, 1,
                                g_win, NULL, inst, NULL);
    pmd_set_font(g_win, pmd_ui_font());
    pmd_set_font(g_empty, pmd_ui_font());
    {
        RECT r;
        GetClientRect(g_win, &r);
        layout(r.right, r.bottom);
    }
    refresh();
    SetTimer(g_win, IDT_TAPE, 100, NULL);
    ShowWindow(g_win, SW_SHOW);
}
