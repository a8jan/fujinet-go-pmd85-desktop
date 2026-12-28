/*
 * Debugger window (Win32) over the session's 8080 debugger engine,
 * core/include/pmd85debug.h. The GNOME window's tabs and behaviour
 * (frontends/gnome/debugger/dbg_window.c) built the way
 * fujinet-go-coco-desktop's Win32 debugger is: plain common controls, with
 * the disassembly and the memory dump drawn by hand. The registers (PC SP A
 * F BC DE HL) and the flags (S Z AC P CY) sit in a strip under the tabs, on
 * every tab.
 *
 * Tabs: Console, Disassembly, Memory, Breakpoints, Watches, I/O, Trace,
 * Symbols, FujiNet. Each tab's controls are children of a container
 * window of their own, so Pop Out can SetParent a tab into a window titled
 * "PMD 85 Debugger - <Tab>" (Dock, or closing that window, puts it back in
 * its place; one tab always stays).
 *
 * The engine only engages while this window is showing: showing it engages
 * (and stops the machine) and hiding it (the close box, or F12 / Alt+F12
 * inside the window) releases it, which lets the machine run on at full
 * speed. The toolbar carries a Pause/Run button (the accent while stopped),
 * Step, Over, Out, To Cursor, Clear BPs, a "Break at" box, the symbol
 * buttons and how the disassembly reads (Intel 8080 or Z80 mnemonics, hex as
 * C000h, $C000, 0xC000 or #C000); F5 F7 F8 Shift+F8 F9 F12 work wherever the
 * focus is inside the window (pmd85_debugger_pretranslate). In the main
 * window F5 to F12 are the PMD's K4 to K11; here they are the debugger's.
 *
 * A 100 ms timer polls the engine's generation counter and stop snapshot
 * (never a callback, which would fire off the UI thread) and refreshes the
 * tabs showing when something changed; while the machine runs it refreshes
 * their live values twice a second (the I/O log and the Trace sooner). Every
 * new stop brings every view to the spot. After a step the window waits a
 * few milliseconds for the stop to settle so the status does not flash
 * "Running".
 *
 * Address fields take a symbol, else bare hex, else the engine's grammar
 * (C000h, $C000, 0xC000, #C000, registers, arithmetic, [ptr]); the register
 * boxes show hex without a prefix and read it back the same way. Only the
 * console reads bare digits as decimal.
 *
 * PMD85_DEBUGGER_TAB (a tab number, or the start of a tab's name, any case;
 * cpu, disasm, io, iolog, breaks, mem and regs are aliases) picks the tab
 * the window opens on. For captures: PMD85_WATCH (a comma-separated list of
 * watches), PMD85_WATCH_BREAK (a break-on-change over a range),
 * PMD85_MEM_GOTO (the Memory tab's Go to), PMD85_HISTORY=1 (recording on)
 * and PMD85_POPOUT (a tab to pop out, named like PMD85_DEBUGGER_TAB).
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "dbg_window.h"

#include <commctrl.h>
#include <commdlg.h>
#include <windowsx.h>

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pmd85debug.h"
#include "pmd85memtools.h"
#include "pmd85session.h"
#include "../resource.h"

/* The blue of the PMD 85's K0-K11 keys (#6894B2, as in the app's icon) with
 * white on it, as on the keys, dimmed to 82 % so the white reads at 4.6:1;
 * the darker blue is for outlines and text. */
#define COCO_ACCENT_COLORREF RGB(0x55, 0x79, 0x92)
#define COCO_ACCENT_TEXT RGB(0xFF, 0xFF, 0xFF)
#define COCO_ACCENT_DARK_COLORREF RGB(0x2F, 0x5F, 0x80)

static HBRUSH coco_accent_brush(void)
{
    static HBRUSH brush;
    if (!brush) brush = CreateSolidBrush(COCO_ACCENT_COLORREF);
    return brush;
}

static HBRUSH coco_accent_hot_brush(void)
{
    static HBRUSH brush;
    if (!brush)
        brush = CreateSolidBrush(RGB(0x55 + (255 - 0x55) / 3, 0x79 + (255 - 0x79) / 3, 0x92 + (255 - 0x92) / 3));
    return brush;
}

static HBRUSH coco_accent_dark_brush(void)
{
    static HBRUSH brush;
    if (!brush) brush = CreateSolidBrush(COCO_ACCENT_DARK_COLORREF);
    return brush;
}

/* A checkable push button's NM_CUSTOMDRAW: the accent while it is on, the
 * stock look (and focus, hover and press) while off. */
static LRESULT coco_accent_customdraw(const NMCUSTOMDRAW *cd, int on)
{
    char text[64];
    RECT r;
    if (cd->dwDrawStage != CDDS_PREPAINT || !on) return CDRF_DODEFAULT;
    r = cd->rc;
    FillRect(cd->hdc, &r, (cd->uItemState & CDIS_HOT) ? coco_accent_hot_brush() : coco_accent_brush());
    FrameRect(cd->hdc, &r, coco_accent_dark_brush());
    SetBkMode(cd->hdc, TRANSPARENT);
    SetTextColor(cd->hdc, COCO_ACCENT_TEXT);
    text[0] = '\0';
    GetWindowTextA(cd->hdr.hwndFrom, text, sizeof text);
    {
        HFONT f = (HFONT)SendMessageA(cd->hdr.hwndFrom, WM_GETFONT, 0, 0);
        HGDIOBJ old = f ? SelectObject(cd->hdc, f) : NULL;
        DrawTextA(cd->hdc, text, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        if (old) SelectObject(cd->hdc, old);
    }
    if (GetFocus() == cd->hdr.hwndFrom) {
        InflateRect(&r, -3, -3);
        DrawFocusRect(cd->hdc, &r);
    }
    return CDRF_SKIPDEFAULT;
}

#define DISASM_MAX 96        /* rows fetched at most; the view shows what fits */
#define MEM_BUF_ROWS 160     /* dump rows (16 bytes) held: more than any window shows */
#define MAX_BPS PMD85DEBUG_MAX_BREAKPOINTS
#define HISTORY_MAX 64
#define TRACE_MAX 513        /* FujiNet packets asked for: all the engine keeps, plus the one in progress */
#define IOLOG_READ 4096      /* I/O accesses read from the engine's log */
#define HIST_RING 65536      /* the engine's instruction ring */
#define HIST_SHOWN 2000      /* the newest matching lines the Trace tab shows */
#define HIST_TICKS 4         /* the Trace tab, every ~400 ms while the machine runs */
#define MEM_REGION_MAX 64    /* regions of the memory map held */
#define SYMBOL_MAX 4096      /* symbols the Symbols tab lists at most */
#define CONSOLE_KEEP (256 * 1024)
#define NOTICE_MS 4000       /* how long a notice holds the status line */

/* A disassembly row's columns, in characters: address, bytes (up to three,
 * "C3 00 8C"), label, the instruction, and the comment. */
#define COL_BYTES 6
#define COL_LABEL 16
#define LABEL_W 14
#define COL_DISASM (COL_LABEL + LABEL_W + 1)
#define COMMENT_COL (COL_DISASM + 22)

/* Sizes at 96 dpi; S() scales them to the window's. */
#define GUTTER_W 18          /* the disassembly's breakpoint column */
#define MONO_PX 13           /* the monospace font */
#define START_W 1280
#define START_H 820

#define WM_DBG_ACCEPT  (WM_APP + 2)   /* wp: control id -- Enter in an edit */
#define WM_DBG_TAB     (WM_APP + 3)   /* Tab in the console: complete */
#define WM_DBG_HISTORY (WM_APP + 4)   /* wp: 0 Up (older), 1 Down (newer) in the console */
#define WM_DBG_SYNC    (WM_APP + 5)   /* resync once a list's notification is over */

#define TIMER_REFRESH 1

#define DBG_CLASS "Pmd85DebuggerWindow"
#define DISASM_CLASS "Pmd85DbgDisasm"
#define MEMVIEW_CLASS "Pmd85DbgMem"
#define PAGE_CLASS "Pmd85DbgPage"
#define POP_CLASS "Pmd85DbgPop"

enum { TAB_CONSOLE, TAB_DISASM, TAB_MEMORY, TAB_BREAKS, TAB_WATCHES, TAB_IO, TAB_TRACE,
       TAB_SYMBOLS, TAB_FUJINET, TAB_COUNT };

/* The tabs, in order: the names PMD85_DEBUGGER_TAB takes, and their labels
 * (which it takes too). */
static const struct { const char *name, *label; } k_tabs[TAB_COUNT] = {
    { "console", "Console" }, { "disassembly", "Disassembly" }, { "memory", "Memory" },
    { "breakpoints", "Breakpoints" }, { "watches", "Watches" }, { "io", "I/O" },
    { "trace", "Trace" }, { "symbols", "Symbols" }, { "fujinet", "FujiNet" },
};

#define NREGS 7             /* PC SP A F BC DE HL */
#define NCHECKS 5           /* S Z AC P CY */

enum {
    IDC_RUN = 1000, IDC_STEP, IDC_OVER, IDC_OUT, IDC_RUN_TO, IDC_SYMBOLS,
    IDC_STATUS, IDC_TABS, IDC_TOGGLE_BP, IDC_POPOUT, IDC_DOCK, IDC_CLEAR_BPS,
    IDC_BREAK_AT, IDC_CLEAR_SYMBOLS, IDC_SYNTAX, IDC_HEXSTYLE, IDC_SYM_FILTER, IDC_SYM_LIST,
    IDC_SYM_GOTO, IDC_SYM_BREAK, IDC_SYM_LOAD, IDC_SYM_CLEAR,
    IDC_CON_OUT, IDC_CON_PROMPT, IDC_CON_IN,
    IDC_REG0, IDC_REG_LAST = IDC_REG0 + NREGS - 1,
    IDC_CHK0, IDC_CHK_LAST = IDC_CHK0 + NCHECKS - 1,
    IDC_MEM_VIEW, IDC_MEM_GOTO, IDC_MEM_WRITE,
    IDC_FOLLOW_PC, IDC_JUMP, IDC_DISASM,
    IDC_BP_LIST, IDC_BP_REMOVE, IDC_BP_CLEAR, IDC_BP_TYPE, IDC_BP_EXACT, IDC_BP_START, IDC_BP_END, IDC_BP_COND,
    IDC_BP_ADD, IDC_BP_CLEAR_HITS,
    IDC_WT_ENTRY, IDC_WT_ADD, IDC_WT_LIST, IDC_WT_REMOVE, IDC_WT_MEM, IDC_WT_BRK,
    IDC_SRCH_KIND, IDC_SRCH_ENTRY, IDC_SRCH_NEXT, IDC_SRCH_PREV,
    IDC_IO_TEXT, IDC_IO_ON, IDC_IO_FILTER, IDC_IO_CLEAR, IDC_IO_LOG,
    IDC_H_REC, IDC_H_CLEAR, IDC_H_FILTER, IDC_H_RANGE, IDC_H_TEXT,
    IDC_FUJI_CLEAR, IDC_FUJI_HIDE, IDC_FUJI_TEXT, IDC_FUJI_STATE,
    IDC_LABEL_FIRST
};

typedef struct {
    HWND hwnd, tabs;
    HWND run_btn, step_btn, over_btn, out_btn, run_to_btn, clear_bps_btn, break_at_label,
         break_at, sym_btn, clear_sym_btn, syntax_label, syntax, hex_label, hexstyle, popout_btn, status;

    /* Each tab's controls are children of a container of its own, so a tab can
     * be peeled off into a window (SetParent) and put back. */
    HWND pg[TAB_COUNT];
    HWND popped[TAB_COUNT];     /* the window a tab lives in, or NULL */
    int tab_page[TAB_COUNT];    /* the tab at each tab-control index */
    int ntabs;
    HWND new_parent;            /* where child() puts the next control */

    /* console */
    HWND con_out, con_prompt, con_in;
    char history[HISTORY_MAX][256];
    int nhistory, history_pos;

    /* the registers strip, under the tabs */
    HWND reg_label[NREGS], reg[NREGS], chk[NCHECKS], info;
    int strip_rows;             /* register rows the strip's last layout used */
    pmd85debug_regs regs;        /* as last read */
    int regs_ok;                /* regs holds a stop's values */

    /* memory */
    HWND mem_title, mem_view, goto_label, mem_goto, write_label, mem_write;
    HWND srch_kind, srch_entry, srch_next, srch_prev, srch_note;
    int mem_sp;                 /* the space showing: PMD85DEBUG_SPACE_CPU, the one there is */
    int mem_digits;             /* hex digits of an address in it */
    uint32_t mem_size;          /* its size in bytes */
    int mem_hl;                 /* a highlighted range (Go to, Find, a watch) */
    uint32_t mem_hl_lo, mem_hl_hi;
    uint8_t mem_buf[MEM_BUF_ROWS * 16];   /* the rows on screen */
    int mem_buf_line;           /* the dump line mem_buf starts at (-1: none), mem_buf_rows rows held */
    int mem_buf_rows;
    int mem_buf_space;
    pmd85debug_region mem_map[MEM_REGION_MAX];   /* the memory map the rows are labelled from (CPU) */
    int mem_map_count;
    int mem_first;              /* the dump's first visible text line */
    int mem_recentre;           /* a stop happened: bring the PC's row into view */

    /* disassembly */
    HWND follow_pc, jump_label, jump, disasm_hint, disasm;
    int disasm_top;             /* address of the first disassembly line */
    int recentre;               /* a stop happened: bring the PC into view */
    uint64_t stop_serial;       /* the last stop the window followed */
    int selected;               /* the selected line's address, or -1 */
    pmd85debug_line lines[DISASM_MAX];
    int line_count, pc_line;

    /* i/o: the chips and the map left, the I/O log right */
    HWND io_label, io_text, io_log_label, io_on, io_filter_label, io_filter, io_clear, io_note, io_log;
    uint64_t io_cap_sig;        /* the port set last given to the engine */
    uint64_t io_sig;            /* what the log view shows */
    int io_ok;

    /* symbols */
    HWND sym_filter_label, sym_filter, sym_count, sym_info, sym_list, sym_goto, sym_break, sym_load, sym_clear;
    int sym_indices[SYMBOL_MAX];
    int sym_shown;
    char sym_sig[128];
    int sym_force;              /* rebuild the list even if its signature held (symbols loaded) */

    /* breakpoints */
    HWND bp_hint, bp_stop, bp_remove, bp_clear, bp_clear_hits, bp_list, bp_empty;
    HWND bp_type, bp_exact, bp_start, bp_end, bp_cond, bp_add, bp_msg;
    pmd85debug_breakpoint bps[MAX_BPS];
    int nbps;
    char bp_sig[MAX_BPS * 300]; /* what the list shows, to rebuild on change */
    int bp_sig_ok;

    /* watches */
    HWND wt_label, wt_entry, wt_add, wt_list, wt_remove, wt_mem, wt_brk, wt_msg;
    char wt_sig[PMD85WATCH_MAX * 120];
    int wt_sig_ok;

    /* trace (0) and history (1) share the engine's ring */
    HWND h_rec, h_clear, h_filter, h_range, h_note, h_text;
    uint64_t h_sig;
    int h_ok;
    int h_ticks;

    /* fujinet */
    HWND fuji_title, fuji_note, fuji_hide, fuji_clear, fuji_text, fuji_state_title, fuji_state;
    uint64_t fuji_last;
    int fuji_count;

    HWND views[24];             /* the read-only text views, drawn on the window colour */
    int nviews;
    HWND dim[64];               /* captions and hints, drawn grey */
    int ndim, nlabels;

    HFONT ui, ui_bold, mono;
    int dpi;
    int mono_w, mono_h, line_h;
    HACCEL accel;
    HBRUSH bp_on;

    pmd85session *session;
    pmd85debug *dbg;

    int page;
    unsigned seen_gen;
    int was_stopped;
    int running_ticks;
    int updating;               /* a refresh is setting controls */

    char notice[200];           /* a message holding the status line a moment */
    DWORD notice_until;
} debugger;

static debugger *g_dbg;

/* The editable registers, in the order the strip lays them out. */
static const char *const k_reg_names[NREGS] = { "PC", "SP", "A", "F", "BC", "DE", "HL" };
static const int k_reg_ids[NREGS] = { PMD85DEBUG_REG_PC, PMD85DEBUG_REG_SP, PMD85DEBUG_REG_A, PMD85DEBUG_REG_F,
                                      PMD85DEBUG_REG_BC, PMD85DEBUG_REG_DE, PMD85DEBUG_REG_HL };
static const int k_reg_digits[NREGS] = { 4, 4, 2, 2, 4, 4, 4 };

/* The F flag boxes, high bit first. */
static const char *const k_chk_names[NCHECKS] = { "S", "Z", "AC", "P", "CY" };
static const unsigned k_chk_masks[NCHECKS] = { PMD85DEBUG_F_S, PMD85DEBUG_F_Z, PMD85DEBUG_F_AC, PMD85DEBUG_F_P,
                                               PMD85DEBUG_F_CY };

/* The breakpoint types the chooser offers; from IN port on they take ports. */
#define NBPTYPES 7
#define BP_FIRST_PORT 4
static const char *const k_bp_types[NBPTYPES] = { "Execute", "Read", "Write", "Access", "IN port", "OUT port",
                                                  "IN/OUT port" };
static const int k_bp_type_ids[NBPTYPES] = { PMD85DEBUG_BP_EXEC, PMD85DEBUG_BP_READ, PMD85DEBUG_BP_WRITE,
                                             PMD85DEBUG_BP_ACCESS, PMD85DEBUG_BP_IN, PMD85DEBUG_BP_OUT,
                                             PMD85DEBUG_BP_IO };

/* ---- helpers ---------------------------------------------------------------- */

static void edit_text(HWND h, char *out, int outsz) { GetWindowTextA(h, out, outsz); }

static void wide(const char *utf8, wchar_t *out, int outn)
{
    if (outn <= 0) return;
    out[0] = 0;
    if (utf8 && MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out, outn) <= 0) out[0] = 0;
    out[outn - 1] = 0;
}

/* A label set only when it changed (no flicker on the live refresh). */
static void set_label(HWND h, const char *utf8)
{
    wchar_t cur[512], w[512];
    wide(utf8, w, 512);
    GetWindowTextW(h, cur, 512);
    if (wcscmp(cur, w) != 0) SetWindowTextW(h, w);
}

/* EDIT controls want CR LF and draw control characters as boxes: engine
 * text (UTF-8) as the wide text a view shows. */
static wchar_t *wide_view_text(const char *text)
{
    size_t n = strlen(text), i, o = 0;
    char *buf = malloc(n * 2 + 1);
    wchar_t *w = NULL;
    int wn;
    if (!buf) return NULL;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)text[i];
        if (c == '\n') { buf[o++] = '\r'; buf[o++] = '\n'; }
        else if (c >= 0x20 || c == '\t') buf[o++] = (char)c;
    }
    buf[o] = '\0';
    wn = MultiByteToWideChar(CP_UTF8, 0, buf, -1, NULL, 0);
    if (wn > 0 && (w = malloc((size_t)wn * sizeof *w)) != NULL)
        MultiByteToWideChar(CP_UTF8, 0, buf, -1, w, wn);
    free(buf);
    return w;
}

static size_t addf(char *s, size_t len, size_t cap, const char *fmt, ...)
{
    va_list ap;
    int n;
    if (len >= cap) return len;
    va_start(ap, fmt);
    n = vsnprintf(s + len, cap - len, fmt, ap);
    va_end(ap);
    if (n < 0) return len;
    return len + (size_t)n < cap ? len + (size_t)n : cap - 1;
}

/* Blanks off both ends, in place. */
static char *strip(char *s)
{
    char *e;
    while (*s == ' ' || *s == '\t') s++;
    e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = '\0';
    return s;
}

/* The engine's address grammar in one space (symbols, $ and 0x, registers,
 * label+n, [ptr], lo-hi and lo..hi ranges; a bare token of hex digits is hex
 * unless it names a symbol). 1 and lo..hi, or 0 with the reason in err. */
static int parse_in_space(debugger *d, int space, const char *text, uint32_t *lo, uint32_t *hi, char *err, int errsz)
{
    char buf[128], *s;
    snprintf(buf, sizeof buf, "%s", text);
    s = strip(buf);
    if (!*s) {
        snprintf(err, (size_t)errsz, "Nothing typed");
        return 0;
    }
    err[0] = '\0';
    if (!pmd85sym_parse_range(d->dbg, space, s, lo, hi)) {
        snprintf(err, (size_t)errsz, "Not an address, a symbol or an expression");
        return 0;
    }
    return 1;
}

/* An expression through the engine's grammar (CPU); one value. 0 and
 * *value, or -1 with the reason in err. */
static int eval_expression(debugger *d, const char *text, long *value, char *err, int errsz)
{
    uint32_t low, high;
    if (!parse_in_space(d, PMD85DEBUG_SPACE_CPU, text, &low, &high, err, errsz)) return -1;
    *value = (long)low;
    return 0;
}

/* A CPU address field: a symbol first, then bare digits as hex (as the dumps
 * show them), else the engine's grammar, wrapped to 16 bits. -1 with the
 * reason in err when it is none of them. (The console keeps the engine's own
 * rule: bare digits decimal.) */
static int resolve_addr(debugger *d, const char *text, char *err, int errsz)
{
    uint32_t low, high;
    if (!parse_in_space(d, PMD85DEBUG_SPACE_CPU, text, &low, &high, err, errsz)) return -1;
    return (int)(low & 0xFFFF);
}

/* A CPU range field: "lo-hi" or "lo..hi", else a symbol, an address or an
 * expression (one byte). */
static int parse_range_ui(debugger *d, const char *text, uint16_t *lo, uint16_t *hi, char *err, int errsz)
{
    uint32_t low, high;
    if (!parse_in_space(d, PMD85DEBUG_SPACE_CPU, text, &low, &high, err, errsz)) return 0;
    *lo = (uint16_t)low;
    *hi = (uint16_t)high;
    return 1;
}

/* A register or byte box: hex without a prefix, as the boxes show it, or
 * else the engine's grammar. */
static int parse_hexish(debugger *d, const char *text, long *out)
{
    char buf[64], err[64], *s, *end;
    long v;
    snprintf(buf, sizeof buf, "%s", text);
    s = strip(buf);
    if (!*s) return 0;
    v = strtol(s, &end, 16);
    if (end != s && !*end) {
        *out = v;
        return 1;
    }
    err[0] = '\0';
    return eval_expression(d, s, out, err, sizeof err) == 0;
}

static const char *base_name(const char *path)
{
    const char *a = strrchr(path, '\\'), *b = strrchr(path, '/');
    if (b && (!a || b > a)) a = b;
    return a ? a + 1 : path;
}

/* ---- scale and fonts --------------------------------------------------------- */

static int system_dpi(void)
{
    HDC dc = GetDC(NULL);
    int v = dc ? GetDeviceCaps(dc, LOGPIXELSY) : 96;
    if (dc) ReleaseDC(NULL, dc);
    return v > 0 ? v : 96;
}

/* The window's DPI (Windows 10 1607+), else the system's. */
static int window_dpi(HWND hwnd)
{
    typedef UINT (WINAPI *dpi_fn)(HWND);
    static dpi_fn fn;
    static int looked;
    if (!looked) {
        HMODULE user = GetModuleHandleA("user32.dll");
        fn = user ? (dpi_fn)(void (*)(void))GetProcAddress(user, "GetDpiForWindow") : NULL;
        looked = 1;
    }
    if (fn && hwnd) {
        const UINT v = fn(hwnd);
        if (v) return (int)v;
    }
    return system_dpi();
}

static int S(const debugger *d, int v) { return MulDiv(v, d->dpi, 96); }

/* The message font at dpi (system metrics come at the system DPI), at its
 * own size (px 0) or px pixels at 96 dpi; face NULL keeps the message
 * font's, otherwise a fixed-pitch face (Consolas). */
static HFONT make_font(int dpi, int px, int weight, const char *face)
{
    NONCLIENTMETRICSA ncm;
    LOGFONTA lf;
    ZeroMemory(&ncm, sizeof ncm);
    ncm.cbSize = sizeof ncm;
    if (SystemParametersInfoA(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0))
        lf = ncm.lfMessageFont;
    else
        GetObjectA(GetStockObject(DEFAULT_GUI_FONT), sizeof lf, &lf);
    if (px > 0) lf.lfHeight = -MulDiv(px, dpi, 96);
    else lf.lfHeight = -MulDiv(abs(lf.lfHeight ? lf.lfHeight : 12), dpi, system_dpi());
    lf.lfWidth = 0;
    lf.lfWeight = weight;
    if (face) {
        snprintf(lf.lfFaceName, sizeof lf.lfFaceName, "%s", face);
        lf.lfPitchAndFamily = FIXED_PITCH | FF_MODERN;
    }
    return CreateFontIndirectA(&lf);
}

static BOOL CALLBACK refont_child(HWND h, LPARAM lp)
{
    const HFONT *map = (const HFONT *)lp;     /* old ui, bold, mono; new ui, bold, mono */
    const HFONT f = (HFONT)SendMessageA(h, WM_GETFONT, 0, 0);
    int i;
    for (i = 0; i < 3; i++)
        if (f && f == map[i]) SendMessageA(h, WM_SETFONT, (WPARAM)map[i + 3], TRUE);
    return TRUE;
}

/* The message font and Consolas at the window's DPI; the controls already
 * made take the new ones. */
static void make_fonts(debugger *d)
{
    HFONT old[3] = { d->ui, d->ui_bold, d->mono };
    HDC dc;
    TEXTMETRICA tm;
    HGDIOBJ prev;
    int i;

    d->ui = make_font(d->dpi, 0, FW_NORMAL, NULL);
    d->ui_bold = make_font(d->dpi, 0, FW_BOLD, NULL);
    d->mono = make_font(d->dpi, MONO_PX, FW_NORMAL, "Consolas");

    /* the monospace cell, for the hand-drawn views */
    dc = GetDC(d->hwnd);
    prev = SelectObject(dc, d->mono);
    d->mono_w = S(d, 7);
    d->mono_h = S(d, 15);
    if (GetTextMetricsA(dc, &tm)) {
        d->mono_w = tm.tmAveCharWidth;
        d->mono_h = tm.tmHeight;
    }
    d->line_h = d->mono_h + S(d, 2);
    SelectObject(dc, prev);
    ReleaseDC(d->hwnd, dc);

    if (old[0]) {
        HFONT map[6] = { old[0], old[1], old[2], d->ui, d->ui_bold, d->mono };
        int p;
        EnumChildWindows(d->hwnd, refont_child, (LPARAM)map);
        for (p = 0; p < TAB_COUNT; p++)
            if (d->popped[p]) EnumChildWindows(d->popped[p], refont_child, (LPARAM)map);
    }
    for (i = 0; i < 3; i++)
        if (old[i]) DeleteObject(old[i]);
}

static int text_w(debugger *d, HFONT f, const char *text)
{
    HDC dc = GetDC(d->hwnd);
    HGDIOBJ old = SelectObject(dc, f);
    SIZE sz = { 0, 0 };
    GetTextExtentPoint32A(dc, text, (int)strlen(text), &sz);
    SelectObject(dc, old);
    ReleaseDC(d->hwnd, dc);
    return sz.cx;
}

static int btn_w(debugger *d, const char *text)
{
    const int w = text_w(d, d->ui, text) + S(d, 24);
    return w < S(d, 64) ? S(d, 64) : w;
}

static int in_list(HWND h, const HWND *list, int n)
{
    int i;
    for (i = 0; i < n; i++)
        if (list[i] == h) return 1;
    return 0;
}

/* ---- the text views ------------------------------------------------------------ */

/* The rows an EDIT view shows. */
static int edit_rows(debugger *d, HWND h)
{
    RECT c;
    GetClientRect(h, &c);
    return d->mono_h > 0 && c.bottom > d->mono_h ? c.bottom / d->mono_h : 1;
}

/* Whether a log's reader is at its end (it then follows new lines). */
static int edit_at_end(debugger *d, HWND h)
{
    const int first = (int)SendMessageW(h, EM_GETFIRSTVISIBLELINE, 0, 0);
    const int count = (int)SendMessageW(h, EM_GETLINECOUNT, 0, 0);
    return first + edit_rows(d, h) >= count;
}

static void edit_to_end(HWND h)
{
    SendMessageW(h, EM_LINESCROLL, 0, SendMessageW(h, EM_GETLINECOUNT, 0, 0));
}

static void edit_scroll_to(HWND h, int first)
{
    SendMessageW(h, EM_LINESCROLL, 0, first - (int)SendMessageW(h, EM_GETFIRSTVISIBLELINE, 0, 0));
}

/* Replaces a view's text where the reader left it (a refresh must not throw
 * a scrolled view back to its top), or, following, at its end. */
static void set_text_at(HWND h, const char *text, int follow)
{
    const int first = (int)SendMessageW(h, EM_GETFIRSTVISIBLELINE, 0, 0);
    wchar_t *w = wide_view_text(text);
    if (!w) return;
    SendMessageW(h, WM_SETREDRAW, FALSE, 0);
    SetWindowTextW(h, w);
    if (follow) edit_to_end(h);
    else edit_scroll_to(h, first);
    SendMessageW(h, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(h, NULL, TRUE);
    free(w);
}

static void refresh_status(debugger *d);

static int notice_showing(debugger *d)
{
    return d->notice[0] && (LONG)(GetTickCount() - d->notice_until) < 0;
}

/* The other frontends' toasts: the message holds the status line a moment. */
static void toast(debugger *d, const char *msg)
{
    snprintf(d->notice, sizeof d->notice, "%s", msg);
    d->notice_until = GetTickCount() + NOTICE_MS;
    refresh_status(d);
}

/* ---- the console ---------------------------------------------------------------- */

/* Long sessions keep the last CONSOLE_KEEP characters, whole lines. */
static void console_trim(debugger *d)
{
    const int len = GetWindowTextLengthW(d->con_out);
    wchar_t *all, *nl;
    int cut;
    if (len <= CONSOLE_KEEP) return;
    all = malloc(((size_t)len + 1) * sizeof *all);
    if (!all) return;
    GetWindowTextW(d->con_out, all, len + 1);
    cut = len - CONSOLE_KEEP * 3 / 4;
    nl = wcschr(all + cut, L'\n');
    if (nl) cut = (int)(nl - all) + 1;
    free(all);
    SendMessageW(d->con_out, EM_SETSEL, 0, (LPARAM)cut);
    SendMessageW(d->con_out, EM_REPLACESEL, FALSE, (LPARAM)L"");
}

/* Onto the console's transcript, which follows its end only while the
 * reader is there. */
static void console_append(debugger *d, const char *text)
{
    const int follow = edit_at_end(d, d->con_out);
    const int first = (int)SendMessageW(d->con_out, EM_GETFIRSTVISIBLELINE, 0, 0);
    wchar_t *w = wide_view_text(text);
    int len;
    if (!w) return;
    len = GetWindowTextLengthW(d->con_out);
    SendMessageW(d->con_out, EM_SETSEL, (WPARAM)len, (LPARAM)len);
    SendMessageW(d->con_out, EM_REPLACESEL, FALSE, (LPARAM)w);
    free(w);
    console_trim(d);
    if (follow) edit_to_end(d->con_out);
    else edit_scroll_to(d->con_out, first);
}

/* Command output, ended with a newline. */
static void console_output(debugger *d, const char *text)
{
    const size_t n = strlen(text);
    if (!n) return;
    console_append(d, text);
    if (text[n - 1] != '\n') console_append(d, "\n");
}

/* Messages from Load Symbols and Save land in the console and, since it may
 * not be the tab showing, on the status line. */
static void say(debugger *d, const char *msg)
{
    console_output(d, msg);
    toast(d, msg);
}

/* ---- refreshers -------------------------------------------------------------- */

static void layout(debugger *d);

/* "Stopped" and the engine's reason: "stopped at 8C00h" reads "Stopped at
 * 8C00h", anything else "Stopped: <reason>". */
static void stopped_text(const char *reason, char *out, size_t cap)
{
    if (!reason[0] || strcmp(reason, "stopped") == 0) snprintf(out, cap, "Stopped");
    else if (strncmp(reason, "stopped ", 8) == 0) snprintf(out, cap, "S%s", reason + 1);
    else snprintf(out, cap, "Stopped: %s", reason);
}

static void refresh_status(debugger *d)
{
    pmd85debug_stop stop;
    char text[260];

    pmd85debug_stop_snapshot(d->dbg, &stop);
    if (notice_showing(d)) snprintf(text, sizeof text, "%s", d->notice);
    else if (stop.paused) stopped_text(stop.reason, text, sizeof text);
    else snprintf(text, sizeof text, "Running");
    set_label(d->status, text);
    set_label(d->run_btn, stop.paused ? "Run (F5)" : "Pause (F5)");
    InvalidateRect(d->run_btn, NULL, FALSE);
    InvalidateRect(d->status, NULL, TRUE);
}

/* The strip: every register's box and the F flags from the stop; blank
 * while the machine runs (the engine's registers are only valid parked). */
static void refresh_cpu(debugger *d)
{
    const pmd85debug_regs *regs = &d->regs;
    char buf[240], name[64];
    int idx;

    d->regs_ok = pmd85debug_regs_get(d->dbg, &d->regs);
    if (d->regs_ok) {
        const unsigned value[NREGS] = { regs->pc, regs->sp, regs->a, regs->f, (unsigned)(regs->b << 8 | regs->c),
                                        (unsigned)(regs->d << 8 | regs->e), (unsigned)(regs->h << 8 | regs->l) };
        for (idx = 0; idx < NREGS; idx++) {
            if (GetFocus() == d->reg[idx]) continue;      /* do not fight the user's typing */
            snprintf(buf, sizeof buf, "%0*X", k_reg_digits[idx], value[idx]);
            set_label(d->reg[idx], buf);
        }
    } else {
        for (idx = 0; idx < NREGS; idx++)
            if (GetFocus() != d->reg[idx]) set_label(d->reg[idx], "");
    }
    d->updating = 1;
    for (idx = 0; idx < NCHECKS; idx++)
        SendMessageA(d->chk[idx], BM_SETCHECK, d->regs_ok && (regs->f & k_chk_masks[idx]) ? BST_CHECKED : BST_UNCHECKED, 0);
    d->updating = 0;
    if (d->regs_ok) {
        name[0] = '\0';
        pmd85debug_symbol_at(d->dbg, regs->pc, name, sizeof name);
        snprintf(buf, sizeof buf, "%s, MHB8080A   %s%s%s%s",
                 pmd85session_model_name(pmd85session_model(d->session)), regs->iff ? "EI" : "DI",
                 regs->halt ? "   HALT" : "", name[0] ? "   " : "", name);
    } else {
        snprintf(buf, sizeof buf, "running: stop the machine (F5) to read the registers");
    }
    set_label(d->info, buf);
}

/* ---- the memory dump ------------------------------------------------------------ */

/* An EDIT cannot give a byte range its own background, so the dump is a
 * small window class: a header line and a row of 16 bytes a line, painted by
 * hand, scrolled on its own scroll bar, the highlighted range (Go to, Find,
 * a watch) in the accent. It shows the space selected, and only the rows on
 * screen are read, so a 2M physical space costs nothing. */
static int mem_lines(const debugger *d)
{
    return (int)((d->mem_size + 15) / 16) + 1;
}

static int mem_addr_w(const debugger *d)
{
    return d->mem_digits + 2;
}

static int mem_vis_rows(debugger *d)
{
    RECT c;
    GetClientRect(d->mem_view, &c);
    return d->line_h > 0 && c.bottom > d->line_h ? c.bottom / d->line_h : 1;
}

static void mem_sync_scroll(debugger *d)
{
    SCROLLINFO info;
    const int vis = mem_vis_rows(d), total = mem_lines(d);
    int max_first = total - vis;
    if (max_first < 0) max_first = 0;
    if (d->mem_first > max_first) d->mem_first = max_first;
    if (d->mem_first < 0) d->mem_first = 0;
    memset(&info, 0, sizeof info);
    info.cbSize = sizeof info;
    info.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    info.nMin = 0;
    info.nMax = total - 1;
    info.nPage = (UINT)vis;
    info.nPos = d->mem_first;
    SetScrollInfo(d->mem_view, SB_VERT, &info, TRUE);
}

static void refresh_mem(debugger *d);

static void mem_scroll_to(debugger *d, int first)
{
    d->mem_first = first;
    mem_sync_scroll(d);
    refresh_mem(d);                 /* the rows now on screen */
    InvalidateRect(d->mem_view, NULL, FALSE);
}

/* A row's address in the space's own notation. */
static int mem_addr_text(const debugger *d, uint32_t base, char *out, size_t cap)
{
    return snprintf(out, cap, "%0*X", d->mem_digits, (unsigned)base);
}

/* The 16 bytes of dump line `line` (1 and up), or NULL when they were not read. */
static const uint8_t *mem_row(const debugger *d, int line)
{
    const int row = line - d->mem_buf_line;
    if (d->mem_buf_line < 0 || d->mem_buf_space != d->mem_sp || row < 0 || row >= d->mem_buf_rows) return NULL;
    return d->mem_buf + row * 16;
}

static void paint_mem(debugger *d, HDC dc, const RECT *c)
{
    const int x0 = S(d, 4), cw = d->mono_w, total = mem_lines(d), aw = mem_addr_w(d);
    int idx, col;
    FillRect(dc, c, GetSysColorBrush(COLOR_WINDOW));
    SelectObject(dc, d->mono);
    SetBkMode(dc, TRANSPARENT);
    for (idx = 0; (d->mem_first + idx) < total && idx * d->line_h < c->bottom; idx++) {
        const int line = d->mem_first + idx, y = idx * d->line_h, ty = y + (d->line_h - d->mono_h) / 2;
        char text[24];
        if (line == 0) {
            SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
            for (col = 0; col < 16; col++) {
                const int len = snprintf(text, sizeof text, "%X", col);
                TextOutA(dc, x0 + cw * (aw + col * 3 + (col >= 8)), ty, text, len);
            }
        } else {
            const uint32_t base = (uint32_t)(line - 1) * 16;
            const uint8_t *row = mem_row(d, line);
            const int hl_here = d->mem_hl;
            int len = mem_addr_text(d, base, text, sizeof text);
            SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
            TextOutA(dc, x0, ty, text, len);
            for (col = 0; col < 16; col++) {
                const int hl = hl_here && base + (uint32_t)col >= d->mem_hl_lo && base + (uint32_t)col <= d->mem_hl_hi;
                const int bx = x0 + cw * (aw + col * 3 + (col >= 8));
                const int ax = x0 + cw * (aw + 16 * 3 + 2 + col);
                char ascii = row ? (char)(row[col] >= 0x20 && row[col] < 0x7F ? row[col] : '.') : ' ';
                if (base + (uint32_t)col >= d->mem_size) break;
                if (hl) {
                    RECT b1 = { bx - 1, y, bx + 2 * cw + 1, y + d->line_h };
                    RECT b2 = { ax, y, ax + cw, y + d->line_h };
                    FillRect(dc, &b1, coco_accent_brush());
                    FillRect(dc, &b2, coco_accent_brush());
                    SetTextColor(dc, COCO_ACCENT_TEXT);
                } else {
                    SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
                }
                len = row ? snprintf(text, sizeof text, "%02X", row[col]) : snprintf(text, sizeof text, "..");
                TextOutA(dc, bx, ty, text, len);
                TextOutA(dc, ax, ty, &ascii, 1);
            }
            {
                char region[64];
                const int rx = x0 + cw * (aw + 16 * 3 + 2 + 16 + 2);
                region[0] = '\0';
                if (d->mem_sp == PMD85DEBUG_SPACE_CPU)
                    pmd85mem_region_name(d->mem_map, d->mem_map_count, (uint16_t)base, region, sizeof region);
                SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
                TextOutA(dc, rx, ty, region, (int)strlen(region));
            }
        }
    }
}

static LRESULT CALLBACK memview_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    debugger *d = g_dbg;
    if (!d) return DefWindowProcA(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps), mem;
        RECT c;
        HBITMAP bmp;
        HGDIOBJ oldbmp;
        GetClientRect(hwnd, &c);
        mem = CreateCompatibleDC(dc);
        bmp = CreateCompatibleBitmap(dc, c.right > 0 ? c.right : 1, c.bottom > 0 ? c.bottom : 1);
        oldbmp = SelectObject(mem, bmp);
        paint_mem(d, mem, &c);
        BitBlt(dc, 0, 0, c.right, c.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, oldbmp);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_PRINTCLIENT: {
        RECT c;
        GetClientRect(hwnd, &c);
        paint_mem(d, (HDC)wp, &c);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        if (d->mem_view == hwnd) {
            mem_sync_scroll(d);
            refresh_mem(d);
        }
        return 0;
    case WM_GETDLGCODE:
        return DLGC_WANTARROWS;
    case WM_LBUTTONDOWN:
        SetFocus(hwnd);
        return 0;
    case WM_MOUSEWHEEL: {
        const int delta = GET_WHEEL_DELTA_WPARAM(wp);
        int rows = -delta * 3 / WHEEL_DELTA;
        if (!rows) rows = delta > 0 ? -1 : 1;
        mem_scroll_to(d, d->mem_first + rows);
        return 0;
    }
    case WM_VSCROLL: {
        SCROLLINFO info;
        const int vis = mem_vis_rows(d);
        int first = d->mem_first;
        memset(&info, 0, sizeof info);
        info.cbSize = sizeof info;
        info.fMask = SIF_TRACKPOS;
        GetScrollInfo(hwnd, SB_VERT, &info);
        switch (LOWORD(wp)) {
        case SB_LINEUP: first--; break;
        case SB_LINEDOWN: first++; break;
        case SB_PAGEUP: first -= vis; break;
        case SB_PAGEDOWN: first += vis; break;
        case SB_TOP: first = 0; break;
        case SB_BOTTOM: first = mem_lines(d); break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: first = info.nTrackPos; break;
        default: break;
        }
        mem_scroll_to(d, first);
        return 0;
    }
    case WM_KEYDOWN: {
        const int vis = mem_vis_rows(d);
        int first = d->mem_first;
        switch (wp) {
        case VK_UP: first--; break;
        case VK_DOWN: first++; break;
        case VK_PRIOR: first -= vis; break;
        case VK_NEXT: first += vis; break;
        case VK_HOME: first = 0; break;
        case VK_END: first = mem_lines(d); break;
        default: return DefWindowProcA(hwnd, msg, wp, lp);
        }
        mem_scroll_to(d, first);
        return 0;
    }
    default: break;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

/* Reads the rows on screen (and a few around them) of the space showing; a
 * running machine keeps what the last stop read. */
static void refresh_mem(debugger *d)
{
    uint32_t size = pmd85debug_space_size(d->dbg, d->mem_sp);
    int vis, first_line, rows;

    d->mem_digits = 4;
    d->mem_size = size;
    if (d->mem_sp == PMD85DEBUG_SPACE_CPU) {
        d->mem_map_count = pmd85debug_memory_map(d->dbg, d->mem_map, MEM_REGION_MAX);
        if (d->mem_map_count < 0) d->mem_map_count = 0;
    }
    if (d->mem_recentre && pmd85debug_is_paused(d->dbg)) {
        /* a new stop: the CPU space to the PC, a third of the way down */
        d->mem_recentre = 0;
        if (d->mem_sp == PMD85DEBUG_SPACE_CPU && d->regs_ok)
            d->mem_first = 1 + d->regs.pc / 16 - mem_vis_rows(d) / 3;
    }
    mem_sync_scroll(d);
    vis = mem_vis_rows(d);
    first_line = d->mem_first > 1 ? d->mem_first : 1;
    rows = vis + 2;
    if (rows > MEM_BUF_ROWS) rows = MEM_BUF_ROWS;
    if (pmd85debug_is_paused(d->dbg) && size > 0) {
        const uint32_t from = (uint32_t)(first_line - 1) * 16;
        const int want = (int)(size - from > (uint32_t)rows * 16 ? (uint32_t)rows * 16 : size - from);
        memset(d->mem_buf, 0, sizeof d->mem_buf);
        if (from < size && want > 0 && pmd85debug_mem_read(d->dbg, d->mem_sp, from, d->mem_buf, want) > 0) {
            d->mem_buf_line = first_line;
            d->mem_buf_rows = (want + 15) / 16;
            d->mem_buf_space = d->mem_sp;
        }
    }
    InvalidateRect(d->mem_view, NULL, FALSE);
}

/* lo..hi of `space` highlighted and scrolled to in the dump (a Go to, a Find,
 * a watch's Memory button). */
static void show_in_memory(debugger *d, int space, uint32_t lo, uint32_t hi)
{
    int line;
    (void)space;                /* the PMD has one: the CPU's 64K */
    d->mem_hl = 1;
    d->mem_hl_lo = lo;
    d->mem_hl_hi = hi;
    d->mem_recentre = 0;
    /* the row 30% of the way down */
    line = 1 + (int)(lo / 16) - mem_vis_rows(d) * 3 / 10;
    mem_scroll_to(d, line > 0 ? line : 0);
}

/* The disassembly rows the view has room for. */
static int disasm_rows(debugger *d)
{
    RECT c;
    int rows;
    if (!d->disasm || d->line_h <= 0) return 1;
    GetClientRect(d->disasm, &c);
    rows = (c.bottom - c.top) / d->line_h;
    if (rows < 1) rows = 1;
    if (rows > DISASM_MAX) rows = DISASM_MAX;
    return rows;
}

static int row_address(debugger *d, int addr, int rows)
{
    if (!pmd85debug_is_paused(d->dbg)) return addr;
    return pmd85debug_row_address(d->dbg, (uint16_t)addr, rows) & 0xFFFF;
}

static int following(debugger *d)
{
    return SendMessageA(d->follow_pc, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

/* The lines from disasm_top. A running machine cannot be read, so the lines
 * of the last stop stay (the PC bar is dropped by paint_disasm). */
static void refresh_disasm(debugger *d)
{
    int pc_line = -1, count;
    const int rows = disasm_rows(d);

    if (!pmd85debug_is_paused(d->dbg)) {
        d->pc_line = -1;
        InvalidateRect(d->disasm, NULL, FALSE);
        return;
    }
    if ((following(d) || d->recentre) && d->regs_ok) {
        /* the PC a third of the way down, so what led to it shows too; after a
         * stop, even if the user had scrolled away */
        d->disasm_top = row_address(d, d->regs.pc, -(rows / 3));
    }
    d->recentre = 0;
    count = pmd85debug_disassemble_ex(d->dbg, (uint16_t)d->disasm_top, d->lines, rows, &pc_line);
    d->line_count = count < 0 ? 0 : count;
    d->pc_line = pc_line;
    InvalidateRect(d->disasm, NULL, FALSE);
}

static void lv_set(HWND lv, int row, int col, const char *text)
{
    wchar_t w[256];
    LVITEMW it;
    wide(text, w, 256);
    memset(&it, 0, sizeof it);
    it.iSubItem = col;
    it.pszText = w;
    SendMessageW(lv, LVM_SETITEMTEXTW, (WPARAM)row, (LPARAM)&it);
}

static int page_visible(debugger *d, int page)
{
    return d->popped[page] != NULL || d->page == page;
}

/* The list, or (empty) the hint in its place. */
static void show_bp_list(debugger *d)
{
    const int on = page_visible(d, TAB_BREAKS);
    ShowWindow(d->bp_list, on && d->nbps > 0 ? SW_SHOW : SW_HIDE);
    ShowWindow(d->bp_empty, on && d->nbps == 0 ? SW_SHOW : SW_HIDE);
}

/* "Paused: <why>" / "Running." over the list. */
static void refresh_bp_stop(debugger *d)
{
    pmd85debug_stop stop;
    char text[200];
    pmd85debug_stop_snapshot(d->dbg, &stop);
    if (stop.paused) stopped_text(stop.reason, text, sizeof text);
    else snprintf(text, sizeof text, "Running.");
    set_label(d->bp_stop, text);
}

/* Rebuilt only when something in it changed (each step refreshes), keeping
 * the selected breakpoint selected. */
static void refresh_bps(debugger *d)
{
    static char sig[sizeof d->bp_sig];
    size_t len = 0;
    int idx, sel_id = -1;
    const int sel = (int)SendMessageA(d->bp_list, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED);

    refresh_bp_stop(d);
    if (sel >= 0 && sel < d->nbps) sel_id = d->bps[sel].id;
    d->nbps = pmd85debug_breakpoints_list(d->dbg, d->bps, MAX_BPS);
    if (d->nbps < 0) d->nbps = 0;
    sig[0] = '\0';
    for (idx = 0; idx < d->nbps; idx++) {
        char desc[256];
        pmd85bp_describe(d->dbg, &d->bps[idx], desc, sizeof desc);
        len = addf(sig, len, sizeof sig, "%d %d %u %s\n", d->bps[idx].id, d->bps[idx].enabled, d->bps[idx].hits, desc);
    }
    if (d->bp_sig_ok && strcmp(sig, d->bp_sig) == 0) { show_bp_list(d); return; }
    memcpy(d->bp_sig, sig, sizeof sig);
    d->bp_sig_ok = 1;

    d->updating = 1;
    SendMessageA(d->bp_list, LVM_DELETEALLITEMS, 0, 0);
    for (idx = 0; idx < d->nbps; idx++) {
        const pmd85debug_breakpoint *bpt = &d->bps[idx];
        LVITEMA item;
        char id[16], desc[256], hits[24];
        snprintf(id, sizeof id, "#%d", bpt->id);
        pmd85bp_describe(d->dbg, bpt, desc, sizeof desc);
        snprintf(hits, sizeof hits, "%u", bpt->hits);
        memset(&item, 0, sizeof item);
        item.mask = LVIF_TEXT;
        item.iItem = idx;
        item.pszText = id;
        SendMessageA(d->bp_list, LVM_INSERTITEMA, 0, (LPARAM)&item);
        lv_set(d->bp_list, idx, 1, desc);
        lv_set(d->bp_list, idx, 2, hits);
        memset(&item, 0, sizeof item);
        item.stateMask = LVIS_STATEIMAGEMASK | LVIS_SELECTED | LVIS_FOCUSED;
        item.state = INDEXTOSTATEIMAGEMASK(bpt->enabled ? 2 : 1);
        if (bpt->id == sel_id) item.state |= LVIS_SELECTED | LVIS_FOCUSED;
        SendMessageA(d->bp_list, LVM_SETITEMSTATE, (WPARAM)idx, (LPARAM)&item);
    }
    d->updating = 0;
    show_bp_list(d);
}

/* ---- watches ---------------------------------------------------------------------- */

/* The rows are rebuilt when a value or the list changed, keeping the
 * selection. */
static void refresh_watches(debugger *d)
{
    static char sig[sizeof d->wt_sig];
    const int n = pmd85watch_count();
    const int keep = (int)SendMessageA(d->wt_list, LB_GETCURSEL, 0, 0);
    char lines[PMD85WATCH_MAX][120];
    size_t len = 0;
    int i;

    sig[0] = '\0';
    for (i = 0; i < n; i++) {
        pmd85watch_format(d->dbg, i, lines[i], sizeof lines[i]);
        len = addf(sig, len, sizeof sig, "%s\n", lines[i]);
    }
    if (d->wt_sig_ok && strcmp(sig, d->wt_sig) == 0) return;
    memcpy(d->wt_sig, sig, sizeof sig);
    d->wt_sig_ok = 1;
    SendMessageA(d->wt_list, WM_SETREDRAW, FALSE, 0);
    SendMessageA(d->wt_list, LB_RESETCONTENT, 0, 0);
    for (i = 0; i < n; i++) SendMessageA(d->wt_list, LB_ADDSTRING, 0, (LPARAM)lines[i]);
    if (keep >= 0 && keep < n) SendMessageA(d->wt_list, LB_SETCURSEL, (WPARAM)keep, 0);
    SendMessageA(d->wt_list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(d->wt_list, NULL, TRUE);
}

/* ---- the I/O tab ------------------------------------------------------------------- */

static size_t pio_text(char *text, size_t len, size_t cap, const char *name, const pmd85debug_pio *pio)
{
    if (!pio->valid) return len;
    return addf(text, len, cap,
                "  %-8s CWR %02X   out PA %02X  PB %02X  PC %02X\n"
                "  %-8s INTE %X   in  PA %02X  PB %02X  PC %02X\n",
                name, pio->cwr, pio->a, pio->b, pio->c, "", pio->inte, pio->in_a, pio->in_b, pio->in_c);
}

/* The model and the memory map, then the chips. */
static void refresh_io(debugger *d)
{
    static char text[16384], current[16384], decode[2048];
    pmd85debug_io io;
    size_t len = 0;
    int idx;

    if (!pmd85debug_is_paused(d->dbg)) {
        len = addf(text, len, sizeof text, "The machine is running: stop it (F5) to read the chips.");
    } else if (!pmd85debug_io_get(d->dbg, &io)) {
        len = addf(text, len, sizeof text, "(no machine)");
    } else {
        len = addf(text, len, sizeof text, "%s   LEDs %02X%s%s%s\n\nMemory map (as mapped now)\n",
                   pmd85session_model_name(io.model), io.led, io.allram ? "   ALLRAM" : "",
                   io.remapped ? "   remapped" : "", io.in_reset ? "   (reset map)" : "");
        d->mem_map_count = pmd85debug_memory_map(d->dbg, d->mem_map, MEM_REGION_MAX);
        if (d->mem_map_count < 0) d->mem_map_count = 0;
        for (idx = 0; idx < d->mem_map_count; idx++)
            len = addf(text, len, sizeof text, "  %04X-%04X  %s  %s\n", d->mem_map[idx].lo, d->mem_map[idx].hi,
                       d->mem_map[idx].writable ? "RW" : "R-", d->mem_map[idx].name);
        len = addf(text, len, sizeof text, "\n8255 PIOs\n");
        len = pio_text(text, len, sizeof text, "SYS PIO", &io.sys);
        len = pio_text(text, len, sizeof text, "GPIO", &io.gpio);
        len = pio_text(text, len, sizeof text, "ROM PIO", &io.rom);
        if (io.pit[0].valid) {
            len = addf(text, len, sizeof text, "\n8253 timer\n");
            for (idx = 0; idx < 3; idx++)
                len = addf(text, len, sizeof text, "  CT%d  CWR %02X  init %04X  count %04X  G%d O%d%s\n", idx,
                           io.pit[idx].cwr, io.pit[idx].init, io.pit[idx].value, io.pit[idx].gate, io.pit[idx].out,
                           io.pit[idx].counting ? "  run" : "");
        }
        if (io.usart_valid)
            len = addf(text, len, sizeof text, "\n8251 USART (tape)\n  mode %02X  command %02X  status %02X\n",
                       io.usart_mode, io.usart_command, io.usart_status);
        len = addf(text, len, sizeof text, "\nModules and expansions\n");
        if (io.mega_page >= 0) len = addf(text, len, sizeof text, "  MegaModule        page %d\n", io.mega_page);
        else len = addf(text, len, sizeof text, "  MegaModule        -\n");
        if (io.mm256 >= 0) len = addf(text, len, sizeof text, "  256K mapper       page %02X\n", io.mm256);
        else len = addf(text, len, sizeof text, "  256K mapper       -\n");
        len = addf(text, len, sizeof text, "  MIF 85            %s\n  PMD 32            %s\n",
                   io.mif85 ? "fitted" : "-", io.pmd32 ? "fitted" : "-");
        if (io.becker)
            len = addf(text, len, sizeof text, "\nBecker (DriveWire) link   %s   %d byte%s waiting for the CPU\n",
                       io.becker_link ? "up" : "down", io.becker_rx, io.becker_rx == 1 ? "" : "s");
        else
            len = addf(text, len, sizeof text, "\nBecker port: not fitted (FujiNet is off)\n");
        /* the chips decode only some address bits: each register has mirrors */
        decode[0] = '\0';
        pmd85ports_describe(d->dbg, decode, sizeof decode);
        len = addf(text, len, sizeof text, "\nI/O decode (the first match answers; the other ports are mirrors)\n%s",
                   decode);
    }
    if (strcmp(text, current) != 0) {
        memcpy(current, text, sizeof current);
        set_text_at(d->io_text, text, 0);
    }
}

/* The newest accesses, oldest first. The port filter is what the engine
 * records from now on (so a quiet port is not pushed out by the keyboard
 * scan), and what is shown of what it recorded before. Rebuilt only when the
 * log moved on. */
static void refresh_iolog(debugger *d, int force)
{
    static pmd85debug_io_access log[IOLOG_READ];
    static pmd85portfilter filter;
    static char text[IOLOG_READ * 72 + 128];
    char ftext[128], note[160];
    int count, idx, shown = 0, all = 1;
    uint64_t sig = 1469598103934665603ull;
    size_t len = 0;

    d->updating = 1;
    SendMessageA(d->io_on, BM_SETCHECK, pmd85debug_io_log_enabled(d->dbg) ? BST_CHECKED : BST_UNCHECKED, 0);
    d->updating = 0;
    edit_text(d->io_filter, ftext, sizeof ftext);
    /* a port or lo-hi (and their mirrors), =port (that number only), or a name */
    if (!pmd85portfilter_parse(d->dbg, ftext, &filter)) {
        set_label(d->io_note, "Filter: a port (3E), a range (F4-F7), =86 for that number only, or a name "
                              "(SYS PIO). Until then it records as before.");
        return;
    }
    for (idx = 0; idx < 256; idx++) {
        sig = (sig ^ filter.hit[idx]) * 1099511628211ull;
        all &= filter.hit[idx];
    }
    if (sig != d->io_cap_sig) {
        pmd85debug_io_log_set_ports(d->dbg, all ? NULL : filter.hit);
        d->io_cap_sig = sig;
    }
    count = pmd85debug_io_log(d->dbg, log, IOLOG_READ);
    if (count < 0) count = 0;
    sig ^= ((uint64_t)count << 48) ^ (count ? log[0].tstates : 0);
    if (!force && d->io_ok && sig == d->io_sig) return;
    d->io_sig = sig;
    d->io_ok = 1;
    text[0] = '\0';
    for (idx = count - 1; idx >= 0; idx--) {
        const char *name;
        char port[16], value[16];
        if (!filter.hit[log[idx].port]) continue;
        name = pmd85debug_port_name(d->dbg, log[idx].port);
        pmd85debug_format_hex(d->dbg, log[idx].port, 2, port, sizeof port);
        pmd85debug_format_hex(d->dbg, log[idx].value, 2, value, sizeof value);
        len = addf(text, len, sizeof text, "%14llu  %04X  %-3s %-5s = %-5s  %s\n",
                   (unsigned long long)log[idx].tstates, log[idx].pc, log[idx].out ? "OUT" : "IN", port, value,
                   name ? name : "");
        shown++;
    }
    if (!shown)
        len = addf(text, len, sizeof text, "%s", pmd85debug_io_log_enabled(d->dbg)
                                                     ? "(nothing yet: it records while the debugger is open)"
                                                     : "The I/O log is off.");
    set_text_at(d->io_log, text, 1);
    if (all) snprintf(note, sizeof note, "%d access%s (the newest %d kept)", shown, shown == 1 ? "" : "es", IOLOG_READ);
    else snprintf(note, sizeof note, "%d access%s (only these ports are recorded, the newest %d kept)", shown,
                  shown == 1 ? "" : "es", IOLOG_READ);
    set_label(d->io_note, note);
}

/* The symbol table, filtered by the box: address and name, in the engine's
 * order (address, then name). The indices are fetched afresh every time: the
 * engine reorders them when symbols are loaded or cleared. */
static void refresh_symbols(debugger *d)
{
    char filter[96], signature[128], count_text[160], info[160];
    int total, shown, idx;

    edit_text(d->sym_filter, filter, sizeof filter);
    total = pmd85debug_symbols_count(d->dbg);
    shown = pmd85debug_symbols_filter(d->dbg, strip(filter), d->sym_indices, SYMBOL_MAX);
    if (shown < 0) shown = 0;
    snprintf(signature, sizeof signature, "%d %d %d %s", total, shown, (int)pmd85debug_hex_style(d->dbg), filter);
    info[0] = '\0';
    pmd85debug_monitor_symbols_info(d->dbg, info, sizeof info);
    if (info[0] >= 'a' && info[0] <= 'z') info[0] = (char)(info[0] - 'a' + 'A');
    set_label(d->sym_info, info);
    if (d->sym_shown >= 0 && strcmp(signature, d->sym_sig) == 0 && !d->sym_force) return;
    d->sym_force = 0;
    snprintf(d->sym_sig, sizeof d->sym_sig, "%s", signature);
    d->sym_shown = shown;
    SendMessageA(d->sym_list, WM_SETREDRAW, FALSE, 0);
    SendMessageA(d->sym_list, LVM_DELETEALLITEMS, 0, 0);
    for (idx = 0; idx < shown; idx++) {
        uint16_t address = 0;
        char name[96], address_text[16];
        LVITEMA item;
        if (!pmd85debug_symbols_get(d->dbg, d->sym_indices[idx], &address, name, sizeof name)) continue;
        pmd85debug_format_hex(d->dbg, address, 4, address_text, sizeof address_text);
        memset(&item, 0, sizeof item);
        item.mask = LVIF_TEXT | LVIF_PARAM;
        item.iItem = idx;
        item.pszText = address_text;
        item.lParam = address;      /* the row's own address: the text is in the hex style */
        SendMessageA(d->sym_list, LVM_INSERTITEMA, 0, (LPARAM)&item);
        lv_set(d->sym_list, idx, 1, name);
    }
    SendMessageA(d->sym_list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(d->sym_list, NULL, TRUE);
    snprintf(count_text, sizeof count_text, "%d of %d symbol%s", shown, total, total == 1 ? "" : "s");
    set_label(d->sym_count, count_text);
}

/* ---- trace ------------------------------------------------------------------------ */

/* The engine's one ring (newest first): followed while the machine runs, and
 * read whole at a stop; the newest HIST_SHOWN matching entries, oldest
 * first. */
static void hist_refresh(debugger *d, int force)
{
    static pmd85debug_trace_entry ring[HIST_RING];
    static int hit[HIST_SHOWN];
    static char text[HIST_SHOWN * 120];
    const int on = pmd85debug_trace_enabled(d->dbg);
    const int total = pmd85debug_trace_count(d->dbg);
    uint16_t lo = 0, hi = 0xFFFF;
    int filter = PMD85DEBUG_TRACE_ALL, n, i, shown = 0;
    uint64_t sig;
    size_t len = 0;
    char note[120], range[96], err[96];

    {                                        /* the Record button follows the engine */
        const int was = SendMessageA(d->h_rec, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (was != (on != 0)) {
            SendMessageA(d->h_rec, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
            InvalidateRect(d->h_rec, NULL, FALSE);
        }
    }
    switch ((int)SendMessageA(d->h_filter, CB_GETCURSEL, 0, 0)) {
    case 1: filter = PMD85DEBUG_TRACE_BRANCHES; break;
    case 3: filter = PMD85DEBUG_TRACE_IO; break;
    case 2:
        edit_text(d->h_range, range, sizeof range);
        if (parse_range_ui(d, range, &lo, &hi, err, sizeof err)) filter = PMD85DEBUG_TRACE_RANGE;
        else {
            set_label(d->h_note, err);
            return;
        }
        break;
    default: break;
    }
    n = total > 0 ? pmd85debug_trace_read(d->dbg, ring, HIST_RING) : 0;
    /* what the view shows depends on the newest entry, the count and the filter */
    sig = (uint64_t)n * 1000003u + (n ? ring[0].tstates * 31u + ring[0].pc : 0) + (uint64_t)filter * 7919u +
          lo * 131u + hi + (uint64_t)on * 17u;
    if (!force && d->h_ok && sig == d->h_sig) return;
    d->h_sig = sig;
    d->h_ok = 1;
    for (i = 0; i < n && shown < HIST_SHOWN; i++)       /* newest matches first */
        if (pmd85debug_trace_match(&ring[i], filter, lo, hi)) hit[shown++] = i;
    text[0] = '\0';
    for (i = shown - 1; i >= 0; i--) {                   /* oldest first */
        char line[160];
        pmd85debug_trace_format(d->dbg, &ring[hit[i]], line, sizeof line);
        len = addf(text, len, sizeof text, "%s\n", line);
    }
    if (!shown) len = addf(text, len, sizeof text, on ? "(nothing recorded yet)" : "(recording is off: press Record)");
    set_text_at(d->h_text, text, 1);
    if (!on && n == 0) snprintf(note, sizeof note, "recording off");
    else snprintf(note, sizeof note, "%s%d instruction%s recorded, %d shown", on ? "Recording. " : "", n, n == 1 ? "" : "s",
                  shown);
    set_label(d->h_note, note);
}

/* An exchange's bytes as the Becker port's own debug dump has them: a line
 * per 16 bytes in one direction, OUT: (PMD to FujiNet) or IN: (back), a gap
 * after the eighth, then the bytes as text. A direction up to 16 bytes past
 * PMD85_FUJI_DIR (a 256-byte payload and its command) is shown whole; a
 * longer one stops there with a count of the rest. */
static size_t dump_packet(char *text, size_t len, size_t cap, const pmd85_fuji_packet *p)
{
    const int in_total = p->length > 0 ? p->length : 0;
    const int total[2] = { in_total, p->nbytes - in_total };   /* [1]: out */
    int limit[2], shown[2] = { 0, 0 }, at = 0, dir;
    for (dir = 0; dir < 2; dir++) limit[dir] = total[dir] <= PMD85_FUJI_KEEP ? total[dir] : PMD85_FUJI_DIR;
#define OUT_AT(i) ((p->out_bits[(i) / 8] >> ((i) % 8)) & 1)
    while (at < p->nkept) {
        const int out = OUT_AT(at);
        int run = 0, col;
        uint8_t line[16];
        char ascii[17];
        /* one line: up to 16 bytes that went the same way */
        while (at < p->nkept && run < 16 && OUT_AT(at) == out) {
            if (shown[out] < limit[out]) {
                line[run++] = p->data[at];
                shown[out]++;
            }
            at++;
            if (shown[out] == limit[out]) break;
        }
        if (run) {
            len = addf(text, len, cap, out ? "  OUT: " : "  IN:  ");
            for (col = 0; col < 16; col++) {
                if (col == 8) len = addf(text, len, cap, " ");
                if (col < run) {
                    len = addf(text, len, cap, "%02X ", line[col]);
                    ascii[col] = (line[col] >= 0x20 && line[col] < 0x7F) ? (char)line[col] : '.';
                } else {
                    len = addf(text, len, cap, "   ");   /* keeps the text column in line */
                }
            }
            ascii[run] = '\0';
            len = addf(text, len, cap, " %s\n", ascii);
        }
        if (shown[out] == limit[out] && total[out] > limit[out]) {
            len = addf(text, len, cap, "        \xe2\x80\xa6 %d more %s byte%s\n", total[out] - limit[out],
                       out ? "OUT" : "IN", total[out] - limit[out] == 1 ? "" : "s");
            limit[out] = -1;   /* said once; nothing more of it is shown */
        }
    }
#undef OUT_AT
    return len;
}

/* The packet log is rebuilt only when it changed: a new packet, or a
 * repeat (which moves the newest serial on), or the READY filter. */
static void refresh_fujinet(debugger *d, int force)
{
    static pmd85_fuji_packet p[TRACE_MAX];
    static char t[TRACE_MAX * 2600 + 128];   /* an entry with two whole directions is ~2400 */
    static char state[4096];
    char note[200];
    size_t len = 0;
    const int count = pmd85debug_fujinet_trace(d->dbg, p, TRACE_MAX);
    const int hide = SendMessageA(d->fuji_hide, BM_GETCHECK, 0, 0) == BST_CHECKED;
    int idx, follow, shown = 0;

    if (!pmd85session_fujinet_running(d->session) && !pmd85session_fujinet_external(d->session)) {
        snprintf(note, sizeof note, "FujiNet is off (Settings \xe2\x96\xb8 Preferences \xe2\x96\xb8 FujiNet).");
    } else {
        snprintf(note, sizeof note, "%s FujiNet on the Becker port %s, %s.",
                 pmd85session_fujinet_external(d->session) ? "External" : "Built-in",
                 pmd85session_becker_endpoint(d->session),
                 pmd85session_fujinet_link(d->session) ? "connected" : "not connected");
    }
    set_label(d->fuji_note, note);
    state[0] = '\0';
    pmd85debug_fujinet_state(d->dbg, state, (int)sizeof state);
    set_text_at(d->fuji_state, state, 0);

    if (!force && count == d->fuji_count && (count == 0 || p[count - 1].serial == d->fuji_last)) return;
    follow = force || d->fuji_count < 0 || edit_at_end(d, d->fuji_text);
    d->fuji_count = count;
    d->fuji_last = count > 0 ? p[count - 1].serial : 0;
    t[0] = '\0';
    for (idx = 0; idx < count && len + 2400 < sizeof t; idx++) {
        if (hide && pmd85debug_fujinet_is_ready(&p[idx])) continue;
        len = addf(t, len, sizeof t, "%s%s", shown++ ? "\n" : "", p[idx].text);
        if (p[idx].repeat > 1) len = addf(t, len, sizeof t, " \xc3\x97%u", p[idx].repeat);
        len = addf(t, len, sizeof t, "\n");
        len = dump_packet(t, len, sizeof t, &p[idx]);
    }
    if (shown == 0)
        len = addf(t, len, sizeof t, "%s", count ? "(only READY probes since the trace was cleared)"
                                               : "(no DriveWire traffic since the trace was cleared)");
    set_text_at(d->fuji_text, t, follow);
}

static void resync(debugger *d);

/* One tab's contents. */
static void refresh_tab(debugger *d, int page)
{
    switch (page) {
    case TAB_DISASM: refresh_disasm(d); break;
    case TAB_MEMORY: refresh_mem(d); break;
    case TAB_BREAKS: refresh_bps(d); break;
    case TAB_WATCHES: refresh_watches(d); break;
    case TAB_IO:
        refresh_io(d);
        refresh_iolog(d, 0);
        break;
    case TAB_TRACE: hist_refresh(d, 0); break;
    case TAB_SYMBOLS: refresh_symbols(d); break;
    case TAB_FUJINET: refresh_fujinet(d, 0); break;
    default: break;
    }
}

/* The registers strip, and every tab on screen (the one the tab control
 * shows and the popped-out ones); the others catch up when they are shown. */
static void refresh_visible(debugger *d)
{
    int page;
    refresh_cpu(d);
    for (page = 0; page < TAB_COUNT; page++)
        if (page_visible(d, page)) refresh_tab(d, page);
}

/* At a stop the console says why, as the other frontends' do. */
static void console_stop(debugger *d, const pmd85debug_stop *stop)
{
    char line[200];
    if (!stop->reason[0]) return;
    snprintf(line, sizeof line, "\xe2\x80\x94 %s", stop->reason);
    console_output(d, line);
}

/* After anything that may have moved the engine: the status and the tab
 * showing follow it. */
static void resync(debugger *d)
{
    pmd85debug_stop stop;
    pmd85debug_stop_snapshot(d->dbg, &stop);
    if (stop.paused && !d->was_stopped) console_stop(d, &stop);
    d->was_stopped = stop.paused;
    d->seen_gen = pmd85debug_generation(d->dbg);
    d->running_ticks = 0;
    d->h_ticks = 0;
    /* a new stop brings every view to the spot: the Disassembly back to the
     * PC, wherever it was scrolled, the Memory dump to the PC's row, the
     * Trace to its newest line (it follows the end of its text when rebuilt) */
    if (stop.serial != d->stop_serial) {
        d->stop_serial = stop.serial;
        d->recentre = 1;
        d->mem_recentre = 1;
        d->h_ok = 0;
    }
    refresh_status(d);
    refresh_visible(d);
}

/* A step takes microseconds: a moment's wait for the stop keeps the window
 * from flashing "Running" in between. */
static void settle_and_sync(debugger *d, int expect_stop)
{
    int idx;
    d->notice[0] = '\0';        /* the machine moved: its new state replaces a notice */
    for (idx = 0; expect_stop && idx < 40 && !pmd85debug_is_paused(d->dbg); idx++)
        Sleep(1);
    resync(d);
}

static void tick(debugger *d)
{
    unsigned gen;
    int stopped;
    if (!IsWindowVisible(d->hwnd)) return;
    /* showing across a session restart: the engine comes up with the machine */
    if (!pmd85debug_is_engaged(d->dbg) && pmd85session_is_running(d->session)) {
        pmd85debug_set_engaged(d->dbg, 1);
        pmd85debug_pause(d->dbg);
        d->bp_sig_ok = 0;
        settle_and_sync(d, 1);
        return;
    }
    if (d->notice[0] && !notice_showing(d)) {
        d->notice[0] = '\0';
        refresh_status(d);
    }
    gen = pmd85debug_generation(d->dbg);
    stopped = pmd85debug_is_paused(d->dbg) != 0;
    if (gen != d->seen_gen || stopped != d->was_stopped) {
        if (stopped != d->was_stopped) d->notice[0] = '\0';   /* a stop (or a go) says so at once */
        resync(d);
    } else if (!stopped) {
        int page;
        if (++d->running_ticks >= 5) {
            /* running: the live values of the tabs showing, twice a second
             * (the Trace has its own, faster, beat) */
            d->running_ticks = 0;
            refresh_status(d);
            refresh_cpu(d);
            for (page = 0; page < TAB_COUNT; page++)
                if (page_visible(d, page) && page != TAB_TRACE && page != TAB_IO)
                    refresh_tab(d, page);
        }
        if (page_visible(d, TAB_IO)) refresh_iolog(d, 0);
        if (++d->h_ticks >= HIST_TICKS) {
            d->h_ticks = 0;
            if (page_visible(d, TAB_TRACE)) hist_refresh(d, 0);
        }
    }
}

/* ---- actions ------------------------------------------------------------------ */

static void on_run(debugger *d)
{
    const int paused = pmd85debug_is_paused(d->dbg);
    if (paused) pmd85debug_resume(d->dbg);
    else pmd85debug_pause(d->dbg);
    settle_and_sync(d, !paused);
}

static void on_run_to(debugger *d)
{
    if (d->selected < 0) {
        toast(d, "Select a disassembly line to run to");
        return;
    }
    pmd85debug_run_to(d->dbg, (uint16_t)d->selected);
    settle_and_sync(d, 1);
}

/* A breakpoint on a disassembly address; the lines on screen follow at once,
 * even when the machine runs and they are those of the last stop. */
static void toggle_breakpoint(debugger *d, int addr)
{
    static pmd85debug_breakpoint list[MAX_BPS];
    const int n = pmd85debug_breakpoints_list(d->dbg, list, MAX_BPS);
    int idx;
    /* a click on a breakpoint that is switched off (the hollow dot) switches it
     * back on; otherwise the breakpoint is set or removed */
    for (idx = 0; idx < n; idx++)
        if (list[idx].type == PMD85DEBUG_BP_EXEC && !list[idx].enabled && (uint32_t)addr >= list[idx].start &&
            (uint32_t)addr <= list[idx].end) {
            pmd85debug_breakpoint_enable(d->dbg, list[idx].id, 1);
            resync(d);
            return;
        }
    pmd85debug_breakpoint_toggle(d->dbg, (uint16_t)addr);
    for (idx = 0; idx < d->line_count; idx++)
        if (d->lines[idx].address == addr) {
            d->lines[idx].has_breakpoint = pmd85debug_breakpoint_is_set(d->dbg, (uint16_t)addr);
            d->lines[idx].bp_disabled = 0;
        }
    resync(d);
}

/* F9: the breakpoint on the selected disassembly line. */
static void on_toggle_bp(debugger *d)
{
    if (d->selected < 0) {
        toast(d, "Select a disassembly line first");
        return;
    }
    toggle_breakpoint(d, d->selected);
}

static void on_console(debugger *d)
{
    static char out[65536];
    char buf[256], line[300], *cmd;
    const int was = pmd85debug_is_paused(d->dbg);

    edit_text(d->con_in, buf, sizeof buf);
    cmd = strip(buf);
    if (!*cmd) return;
    /* history: the newest last, no repeats of the one before */
    if (d->nhistory == 0 || strcmp(d->history[d->nhistory - 1], cmd) != 0) {
        if (d->nhistory == HISTORY_MAX) {
            memmove(d->history[0], d->history[1], sizeof d->history[0] * (HISTORY_MAX - 1));
            d->nhistory--;
        }
        snprintf(d->history[d->nhistory++], sizeof d->history[0], "%s", cmd);
    }
    d->history_pos = d->nhistory;
    snprintf(line, sizeof line, "> %s\n", cmd);
    edit_to_end(d->con_out);     /* a command brings the reader back down */
    console_append(d, line);

    out[0] = '\0';
    pmd85debug_command(d->dbg, cmd, out, sizeof out);
    SetWindowTextA(d->con_in, "");
    console_output(d, out);
    settle_and_sync(d, was);
}

/* Up and Down walk the commands already run; past the newest is an empty
 * line again. */
static void history_step(debugger *d, int newer)
{
    int len;
    if (d->nhistory == 0) return;
    d->history_pos += newer ? 1 : -1;
    if (d->history_pos < 0) d->history_pos = 0;
    if (d->history_pos >= d->nhistory) {
        d->history_pos = d->nhistory;
        SetWindowTextA(d->con_in, "");
        return;
    }
    SetWindowTextA(d->con_in, d->history[d->history_pos]);
    len = GetWindowTextLengthA(d->con_in);
    SendMessageA(d->con_in, EM_SETSEL, (WPARAM)len, (LPARAM)len);
}

/* Tab: the engine completes the end of the line; one answer takes its
 * place, several are listed (and the part they share is typed). */
static void complete_console(debugger *d)
{
    char text[256], comps[4096], common[256] = "", line[256];
    char *sp, *cur, *nl;
    int n, first = 1;
    edit_text(d->con_in, text, sizeof text);
    n = pmd85debug_completions(d->dbg, text, comps, sizeof comps);
    if (n <= 0) return;
    for (cur = comps; *cur; cur = nl ? nl + 1 : cur + strlen(cur)) {
        int k = 0;
        nl = strchr(cur, '\n');
        snprintf(line, sizeof line, "%.*s", nl ? (int)(nl - cur) : (int)strlen(cur), cur);
        if (!line[0]) continue;
        if (first) {
            snprintf(common, sizeof common, "%s", line);
            first = 0;
        } else {
            while (common[k] && line[k] && common[k] == line[k]) k++;
            common[k] = '\0';
        }
    }
    if (n > 1) console_append(d, comps);
    sp = strrchr(text, ' ');
    if ((int)strlen(common) < (int)strlen(sp ? sp + 1 : text))
        snprintf(common, sizeof common, "%s", sp ? sp + 1 : text);   /* never shorter than typed */
    if (sp) sp[1] = '\0'; else text[0] = '\0';
    {
        char joined[600];
        snprintf(joined, sizeof joined, "%s%s%s", text, common, n == 1 ? " " : "");
        SetWindowTextA(d->con_in, joined);
        SendMessageA(d->con_in, EM_SETSEL, (WPARAM)strlen(joined), (LPARAM)strlen(joined));
    }
}

/* A register box: set while paused, refused with a notice otherwise. */
static void on_reg(debugger *d, int idx)
{
    char buf[32];
    long value;
    edit_text(d->reg[idx], buf, sizeof buf);
    if (!parse_hexish(d, buf, &value))
        toast(d, "Not a number (hex, or an expression)");
    else if (!pmd85debug_is_paused(d->dbg))
        toast(d, "Stop the machine to edit the registers");
    else if (!pmd85debug_regs_set(d->dbg, k_reg_ids[idx], (unsigned)value))
        toast(d, "That register cannot be set");
    else if (idx == 0)
        d->recentre = 1;        /* a new PC: the Disassembly follows */
    SetFocus(d->hwnd);
    resync(d);
}

static void on_check(debugger *d, int idx)
{
    if (d->updating) return;
    if (!pmd85debug_is_paused(d->dbg)) {
        toast(d, "Stop the machine to edit the flags");
        refresh_cpu(d);     /* the box goes back to the CPU's */
        return;
    }
    pmd85debug_flag_set(d->dbg, k_chk_masks[idx], SendMessageA(d->chk[idx], BM_GETCHECK, 0, 0) == BST_CHECKED);
    resync(d);
}

/* Go to: an address, symbol or range in the space showing; the dump from
 * just above it, the bytes found highlighted and scrolled to. */
static void on_mem_goto(debugger *d)
{
    char buf[64], err[96];
    uint32_t lo, hi;
    edit_text(d->mem_goto, buf, sizeof buf);
    if (!parse_in_space(d, d->mem_sp, buf, &lo, &hi, err, sizeof err)) {
        d->mem_hl = 0;
        refresh_mem(d);
        toast(d, err);
        return;
    }
    if (lo >= d->mem_size) {
        toast(d, "That is past the end of the space");
        return;
    }
    show_in_memory(d, d->mem_sp, lo, hi);
}

/* Find Next / Find Previous: from the highlighted bytes on (or back), else
 * from the top of the space; the machine must be paused. */
static void on_search(debugger *d, int backward)
{
    char text[200];
    uint8_t pat[PMD85SEARCH_MAX], mask;
    uint32_t found, from;
    int count = 0, flags = 0, result;
    edit_text(d->srch_entry, text, sizeof text);
    if (!pmd85search_parse((int)SendMessageA(d->srch_kind, CB_GETCURSEL, 0, 0), text, pat, &count, &mask, &flags) ||
        count <= 0) {
        set_label(d->srch_note, "Type hex bytes (86 41) or some text");
        return;
    }
    if (!pmd85debug_is_paused(d->dbg)) {
        set_label(d->srch_note, "Stop the machine first");
        return;
    }
    from = d->mem_hl ? (backward ? d->mem_hl_lo : d->mem_hl_lo + 1) : 0;
    result = pmd85debug_search_next(d->dbg, d->mem_sp, pat, count, mask, flags, from, backward, &found);
    if (result > 0) {
        char note[64], hex[16];
        pmd85debug_format_hex(d->dbg, found, 4, hex, sizeof hex);
        snprintf(note, sizeof note, "Found at %s", hex);
        set_label(d->srch_note, note);
        show_in_memory(d, d->mem_sp, found, found + (uint32_t)count - 1);
    } else {
        set_label(d->srch_note, result < 0 ? "Stop the machine first" : "Not found");
    }
}

/* "address value [value...]": bytes into the space showing from the address on. */
static void on_mem_write(debugger *d)
{
    char buf[256], err[96], *tok, *save = NULL, msg[160];
    uint8_t bytes[64];
    uint32_t lo, hi;
    int count = 0, stored;
    edit_text(d->mem_write, buf, sizeof buf);
    tok = strtok_s(buf, " \t,", &save);
    if (!tok) return;
    if (!parse_in_space(d, d->mem_sp, tok, &lo, &hi, err, sizeof err)) {
        toast(d, err);
        return;
    }
    while ((tok = strtok_s(NULL, " \t,", &save)) != NULL) {
        long value;
        if (!parse_hexish(d, tok, &value) || value < 0 || value > 0xFF) {
            toast(d, "A value is a byte (00-FF)");
            return;
        }
        if (lo + (uint32_t)count >= d->mem_size || count >= (int)sizeof bytes) {
            toast(d, "That is past the end of the space");
            return;
        }
        bytes[count++] = (uint8_t)value;
    }
    if (!count) {
        toast(d, "Poke takes an address and hex bytes, e.g. 0100 41 42");
        return;
    }
    if (!pmd85debug_is_paused(d->dbg)) {
        toast(d, "Stop the machine to poke memory");
        return;
    }
    stored = pmd85debug_mem_write(d->dbg, d->mem_sp, lo, bytes, count);
    if (stored < count) {
        snprintf(msg, sizeof msg, "Only RAM takes a poke: ROM was skipped");
    } else {
        char hex[16];
        pmd85debug_format_hex(d->dbg, lo, 4, hex, sizeof hex);
        snprintf(msg, sizeof msg, "Wrote %d byte%s at %s", stored, stored == 1 ? "" : "s", hex);
    }
    toast(d, msg);
    resync(d);
}

static void on_jump(debugger *d)
{
    char buf[64], err[96];
    int addr;
    edit_text(d->jump, buf, sizeof buf);
    addr = resolve_addr(d, buf, err, sizeof err);
    if (addr < 0) {
        toast(d, err);
        return;
    }
    SendMessageA(d->follow_pc, BM_SETCHECK, BST_UNCHECKED, 0);
    d->disasm_top = addr;
    d->selected = addr;
    refresh_disasm(d);
}

/* The selected breakpoint row's index, or -1. */
static int bp_selected(debugger *d)
{
    const int idx = (int)SendMessageA(d->bp_list, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED);
    return idx >= 0 && idx < d->nbps ? idx : -1;
}

static void on_bp_remove(debugger *d)
{
    const int idx = bp_selected(d);
    if (idx < 0) {
        set_label(d->bp_msg, "Select a breakpoint to remove");
        return;
    }
    set_label(d->bp_msg, "");
    pmd85debug_breakpoint_remove(d->dbg, d->bps[idx].id);
    resync(d);
}

/* The type takes an address, a symbol or a port; the end is optional; the
 * condition is an expression the engine checks. Exact applies to the port
 * types only. */
static void on_bp_add(debugger *d)
{
    char first[64], last[64], cond[256], err[160];
    uint32_t start, end, lo, hi;
    int sel, id, type;
    edit_text(d->bp_start, first, sizeof first);
    edit_text(d->bp_end, last, sizeof last);
    edit_text(d->bp_cond, cond, sizeof cond);
    sel = (int)SendMessageA(d->bp_type, CB_GETCURSEL, 0, 0);
    if (sel < 0 || sel >= NBPTYPES) sel = 0;
    type = k_bp_type_ids[sel];
    if (!parse_in_space(d, PMD85DEBUG_SPACE_CPU, first, &lo, &hi, err, sizeof err)) {
        set_label(d->bp_msg, err);
        return;
    }
    start = lo;
    end = hi;
    if (strip(last)[0]) {
        if (!parse_in_space(d, PMD85DEBUG_SPACE_CPU, last, &lo, &hi, err, sizeof err)) {
            set_label(d->bp_msg, err);
            return;
        }
        end = lo;
    }
    if (end < start) {
        set_label(d->bp_msg, "The end comes before the start");
        return;
    }
    if ((type & PMD85DEBUG_BP_IO) && SendMessageA(d->bp_exact, BM_GETCHECK, 0, 0) == BST_CHECKED)
        type |= PMD85DEBUG_BP_EXACT;
    id = pmd85debug_breakpoint_add(d->dbg, type, start, end, strip(cond));
    if (id < 0) {
        set_label(d->bp_msg, (type & PMD85DEBUG_BP_IO)
                                 ? "The breakpoint was refused (a port is 0-FF; does the condition parse?)"
                                 : "The breakpoint was refused (does the condition parse?)");
        return;
    }
    set_label(d->bp_msg, "");
    SetWindowTextA(d->bp_start, "");
    SetWindowTextA(d->bp_end, "");
    SetWindowTextA(d->bp_cond, "");
    resync(d);
}

/* The type decides what the boxes take: a port, and Exact, for the port types. */
static void on_bp_type(debugger *d)
{
    const int sel = (int)SendMessageA(d->bp_type, CB_GETCURSEL, 0, 0);
    const int port = sel >= BP_FIRST_PORT;
    EnableWindow(d->bp_exact, port);
    SendMessageW(d->bp_start, EM_SETCUEBANNER, TRUE, (LPARAM)(port ? L"port: 3E, or F4" : L"C000h / symbol"));
    SendMessageW(d->bp_end, EM_SETCUEBANNER, TRUE, (LPARAM)L"(end)");
}

static int pick_file(debugger *d, int save, const char *title, const char *filter, char *path, DWORD pathsz)
{
    OPENFILENAMEA ofn;
    memset(&ofn, 0, sizeof ofn);
    path[0] = '\0';
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = d->hwnd;
    ofn.lpstrFile = path;
    ofn.nMaxFile = pathsz;
    ofn.lpstrTitle = title;
    ofn.lpstrFilter = filter;
    if (save) {
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        return GetSaveFileNameA(&ofn) ? 1 : 0;
    }
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    return GetOpenFileNameA(&ofn) ? 1 : 0;
}

static void goto_tab(debugger *d, int page);

static void on_symbols(debugger *d)
{
    char path[MAX_PATH], msg[512];
    int count;
    if (!pick_file(d, 0, "Load symbols",
                   "Symbol files (*.sym;*.map;*.txt)\0*.sym;*.map;*.txt\0All files\0*.*\0\0",
                   path, sizeof path))
        return;
    count = pmd85debug_symbols_load(d->dbg, path);
    if (count < 0) snprintf(msg, sizeof msg, "Could not open %s", base_name(path));
    else if (count == 0) snprintf(msg, sizeof msg, "No symbols found in %s", base_name(path));
    else snprintf(msg, sizeof msg, "Loaded %d symbol%s from %s", count, count == 1 ? "" : "s", base_name(path));
    d->sym_force = 1;
    say(d, msg);
    resync(d);
}

static void on_clear_symbols(debugger *d)
{
    pmd85debug_symbols_clear(d->dbg);
    d->sym_force = 1;
    d->bp_sig_ok = 0;
    say(d, "Symbols cleared (the built-in ones stay)");
    resync(d);
}

static void on_clear_breakpoints(debugger *d)
{
    pmd85debug_breakpoint_clear_all(d->dbg);
    set_label(d->bp_msg, "");
    resync(d);
}

/* "Break at:" -- a symbol or an address, Enter: an execute breakpoint. */
static void on_break_at(debugger *d)
{
    char text[96], err[96], msg[160];
    int address;
    edit_text(d->break_at, text, sizeof text);
    address = resolve_addr(d, text, err, sizeof err);
    if (address < 0) {
        toast(d, err);
        return;
    }
    if (!pmd85debug_breakpoint_is_set(d->dbg, (uint16_t)address))
        pmd85debug_breakpoint_toggle(d->dbg, (uint16_t)address);
    {
        char hex[16];
        pmd85debug_format_hex(d->dbg, (unsigned)address, 4, hex, sizeof hex);
        snprintf(msg, sizeof msg, "Breakpoint at %s", hex);
    }
    SetWindowTextA(d->break_at, "");
    toast(d, msg);
    resync(d);
}

/* The address of the selected Symbols row, from the row itself: the engine's
 * table order is not stable between the listing and the click (a lookup can
 * move entries), and the row's text is in the hex style. */
static int symbol_row_address(debugger *d, unsigned *address)
{
    const int row = (int)SendMessageA(d->sym_list, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED);
    LVITEMA item;
    if (row < 0 || row >= d->sym_shown) return 0;
    memset(&item, 0, sizeof item);
    item.mask = LVIF_PARAM;
    item.iItem = row;
    if (!SendMessageA(d->sym_list, LVM_GETITEMA, 0, (LPARAM)&item)) return 0;
    *address = (unsigned)item.lParam & 0xFFFF;
    return 1;
}

/* A symbol row (double-click, Enter, the button) goes to its address in the Disassembly. */
static void on_symbol_activate(debugger *d)
{
    unsigned address;
    char text[32];
    if (!symbol_row_address(d, &address)) {
        toast(d, "Select a symbol first");
        return;
    }
    snprintf(text, sizeof text, "$%04X", address & 0xFFFF);
    goto_tab(d, TAB_DISASM);
    SetWindowTextA(d->jump, text);
    on_jump(d);
}

/* The symbol row's address as an execute breakpoint. */
static void on_symbol_break(debugger *d)
{
    unsigned address;
    char msg[64];
    if (!symbol_row_address(d, &address)) {
        toast(d, "Select a symbol first");
        return;
    }
    if (!pmd85debug_breakpoint_is_set(d->dbg, (uint16_t)address)) pmd85debug_breakpoint_toggle(d->dbg, (uint16_t)address);
    {
        char hex[16];
        pmd85debug_format_hex(d->dbg, address & 0xFFFF, 4, hex, sizeof hex);
        snprintf(msg, sizeof msg, "Breakpoint at %s", hex);
    }
    toast(d, msg);
    resync(d);
}

/* ---- watches, trace and history ---------------------------------------------------- */

static void on_watch_add(debugger *d)
{
    char text[96];
    edit_text(d->wt_entry, text, sizeof text);
    if (pmd85watch_add(strip(text), PMD85DEBUG_SPACE_CPU) < 0) {
        set_label(d->wt_msg, pmd85watch_count() >= PMD85WATCH_MAX ? "The watch list is full"
                                                                   : "Type an address, a symbol, an expression or a range");
        return;
    }
    set_label(d->wt_msg, "");
    SetWindowTextA(d->wt_entry, "");
    refresh_watches(d);
}

static int watch_selected(debugger *d)
{
    const int i = (int)SendMessageA(d->wt_list, LB_GETCURSEL, 0, 0);
    return i >= 0 && i < pmd85watch_count() ? i : -1;
}

static void on_watch_remove(debugger *d)
{
    const int i = watch_selected(d);
    if (i < 0) {
        set_label(d->wt_msg, "Select a watch to remove");
        return;
    }
    set_label(d->wt_msg, "");
    pmd85watch_remove(i);
    refresh_watches(d);
}

static void goto_tab(debugger *d, int page);

/* The selected watch's bytes in the Memory tab, in the space it was made in. */
static void on_watch_memory(debugger *d)
{
    uint32_t lo, hi;
    const int i = watch_selected(d);
    if (i < 0) {
        set_label(d->wt_msg, "Select a watch first");
        return;
    }
    if (!pmd85watch_range(d->dbg, i, &lo, &hi)) {
        set_label(d->wt_msg, "That watch does not resolve to an address");
        return;
    }
    set_label(d->wt_msg, "");
    goto_tab(d, TAB_MEMORY);
    show_in_memory(d, pmd85watch_space(i), lo, hi);
}

/* A write breakpoint over a range of a space that stops only when the value
 * changes. */
static int break_on_change(debugger *d, int space, uint32_t lo, uint32_t hi, char *err, int errsz)
{
    const int id = pmd85debug_breakpoint_add(d->dbg, PMD85DEBUG_BP_WRITE, lo, hi, "value != old");
    (void)space;
    if (id < 0) snprintf(err, (size_t)errsz, "That breakpoint could not be set (the table may be full)");
    return id;
}

static void on_watch_break(debugger *d)
{
    uint32_t lo, hi;
    char err[160];
    const int i = watch_selected(d);
    if (i < 0) {
        set_label(d->wt_msg, "Select a watch first");
        return;
    }
    if (!pmd85watch_range(d->dbg, i, &lo, &hi)) {
        set_label(d->wt_msg, "That watch does not resolve to an address");
        return;
    }
    err[0] = '\0';
    if (break_on_change(d, pmd85watch_space(i), lo, hi, err, sizeof err) < 0) {
        set_label(d->wt_msg, err[0] ? err : "That breakpoint could not be set");
        return;
    }
    set_label(d->wt_msg, "Breaking when it changes (see Breakpoints)");
    resync(d);
}

/* Record: the engine's one recorder. */
static void on_record(debugger *d)
{
    pmd85debug_trace_enable(d->dbg, SendMessageA(d->h_rec, BM_GETCHECK, 0, 0) == BST_CHECKED);
    d->h_ok = 0;
    resync(d);
}

static void on_hist_clear(debugger *d)
{
    pmd85debug_trace_clear(d->dbg);
    d->h_ok = 0;
    if (page_visible(d, TAB_TRACE)) hist_refresh(d, 1);
}

static void on_hist_filter(debugger *d)
{
    EnableWindow(d->h_range, SendMessageA(d->h_filter, CB_GETCURSEL, 0, 0) == 2);
    hist_refresh(d, 1);
}

static void on_accept(debugger *d, int id)
{
    if (id >= IDC_REG0 && id <= IDC_REG_LAST) {
        on_reg(d, id - IDC_REG0);
        return;
    }
    switch (id) {
    case IDC_CON_IN: on_console(d); break;
    case IDC_MEM_GOTO: on_mem_goto(d); break;
    case IDC_SRCH_ENTRY: on_search(d, 0); break;
    case IDC_WT_ENTRY: on_watch_add(d); break;
    case IDC_H_RANGE: hist_refresh(d, 1); break;
    case IDC_MEM_WRITE: on_mem_write(d); break;
    case IDC_JUMP: on_jump(d); break;
    case IDC_BREAK_AT: on_break_at(d); break;
    case IDC_BP_START:
    case IDC_BP_END:
    case IDC_BP_COND: on_bp_add(d); break;
    default: break;
    }
}

/* ---- the disassembly -------------------------------------------------------------- */

/* One run of a row's text at a column. */
static void put(debugger *d, HDC dc, int col, int ty, COLORREF fg, const char *text, int len)
{
    SetTextColor(dc, fg);
    TextOutA(dc, S(d, GUTTER_W) + d->mono_w * col, ty, text, len);
}

/* Drawn by hand, one row per line: the breakpoint gutter (a red dot when the
 * breakpoint is enabled, grey when disabled), address, bytes, label,
 * instruction, and the comment (a jump target's label, a port's name); the
 * label and the comment in grey. The selected line takes the system
 * selection colours, the PC's line (applied last, so it wins) is filled with
 * the accent and drawn in white. */
static void paint_disasm(debugger *d, HWND hwnd, HDC dc)
{
    RECT c;
    int i;
    const int paused = pmd85debug_is_paused(d->dbg);
    GetClientRect(hwnd, &c);
    FillRect(dc, &c, GetSysColorBrush(COLOR_WINDOW));
    SelectObject(dc, d->mono);
    SetBkMode(dc, TRANSPARENT);
    if (d->line_count == 0) {
        put(d, dc, 0, 0, GetSysColor(COLOR_GRAYTEXT), "(no disassembly)", 16);
        return;
    }
    for (i = 0; i < d->line_count && i * d->line_h < c.bottom; i++) {
        const pmd85debug_line *l = &d->lines[i];
        const int y = i * d->line_h, ty = y + (d->line_h - d->mono_h) / 2;
        const int is_pc = l->is_pc && paused, sel = l->address == d->selected;
        COLORREF fg = GetSysColor(COLOR_WINDOWTEXT), dim = GetSysColor(COLOR_GRAYTEXT);
        RECT row;
        char text[240];
        int len;
        SetRect(&row, 0, y, c.right, y + d->line_h);
        if (sel) {
            FillRect(dc, &row, GetSysColorBrush(COLOR_HIGHLIGHT));
            fg = dim = GetSysColor(COLOR_HIGHLIGHTTEXT);
        }
        if (is_pc) {
            FillRect(dc, &row, coco_accent_brush());
            fg = dim = COCO_ACCENT_TEXT;
        }
        if (l->has_breakpoint || l->bp_disabled) {
            /* a red dot for an enabled breakpoint, a grey hollow one for a disabled one */
            const int size = d->line_h - S(d, 6) > 4 ? d->line_h - S(d, 6) : 4;
            HGDIOBJ oldb = SelectObject(dc, l->has_breakpoint ? d->bp_on
                                                              : GetStockObject(NULL_BRUSH));
            HPEN grey_pen = CreatePen(PS_SOLID, 2, is_pc ? RGB(0x5a, 0x58, 0x55) : RGB(0x9a, 0x99, 0x96));
            HGDIOBJ oldp = SelectObject(dc, l->has_breakpoint ? GetStockObject(NULL_PEN) : grey_pen);
            Ellipse(dc, S(d, 4), y + (d->line_h - size) / 2, S(d, 4) + size + 1, y + (d->line_h - size) / 2 + size + 1);
            SelectObject(dc, oldp);
            SelectObject(dc, oldb);
            DeleteObject(grey_pen);
        }
        len = snprintf(text, sizeof text, "%04X", l->address);
        put(d, dc, 0, ty, fg, text, len);
        len = snprintf(text, sizeof text, "%.15s", l->bytes);
        put(d, dc, COL_BYTES, ty, fg, text, len);
        len = snprintf(text, sizeof text, "%.*s", LABEL_W, l->label);
        if (len > 0) put(d, dc, COL_LABEL, ty, dim, text, len);
        len = snprintf(text, sizeof text, "%s", l->disasm);
        if (len > (int)sizeof text - 1) len = (int)sizeof text - 1;
        if (len > 0) put(d, dc, COL_DISASM, ty, fg, text, len);
        if (l->comment[0]) {
            len = snprintf(text, sizeof text, "; %s", l->comment);
            if (len > (int)sizeof text - 1) len = (int)sizeof text - 1;
            put(d, dc, COMMENT_COL, ty, dim, text, len);
        }
    }
}

/* A click selects a line (it works while the machine runs, too); a click on
 * the gutter, or a double-click, toggles its breakpoint. The wheel and the
 * keys browse by instructions (and turn Follow PC off). */
static LRESULT CALLBACK disasm_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    debugger *d = g_dbg;
    if (!d) return DefWindowProcA(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT c;
        HDC mem;
        HBITMAP bmp;
        HGDIOBJ oldbmp, oldfont;
        GetClientRect(hwnd, &c);
        mem = CreateCompatibleDC(dc);
        bmp = CreateCompatibleBitmap(dc, c.right > 0 ? c.right : 1, c.bottom > 0 ? c.bottom : 1);
        oldbmp = SelectObject(mem, bmp);
        oldfont = SelectObject(mem, d->mono);
        paint_disasm(d, hwnd, mem);
        BitBlt(dc, 0, 0, c.right, c.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, oldfont);
        SelectObject(mem, oldbmp);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_PRINTCLIENT:
        paint_disasm(d, hwnd, (HDC)wp);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        /* more or fewer rows fit now */
        if (d->disasm == hwnd && page_visible(d, TAB_DISASM)) refresh_disasm(d);
        return 0;
    case WM_GETDLGCODE:
        return DLGC_WANTARROWS;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK: {
        const int line = d->line_h > 0 ? GET_Y_LPARAM(lp) / d->line_h : -1;
        const int gutter = GET_X_LPARAM(lp) < S(d, GUTTER_W);
        SetFocus(hwnd);
        if (line < 0 || line >= d->line_count) return 0;
        d->selected = d->lines[line].address;
        if (gutter ? msg == WM_LBUTTONDOWN : msg == WM_LBUTTONDBLCLK)
            toggle_breakpoint(d, d->lines[line].address);
        else
            InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        const int delta = GET_WHEEL_DELTA_WPARAM(wp);
        int rows = -delta * 3 / WHEEL_DELTA;
        if (!rows) rows = delta > 0 ? -1 : 1;
        SendMessageA(d->follow_pc, BM_SETCHECK, BST_UNCHECKED, 0);
        d->disasm_top = row_address(d, d->disasm_top, rows);
        refresh_disasm(d);
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_PRIOR || wp == VK_NEXT || wp == VK_UP || wp == VK_DOWN) {
            const int half = disasm_rows(d) / 2 > 0 ? disasm_rows(d) / 2 : 1;
            const int rows = wp == VK_PRIOR ? -half : wp == VK_NEXT ? half : wp == VK_UP ? -1 : 1;
            SendMessageA(d->follow_pc, BM_SETCHECK, BST_UNCHECKED, 0);
            d->disasm_top = row_address(d, d->disasm_top, rows);
            refresh_disasm(d);
            return 0;
        }
        break;
    default: break;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

/* ---- edit subclassing ------------------------------------------------------------- */

static WNDPROC g_edit_proc;

/* Enter in a single-line field means "apply this value"; Tab in the console
 * completes and Up/Down recall. None may beep its way through the default
 * handler. */
static LRESULT CALLBACK edit_subclass(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    const int id = (int)GetWindowLongPtrW(hwnd, GWLP_ID);
    if (msg == WM_KEYDOWN && wp == VK_RETURN) {
        PostMessageA(g_dbg->hwnd, WM_DBG_ACCEPT, (WPARAM)id, 0);
        return 0;
    }
    if (msg == WM_CHAR && (wp == '\r' || wp == '\n')) return 0;
    if (id == IDC_CON_IN) {
        if (msg == WM_KEYDOWN && wp == VK_TAB) {
            PostMessageA(g_dbg->hwnd, WM_DBG_TAB, 0, 0);
            return 0;
        }
        if (msg == WM_KEYDOWN && (wp == VK_UP || wp == VK_DOWN)) {
            PostMessageA(g_dbg->hwnd, WM_DBG_HISTORY, wp == VK_DOWN, 0);
            return 0;
        }
        if (msg == WM_CHAR && wp == VK_TAB) return 0;
        if (msg == WM_GETDLGCODE) return DLGC_WANTALLKEYS;
    }
    return CallWindowProcW(g_edit_proc, hwnd, msg, wp, lp);
}

/* ---- construction ----------------------------------------------------------------- */

/* The standard controls are made as Unicode windows, so the engine's UTF-8
 * (the arrows and dashes of its text) shows as it is. */
static HWND child_ex(debugger *d, DWORD ex, const char *cls, const char *text, DWORD style, int id, HFONT font)
{
    wchar_t wcls[64], wtext[512];
    HWND h;
    wide(cls, wcls, 64);
    wide(text, wtext, 512);
    h = CreateWindowExW(ex, wcls, wtext, WS_CHILD | (d->new_parent ? WS_VISIBLE : 0) | style, 0, 0, 10, 10,
                        d->new_parent ? d->new_parent : d->hwnd,
                        (HMENU)(INT_PTR)id,
                        (HINSTANCE)GetWindowLongPtrA(d->hwnd, GWLP_HINSTANCE), NULL);
    SendMessageA(h, WM_SETFONT, (WPARAM)font, TRUE);
    return h;
}

static HWND child(debugger *d, const char *cls, const char *text, DWORD style, int id, HFONT font)
{
    return child_ex(d, 0, cls, text, style, id, font);
}

/* A read-only monospace text view. */
static HWND view(debugger *d, int id, DWORD extra)
{
    HWND h = child(d, "EDIT", "", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | extra,
                   id, d->mono);
    SendMessageA(h, EM_SETLIMITTEXT, 0, 0);
    if (d->nviews < (int)(sizeof d->views / sizeof d->views[0])) d->views[d->nviews++] = h;
    return h;
}

static HWND field(debugger *d, int id, const wchar_t *cue)
{
    HWND h = child(d, "EDIT", "", WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, id, d->mono);
    g_edit_proc = (WNDPROC)SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)edit_subclass);
    if (cue) SendMessageW(h, EM_SETCUEBANNER, TRUE, (LPARAM)cue);
    return h;
}

static HWND label(debugger *d, const char *text, HFONT font, DWORD style)
{
    return child(d, "STATIC", text, style | SS_NOPREFIX, IDC_LABEL_FIRST + d->nlabels++, font);
}

/* A caption or hint, drawn grey. */
static HWND dim_label(debugger *d, const char *text, DWORD style)
{
    HWND h = label(d, text, d->ui, style);
    if (d->ndim < (int)(sizeof d->dim / sizeof d->dim[0])) d->dim[d->ndim++] = h;
    return h;
}

static HWND button(debugger *d, const char *text, int id)
{
    return child(d, "BUTTON", text, BS_PUSHBUTTON | WS_TABSTOP, id, d->ui);
}

static HWND checkbox(debugger *d, const char *text, int id)
{
    return child(d, "BUTTON", text, BS_AUTOCHECKBOX | WS_TABSTOP, id, d->ui);
}

static void size_columns(debugger *d)
{
    static const int widths[3] = { 60, 700, 80 };
    int i;
    for (i = 0; i < 3; i++)
        SendMessageA(d->bp_list, LVM_SETCOLUMNWIDTH, (WPARAM)i, S(d, widths[i]));
}

/* Starts a tab: its container, which the controls made next are children of. */
static void begin_page(debugger *d, int page)
{
    HINSTANCE inst = (HINSTANCE)GetWindowLongPtrA(d->hwnd, GWLP_HINSTANCE);
    d->pg[page] = CreateWindowExA(0, PAGE_CLASS, "", WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, 10, 10,
                                  d->hwnd, NULL, inst, NULL);
    SetWindowLongPtrA(d->pg[page], GWLP_USERDATA, (LONG_PTR)d->hwnd);
    d->new_parent = d->pg[page];
}

/* A tab's label for the tab control ("&" would underline the next letter). */
static void tab_text(int page, char *text, size_t n)
{
    const char *s;
    size_t o = 0;
    for (s = k_tabs[page].label; *s && o < n - 2; s++) {
        if (*s == '&') text[o++] = '&';
        text[o++] = *s;
    }
    text[o] = '\0';
}

static void build_controls(debugger *d)
{
    HINSTANCE inst = (HINSTANCE)GetWindowLongPtrA(d->hwnd, GWLP_HINSTANCE);
    TCITEMA item;
    int idx;

    d->tabs = child(d, "SysTabControl32", "", WS_VISIBLE | WS_CLIPSIBLINGS | WS_TABSTOP, IDC_TABS, d->ui);
    SendMessageA(d->tabs, TCM_SETMINTABWIDTH, 0, S(d, 24));   /* "I/O" no wider than its text */
    memset(&item, 0, sizeof item);
    item.mask = TCIF_TEXT;
    for (idx = 0; idx < TAB_COUNT; idx++) {
        char text[32];
        tab_text(idx, text, sizeof text);
        item.pszText = text;
        SendMessageA(d->tabs, TCM_INSERTITEMA, (WPARAM)idx, (LPARAM)&item);
        d->tab_page[idx] = idx;
    }
    d->ntabs = TAB_COUNT;

    /* The toolbar. Run/Pause is owner-drawn so it can wear the accent colour
     * while the machine is paused. */
    d->run_btn = child(d, "BUTTON", "Pause (F5)", BS_OWNERDRAW | WS_TABSTOP, IDC_RUN, d->ui);
    d->step_btn = button(d, "Step (F7)", IDC_STEP);
    d->over_btn = button(d, "Over (F8)", IDC_OVER);
    d->out_btn = button(d, "Out (Shift+F8)", IDC_OUT);
    d->run_to_btn = button(d, "To Cursor", IDC_RUN_TO);
    d->clear_bps_btn = button(d, "Clear BPs", IDC_CLEAR_BPS);
    d->break_at_label = dim_label(d, "Break at", SS_RIGHT);
    d->break_at = field(d, IDC_BREAK_AT, L"symbol or hex");
    d->sym_btn = button(d, "Symbols...", IDC_SYMBOLS);
    d->clear_sym_btn = button(d, "Clear Symbols", IDC_CLEAR_SYMBOLS);
    d->syntax_label = dim_label(d, "Mnemonics", SS_RIGHT);
    d->syntax = child(d, "COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, IDC_SYNTAX, d->ui);
    SendMessageA(d->syntax, CB_ADDSTRING, 0, (LPARAM)"Intel 8080");
    SendMessageA(d->syntax, CB_ADDSTRING, 0, (LPARAM)"Z80");
    SendMessageA(d->syntax, CB_SETCURSEL, (WPARAM)pmd85debug_syntax(d->dbg), 0);
    d->hex_label = dim_label(d, "Hex", SS_RIGHT);
    d->hexstyle = child(d, "COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, IDC_HEXSTYLE, d->ui);
    SendMessageA(d->hexstyle, CB_ADDSTRING, 0, (LPARAM)"C000h");
    SendMessageA(d->hexstyle, CB_ADDSTRING, 0, (LPARAM)"$C000");
    SendMessageA(d->hexstyle, CB_ADDSTRING, 0, (LPARAM)"0xC000");
    SendMessageA(d->hexstyle, CB_ADDSTRING, 0, (LPARAM)"#C000");
    SendMessageA(d->hexstyle, CB_SETCURSEL, (WPARAM)pmd85debug_hex_style(d->dbg), 0);
    d->popout_btn = button(d, "Pop Out", IDC_POPOUT);
    d->status = child(d, "STATIC", "", SS_RIGHT | SS_ENDELLIPSIS | SS_NOPREFIX, IDC_STATUS, d->ui);
    if (d->ndim < (int)(sizeof d->dim / sizeof d->dim[0])) d->dim[d->ndim++] = d->status;
    {
        HWND bar[16] = { d->run_btn, d->step_btn, d->over_btn, d->out_btn, d->run_to_btn, d->clear_bps_btn,
                         d->break_at_label, d->break_at, d->sym_btn, d->clear_sym_btn, d->syntax_label, d->syntax,
                         d->hex_label, d->hexstyle, d->popout_btn, d->status };
        for (idx = 0; idx < 16; idx++) ShowWindow(bar[idx], SW_SHOW);
    }

    /* The registers strip, under the tabs (children of the window itself) */
    for (idx = 0; idx < NREGS; idx++) {
        d->reg_label[idx] = dim_label(d, k_reg_names[idx], SS_RIGHT);
        d->reg[idx] = field(d, IDC_REG0 + idx, NULL);
        SendMessageA(d->reg[idx], EM_SETLIMITTEXT, 12, 0);
        ShowWindow(d->reg_label[idx], SW_SHOW);
        ShowWindow(d->reg[idx], SW_SHOW);
    }
    for (idx = 0; idx < NCHECKS; idx++) {
        d->chk[idx] = checkbox(d, k_chk_names[idx], IDC_CHK0 + idx);
        ShowWindow(d->chk[idx], SW_SHOW);
    }
    d->info = label(d, "", d->ui, SS_LEFT | SS_ENDELLIPSIS);
    ShowWindow(d->info, SW_SHOW);

    /* Console */
    begin_page(d, TAB_CONSOLE);
    d->con_out = view(d, IDC_CON_OUT, 0);
    SetWindowTextA(d->con_out, "PMD 85 debugger console (MHB8080A). Type 'help' for every command; Tab completes, "
                               "Up/Down recall. Numbers: C000h, $C000, 0xC000, #C000, 49152.\r\n");
    d->con_prompt = child(d, "STATIC", ">", SS_LEFT, IDC_CON_PROMPT, d->mono);
    d->con_in = field(d, IDC_CON_IN, L"help, step, break, bpw, bpout, print, mem, poke, disasm, io, iolog, ...");

    /* Disassembly. Follow PC is a toggle button: the accent while it is on. */
    begin_page(d, TAB_DISASM);
    d->follow_pc = child(d, "BUTTON", "Follow PC", BS_AUTOCHECKBOX | BS_PUSHLIKE | WS_TABSTOP, IDC_FOLLOW_PC,
                         d->ui);
    SendMessageA(d->follow_pc, BM_SETCHECK, BST_CHECKED, 0);
    d->jump_label = dim_label(d, "Jump to", SS_LEFT);
    d->jump = field(d, IDC_JUMP, L"8000h / symbol / expression");
    d->disasm_hint = dim_label(d, "Click selects a line (To Cursor); double-click, F9 or the gutter toggles its "
                                  "breakpoint; scroll to browse",
                               SS_LEFT | SS_ENDELLIPSIS);
    d->disasm = CreateWindowExA(WS_EX_CLIENTEDGE, DISASM_CLASS, "", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 10, 10,
                                d->pg[TAB_DISASM], (HMENU)(INT_PTR)IDC_DISASM, inst, NULL);

    /* Memory: the dump, Go to, Poke, and the search bar */
    begin_page(d, TAB_MEMORY);
    d->mem_title = label(d, "The 64K the CPU sees, as mapped now, each row named by its region", d->ui_bold, SS_LEFT);
    d->mem_view = CreateWindowExA(WS_EX_CLIENTEDGE, MEMVIEW_CLASS, "", WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP, 0, 0,
                                  10, 10, d->pg[TAB_MEMORY], (HMENU)(INT_PTR)IDC_MEM_VIEW, inst, NULL);
    d->goto_label = dim_label(d, "Go to", SS_LEFT);
    d->mem_goto = field(d, IDC_MEM_GOTO, L"C000h / symbol / lo-hi / expression");
    d->write_label = dim_label(d, "Poke", SS_LEFT);
    d->mem_write = field(d, IDC_MEM_WRITE, L"0100 41 42 (address, hex bytes)");
    d->srch_kind = child(d, "COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, IDC_SRCH_KIND, d->ui);
    SendMessageA(d->srch_kind, CB_ADDSTRING, 0, (LPARAM)"Hex");
    SendMessageA(d->srch_kind, CB_ADDSTRING, 0, (LPARAM)"Text");
    SendMessageA(d->srch_kind, CB_SETCURSEL, 0, 0);
    d->srch_entry = field(d, IDC_SRCH_ENTRY, L"86 41 (hex bytes) or text");
    d->srch_next = button(d, "Find Next", IDC_SRCH_NEXT);
    d->srch_prev = button(d, "Find Previous", IDC_SRCH_PREV);
    d->srch_note = dim_label(d, "", SS_LEFT | SS_ENDELLIPSIS);

    /* Breakpoints */
    begin_page(d, TAB_BREAKS);
    d->bp_stop = label(d, "Running.", d->ui_bold, SS_LEFT | SS_ENDELLIPSIS);
    d->bp_hint = dim_label(d, "Numbers are hex. A condition: a, hl, zf, [C000h]; value, addr (or port) and old are the "
                              "access. A port breakpoint stops at every mirror of its port unless it is Exact.",
                           SS_LEFT | SS_ENDELLIPSIS);
    d->bp_remove = button(d, "Remove", IDC_BP_REMOVE);
    d->bp_clear = button(d, "Clear All", IDC_BP_CLEAR);
    d->bp_clear_hits = button(d, "Clear Hits", IDC_BP_CLEAR_HITS);
    d->bp_list = child_ex(d, WS_EX_CLIENTEDGE, "SysListView32", "",
                          WS_TABSTOP | LVS_REPORT | LVS_SHOWSELALWAYS | LVS_SINGLESEL | LVS_NOSORTHEADER,
                          IDC_BP_LIST, d->mono);
    SendMessageA(d->bp_list, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT);
    {
        static const char *const cols[3] = { "#", "Breakpoint", "Hits" };
        LVCOLUMNA col;
        memset(&col, 0, sizeof col);
        col.mask = LVCF_TEXT;
        for (idx = 0; idx < 3; idx++) {
            col.pszText = (char *)cols[idx];
            SendMessageA(d->bp_list, LVM_INSERTCOLUMNA, (WPARAM)idx, (LPARAM)&col);
        }
        size_columns(d);
    }
    d->bp_empty = dim_label(d, "No breakpoints. Select a disassembly line and press F9, or add one below.", SS_CENTER);
    d->bp_type = child(d, "COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, IDC_BP_TYPE, d->ui);
    for (idx = 0; idx < NBPTYPES; idx++) SendMessageA(d->bp_type, CB_ADDSTRING, 0, (LPARAM)k_bp_types[idx]);
    SendMessageA(d->bp_type, CB_SETCURSEL, 0, 0);
    d->bp_exact = checkbox(d, "Exact", IDC_BP_EXACT);
    d->bp_start = field(d, IDC_BP_START, NULL);
    d->bp_end = field(d, IDC_BP_END, NULL);
    d->bp_cond = field(d, IDC_BP_COND, L"condition, e.g. a == FFh && value != old (optional)");
    d->bp_add = button(d, "Add", IDC_BP_ADD);
    d->bp_msg = label(d, "", d->ui, SS_LEFT | SS_ENDELLIPSIS);
    on_bp_type(d);

    /* Watches */
    begin_page(d, TAB_WATCHES);
    d->wt_label = dim_label(d, "Watch", SS_LEFT);
    d->wt_entry = field(d, IDC_WT_ENTRY, L"address, symbol, symbol+3, {ptr}, C000-C03F");
    d->wt_add = button(d, "Add", IDC_WT_ADD);
    d->wt_remove = button(d, "Remove", IDC_WT_REMOVE);
    d->wt_mem = button(d, "Memory", IDC_WT_MEM);
    d->wt_brk = button(d, "Break on change", IDC_WT_BRK);
    d->wt_list = child_ex(d, WS_EX_CLIENTEDGE, "LISTBOX", "",
                          WS_VSCROLL | WS_TABSTOP | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, IDC_WT_LIST, d->mono);
    d->wt_msg = label(d, "", d->ui, SS_LEFT | SS_ENDELLIPSIS);

    /* I/O: the machine, the memory map and the chips left; the I/O log right */
    begin_page(d, TAB_IO);
    d->io_label = label(d, "Machine, memory and chips", d->ui_bold, SS_LEFT);
    d->io_text = view(d, IDC_IO_TEXT, WS_HSCROLL);
    d->io_log_label = label(d, "I/O log (T-state, PC, access, port name)", d->ui_bold, SS_LEFT);
    d->io_on = checkbox(d, "Log", IDC_IO_ON);
    d->io_filter_label = dim_label(d, "Ports", SS_LEFT);
    d->io_filter = field(d, IDC_IO_FILTER, L"port, lo-hi or name: F4-F7, =86, SYS PIO");
    d->io_clear = button(d, "Clear", IDC_IO_CLEAR);
    d->io_note = dim_label(d, "", SS_LEFT | SS_ENDELLIPSIS);
    d->io_log = view(d, IDC_IO_LOG, WS_HSCROLL);

    /* Trace */
    begin_page(d, TAB_TRACE);
    d->h_rec = child(d, "BUTTON", "Record", BS_AUTOCHECKBOX | BS_PUSHLIKE | WS_TABSTOP, IDC_H_REC, d->ui);
    d->h_clear = button(d, "Clear", IDC_H_CLEAR);
    d->h_filter = child(d, "COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, IDC_H_FILTER, d->ui);
    SendMessageA(d->h_filter, CB_ADDSTRING, 0, (LPARAM)"All instructions");
    SendMessageA(d->h_filter, CB_ADDSTRING, 0, (LPARAM)"Branches only");
    SendMessageA(d->h_filter, CB_ADDSTRING, 0, (LPARAM)"In range");
    SendMessageA(d->h_filter, CB_ADDSTRING, 0, (LPARAM)"IN/OUT only");
    SendMessageA(d->h_filter, CB_SETCURSEL, 0, 0);
    d->h_range = field(d, IDC_H_RANGE, L"range: 8000-8FFF or a symbol");
    EnableWindow(d->h_range, FALSE);
    d->h_note = dim_label(d, "recording off", SS_LEFT | SS_ENDELLIPSIS);
    d->h_text = view(d, IDC_H_TEXT, WS_HSCROLL);

    /* Symbols: a filter over the table, a row opens the Disassembly there */
    begin_page(d, TAB_SYMBOLS);
    d->sym_filter_label = dim_label(d, "Filter", SS_LEFT);
    d->sym_filter = field(d, IDC_SYM_FILTER, L"part of a name");
    d->sym_count = dim_label(d, "", SS_LEFT | SS_ENDELLIPSIS);
    d->sym_info = dim_label(d, "", SS_LEFT | SS_ENDELLIPSIS);
    d->sym_goto = button(d, "Disassemble", IDC_SYM_GOTO);
    d->sym_break = button(d, "Break at", IDC_SYM_BREAK);
    d->sym_load = button(d, "Load...", IDC_SYM_LOAD);
    d->sym_clear = button(d, "Clear", IDC_SYM_CLEAR);
    d->sym_list = child_ex(d, WS_EX_CLIENTEDGE, "SysListView32", "",
                           WS_TABSTOP | LVS_REPORT | LVS_SHOWSELALWAYS | LVS_SINGLESEL, IDC_SYM_LIST, d->mono);
    SendMessageA(d->sym_list, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT);
    {
        static const char *const symbol_columns[2] = { "Address", "Name" };
        LVCOLUMNA symbol_column;
        memset(&symbol_column, 0, sizeof symbol_column);
        symbol_column.mask = LVCF_TEXT | LVCF_WIDTH;
        for (idx = 0; idx < 2; idx++) {
            symbol_column.pszText = (char *)symbol_columns[idx];
            symbol_column.cx = S(d, idx == 1 ? 360 : 80);
            SendMessageA(d->sym_list, LVM_INSERTCOLUMNA, (WPARAM)idx, (LPARAM)&symbol_column);
        }
    }
    d->sym_shown = -1;

    /* FujiNet: the note and the log are UTF-8 (see wide_view_text) */
    begin_page(d, TAB_FUJINET);
    d->fuji_title = label(d, "DriveWire packets", d->ui_bold, SS_LEFT);
    d->fuji_note = dim_label(d, "", SS_LEFT | SS_ENDELLIPSIS);
    d->fuji_hide = checkbox(d, "Hide READY probes", IDC_FUJI_HIDE);
    SendMessageA(d->fuji_hide, BM_SETCHECK, BST_CHECKED, 0);
    d->fuji_clear = button(d, "Clear", IDC_FUJI_CLEAR);
    d->fuji_text = view(d, IDC_FUJI_TEXT, WS_HSCROLL);
    d->fuji_state_title = label(d, "Becker port", d->ui_bold, SS_LEFT);
    d->fuji_state = view(d, IDC_FUJI_STATE, WS_HSCROLL);
    d->new_parent = NULL;
}

/* The tab control's index for a tab, or -1 when it is in a window of its own. */
static int tab_index(debugger *d, int page)
{
    int i;
    for (i = 0; i < d->ntabs; i++)
        if (d->tab_page[i] == page) return i;
    return -1;
}

static void show_page(debugger *d, int page)
{
    int p;
    d->page = page;
    for (p = 0; p < TAB_COUNT; p++)   /* a tab's controls follow its container */
        ShowWindow(d->pg[p], d->popped[p] || p == page ? SW_SHOW : SW_HIDE);
    show_bp_list(d);
}

static void place(HWND h, int x, int y, int w, int hgt)
{
    MoveWindow(h, x, y, w > 1 ? w : 1, hgt > 1 ? hgt : 1, TRUE);
}

/* One tab's controls inside its container, which is pw x ph. */
static void layout_page(debugger *d, int page, int pw, int ph)
{
    const int bh = S(d, 26), eh = S(d, 24), lh = S(d, 18), gap = S(d, 6);
    const int px = 0, py = 0;
    int x, y, w, i;

    switch (page) {
    case TAB_CONSOLE:
        /* the transcript, then the prompt and its line */
        w = d->mono_w + S(d, 6);
        place(d->con_out, px, py, pw, ph - eh - S(d, 8));
        place(d->con_prompt, px, py + ph - eh + (eh - d->mono_h) / 2, w, d->mono_h);
        place(d->con_in, px + w + S(d, 2), py + ph - eh, pw - w - S(d, 2), eh);
        break;

    case TAB_DISASM:
        /* Follow PC and Jump to over the lines */
        w = btn_w(d, "Follow PC");
        place(d->follow_pc, px, py - S(d, 1), w, bh);
        x = px + w + S(d, 12);
        w = text_w(d, d->ui, "Jump to") + S(d, 6);
        place(d->jump_label, x, py + (eh - lh) / 2, w, lh);
        x += w;
        place(d->jump, x, py, S(d, 150), eh);
        x += S(d, 162);
        place(d->disasm_hint, x, py + (eh - lh) / 2, px + pw - x, lh);
        place(d->disasm, px, py + eh + S(d, 6), pw, ph - eh - S(d, 6));
        break;

    case TAB_MEMORY: {
        /* its title, the dump, then Go to / Poke, then the search bar */
        const int row2 = py + ph - eh, row1 = row2 - eh - S(d, 8);
        const int top = py + eh + S(d, 4);
        place(d->mem_title, px, py + (eh - lh) / 2, pw, lh);
        place(d->mem_view, px, top, pw, row1 - S(d, 6) - top);
        y = row1 + (eh - lh) / 2;
        x = px;
        w = text_w(d, d->ui, "Go to") + S(d, 6);
        place(d->goto_label, x, y, w, lh);
        x += w;
        place(d->mem_goto, x, row1, S(d, 190), eh);
        x += S(d, 196);
        x += S(d, 24);
        w = text_w(d, d->ui, "Poke") + S(d, 6);
        place(d->write_label, x, y, w, lh);
        x += w;
        place(d->mem_write, x, row1, S(d, 260), eh);

        x = px;
        place(d->srch_kind, x, row2, S(d, 70), S(d, 120));
        x += S(d, 76);
        place(d->srch_entry, x, row2, S(d, 250), eh);
        x += S(d, 256);
        w = btn_w(d, "Find Next");
        place(d->srch_next, x, row2 - S(d, 1), w, bh);
        x += w + S(d, 4);
        w = btn_w(d, "Find Previous");
        place(d->srch_prev, x, row2 - S(d, 1), w, bh);
        x += w + S(d, 12);
        place(d->srch_note, x, row2 + (eh - lh) / 2, px + pw - x, lh);
        break;
    }

    case TAB_BREAKS: {
        /* "Paused: ..." over the hint and the buttons; the list; the add row
         * and a message under it */
        const int msg_y = py + ph - lh, add_y = msg_y - S(d, 8) - eh;
        const int row_y = py + lh + S(d, 4), list_y = row_y + bh + S(d, 6);
        int bw = btn_w(d, "Clear All"), hw = btn_w(d, "Clear Hits"), rbw = btn_w(d, "Remove");
        place(d->bp_stop, px, py, pw, lh);
        place(d->bp_clear, px + pw - bw, row_y, bw, bh);
        place(d->bp_clear_hits, px + pw - bw - gap - hw, row_y, hw, bh);
        place(d->bp_remove, px + pw - bw - hw - 2 * gap - rbw, row_y, rbw, bh);
        place(d->bp_hint, px, row_y + (bh - lh) / 2, pw - bw - hw - rbw - 4 * gap, lh);
        place(d->bp_list, px, list_y, pw, add_y - gap - list_y);
        {
            RECT lc;
            int cw;
            GetClientRect(d->bp_list, &lc);
            cw = lc.right - S(d, 60) - S(d, 80) - GetSystemMetrics(SM_CXVSCROLL);
            SendMessageA(d->bp_list, LVM_SETCOLUMNWIDTH, 1, cw > S(d, 200) ? cw : S(d, 200));
        }
        place(d->bp_empty, px, list_y + S(d, 12), pw, lh);
        x = px;
        place(d->bp_type, x, add_y, S(d, 120), S(d, 260));
        x += S(d, 126);
        w = btn_w(d, "Exact") - S(d, 14);
        place(d->bp_exact, x, add_y + (eh - S(d, 22)) / 2, w, S(d, 22));
        x += w + S(d, 6);
        place(d->bp_start, x, add_y, S(d, 140), eh);
        x += S(d, 146);
        place(d->bp_end, x, add_y, S(d, 110), eh);
        x += S(d, 116);
        bw = btn_w(d, "Add");
        place(d->bp_cond, x, add_y, px + pw - x - bw - gap, eh);
        place(d->bp_add, px + pw - bw, add_y - S(d, 1), bw, bh);
        place(d->bp_msg, px, msg_y, pw, lh);
        break;
    }

    case TAB_WATCHES: {
        const int msg_y = py + ph - lh, row_y = py + eh + S(d, 8);
        int bw = btn_w(d, "Add");
        w = text_w(d, d->ui, "Watch") + S(d, 6);
        place(d->wt_label, px, py + (eh - lh) / 2, w, lh);
        place(d->wt_entry, px + w, py, pw - w - bw - gap, eh);
        place(d->wt_add, px + pw - bw, py - S(d, 1), bw, bh);
        x = px;
        bw = btn_w(d, "Remove");
        place(d->wt_remove, x, row_y, bw, bh);
        x += bw + gap;
        bw = btn_w(d, "Memory");
        place(d->wt_mem, x, row_y, bw, bh);
        x += bw + gap;
        bw = btn_w(d, "Break on change");
        place(d->wt_brk, x, row_y, bw, bh);
        place(d->wt_list, px, row_y + bh + S(d, 6), pw, msg_y - gap - (row_y + bh + S(d, 6)));
        place(d->wt_msg, px, msg_y, pw, lh);
        break;
    }

    case TAB_IO: {
        /* the machine, the map and the chips left; the I/O log right */
        const int lw = pw * 52 / 100, rx = px + lw + S(d, 12), rw = pw - lw - S(d, 12);
        const int row = py + lh + S(d, 4), note_y = row + bh + S(d, 4), log_y = note_y + lh + S(d, 4);
        int cw = btn_w(d, "Clear"), ow = text_w(d, d->ui, "Log") + S(d, 28), fw = text_w(d, d->ui, "Ports") + S(d, 6);
        place(d->io_label, px, py, lw, lh);
        place(d->io_text, px, row, lw, ph - (row - py));
        place(d->io_log_label, rx, py, rw, lh);
        place(d->io_on, rx, row + (bh - S(d, 22)) / 2, ow, S(d, 22));
        place(d->io_filter_label, rx + ow + gap, row + (bh - lh) / 2, fw, lh);
        place(d->io_filter, rx + ow + gap + fw, row + (bh - eh) / 2, rw - ow - gap - fw - cw - gap, eh);
        place(d->io_clear, rx + rw - cw, row, cw, bh);
        place(d->io_note, rx, note_y, rw, lh);
        place(d->io_log, rx, log_y, rw, ph - (log_y - py));
        break;
    }

    case TAB_TRACE: {
        x = px;
        w = btn_w(d, "Record");
        place(d->h_rec, x, py - S(d, 1), w, bh);
        x += w + gap;
        w = btn_w(d, "Clear");
        place(d->h_clear, x, py - S(d, 1), w, bh);
        x += w + S(d, 16);
        place(d->h_filter, x, py, S(d, 130), S(d, 140));
        x += S(d, 136);
        place(d->h_range, x, py, S(d, 190), eh);
        x += S(d, 202);
        place(d->h_note, x, py + (eh - lh) / 2, px + pw - x, lh);
        place(d->h_text, px, py + bh + S(d, 6), pw, ph - bh - S(d, 6));
        break;
    }

    case TAB_SYMBOLS: {
        const char *const names[4] = { "Disassemble", "Break at", "Load...", "Clear" };
        HWND const buttons[4] = { d->sym_goto, d->sym_break, d->sym_load, d->sym_clear };
        int right = px + pw;
        w = text_w(d, d->ui, "Filter") + S(d, 6);
        place(d->sym_filter_label, px, py + (eh - lh) / 2, w, lh);
        place(d->sym_filter, px + w, py, S(d, 260), eh);
        for (i = 3; i >= 0; i--) {
            const int bw = btn_w(d, names[i]);
            right -= bw;
            place(buttons[i], right, py - S(d, 1), bw, bh);
            right -= gap;
        }
        place(d->sym_count, px + w + S(d, 272), py + (eh - lh) / 2, right - (px + w + S(d, 272)), lh);
        place(d->sym_info, px, py + eh + S(d, 6), pw, lh);
        place(d->sym_list, px, py + eh + lh + S(d, 10), pw, ph - eh - lh - S(d, 10));
        break;
    }

    case TAB_FUJINET: {
        /* the packets left (a note, the READY filter and Clear over them), the
         * Becker port's state right */
        const int rw = pw / 3 > S(d, 380) ? S(d, 380) : pw / 3 > S(d, 240) ? pw / 3 : S(d, 240);
        const int lw = pw - rw - S(d, 12) > S(d, 120) ? pw - rw - S(d, 12) : S(d, 120);
        const int cw = btn_w(d, "Clear"), hw = text_w(d, d->ui, "Hide READY probes") + S(d, 28);
        place(d->fuji_title, px, py, lw, lh);
        place(d->fuji_clear, px + lw - cw, py + lh + S(d, 4), cw, bh);
        place(d->fuji_hide, px + lw - cw - gap - hw, py + lh + S(d, 4) + (bh - S(d, 22)) / 2, hw, S(d, 22));
        place(d->fuji_note, px, py + lh + S(d, 4) + (bh - lh) / 2, lw - cw - hw - 2 * gap, lh);
        place(d->fuji_text, px, py + lh + bh + S(d, 10), lw, ph - lh - bh - S(d, 10));
        place(d->fuji_state_title, px + lw + S(d, 12), py, rw, lh);
        place(d->fuji_state, px + lw + S(d, 12), py + lh + S(d, 4), rw, ph - lh - S(d, 4));
        break;
    }
    default: break;
    }
    (void)i;
}

/* The registers strip: PC SP A F BC DE HL in one line or several when
 * narrow, then the flags and the machine. */
static int reg_count(const debugger *d)
{
    (void)d;
    return NREGS;
}

static int strip_height(debugger *d, int width, int *rows)
{
    const int eh = S(d, 24), gap = S(d, 6);
    const int lw = text_w(d, d->ui, "HL") + S(d, 6), rw = d->mono_w * 5 + S(d, 10);
    const int cell = lw + S(d, 4) + rw + S(d, 8);
    int per_row = (width + S(d, 8)) / cell;
    if (per_row < 1) per_row = 1;
    *rows = (reg_count(d) + per_row - 1) / per_row;
    return *rows * (eh + gap) + S(d, 22) + gap;
}

static void layout_strip(debugger *d, int x0, int y0, int width)
{
    const int eh = S(d, 24), gap = S(d, 6), lh = S(d, 18);
    const int lw = text_w(d, d->ui, "HL") + S(d, 6), rw = d->mono_w * 5 + S(d, 10);
    const int cell = lw + S(d, 4) + rw + S(d, 8);
    int rows, per_row, idx, x, y;
    strip_height(d, width, &rows);
    /* the same number of registers on every row */
    per_row = (reg_count(d) + rows - 1) / rows;
    for (idx = 0; idx < reg_count(d); idx++) {
        const int row = idx / per_row, col = idx % per_row;
        const int ry = y0 + row * (eh + gap);
        place(d->reg_label[idx], x0 + col * cell, ry + (eh - lh) / 2, lw, lh);
        place(d->reg[idx], x0 + col * cell + lw + S(d, 4), ry, rw, eh);
    }
    d->strip_rows = rows;
    y = y0 + rows * (eh + gap);
    x = x0;
    for (idx = 0; idx < NCHECKS; idx++) {
        const int w = text_w(d, d->ui, k_chk_names[idx]) + S(d, 28);
        place(d->chk[idx], x, y, w, S(d, 22));
        x += w + S(d, 6);
    }
    place(d->info, x + S(d, 16), y + (S(d, 22) - lh) / 2, x0 + width - x - S(d, 16), lh);
}

static void layout(debugger *d)
{
    RECT client, page;
    int x, y, w, i, px, py, pw, ph, srows, sh;
    const int bh = S(d, 26), eh = S(d, 24), lh = S(d, 18), gap = S(d, 6);

    if (!d->tabs) return;
    GetClientRect(d->hwnd, &client);

    /* The toolbar, two rows: stepping (and the status after it, or on a line
     * of its own when too narrow for the whole stop reason), then Break at,
     * the symbols, how the disassembly reads, and Pop Out. */
    {
        HWND stepping[6] = { d->run_btn, d->step_btn, d->over_btn, d->out_btn, d->run_to_btn, d->clear_bps_btn };
        const char *stepping_text[6] = { "Pause (F5)", "Step (F7)", "Over (F8)", "Out (Shift+F8)", "To Cursor",
                                         "Clear BPs" };
        char status_text[260];
        int status_w, status_own_line;
        x = S(d, 8);
        for (i = 0; i < 6; i++) {
            w = btn_w(d, stepping_text[i]);
            place(stepping[i], x, S(d, 8), w, bh);
            x += w + gap + (i == 3 || i == 4 ? S(d, 14) : 0);
        }
        {
            const int sright = client.right - S(d, 8);
            GetWindowTextA(d->status, status_text, sizeof status_text);
            status_w = text_w(d, d->ui, status_text) + S(d, 16);
            if (status_w < S(d, 220)) status_w = S(d, 220);
            y = S(d, 8) + bh + S(d, 6);
            status_own_line = sright - x < status_w;
            if (!status_own_line) place(d->status, x, S(d, 8) + (bh - lh) / 2, sright - x, lh);
        }
        x = S(d, 8);
        w = text_w(d, d->ui, "Break at") + S(d, 6);
        place(d->break_at_label, x, y + (eh - lh) / 2, w, lh);
        x += w + S(d, 6);
        place(d->break_at, x, y, S(d, 130), eh);
        x += S(d, 130) + S(d, 14);
        w = btn_w(d, "Symbols...");
        place(d->sym_btn, x, y - S(d, 1), w, bh);
        x += w + gap;
        w = btn_w(d, "Clear Symbols");
        place(d->clear_sym_btn, x, y - S(d, 1), w, bh);
        x += w + S(d, 18);
        w = text_w(d, d->ui, "Mnemonics") + S(d, 6);
        place(d->syntax_label, x, y + (eh - lh) / 2, w, lh);
        x += w + S(d, 6);
        place(d->syntax, x, y, S(d, 100), S(d, 120));
        x += S(d, 100) + S(d, 12);
        w = text_w(d, d->ui, "Hex") + S(d, 6);
        place(d->hex_label, x, y + (eh - lh) / 2, w, lh);
        x += w + S(d, 6);
        place(d->hexstyle, x, y, S(d, 80), S(d, 140));
        w = btn_w(d, "Pop Out");
        place(d->popout_btn, client.right - S(d, 8) - w, y - S(d, 1), w, bh);
        y += bh + S(d, 6);
        if (status_own_line) {          /* too narrow for the whole stop reason beside the buttons */
            place(d->status, S(d, 8), y, client.right - S(d, 16), lh);
            y += lh + S(d, 4);
        }
    }

    /* The tab control is the strip alone: the pages sit on the window's own
     * background, which their captions are drawn on. */
    SetRect(&page, 0, 0, S(d, 400), S(d, 400));
    SendMessageA(d->tabs, TCM_ADJUSTRECT, FALSE, (LPARAM)&page);
    place(d->tabs, S(d, 8), y, client.right - S(d, 16), page.top);
    px = S(d, 12);
    py = y + page.top + S(d, 6);
    pw = client.right - 2 * px;

    /* the registers strip under the pages, on every tab */
    sh = strip_height(d, pw, &srows);
    ph = client.bottom - S(d, 6) - sh - S(d, 6) - py;
    if (pw < S(d, 300)) pw = S(d, 300);
    if (ph < S(d, 200)) ph = S(d, 200);
    layout_strip(d, px, py + ph + S(d, 6), pw);

    for (i = 0; i < TAB_COUNT; i++) {
        int cw = pw, ch = ph;
        if (d->popped[i]) {
            RECT pc;
            GetClientRect(d->popped[i], &pc);
            cw = pc.right - S(d, 16);
            ch = pc.bottom - S(d, 46);
            place(d->pg[i], S(d, 8), S(d, 38), cw, ch);
        } else {
            place(d->pg[i], px, py, pw, ph);
        }
        layout_page(d, i, cw > 1 ? cw : 1, ch > 1 ? ch : 1);
    }

    /* everything again: what the controls left behind where they were */
    RedrawWindow(d->hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    for (i = 0; i < TAB_COUNT; i++)
        if (d->popped[i]) RedrawWindow(d->popped[i], NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

/* ---- peeling a tab off into a window of its own, and putting it back ------------------ */

static void goto_tab(debugger *d, int page)
{
    const int i = tab_index(d, page);
    if (d->popped[page]) {
        SetForegroundWindow(d->popped[page]);
        return;
    }
    if (i >= 0) {
        SendMessageA(d->tabs, TCM_SETCURSEL, (WPARAM)i, 0);
        show_page(d, page);
        layout(d);
        refresh_visible(d);
    }
}

static void dock_page(debugger *d, int page)
{
    TCITEMA item;
    char text[32];
    HWND pop = d->popped[page];
    int pos = 0, p, i;

    if (!pop) return;
    d->popped[page] = NULL;
    SetParent(d->pg[page], d->hwnd);
    for (p = 0; p < page; p++)   /* back where it was in the order */
        if (!d->popped[p]) pos++;
    for (i = d->ntabs; i > pos; i--) d->tab_page[i] = d->tab_page[i - 1];
    d->tab_page[pos] = page;
    d->ntabs++;
    memset(&item, 0, sizeof item);
    item.mask = TCIF_TEXT;
    tab_text(page, text, sizeof text);
    item.pszText = text;
    SendMessageA(d->tabs, TCM_INSERTITEMA, (WPARAM)pos, (LPARAM)&item);
    DestroyWindow(pop);
    SendMessageA(d->tabs, TCM_SETCURSEL, (WPARAM)pos, 0);
    show_page(d, page);
    SetWindowPos(d->tabs, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    layout(d);
    refresh_visible(d);
}

static void pop_out(debugger *d, int page)
{
    HWND pop, dock;
    HINSTANCE inst = (HINSTANCE)GetWindowLongPtrA(d->hwnd, GWLP_HINSTANCE);
    char title[96];
    int idx, i, next;

    if (page < 0 || page >= TAB_COUNT || d->popped[page] || d->ntabs <= 1) {
        if (d->ntabs <= 1) toast(d, "One tab always stays in the main window");
        return;
    }
    idx = tab_index(d, page);
    if (idx < 0) return;
    SendMessageA(d->tabs, TCM_DELETEITEM, (WPARAM)idx, 0);
    for (i = idx; i < d->ntabs - 1; i++) d->tab_page[i] = d->tab_page[i + 1];
    d->ntabs--;

    snprintf(title, sizeof title, "PMD 85 Debugger - %s", k_tabs[page].label);
    pop = CreateWindowExA(0, POP_CLASS, title, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
                          S(d, 900), S(d, 620), d->hwnd, NULL, inst, NULL);
    SetWindowLongPtrA(pop, GWLP_USERDATA, page);
    dock = CreateWindowExA(0, "BUTTON", "Dock", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, S(d, 8), S(d, 6),
                           btn_w(d, "Dock"), S(d, 26), pop, (HMENU)(INT_PTR)IDC_DOCK, inst, NULL);
    SendMessageA(dock, WM_SETFONT, (WPARAM)d->ui, TRUE);
    SetParent(d->pg[page], pop);
    d->popped[page] = pop;
    /* the tab shown stays (when it was the popped one, its neighbour takes over) */
    next = d->page == page ? (idx < d->ntabs ? idx : d->ntabs - 1) : tab_index(d, d->page);
    if (next < 0) next = 0;
    SendMessageA(d->tabs, TCM_SETCURSEL, (WPARAM)next, 0);
    show_page(d, d->tab_page[next]);
    layout(d);
    ShowWindow(pop, SW_SHOW);
    refresh_visible(d);
}

/* A tab container: its controls' messages go to the debugger window. */
static LRESULT CALLBACK page_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    HWND main = (HWND)GetWindowLongPtrA(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_COMMAND:
    case WM_NOTIFY:
    case WM_DRAWITEM:
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
        if (main && g_dbg) return SendMessageA(main, msg, wp, lp);
        break;
    case WM_ERASEBKGND: {
        RECT c;
        GetClientRect(hwnd, &c);
        FillRect((HDC)wp, &c, GetSysColorBrush(COLOR_BTNFACE));
        return 1;
    }
    default: break;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

/* The window a popped-out tab lives in. */
static LRESULT CALLBACK pop_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    const int page = (int)GetWindowLongPtrA(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_SIZE:
        if (g_dbg) layout(g_dbg);
        return 0;
    case WM_GETMINMAXINFO:
        ((MINMAXINFO *)lp)->ptMinTrackSize.x = 400;
        ((MINMAXINFO *)lp)->ptMinTrackSize.y = 300;
        return 0;
    case WM_COMMAND:
        if (g_dbg && LOWORD(wp) == IDC_DOCK) dock_page(g_dbg, page);
        return 0;
    case WM_MOUSEWHEEL:
        if (g_dbg) return SendMessageA(g_dbg->hwnd, msg, wp, lp);
        break;
    case WM_CLOSE:
        if (g_dbg) dock_page(g_dbg, page);
        else DestroyWindow(hwnd);
        return 0;
    default: break;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

/* ---- the window ------------------------------------------------------------------- */

static void hide_window(debugger *d)
{
    KillTimer(d->hwnd, TIMER_REFRESH);
    pmd85debug_set_engaged(d->dbg, 0);    /* lets the machine run */
    ShowWindow(d->hwnd, SW_HIDE);
}

static void attach_and_refresh(debugger *d)
{
    pmd85debug_set_engaged(d->dbg, 1);
    pmd85debug_pause(d->dbg);     /* stops the machine */
    d->bp_sig_ok = 0;
    d->was_stopped = 0;
    d->seen_gen = pmd85debug_generation(d->dbg);
    SetTimer(d->hwnd, TIMER_REFRESH, 100, NULL);
    settle_and_sync(d, 1);
}

/* Stop/Run: the accent with white text while the machine is stopped (the
 * button that will start it), the stock look while it runs. */
static void draw_run_button(debugger *d, const DRAWITEMSTRUCT *di)
{
    char text[32];
    const int stopped = pmd85debug_is_paused(d->dbg);
    RECT r = di->rcItem;
    if (stopped) {
        FillRect(di->hDC, &r, coco_accent_brush());
        FrameRect(di->hDC, &r, (HBRUSH)GetStockObject(GRAY_BRUSH));
        SetTextColor(di->hDC, COCO_ACCENT_TEXT);
    } else {
        DrawFrameControl(di->hDC, &r, DFC_BUTTON, DFCS_BUTTONPUSH | ((di->itemState & ODS_SELECTED) ? DFCS_PUSHED : 0));
        SetTextColor(di->hDC, GetSysColor(COLOR_BTNTEXT));
    }
    SetBkMode(di->hDC, TRANSPARENT);
    GetWindowTextA(di->hwndItem, text, sizeof text);
    SelectObject(di->hDC, d->ui);
    DrawTextA(di->hDC, text, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    if (di->itemState & ODS_FOCUS) {
        InflateRect(&r, -3, -3);
        DrawFocusRect(di->hDC, &r);
    }
}


static LRESULT on_notify(debugger *d, NMHDR *nh)
{
    if (nh->hwndFrom == d->tabs && nh->code == (UINT)TCN_SELCHANGE) {
        const int sel = (int)SendMessageA(d->tabs, TCM_GETCURSEL, 0, 0);
        if (sel >= 0 && sel < d->ntabs) {
            show_page(d, d->tab_page[sel]);
            refresh_visible(d);
        }
        return 0;
    }
    if (nh->hwndFrom == d->follow_pc && nh->code == (UINT)NM_CUSTOMDRAW)
        return coco_accent_customdraw((const NMCUSTOMDRAW *)nh, following(d));
    if (nh->code == (UINT)NM_CUSTOMDRAW) {
        /* the Record toggle: the accent while recording */
        if (nh->hwndFrom == d->h_rec)
            return coco_accent_customdraw((const NMCUSTOMDRAW *)nh,
                                           SendMessageA(d->h_rec, BM_GETCHECK, 0, 0) == BST_CHECKED);
    }
    if (nh->hwndFrom == d->sym_list) {
        if (nh->code == (UINT)NM_DBLCLK || nh->code == (UINT)NM_RETURN) on_symbol_activate(d);
        else if (nh->code == (UINT)LVN_KEYDOWN && ((const NMLVKEYDOWN *)nh)->wVKey == VK_RETURN) on_symbol_activate(d);
        return 0;
    }
    if (nh->hwndFrom != d->bp_list) return 0;
    if (nh->code == (UINT)LVN_ITEMCHANGED) {
        const NMLISTVIEW *nm = (const NMLISTVIEW *)nh;
        /* a row's box: its breakpoint on or off (the list follows after) */
        if (!d->updating && nm->iItem >= 0 && nm->iItem < d->nbps && (nm->uChanged & LVIF_STATE) &&
            ((nm->uNewState ^ nm->uOldState) & LVIS_STATEIMAGEMASK) && (nm->uOldState & LVIS_STATEIMAGEMASK)) {
            const int on = ((nm->uNewState & LVIS_STATEIMAGEMASK) >> 12) == 2;
            if (on != (d->bps[nm->iItem].enabled != 0)) {
                pmd85debug_breakpoint_enable(d->dbg, d->bps[nm->iItem].id, on);
                PostMessageA(d->hwnd, WM_DBG_SYNC, 0, 0);
            }
        }
    } else if (nh->code == (UINT)LVN_KEYDOWN) {
        /* after the list's own handling: removing rebuilds it */
        if (((const NMLVKEYDOWN *)nh)->wVKey == VK_DELETE)
            PostMessageA(d->hwnd, WM_COMMAND, MAKEWPARAM(IDC_BP_REMOVE, BN_CLICKED), 0);
    } else if (nh->code == (UINT)NM_DBLCLK) {
        /* an address breakpoint's row opens the disassembly there */
        const int i = bp_selected(d);
        if (i >= 0 && !(d->bps[i].type & PMD85DEBUG_BP_IO)) {
            char a[16];
            snprintf(a, sizeof a, "$%04X", (unsigned)d->bps[i].start);
            goto_tab(d, TAB_DISASM);
            SetWindowTextA(d->jump, a);
            on_jump(d);
        }
    }
    return 0;
}

static LRESULT CALLBACK dbg_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    debugger *d = g_dbg;
    if (msg == WM_GETMINMAXINFO) {
        const int dpi = d && d->dpi ? d->dpi : 96;
        ((MINMAXINFO *)lp)->ptMinTrackSize.x = MulDiv(860, dpi, 96);
        ((MINMAXINFO *)lp)->ptMinTrackSize.y = MulDiv(560, dpi, 96);
        return 0;
    }
    if (!d || d->hwnd != hwnd) return DefWindowProcA(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_SIZE:
        layout(d);
        return 0;
    case WM_DPICHANGED: {
        const RECT *r = (const RECT *)lp;
        d->dpi = HIWORD(wp);
        make_fonts(d);       /* (also the controls of popped-out tabs) */
        size_columns(d);
        SetWindowPos(hwnd, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        layout(d);
        InvalidateRect(hwnd, NULL, TRUE);
        return 0;
    }
    case WM_TIMER:
        if (wp == TIMER_REFRESH) tick(d);
        return 0;
    case WM_DBG_ACCEPT:
        on_accept(d, (int)wp);
        return 0;
    case WM_DBG_TAB:
        complete_console(d);
        return 0;
    case WM_DBG_HISTORY:
        history_step(d, (int)wp);
        return 0;
    case WM_DBG_SYNC:
        resync(d);
        return 0;
    case WM_NOTIFY:
        return on_notify(d, (NMHDR *)lp);
    case WM_DRAWITEM:
        if (wp == IDC_RUN) {
            draw_run_button(d, (const DRAWITEMSTRUCT *)lp);
            return TRUE;
        }
        break;
    case WM_CTLCOLORSTATIC: {
        HWND h = (HWND)lp;
        HDC dc = (HDC)wp;
        if (in_list(h, d->views, d->nviews)) {
            /* read-only views on the window colour, as text views are */
            SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
            SetBkColor(dc, GetSysColor(COLOR_WINDOW));
            return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
        }
        if (h == d->bp_msg || h == d->wt_msg) {
            SetTextColor(dc, RGB(0xc0, 0x1c, 0x28));
            SetBkColor(dc, GetSysColor(COLOR_BTNFACE));
            return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
        }
        if (h == d->status && notice_showing(d)) {
            SetTextColor(dc, GetSysColor(COLOR_BTNTEXT));
            SetBkColor(dc, GetSysColor(COLOR_BTNFACE));
            return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
        }
        if (in_list(h, d->dim, d->ndim)) {
            SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
            SetBkColor(dc, GetSysColor(COLOR_BTNFACE));
            return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
        }
        break;
    }
    case WM_MOUSEWHEEL: {
        /* the disassembly scrolls under the pointer, focused or not */
        POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        RECT r;
        GetWindowRect(d->disasm, &r);
        if (page_visible(d, TAB_DISASM) && PtInRect(&r, p)) return SendMessageA(d->disasm, msg, wp, lp);
        GetWindowRect(d->mem_view, &r);
        if (page_visible(d, TAB_MEMORY) && PtInRect(&r, p)) return SendMessageA(d->mem_view, msg, wp, lp);
        break;
    }
    case WM_COMMAND: {
        const int id = LOWORD(wp);
        if (id == IDC_SYM_FILTER && HIWORD(wp) == EN_CHANGE) {
            refresh_symbols(d);
            return 0;
        }
        if (id == IDC_IO_FILTER && HIWORD(wp) == EN_CHANGE) {
            refresh_iolog(d, 1);
            return 0;
        }
        if (id >= IDC_CHK0 && id <= IDC_CHK_LAST && HIWORD(wp) == BN_CLICKED) {
            on_check(d, id - IDC_CHK0);
            return 0;
        }
        switch (id) {
        case IDC_RUN: on_run(d); return 0;
        case IDC_STEP: pmd85debug_step(d->dbg); settle_and_sync(d, 1); return 0;
        case IDC_OVER: pmd85debug_step_over(d->dbg); settle_and_sync(d, 1); return 0;
        case IDC_OUT: pmd85debug_step_out(d->dbg); settle_and_sync(d, 1); return 0;
        case IDC_CLEAR_BPS: on_clear_breakpoints(d); return 0;
        case IDC_CLEAR_SYMBOLS: on_clear_symbols(d); return 0;
        case IDC_RUN_TO: on_run_to(d); return 0;
        case IDC_TOGGLE_BP: on_toggle_bp(d); return 0;
        case IDC_SYMBOLS: on_symbols(d); return 0;
        case IDC_SYNTAX:
        case IDC_HEXSTYLE:
            /* how the disassembly reads: every view that formats numbers redraws */
            if (HIWORD(wp) == CBN_SELCHANGE) {
                const int sel = (int)SendMessageA((HWND)lp, CB_GETCURSEL, 0, 0);
                if (sel >= 0) {
                    if (id == IDC_SYNTAX) pmd85debug_set_syntax(d->dbg, (i8080_syntax)sel);
                    else pmd85debug_set_hex_style(d->dbg, (i8080_hex)sel);
                }
                d->h_ok = 0;
                d->io_ok = 0;
                d->bp_sig_ok = 0;
                d->sym_force = 1;
                resync(d);
            }
            return 0;
        case IDC_IO_ON:
            if (HIWORD(wp) == BN_CLICKED && !d->updating) {
                pmd85debug_io_log_enable(d->dbg, SendMessageA(d->io_on, BM_GETCHECK, 0, 0) == BST_CHECKED);
                refresh_iolog(d, 1);
            }
            return 0;
        case IDC_IO_CLEAR:
            pmd85debug_io_log_clear(d->dbg);
            refresh_iolog(d, 1);
            return 0;
        case IDC_SYM_GOTO: on_symbol_activate(d); return 0;
        case IDC_SYM_BREAK: on_symbol_break(d); return 0;
        case IDC_SYM_LOAD: on_symbols(d); return 0;
        case IDC_SYM_CLEAR: on_clear_symbols(d); return 0;
        case IDC_FUJI_HIDE:
            if (HIWORD(wp) == BN_CLICKED) refresh_fujinet(d, 1);
            return 0;
        case IDC_FOLLOW_PC: refresh_disasm(d); return 0;
        case IDC_POPOUT:
            pop_out(d, d->page);
            return 0;
        case IDC_SRCH_NEXT: on_search(d, 0); return 0;
        case IDC_SRCH_PREV: on_search(d, 1); return 0;
        case IDC_WT_ADD: on_watch_add(d); return 0;
        case IDC_WT_REMOVE: on_watch_remove(d); return 0;
        case IDC_WT_MEM: on_watch_memory(d); return 0;
        case IDC_WT_BRK: on_watch_break(d); return 0;
        case IDC_WT_LIST:
            if (HIWORD(wp) == LBN_DBLCLK) on_watch_memory(d);
            return 0;
        case IDC_H_REC: on_record(d); return 0;
        case IDC_H_CLEAR: on_hist_clear(d); return 0;
        case IDC_H_FILTER:
            if (HIWORD(wp) == CBN_SELCHANGE) on_hist_filter(d);
            return 0;
        case IDC_BP_CLEAR_HITS:
            pmd85debug_breakpoint_clear_hits(d->dbg);
            d->bp_sig_ok = 0;
            resync(d);
            return 0;
        case IDC_BP_TYPE:
            if (HIWORD(wp) == CBN_SELCHANGE) on_bp_type(d);
            return 0;
        case IDC_BP_ADD: on_bp_add(d); return 0;
        case IDC_BP_REMOVE: on_bp_remove(d); return 0;
        case IDC_BP_CLEAR: on_clear_breakpoints(d); return 0;
        case IDC_FUJI_CLEAR:
            pmd85debug_fujinet_trace_clear(d->dbg);
            refresh_fujinet(d, 1);
            return 0;
        case IDCANCEL: hide_window(d); return 0;
        default: break;
        }
        break;
    }
    case WM_CLOSE:
        /* Hide and let the machine run; F12 brings it back, stopped. */
        hide_window(d);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, TIMER_REFRESH);
        pmd85debug_io_log_set_ports(d->dbg, NULL);     /* the filter goes with the window */
        if (pmd85debug_is_engaged(d->dbg)) pmd85debug_set_engaged(d->dbg, 0);
        DeleteObject(d->ui);
        DeleteObject(d->ui_bold);
        DeleteObject(d->mono);
        DeleteObject(d->bp_on);
        DestroyAcceleratorTable(d->accel);
        free(d);
        g_dbg = NULL;
        return 0;
    default: break;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

/* ---- entry points ----------------------------------------------------------------- */

static void register_class(HINSTANCE inst, const char *name, WNDPROC proc, HBRUSH background, UINT style)
{
    WNDCLASSEXA wc;
    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.style = style;
    wc.lpfnWndProc = proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = background;
    wc.lpszClassName = name;
    if (proc == dbg_proc || proc == pop_proc) wc.hIcon = LoadIconA(inst, MAKEINTRESOURCEA(IDI_APPICON));
    RegisterClassExA(&wc);
}

/* PMD85_DEBUGGER_TAB, PMD85_POPOUT: a number, an alias, or a tab's name or
 * label or the start of one, any case. */
static int tab_from_env_var(const char *var)
{
    static const struct { const char *name; int tab; } aliases[] = {
        { "cpu", TAB_DISASM }, { "disasm", TAB_DISASM }, { "io", TAB_IO }, { "iolog", TAB_IO },
        { "breaks", TAB_BREAKS }, { "mem", TAB_MEMORY }, { "regs", TAB_CONSOLE }, { "history", TAB_TRACE },
    };
    const char *tab = getenv(var);
    char *end;
    long number;
    size_t len, idx;
    if (!tab || !*tab) return -1;
    number = strtol(tab, &end, 10);
    if (end != tab && *end == '\0') return (number >= 0 && number < TAB_COUNT) ? (int)number : -1;
    len = strlen(tab);
    for (idx = 0; idx < sizeof aliases / sizeof aliases[0]; idx++)
        if (_stricmp(tab, aliases[idx].name) == 0) return aliases[idx].tab;
    for (idx = 0; idx < TAB_COUNT; idx++)
        if (_strnicmp(tab, k_tabs[idx].name, len) == 0 || _strnicmp(tab, k_tabs[idx].label, len) == 0)
            return (int)idx;
    for (idx = 0; idx < sizeof aliases / sizeof aliases[0]; idx++)
        if (_strnicmp(tab, aliases[idx].name, len) == 0) return aliases[idx].tab;
    return -1;
}

static int tab_from_env(void)
{
    return tab_from_env_var("PMD85_DEBUGGER_TAB");
}

/* The env hooks for captures, once the window is up: watches, a
 * break-on-change, the Memory tab's Go to, recording and a popped-out tab. */
static void env_hooks(debugger *d)
{
    const char *value;
    int tab;
    if ((value = getenv("PMD85_WATCH")) != NULL && *value) {
        char list[512], *item, *save = NULL;      /* a comma-separated list */
        snprintf(list, sizeof list, "%s", value);
        for (item = strtok_s(list, ",", &save); item; item = strtok_s(NULL, ",", &save)) {
            item = strip(item);
            if (*item) pmd85watch_add(item, PMD85DEBUG_SPACE_CPU);
        }
    }
    if ((value = getenv("PMD85_WATCH_BREAK")) != NULL && *value) {
        uint32_t lo, hi;
        char err[96];
        if (parse_in_space(d, PMD85DEBUG_SPACE_CPU, value, &lo, &hi, err, sizeof err))
            break_on_change(d, PMD85DEBUG_SPACE_CPU, lo, hi, err, sizeof err);
    }
    if ((value = getenv("PMD85_MEM_GOTO")) != NULL && *value) {
        SetWindowTextA(d->mem_goto, value);
        on_mem_goto(d);
    }
    if ((value = getenv("PMD85_HISTORY")) != NULL && *value && *value != '0') pmd85debug_trace_enable(d->dbg, 1);
    if ((tab = tab_from_env_var("PMD85_POPOUT")) >= 0) pop_out(d, tab);
    resync(d);
}

void pmd85_debugger_show(HWND parent, pmd85session *session)
{
    static int registered;
    INITCOMMONCONTROLSEX icc;
    HINSTANCE inst;
    debugger *d;
    ACCEL accels[6];
    int tab, w, h;
    MONITORINFO mi;

    if (g_dbg) {
        d = g_dbg;
        ShowWindow(d->hwnd, IsIconic(d->hwnd) ? SW_RESTORE : SW_SHOW);
        SetForegroundWindow(d->hwnd);
        if (!pmd85debug_is_engaged(d->dbg) || !IsWindowVisible(d->hwnd) || !pmd85debug_is_paused(d->dbg))
            attach_and_refresh(d);
        else
            resync(d);
        return;
    }

    icc.dwSize = sizeof icc;
    icc.dwICC = ICC_TAB_CLASSES | ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);
    inst = (HINSTANCE)GetWindowLongPtrA(parent, GWLP_HINSTANCE);
    if (!inst) inst = GetModuleHandleA(NULL);
    if (!registered) {
        register_class(inst, DBG_CLASS, dbg_proc, (HBRUSH)(COLOR_BTNFACE + 1), CS_HREDRAW | CS_VREDRAW);
        register_class(inst, DISASM_CLASS, disasm_proc, NULL, CS_DBLCLKS);
        register_class(inst, MEMVIEW_CLASS, memview_proc, NULL, 0);
        register_class(inst, PAGE_CLASS, page_proc, (HBRUSH)(COLOR_BTNFACE + 1), 0);
        register_class(inst, POP_CLASS, pop_proc, (HBRUSH)(COLOR_BTNFACE + 1), CS_HREDRAW | CS_VREDRAW);
        registered = 1;
    }

    d = calloc(1, sizeof *d);
    if (!d) return;
    d->session = session;
    d->dbg = pmd85session_debugger(session);
    if (!d->dbg) {
        free(d);
        MessageBoxA(parent, "The debugger could not be created for this session.", "Debugger Unavailable",
                    MB_ICONERROR);
        return;
    }
    d->selected = -1;
    d->pc_line = -1;
    d->fuji_count = -1;
    d->mem_sp = PMD85DEBUG_SPACE_CPU;
    d->mem_digits = 4;
    d->mem_size = 0x10000;
    d->mem_buf_line = -1;
    g_dbg = d;

    /* the start size, held inside the monitor's work area */
    d->dpi = window_dpi(parent);
    w = S(d, START_W);
    h = S(d, START_H);
    mi.cbSize = sizeof mi;
    if (GetMonitorInfoA(MonitorFromWindow(parent, MONITOR_DEFAULTTONEAREST), &mi)) {
        if (w > mi.rcWork.right - mi.rcWork.left - S(d, 40)) w = mi.rcWork.right - mi.rcWork.left - S(d, 40);
        if (h > mi.rcWork.bottom - mi.rcWork.top - S(d, 40)) h = mi.rcWork.bottom - mi.rcWork.top - S(d, 40);
    }
    /* owned by the main window: over it, and gone with it */
    d->hwnd = CreateWindowExA(0, DBG_CLASS, "PMD 85 Debugger", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                              CW_USEDEFAULT, CW_USEDEFAULT, w, h, parent, NULL, inst, NULL);
    if (!d->hwnd) {
        free(d);
        g_dbg = NULL;
        return;
    }
    if (window_dpi(d->hwnd) != d->dpi) {
        /* placed on a monitor of another DPI than the parent's */
        const int was = d->dpi;
        d->dpi = window_dpi(d->hwnd);
        SetWindowPos(d->hwnd, NULL, 0, 0, MulDiv(w, d->dpi, was), MulDiv(h, d->dpi, was),
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    make_fonts(d);
    d->bp_on = CreateSolidBrush(RGB(0xe0, 0x1b, 0x24));

    build_controls(d);

    /* the tab body under every page: its repaints never cover a label or a
     * pane (the Win32 FujiNet-tab overlap of the 2026-11-01 notes) */
    SetWindowPos(d->tabs, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

    /* F5/F7/F8/Shift+F8/F9/F12 work wherever the focus is in the window. */
    accels[0].fVirt = FVIRTKEY;          accels[0].key = VK_F5;  accels[0].cmd = IDC_RUN;
    accels[1].fVirt = FVIRTKEY;          accels[1].key = VK_F7;  accels[1].cmd = IDC_STEP;
    accels[2].fVirt = FVIRTKEY;          accels[2].key = VK_F8;  accels[2].cmd = IDC_OVER;
    accels[3].fVirt = FVIRTKEY | FSHIFT; accels[3].key = VK_F8;  accels[3].cmd = IDC_OUT;
    accels[4].fVirt = FVIRTKEY;          accels[4].key = VK_F9;  accels[4].cmd = IDC_TOGGLE_BP;
    accels[5].fVirt = FVIRTKEY;          accels[5].key = VK_F12; accels[5].cmd = IDCANCEL;
    d->accel = CreateAcceleratorTableA(accels, 6);

    tab = tab_from_env();
    d->page = tab >= 0 ? tab : TAB_CONSOLE;
    SendMessageA(d->tabs, TCM_SETCURSEL, (WPARAM)d->page, 0);
    show_page(d, d->page);
    layout(d);

    ShowWindow(d->hwnd, SW_SHOW);
    if (d->page == TAB_CONSOLE) SetFocus(d->con_in);
    attach_and_refresh(d);
    env_hooks(d);
}

int pmd85_debugger_visible(void)
{
    return g_dbg && IsWindowVisible(g_dbg->hwnd);
}

void pmd85_debugger_toggle(HWND parent, pmd85session *session)
{
    if (pmd85_debugger_visible()) hide_window(g_dbg);
    else pmd85_debugger_show(parent, session);
}

int pmd85_debugger_pretranslate(MSG *msg)
{
    if (!g_dbg || !g_dbg->accel) return 0;
    if (msg->hwnd != g_dbg->hwnd && !IsChild(g_dbg->hwnd, msg->hwnd)) {
        /* a popped-out tab's window: the same keys */
        int p, mine = 0;
        for (p = 0; p < TAB_COUNT; p++)
            if (g_dbg->popped[p] && (msg->hwnd == g_dbg->popped[p] || IsChild(g_dbg->popped[p], msg->hwnd))) mine = 1;
        if (!mine) return 0;
    }
    /* F12 (Alt+F12 too) closes without waiting for the accelerator (Windows
     * keeps F12 for debuggers); its key-up goes with it */
    if ((msg->message == WM_KEYDOWN || msg->message == WM_SYSKEYDOWN) && msg->wParam == VK_F12) {
        hide_window(g_dbg);
        return 1;
    }
    return TranslateAcceleratorA(g_dbg->hwnd, g_dbg->accel, msg) ? 1 : 0;
}
