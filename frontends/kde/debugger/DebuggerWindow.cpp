/*
 * Debugger window (Qt6 Widgets) over the session's 8080 debugger engine,
 * core/include/pmd85debug.h. The GNOME window's tabs and behaviour
 * (frontends/gnome/debugger/dbg_window.c), built the way
 * fujinet-go-coco-desktop's KDE debugger is.
 *
 * Tabs, in this order (PMD85_DEBUGGER_TAB picks the one a window opens on,
 * by number, by name or by the start of one):
 *   0 Console          the engine's command set, Tab completion, history
 *   1 Disassembly      breakpoint gutter, follow-PC, jump box, selectable row;
 *                      Intel 8080 or Z80 mnemonics, hex as C000h/$C000/0xC000/#C000
 *   2 Memory           the CPU's 64K as mapped now: Go to (a range is marked),
 *                      region labels, search (hex or text), poke
 *   3 Breakpoints      why it stopped; execute, read, write, access, IN, OUT,
 *                      IN/OUT on ports (Exact, or every mirror), conditions, hits
 *   4 Watches          addresses, symbols and ranges with their live values
 *   5 I/O              the memory map, the 8255s, the 8253, the 8251, the
 *                      modules and the Becker link; the I/O log beside them
 *   6 Trace            the instruction ring: live while the machine runs, all
 *                      of it (as recorded) at a stop
 *   7 Symbols          every known symbol (the monitor's, and loaded ones)
 *   8 FujiNet          every DriveWire packet, with the Becker port's state
 * The registers (PC SP A F BC DE HL, the flags S Z AC P CY) sit under the
 * tabs on every tab and are editable while the machine is stopped. Any tab
 * can be popped out into a window of its own (Pop Out, then Dock; closing
 * that window docks it); one tab always stays. Keys: F5 run/stop, F7 step,
 * F8 step over, Shift+F8 step out, F9 breakpoint on the selected line, F12
 * or Alt+F12 close. F5 to F12 are the PMD's K4 to K11 in the main window;
 * here they are the debugger's, as on GNOME.
 *
 * Showing the window engages the engine (which stops the machine); hiding it
 * releases, which lets the machine run on at full speed. A short timer polls
 * the engine's generation and stop serial and refreshes the tabs in front
 * when they moved; while the machine runs, the live tabs refresh twice a
 * second. Every new stop re-centres every view on the spot.
 * Environment hooks read at creation: PMD85_DEBUGGER_TAB, PMD85_WATCH,
 * PMD85_WATCH_BREAK, PMD85_MEM_GOTO, PMD85_HISTORY, PMD85_POPOUT.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "DebuggerWindow.h"

extern "C" {
#include "pmd85memtools.h"
}

#include <QCloseEvent>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QHideEvent>
#include <QIcon>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPointer>
#include <QRegularExpression>
#include <QShortcut>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStatusBar>
#include <QTextBlock>
#include <QTextCursor>
#include <QThread>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define DISASM_WINDOW 64        /* instructions fetched; as many lines show as fit */
#define MEM_ROW_TEXT 160        /* bytes of text a Memory row can take */
#define MEM_ROWS_MAX 256        /* rows of the dump shown at once */
#define POKE_MAX 64
#define TRACE_MAX 512
#define HIST_SHOWN 2000         /* lines on the Trace page */
#define HIST_READ 65536         /* the ring */
#define IOLOG_READ 4096
#define CONSOLE_LINES 5000
#define REGION_MAX 64
#define SYMBOLS_SHOWN 2000

namespace {

enum {
    TAB_CONSOLE, TAB_DISASM, TAB_MEMORY, TAB_BREAKS, TAB_WATCHES, TAB_IO, TAB_TRACE,
    TAB_SYMBOLS, TAB_FUJINET, TAB_COUNT
};

const char *const kTabNames[TAB_COUNT] = {
    "Console", "Disassembly", "Memory", "Breakpoints", "Watches", "I/O", "Trace",
    "Symbols", "FujiNet",
};

/* The register entries: the engine's register, its name, hex digits and tip. */
const struct { const char *name; int reg, digits; const char *tip; } kRegs[7] = {
    { "PC", PMD85DEBUG_REG_PC, 4, "The instruction about to run" },
    { "SP", PMD85DEBUG_REG_SP, 4, "The stack pointer" },
    { "A", PMD85DEBUG_REG_A, 2, "The accumulator" },
    { "F", PMD85DEBUG_REG_F, 2, "The flags, S Z 0 AC 0 P 1 CY" },
    { "BC", PMD85DEBUG_REG_BC, 4, "The register pair BC" },
    { "DE", PMD85DEBUG_REG_DE, 4, "The register pair DE" },
    { "HL", PMD85DEBUG_REG_HL, 4, "The register pair HL" },
};

/* The F bits as the strip shows them. */
const struct { const char *name; unsigned mask; const char *tip; } kFlags[5] = {
    { "S", PMD85DEBUG_F_S, "Sign" }, { "Z", PMD85DEBUG_F_Z, "Zero" },
    { "AC", PMD85DEBUG_F_AC, "Auxiliary carry" }, { "P", PMD85DEBUG_F_P, "Parity (even)" },
    { "CY", PMD85DEBUG_F_CY, "Carry" },
};

/* The breakpoint types the Breakpoints tab offers, in the order of its chooser;
 * from IN port on they take ports. */
const struct { const char *label; int type; } kBpTypes[7] = {
    { "Execute", PMD85DEBUG_BP_EXEC }, { "Read", PMD85DEBUG_BP_READ }, { "Write", PMD85DEBUG_BP_WRITE },
    { "Access", PMD85DEBUG_BP_ACCESS }, { "IN port", PMD85DEBUG_BP_IN }, { "OUT port", PMD85DEBUG_BP_OUT },
    { "IN/OUT port", PMD85DEBUG_BP_IO },
};
const int kFirstPortType = 4;

const QString kGray = QStringLiteral("color: gray;");

/* The blue of the PMD 85's K0-K11 keys (#6894B2, as in the app's icon) with
 * white on it, as on the keys, dimmed to 82 % so the white reads at 4.6:1 in
 * either theme; the key blue itself is the accent as text on a dark theme, a
 * darker blue on a light one. */
const QColor kAccent(0x55, 0x79, 0x92);
const QColor kAccentInk(0xFF, 0xFF, 0xFF);

QColor accentTextColor(const QWidget *w)
{
    if (w && w->palette().color(QPalette::Window).lightness() < 128) return QColor(0x68, 0x94, 0xB2);
    return QColor(0x2f, 0x5f, 0x80);
}

QTextCharFormat accentFormat()
{
    QTextCharFormat f;
    f.setBackground(kAccent);
    f.setForeground(kAccentInk);
    return f;
}

/* A watched range in the dump: a green the accent does not hide. */
QTextCharFormat watchFormat()
{
    QTextCharFormat f;
    f.setBackground(QColor(0x26, 0xa2, 0x69));
    f.setForeground(Qt::white);
    return f;
}

void setMono(QWidget *w)
{
    QFont f = w->font();
    f.setFamily(QStringLiteral("monospace"));
    f.setStyleHint(QFont::TypeWriter);
    w->setFont(f);
}

QPlainTextEdit *monoView()
{
    auto *v = new QPlainTextEdit;
    v->setReadOnly(true);
    setMono(v);
    v->setLineWrapMode(QPlainTextEdit::NoWrap);
    return v;
}

/* Engine text for a view: control bytes dropped. */
QString stripControl(const char *s)
{
    const QString in = QString::fromUtf8(s);
    QString out;
    out.reserve(in.size());
    for (const QChar c : in)
        if (c.unicode() >= 0x20 || c == QLatin1Char('\n') || c == QLatin1Char('\t')) out += c;
    return out;
}

QString hx(unsigned v, int digits)
{
    return QStringLiteral("%1").arg(v, digits, 16, QLatin1Char('0')).toUpper();
}

/* "Stopped" and the engine's reason: "stopped at 8C00h" reads "Stopped at
 * 8C00h", anything else "Stopped: <reason>". */
QString stoppedText(const QString &reason)
{
    if (reason.isEmpty() || reason == QLatin1String("stopped")) return QStringLiteral("Stopped");
    if (reason.startsWith(QLatin1String("stopped "))) return QStringLiteral("S") + reason.mid(1);
    return QStringLiteral("Stopped: ") + reason;
}

QLabel *titleLabel(const QString &text)
{
    auto *l = new QLabel(text);
    QFont f = l->font();
    f.setBold(true);
    l->setFont(f);
    return l;
}

QLabel *hintLabel(const QString &text)
{
    auto *l = new QLabel(text);
    l->setStyleSheet(kGray);
    l->setWordWrap(true);
    return l;
}

QLineEdit *smallEntry(const QString &placeholder, int chars)
{
    auto *e = new QLineEdit;
    e->setPlaceholderText(placeholder);
    e->setFixedWidth(e->fontMetrics().averageCharWidth() * chars + 16);
    return e;
}

/* A register entry exactly wide enough for its hex digits. */
void setDigits(QLineEdit *e, int digits)
{
    e->setFixedWidth(e->fontMetrics().horizontalAdvance(QString(digits, QLatin1Char('0'))) + 16);
}

/* A toggle takes the checked style (the accent), which is not the native
 * button's: one size for both states and every text, so it never jumps. */
void fixToggleSize(QPushButton *b, const QStringList &texts, int minHeight)
{
    b->ensurePolished();
    QSize s(0, minHeight);
    for (const bool on : { false, true })
        for (const QString &t : texts) {
            b->setChecked(on);
            b->setText(t);
            s = s.expandedTo(b->sizeHint());
        }
    b->setChecked(false);
    b->setText(texts.first());
    b->setFixedSize(s);
}

QString accentStyle()
{
    return QStringLiteral("QPushButton:checked { background:%1; color:%2; }").arg(kAccent.name(), kAccentInk.name());
}

/* Whether a view's reader is at its end (a log then follows new lines). */
bool atEnd(QPlainTextEdit *v)
{
    return v->verticalScrollBar()->value() >= v->verticalScrollBar()->maximum() - 1;
}

/* Replaces a view's text where the reader left it (a refresh must not throw
 * a scrolled view back to its top), or, following, at its end. */
void setText(QPlainTextEdit *v, const QString &text, bool follow = false)
{
    if (v->toPlainText() == text) {
        if (follow) v->verticalScrollBar()->setValue(v->verticalScrollBar()->maximum());
        return;
    }
    const int top = v->verticalScrollBar()->value(), left = v->horizontalScrollBar()->value();
    v->setPlainText(text);
    v->verticalScrollBar()->setValue(follow ? v->verticalScrollBar()->maximum() : top);
    v->horizontalScrollBar()->setValue(left);
}

/* A stretch of one line of a view in a format. */
QTextEdit::ExtraSelection spanSelection(QPlainTextEdit *v, int line, int from, int length, const QTextCharFormat &fmt)
{
    QTextEdit::ExtraSelection s;
    const QTextBlock block = v->document()->findBlockByNumber(line);
    s.cursor = QTextCursor(block);
    s.cursor.setPosition(block.position() + from);
    s.cursor.setPosition(block.position() + from + length, QTextCursor::KeepAnchor);
    s.format = fmt;
    return s;
}

/* A number as typed: hex by default; $, #, 0x or a trailing h say so too. */
bool parseNum(const QString &text, long *out)
{
    QString t = text.trimmed();
    int base = 16;
    if (t.isEmpty()) return false;
    if (t.startsWith(QLatin1Char('$')) || t.startsWith(QLatin1Char('#'))) t = t.mid(1);
    else if (t.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) t = t.mid(2);
    else if (t.endsWith(QLatin1Char('h'), Qt::CaseInsensitive)) t.chop(1);
    bool ok = false;
    const long v = t.toLong(&ok, base);
    if (!ok || t.isEmpty()) return false;
    *out = v;
    return true;
}

/* PMD85_DEBUGGER_TAB, PMD85_POPOUT: a number, an alias, or a tab's name or
 * the start of one, any case. */
int tabFromEnv(const char *var)
{
    static const struct { const char *name; int tab; } aliases[] = {
        { "cpu", TAB_DISASM }, { "disasm", TAB_DISASM }, { "io", TAB_IO }, { "iolog", TAB_IO },
        { "breaks", TAB_BREAKS }, { "mem", TAB_MEMORY }, { "regs", TAB_CONSOLE }, { "history", TAB_TRACE },
    };
    const QString tab = qEnvironmentVariable(var).trimmed();
    if (tab.isEmpty()) return -1;
    bool isNum = false;
    const int n = tab.toInt(&isNum);
    if (isNum) return n >= 0 && n < TAB_COUNT ? n : -1;
    for (const auto &a : aliases)
        if (tab.compare(QLatin1String(a.name), Qt::CaseInsensitive) == 0) return a.tab;
    for (int i = 0; i < TAB_COUNT; ++i)
        if (QString::fromUtf8(kTabNames[i]).startsWith(tab, Qt::CaseInsensitive)) return i;
    for (const auto &a : aliases)
        if (QString::fromUtf8(a.name).startsWith(tab, Qt::CaseInsensitive)) return a.tab;
    return -1;
}

/* The debugger's keys: F5 run/stop, F7 step, F8 step over, Shift+F8 step
 * out, F9 breakpoint, F12 (with Alt or without) close. */
bool isDebuggerKey(const QKeyEvent *e)
{
    const Qt::KeyboardModifiers mods = e->modifiers() & ~Qt::KeypadModifier;
    switch (e->key()) {
    case Qt::Key_F5: case Qt::Key_F7: case Qt::Key_F9: return mods == Qt::NoModifier;
    case Qt::Key_F8: return mods == Qt::NoModifier || mods == Qt::ShiftModifier;
    case Qt::Key_F12: return mods == Qt::NoModifier || mods == Qt::AltModifier;
    default: return false;
    }
}

QPointer<DebuggerWindow> s_win;

/* A tab's window: closing it docks the tab again. */
class PopWindow : public QWidget {
public:
    std::function<void()> onClose;
protected:
    void closeEvent(QCloseEvent *e) override
    {
        if (onClose) onClose();
        QWidget::closeEvent(e);
    }
};

} // namespace

void DebuggerWindow::show(QWidget *parent, pmd85session *session)
{
    if (!pmd85session_debugger(session)) return;
    if (!s_win) s_win = new DebuggerWindow(session, parent);
    /* showEvent engages, which stops the machine */
    s_win->QMainWindow::show();
    s_win->raise();
    s_win->activateWindow();
}

void DebuggerWindow::toggle(QWidget *parent, pmd85session *session)
{
    if (s_win && s_win->isVisible()) s_win->hide();
    else show(parent, session);
}

DebuggerWindow *DebuggerWindow::instance()
{
    return s_win;
}

DebuggerWindow::DebuggerWindow(pmd85session *session, QWidget *parent)
    : QMainWindow(parent, Qt::Window), m_session(session), m_dbg(pmd85session_debugger(session))
{
    setObjectName(QStringLiteral("debugger"));
    setWindowTitle(QStringLiteral("PMD 85 Debugger"));
    resize(1250, 820);

    auto *central = new QWidget;
    auto *root = new QVBoxLayout(central);
    root->addWidget(buildToolbar());
    m_tabs = new QTabWidget;
    m_tabs->setUsesScrollButtons(true);
    m_pages[TAB_CONSOLE] = buildConsole();
    m_pages[TAB_DISASM] = buildDisasm();
    m_pages[TAB_MEMORY] = buildMemory();
    m_pages[TAB_BREAKS] = buildBreaks();
    m_pages[TAB_WATCHES] = buildWatches();
    m_pages[TAB_IO] = buildIo();
    m_pages[TAB_TRACE] = buildTrace();
    m_pages[TAB_SYMBOLS] = buildSymbols();
    m_pages[TAB_FUJINET] = buildFujinet();
    for (int i = 0; i < TAB_COUNT; ++i) {
        /* a page's place in the tab widget is not its identity once tabs move
         * into windows of their own: each carries its own number */
        m_pages[i]->setProperty("tab", i);
        m_tabs->addTab(m_pages[i], QString::fromUtf8(kTabNames[i]).replace(QLatin1Char('&'), QLatin1String("&&")));
    }
    const int tab = tabFromEnv("PMD85_DEBUGGER_TAB");
    if (tab >= 0) m_tabs->setCurrentIndex(tab);
    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int) {
        const int page = currentTab();
        refreshPage(page, false);
        if (page == TAB_CONSOLE) m_conIn->setFocus();
    });
    root->addWidget(m_tabs, 1);
    root->addWidget(buildRegs());
    setCentralWidget(central);
    statusBar();

    /* for captures and tests: a watch list, a break-on-change, a Go to, a
     * popped-out tab (PMD85_HISTORY records from the first show) */
    {
        const QByteArray mg = qgetenv("PMD85_MEM_GOTO");
        const QByteArray wb = qgetenv("PMD85_WATCH_BREAK").trimmed();
        for (const QString &text : qEnvironmentVariable("PMD85_WATCH").split(QLatin1Char(','), Qt::SkipEmptyParts))
            if (!text.trimmed().isEmpty()) pmd85watch_add(text.trimmed().toUtf8().constData(), PMD85DEBUG_SPACE_CPU);
        uint32_t lo, hi;
        if (!wb.isEmpty() && pmd85sym_parse_range(m_dbg, PMD85DEBUG_SPACE_CPU, wb.constData(), &lo, &hi))
            pmd85debug_breakpoint_add(m_dbg, PMD85DEBUG_BP_WRITE, lo, hi, "value != old");
        if (!mg.isEmpty() && pmd85sym_parse_range(m_dbg, PMD85DEBUG_SPACE_CPU, mg.constData(), &lo, &hi))
            showInMemory(lo, hi);
        if (tabFromEnv("PMD85_POPOUT") >= 0) popOut(tabFromEnv("PMD85_POPOUT"));
    }

    /* the timer runs only while the window is shown (showEvent/hideEvent) */
    connect(&m_timer, &QTimer::timeout, this, [this] { tick(); });
}

/* Only at exit, with the main window: the session outlives its windows. */
DebuggerWindow::~DebuggerWindow()
{
    m_closing = true;       /* a peeled-off tab's window goes with the debugger */
    for (QWidget *&win : m_popped)
        if (win) {
            QWidget *w = win;
            win = nullptr;
            w->close();
        }
    pmd85debug_io_log_set_ports(m_dbg, nullptr);     /* the filter goes with the window */
    if (pmd85debug_is_engaged(m_dbg)) pmd85debug_set_engaged(m_dbg, 0);
}

/* ---- building ------------------------------------------------------------- */

/* Three rows: the stepping controls and Pop Out; then Break at, the symbols
 * and how the disassembly reads; then the status line, which has the width
 * of the window and is never cut. */
QWidget *DebuggerWindow::buildToolbar()
{
    auto *bar = new QWidget;
    auto *rows = new QVBoxLayout(bar);
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setSpacing(2);
    auto *h = new QHBoxLayout;
    h->setContentsMargins(0, 0, 0, 0);
    rows->addLayout(h);
    auto add = [&](QHBoxLayout *row, const QString &label, const QString &tip, std::function<void()> fn) {
        auto *b = new QPushButton(label);
        b->setFocusPolicy(Qt::NoFocus);
        b->setToolTip(tip);
        connect(b, &QPushButton::clicked, this, fn);
        row->addWidget(b);
        return b;
    };
    /* Run is a checkable button, checked while the machine is stopped: its
     * stylesheet gives that the accent. */
    m_runBtn = add(h, QStringLiteral("Pause (F5)"), QStringLiteral("Run, or pause before the next instruction"),
                   [this] { toggleRun(); });
    m_runBtn->setCheckable(true);
    m_runBtn->setStyleSheet(accentStyle());
    auto *step = add(h, QStringLiteral("Step (F7)"), QStringLiteral("One instruction"),
                     [this] { stepAnd([this] { pmd85debug_step(m_dbg); }); });
    add(h, QStringLiteral("Over (F8)"), QStringLiteral("Over a subroutine call (CALL, RST)"),
        [this] { stepAnd([this] { pmd85debug_step_over(m_dbg); }); });
    add(h, QStringLiteral("Out (Shift+F8)"), QStringLiteral("Until this routine returns"),
        [this] { stepAnd([this] { pmd85debug_step_out(m_dbg); }); });
    add(h, QStringLiteral("To Cursor"), QStringLiteral("Run to the selected disassembly line"), [this] { runToCursor(); });
    add(h, QStringLiteral("Clear BPs"), QStringLiteral("Remove every breakpoint"), [this] {
        clearBreakpoints();
        resync();
    });
    fixToggleSize(m_runBtn, { QStringLiteral("Pause (F5)"), QStringLiteral("Run (F5)") }, step->sizeHint().height());
    h->addStretch(1);
    add(h, QStringLiteral("Pop Out"), QStringLiteral("Move the tab showing into a window of its own; Dock puts it back"),
        [this] { popOut(currentTab()); });

    auto *second = new QHBoxLayout;
    second->setContentsMargins(0, 0, 0, 0);
    rows->addLayout(second);
    second->addWidget(new QLabel(QStringLiteral("Break at")));
    m_breakAt = smallEntry(QStringLiteral("symbol or hex"), 16);
    m_breakAt->setToolTip(QStringLiteral("Set an execute breakpoint at a symbol, a hex address or an expression"));
    connect(m_breakAt, &QLineEdit::returnPressed, this, [this] { breakAt(); });
    second->addWidget(m_breakAt);
    add(second, QStringLiteral("Symbols…"),
        QStringLiteral("Load a symbol file (NAME EQU addr, a z88dk .map, or NAME ADDR lines)"), [this] { loadSymbols(); });
    add(second, QStringLiteral("Clear Symbols"), QStringLiteral("Forget every loaded symbol; the monitor's stay"),
        [this] { clearSymbols(); });
    second->addSpacing(12);
    second->addWidget(new QLabel(QStringLiteral("Mnemonics")));
    m_syntax = new QComboBox;
    m_syntax->addItems({ QStringLiteral("Intel 8080"), QStringLiteral("Z80") });
    m_syntax->setToolTip(QStringLiteral("The mnemonics: Intel's own, or the Z80 spelling"));
    m_syntax->setFocusPolicy(Qt::NoFocus);
    m_syntax->setCurrentIndex((int)pmd85debug_syntax(m_dbg));
    connect(m_syntax, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int i) {
        if (i < 0) return;
        pmd85debug_set_syntax(m_dbg, (i8080_syntax)i);
        styleChanged();
    });
    second->addWidget(m_syntax);
    second->addWidget(new QLabel(QStringLiteral("Hex")));
    m_hexStyle = new QComboBox;
    m_hexStyle->addItems({ QStringLiteral("C000h"), QStringLiteral("$C000"), QStringLiteral("0xC000"),
                           QStringLiteral("#C000") });
    m_hexStyle->setToolTip(QStringLiteral("How hex numbers are shown (any of them is accepted when typed)"));
    m_hexStyle->setFocusPolicy(Qt::NoFocus);
    m_hexStyle->setCurrentIndex((int)pmd85debug_hex_style(m_dbg));
    connect(m_hexStyle, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int i) {
        if (i < 0) return;
        pmd85debug_set_hex_style(m_dbg, (i8080_hex)i);
        styleChanged();
    });
    second->addWidget(m_hexStyle);
    second->addStretch(1);

    /* the status line has a row of its own: its text is never cut or wrapped */
    m_status = new QLabel;
    m_status->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_status->setStyleSheet(kGray);
    m_status->setContentsMargins(2, 0, 2, 0);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_status->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    rows->addWidget(m_status);
    return bar;
}

QWidget *DebuggerWindow::buildConsole()
{
    auto *w = new QWidget;
    auto *v = new QVBoxLayout(w);
    m_conOut = monoView();
    m_conOut->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    m_conOut->setMaximumBlockCount(CONSOLE_LINES);
    m_conOut->setPlainText(QStringLiteral("PMD 85 debugger console (MHB8080A). Type 'help' for every command. "
                                          "Numbers: C000h, $C000, 0xC000, #C000, 49152.\n"));
    m_conIn = new QLineEdit;
    setMono(m_conIn);
    m_conIn->setPlaceholderText(QStringLiteral("Command (help, step, break, bpw, bpout, print, mem, poke, disasm, io, "
                                               "iolog, ...) — Tab completes, Up/Down recall"));
    m_conIn->installEventFilter(this);
    connect(m_conIn, &QLineEdit::returnPressed, this, [this] { runConsole(); });
    v->addWidget(m_conOut, 1);
    v->addWidget(m_conIn);
    return w;
}

/* Under the tabs, on every one of them: PC SP A F BC DE HL (Enter sets one
 * while the machine is stopped), the flags, and the machine. */
QWidget *DebuggerWindow::buildRegs()
{
    auto *w = new QWidget;
    auto *row = new QHBoxLayout(w);
    row->setContentsMargins(0, 0, 8, 0);
    row->setSpacing(6);
    for (int i = 0; i < 7; ++i) {
        auto *label = new QLabel(QString::fromUtf8(kRegs[i].name));
        label->setStyleSheet(kGray);
        row->addWidget(label);
        QLineEdit *e = m_reg[i] = new QLineEdit;
        setMono(e);
        e->setMaxLength(12);
        setDigits(e, kRegs[i].digits);
        e->setToolTip(QString::fromUtf8(kRegs[i].tip) +
                      QStringLiteral(" (Enter sets it, hex or an expression; only while stopped)"));
        connect(e, &QLineEdit::returnPressed, this, [this, i] { setReg(i); });
        row->addWidget(e);
        row->addSpacing(4);
    }
    row->addSpacing(8);
    for (int i = 0; i < 5; ++i) {
        m_flag[i] = new QCheckBox(QString::fromUtf8(kFlags[i].name));
        m_flag[i]->setFocusPolicy(Qt::NoFocus);
        m_flag[i]->setToolTip(QString::fromUtf8(kFlags[i].tip) + QStringLiteral(" (click to flip it; only while stopped)"));
        const unsigned mask = kFlags[i].mask;
        connect(m_flag[i], &QCheckBox::toggled, this, [this, mask](bool on) { setFlag(mask, on); });
        row->addWidget(m_flag[i]);
    }
    row->addStretch(1);
    m_machine = new QLabel;
    m_machine->setStyleSheet(kGray);
    row->addWidget(m_machine);
    return w;
}

/* The dump, Go to (an address, a symbol or a range, which it marks), Poke,
 * and the search bar. */
QWidget *DebuggerWindow::buildMemory()
{
    auto *w = new QWidget;
    auto *v = new QVBoxLayout(w);

    auto *nav = new QHBoxLayout;
    nav->addWidget(new QLabel(QStringLiteral("Go to")));
    m_memGoto = smallEntry(QStringLiteral("C000h / symbol / lo-hi"), 22);
    connect(m_memGoto, &QLineEdit::returnPressed, this, [this] { memGoto(); });
    nav->addWidget(m_memGoto);
    nav->addSpacing(12);
    nav->addWidget(new QLabel(QStringLiteral("Poke (address bytes)")));
    m_memPoke = smallEntry(QStringLiteral("0100 41 42"), 18);
    connect(m_memPoke, &QLineEdit::returnPressed, this, [this] { memWrite(); });
    nav->addWidget(m_memPoke);
    nav->addWidget(hintLabel(QStringLiteral("RAM and video RAM take it; ROM does not")), 1);
    v->addLayout(nav);
    v->addWidget(buildSearchBar());

    auto *dump = new QHBoxLayout;
    dump->setSpacing(0);
    m_mem = monoView();
    /* no scroll bar of its own: the dump is a window of rows over the space */
    m_mem->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_mem->viewport()->installEventFilter(this);
    m_memBar = new QScrollBar(Qt::Vertical);
    connect(m_memBar, &QScrollBar::valueChanged, this, [this](int row) {
        if (m_memFilling) return;
        m_memTop = (uint32_t)row;
        refreshMem();
    });
    dump->addWidget(m_mem, 1);
    dump->addWidget(m_memBar);
    v->addLayout(dump, 1);
    return w;
}

QWidget *DebuggerWindow::buildSearchBar()
{
    auto *bar = new QWidget;
    auto *row = new QHBoxLayout(bar);
    row->setContentsMargins(0, 0, 0, 0);
    row->addWidget(new QLabel(QStringLiteral("Search")));
    m_srchKind = new QComboBox;
    m_srchKind->addItems({ QStringLiteral("Hex"), QStringLiteral("Text") });
    m_srchKind->setToolTip(QStringLiteral("Hex bytes (86 41) or text (one byte per character)"));
    row->addWidget(m_srchKind);
    m_srchEntry = new QLineEdit;
    setMono(m_srchEntry);
    m_srchEntry->setPlaceholderText(QStringLiteral("search the 64K: 86 41, or text"));
    connect(m_srchEntry, &QLineEdit::returnPressed, this, [this] { memSearch(false); });
    row->addWidget(m_srchEntry, 1);
    auto *next = new QPushButton(QStringLiteral("Find Next"));
    auto *prev = new QPushButton(QStringLiteral("Find Previous"));
    connect(next, &QPushButton::clicked, this, [this] { memSearch(false); });
    connect(prev, &QPushButton::clicked, this, [this] { memSearch(true); });
    row->addWidget(next);
    row->addWidget(prev);
    m_srchNote = new QLabel;
    m_srchNote->setStyleSheet(kGray);
    m_srchNote->setMinimumWidth(m_srchNote->fontMetrics().averageCharWidth() * 18);
    row->addWidget(m_srchNote);
    return bar;
}

QWidget *DebuggerWindow::buildDisasm()
{
    auto *w = new QWidget;
    auto *v = new QVBoxLayout(w);
    auto *row = new QHBoxLayout;
    m_followPc = new QCheckBox(QStringLiteral("Follow PC"));
    m_followPc->setChecked(true);
    connect(m_followPc, &QCheckBox::clicked, this, [this] { refreshDisasm(); });
    m_jump = smallEntry(QStringLiteral("8000h / symbol / expression"), 24);
    connect(m_jump, &QLineEdit::returnPressed, this, [this] { jumpTo(); });
    row->addWidget(m_followPc);
    row->addSpacing(8);
    row->addWidget(new QLabel(QStringLiteral("Jump to")));
    row->addWidget(m_jump);
    row->addSpacing(8);
    row->addWidget(hintLabel(QStringLiteral("Click selects a line; double-click, F9 or the gutter toggles its "
                                            "breakpoint; scroll to browse")), 1);
    v->addLayout(row);
    m_disasm = monoView();
    /* no scrollbar: the wheel scrolls by instructions, as many lines as fit */
    m_disasm->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_disasm->setFocusPolicy(Qt::NoFocus);
    m_disasm->viewport()->setCursor(Qt::ArrowCursor);
    m_disasm->viewport()->installEventFilter(this);
    v->addWidget(m_disasm, 1);
    return w;
}

QWidget *DebuggerWindow::buildBreaks()
{
    auto *w = new QWidget;
    auto *v = new QVBoxLayout(w);

    auto *head = new QHBoxLayout;
    m_bpStop = new QLabel;
    m_bpStop->setStyleSheet(QStringLiteral("font-weight: bold;"));
    m_bpStop->setWordWrap(true);
    head->addWidget(m_bpStop, 1);
    auto *clearHits = new QPushButton(QStringLiteral("Clear Hits"));
    clearHits->setToolTip(QStringLiteral("Zero every hit count"));
    connect(clearHits, &QPushButton::clicked, this, [this] {
        pmd85debug_breakpoint_clear_hits(m_dbg);
        resync();
    });
    head->addWidget(clearHits);
    v->addLayout(head);

    m_bpTable = new QTableWidget(0, 4);
    m_bpTable->setHorizontalHeaderLabels({ QStringLiteral("On"), QStringLiteral("Breakpoint"), QStringLiteral("Hits"),
                                           QString() });
    m_bpTable->verticalHeader()->setVisible(false);
    m_bpTable->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_bpTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_bpTable->setSelectionMode(QAbstractItemView::NoSelection);
    m_bpTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_bpTable->setFocusPolicy(Qt::NoFocus);
    connect(m_bpTable, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *item) {
        if (m_bpFilling || item->column() != 0) return;
        pmd85debug_breakpoint_enable(m_dbg, item->data(Qt::UserRole).toInt(), item->checkState() == Qt::Checked);
        syncLater();
    });
    v->addWidget(m_bpTable, 1);
    m_bpEmpty = hintLabel(QStringLiteral("No breakpoints. Select a disassembly line and press F9, or add one below."));
    v->addWidget(m_bpEmpty);

    auto *row = new QHBoxLayout;
    m_bpType = new QComboBox;
    for (const auto &entry : kBpTypes) m_bpType->addItem(QString::fromUtf8(entry.label));
    m_bpExact = new QCheckBox(QStringLiteral("Exact"));
    m_bpExact->setToolTip(QStringLiteral("A port breakpoint on these port numbers only. Without it, it is on the "
                                         "register they reach, at every mirror (the PMD's chips decode only some "
                                         "address bits: the system PIO's port C is F6h, and 86h as BASIC writes it)."));
    m_bpExact->setEnabled(false);
    connect(m_bpType, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int i) { m_bpExact->setEnabled(i >= kFirstPortType); });
    m_bpStart = smallEntry(QStringLiteral("C000h / symbol / port"), 22);
    m_bpEnd = smallEntry(QStringLiteral("(end)"), 9);
    m_bpCond = new QLineEdit;
    m_bpCond->setPlaceholderText(QStringLiteral("condition, e.g. a == FFh && value != old — optional"));
    auto *add = new QPushButton(QStringLiteral("Add"));
    auto *clear = new QPushButton(QStringLiteral("Clear All"));
    connect(add, &QPushButton::clicked, this, [this] { addBreakpoint(); });
    connect(clear, &QPushButton::clicked, this, [this] {
        clearBreakpoints();
        resync();
    });
    for (QLineEdit *e : { m_bpStart, m_bpEnd, m_bpCond })
        connect(e, &QLineEdit::returnPressed, this, [this] { addBreakpoint(); });
    row->addWidget(m_bpType);
    row->addWidget(m_bpExact);
    row->addWidget(m_bpStart);
    row->addWidget(m_bpEnd);
    row->addWidget(m_bpCond, 1);
    row->addWidget(add);
    row->addWidget(clear);
    v->addLayout(row);

    m_bpMsg = new QLabel;
    m_bpMsg->setWordWrap(true);
    m_bpMsg->setStyleSheet(QStringLiteral("color: %1;").arg(accentTextColor(this).name()));
    v->addWidget(m_bpMsg);
    v->addWidget(hintLabel(QStringLiteral("Numbers are hex. A condition is an expression like the console's (a, hl, "
                                          "zf, [C000h]); `value`, `addr` (or `port`) and `old` are the access. A "
                                          "read, write or port breakpoint stops right after the instruction that "
                                          "made the access. A disabled execute breakpoint shows as a grey hollow "
                                          "dot. A port breakpoint stops at every mirror of its port (the I/O tab "
                                          "lists them) unless it is Exact.")));
    return w;
}

QWidget *DebuggerWindow::buildWatches()
{
    auto *w = new QWidget;
    auto *v = new QVBoxLayout(w);
    auto *row = new QHBoxLayout;
    row->addWidget(new QLabel(QStringLiteral("Watch")));
    m_wtEntry = new QLineEdit;
    setMono(m_wtEntry);
    m_wtEntry->setPlaceholderText(QStringLiteral("address, symbol, symbol+3, {ptr}, C000-C03F"));
    connect(m_wtEntry, &QLineEdit::returnPressed, this, [this] { addWatch(m_wtEntry->text()); });
    auto *add = new QPushButton(QStringLiteral("Add"));
    connect(add, &QPushButton::clicked, this, [this] { addWatch(m_wtEntry->text()); });
    row->addWidget(m_wtEntry, 1);
    row->addWidget(add);
    v->addLayout(row);

    m_wtTable = new QTableWidget(0, 2);
    m_wtTable->setHorizontalHeaderLabels({ QStringLiteral("Watch"), QString() });
    m_wtTable->verticalHeader()->setVisible(false);
    m_wtTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_wtTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Fixed);
    m_wtTable->setColumnWidth(1, 350);
    m_wtTable->verticalHeader()->setDefaultSectionSize(34);
    m_wtTable->setSelectionMode(QAbstractItemView::NoSelection);
    m_wtTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_wtTable->setFocusPolicy(Qt::NoFocus);
    v->addWidget(m_wtTable, 1);
    v->addWidget(hintLabel(QStringLiteral("No watches yet? Type an address, a symbol, symbol+3, {ptr} or a range "
                                          "(C000-C03F) above. The values are read at a stop. A watch is kept as "
                                          "text, so a symbol that loads later starts resolving. Break on change "
                                          "stops after a write that alters the value.")));
    return w;
}

/* The chips and the map left, the I/O log right. */
QWidget *DebuggerWindow::buildIo()
{
    auto *split = new QSplitter(Qt::Horizontal);
    auto *left = new QWidget;
    auto *lv = new QVBoxLayout(left);
    lv->addWidget(titleLabel(QStringLiteral("Machine, memory and chips")));
    m_ioText = monoView();
    m_ioText->setObjectName(QStringLiteral("ioText"));
    lv->addWidget(m_ioText, 1);
    left->setMinimumWidth(480);

    auto *right = new QWidget;
    auto *rv = new QVBoxLayout(right);
    rv->addWidget(titleLabel(QStringLiteral("I/O log (T-state, PC, access, port name)")));
    auto *row = new QHBoxLayout;
    m_ioOn = new QCheckBox(QStringLiteral("Log"));
    m_ioOn->setToolTip(QStringLiteral("Record every IN and OUT while the debugger is open"));
    connect(m_ioOn, &QCheckBox::toggled, this, [this](bool on) {
        if (m_ioSync) return;
        pmd85debug_io_log_enable(m_dbg, on ? 1 : 0);
        refreshIoLog(true);
    });
    m_ioFilter = new QLineEdit;
    m_ioFilter->setPlaceholderText(QStringLiteral("port, lo-hi or name: F4-F7, =86, SYS PIO"));
    m_ioFilter->setToolTip(QStringLiteral("A port or a range takes its mirrors too (the system PIO is F4-F7 and "
                                          "84-87, A4-A7...); =86 is that number only; a name takes every port of "
                                          "that chip or register. Only these ports are recorded from then on."));
    connect(m_ioFilter, &QLineEdit::textChanged, this, [this] { refreshIoLog(true); });
    auto *clear = new QPushButton(QStringLiteral("Clear"));
    connect(clear, &QPushButton::clicked, this, [this] {
        pmd85debug_io_log_clear(m_dbg);
        refreshIoLog(true);
    });
    row->addWidget(m_ioOn);
    row->addWidget(new QLabel(QStringLiteral("Ports")));
    row->addWidget(m_ioFilter, 1);
    row->addWidget(clear);
    rv->addLayout(row);
    /* under the filter, wrapping: its text changes as one types, and it must
     * not widen the window */
    m_ioNote = hintLabel(QString());
    rv->addWidget(m_ioNote);
    m_ioLog = monoView();
    m_ioLog->setObjectName(QStringLiteral("ioLog"));
    rv->addWidget(m_ioLog, 1);
    right->setMinimumWidth(420);

    split->addWidget(left);
    split->addWidget(right);
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 1);
    split->setChildrenCollapsible(false);
    return split;
}

/* Trace: Record, a filter, Clear, and the engine's instruction ring. */
QWidget *DebuggerWindow::buildTrace()
{
    auto *w = new QWidget;
    auto *v = new QVBoxLayout(w);
    auto *bar = new QHBoxLayout;

    m_hRec = new QPushButton(QStringLiteral("Record"));
    m_hRec->setCheckable(true);
    m_hRec->setFocusPolicy(Qt::NoFocus);
    m_hRec->setToolTip(QStringLiteral("Record every instruction the CPU runs (the machine runs slower)"));
    m_hRec->setStyleSheet(accentStyle());
    fixToggleSize(m_hRec, { QStringLiteral("Record") }, m_hRec->sizeHint().height());
    connect(m_hRec, &QPushButton::toggled, this, [this](bool on) {
        if (m_hSync) return;
        pmd85debug_trace_enable(m_dbg, on ? 1 : 0);
        m_hSig = ~(uint64_t)0;
        refreshAll();
    });
    m_hFilter = new QComboBox;
    m_hFilter->addItems({ QStringLiteral("All instructions"), QStringLiteral("Branches only"),
                          QStringLiteral("In range"), QStringLiteral("IN/OUT only") });
    m_hRange = new QLineEdit;
    setMono(m_hRange);
    m_hRange->setPlaceholderText(QStringLiteral("range: 8000-8FFF or a symbol"));
    connect(m_hFilter, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { refreshTrace(true); });
    connect(m_hRange, &QLineEdit::returnPressed, this, [this] { refreshTrace(true); });
    auto *clear = new QPushButton(QStringLiteral("Clear"));
    connect(clear, &QPushButton::clicked, this, [this] {
        pmd85debug_trace_clear(m_dbg);
        m_hSig = ~(uint64_t)0;
        refreshAll();
    });
    m_hNote = new QLabel;
    m_hNote->setStyleSheet(kGray);
    m_hNote->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    bar->addWidget(m_hRec);
    bar->addWidget(m_hFilter);
    bar->addWidget(m_hRange, 1);
    bar->addWidget(clear);
    bar->addWidget(m_hNote, 1);
    v->addLayout(bar);
    m_hText = monoView();
    v->addWidget(m_hText, 1);
    return w;
}

/* A filter over every known symbol, built-in and loaded; activating a row
 * opens the disassembly at its address. */
QWidget *DebuggerWindow::buildSymbols()
{
    auto *w = new QWidget;
    auto *v = new QVBoxLayout(w);
    auto *row = new QHBoxLayout;
    row->addWidget(new QLabel(QStringLiteral("Filter")));
    m_symFilter = new QLineEdit;
    m_symFilter->setPlaceholderText(QStringLiteral("filter by name"));
    m_symFilter->setClearButtonEnabled(true);
    connect(m_symFilter, &QLineEdit::textChanged, this, [this] { refreshSymbols(true); });
    row->addWidget(m_symFilter, 1);
    m_symCount = new QLabel;
    m_symCount->setStyleSheet(kGray);
    row->addWidget(m_symCount);
    auto *brk = new QPushButton(QStringLiteral("Break at"));
    brk->setToolTip(QStringLiteral("An execute breakpoint at the selected symbol"));
    connect(brk, &QPushButton::clicked, this, [this] {
        const int r = m_symTable->currentRow();
        QTableWidgetItem *item = r >= 0 ? m_symTable->item(r, 0) : nullptr;
        if (!item) {
            message(QStringLiteral("Select a symbol first"));
            return;
        }
        const uint16_t addr = (uint16_t)item->data(Qt::UserRole).toUInt();
        if (!pmd85debug_breakpoint_is_set(m_dbg, addr)) pmd85debug_breakpoint_toggle(m_dbg, addr);
        resync();
    });
    auto *load = new QPushButton(QStringLiteral("Load…"));
    load->setToolTip(QStringLiteral("Load a symbol file on top of the symbols already known"));
    connect(load, &QPushButton::clicked, this, [this] { loadSymbols(); });
    auto *clear = new QPushButton(QStringLiteral("Clear"));
    clear->setToolTip(QStringLiteral("Forget every loaded symbol; the monitor's stay"));
    connect(clear, &QPushButton::clicked, this, [this] { clearSymbols(); });
    row->addWidget(brk);
    row->addWidget(load);
    row->addWidget(clear);
    v->addLayout(row);
    m_symInfo = hintLabel(QString());
    v->addWidget(m_symInfo);

    m_symTable = new QTableWidget(0, 2);
    m_symTable->setHorizontalHeaderLabels({ QStringLiteral("Address"), QStringLiteral("Name") });
    m_symTable->verticalHeader()->setVisible(false);
    m_symTable->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_symTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_symTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_symTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_symTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    setMono(m_symTable);
    auto activate = [this](int r) {
        QTableWidgetItem *item = r >= 0 ? m_symTable->item(r, 0) : nullptr;
        if (item) showInDisassembly((uint16_t)item->data(Qt::UserRole).toUInt());
    };
    connect(m_symTable, &QTableWidget::cellDoubleClicked, this, [activate](int r, int) { activate(r); });
    connect(m_symTable, &QTableWidget::itemActivated, this, [activate](QTableWidgetItem *item) { activate(item->row()); });
    v->addWidget(m_symTable, 1);

    auto *addRow = new QHBoxLayout;
    addRow->addWidget(new QLabel(QStringLiteral("Add a symbol")));
    m_symAddr = smallEntry(QStringLiteral("address"), 10);
    m_symName = smallEntry(QStringLiteral("name"), 20);
    auto *add = new QPushButton(QStringLiteral("Add"));
    auto doAdd = [this] {
        long a;
        const QString name = m_symName->text().trimmed();
        if (name.isEmpty()) {
            message(QStringLiteral("Give the symbol a name"));
            return;
        }
        if (!addressOf(m_symAddr->text(), &a)) return;
        pmd85debug_symbol_add(m_dbg, (uint16_t)a, name.toUtf8().constData());
        m_symName->clear();
        m_symAddr->clear();
        refreshSymbols(true);
        resync();
    };
    connect(add, &QPushButton::clicked, this, doAdd);
    connect(m_symName, &QLineEdit::returnPressed, this, doAdd);
    connect(m_symAddr, &QLineEdit::returnPressed, this, doAdd);
    addRow->addWidget(m_symAddr);
    addRow->addWidget(m_symName);
    addRow->addWidget(add);
    addRow->addStretch(1);
    v->addLayout(addRow);
    v->addWidget(hintLabel(QStringLiteral("Double-click a row (or press Enter on it) to open its address in the "
                                          "Disassembly.")));
    return w;
}

/* The packets left (a note, Hide READY probes and Clear over them), the
 * Becker port's state right. */
QWidget *DebuggerWindow::buildFujinet()
{
    auto *split = new QSplitter(Qt::Horizontal);
    auto *left = new QWidget;
    auto *lv = new QVBoxLayout(left);
    lv->addWidget(titleLabel(QStringLiteral("DriveWire packets")));
    auto *row = new QHBoxLayout;
    m_fujiNote = new QLabel;
    m_fujiNote->setStyleSheet(kGray);
    m_fujiNote->setWordWrap(true);
    m_fujiHideReady = new QCheckBox(QStringLiteral("Hide READY probes"));
    m_fujiHideReady->setChecked(true);
    m_fujiHideReady->setToolTip(QStringLiteral("FujiNet CONFIG asks E2 00 before every call"));
    connect(m_fujiHideReady, &QCheckBox::toggled, this, [this] { refreshFujinet(true); });
    auto *clear = new QPushButton(QStringLiteral("Clear"));
    connect(clear, &QPushButton::clicked, this, [this] {
        pmd85debug_fujinet_trace_clear(m_dbg);
        refreshFujinet(true);
    });
    row->addWidget(m_fujiNote, 1);
    row->addWidget(m_fujiHideReady);
    row->addWidget(clear);
    lv->addLayout(row);
    m_fujiText = monoView();
    lv->addWidget(m_fujiText, 1);
    left->setMinimumWidth(560);

    auto *right = new QWidget;
    auto *rv = new QVBoxLayout(right);
    rv->addWidget(titleLabel(QStringLiteral("Becker port")));
    m_fujiState = monoView();
    rv->addWidget(m_fujiState, 1);
    right->setMinimumWidth(340);
    split->addWidget(left);
    split->addWidget(right);
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 2);
    split->setChildrenCollapsible(false);
    return split;
}

/* ---- refresh -------------------------------------------------------------- */

/* The one question every refresh asks, answered from the engine's locked
 * snapshot. */
bool DebuggerWindow::stopped()
{
    pmd85debug_stop snap;
    pmd85debug_stop_snapshot(m_dbg, &snap);
    return snap.paused != 0;
}

/* A number in the hex style the toolbar picked. */
QString DebuggerWindow::hexOf(unsigned value, int digits)
{
    char buf[24];
    pmd85debug_format_hex(m_dbg, value, digits, buf, sizeof buf);
    return QString::fromLatin1(buf);
}

void DebuggerWindow::refreshStatus()
{
    pmd85debug_stop snap;
    pmd85debug_stop_snapshot(m_dbg, &snap);
    const bool stop = snap.paused != 0;
    QString text = QStringLiteral("Running");
    if (stop) {
        text = stoppedText(stripControl(snap.reason));
        /* where, by name when it has one */
        char name[64];
        if (snap.reason_addr >= 0 && pmd85debug_symbol_at(m_dbg, (uint16_t)snap.reason_addr, name, sizeof name) &&
            name[0] && !text.contains(QString::fromUtf8(name)))
            text += QStringLiteral("  (%1)").arg(QString::fromUtf8(name));
    }
    if (m_status->text() != text) {
        m_status->setText(text);
        m_status->setToolTip(text);
    }
    const QString run = stop ? QStringLiteral("Run (F5)") : QStringLiteral("Pause (F5)");
    if (m_runBtn->text() != run) m_runBtn->setText(run);
    if (m_runBtn->isChecked() != stop) m_runBtn->setChecked(stop);
}

/* The refresh never overwrites a value being typed. */
void DebuggerWindow::setEntry(QLineEdit *e, const QString &text)
{
    if (e->hasFocus()) return;
    if (e->text() != text) e->setText(text);
}

void DebuggerWindow::refreshCpu()
{
    pmd85debug_regs r;
    const bool ok = pmd85debug_regs_get(m_dbg, &r) != 0;
    m_regFilling = true;
    for (QLineEdit *e : m_reg) e->setEnabled(ok);
    for (QCheckBox *c : m_flag) c->setEnabled(ok);
    if (!ok) {
        for (QLineEdit *e : m_reg) setEntry(e, QString());
        m_regFilling = false;
        return;
    }
    const unsigned vals[7] = { r.pc, r.sp, r.a, r.f, (unsigned)(r.b << 8 | r.c), (unsigned)(r.d << 8 | r.e),
                               (unsigned)(r.h << 8 | r.l) };
    for (int i = 0; i < 7; ++i) setEntry(m_reg[i], hx(vals[i], kRegs[i].digits));
    for (int i = 0; i < 5; ++i) m_flag[i]->setChecked((r.f & kFlags[i].mask) != 0);
    m_machine->setText(QStringLiteral("%1, MHB8080A   %2%3")
                           .arg(QString::fromUtf8(pmd85session_model_name(pmd85session_model(m_session))),
                                r.iff ? QStringLiteral("EI") : QStringLiteral("DI"),
                                r.halt ? QStringLiteral("   HALT") : QString()));
    m_regFilling = false;
}

/* The dump lines that fit the view (the header takes one). */
int DebuggerWindow::memVisibleRows() const
{
    const int line = m_mem->fontMetrics().lineSpacing();
    const int height = m_mem->viewport()->height() - 2 * (int)m_mem->document()->documentMargin();
    if (line <= 0 || height <= 0) return 24;
    return qBound(4, height / line - 1, MEM_ROWS_MAX);
}

/* The window of rows the dump shows: the address, 3 columns a byte, the text,
 * and the memory-map region each row starts in (one fetch of the map). The
 * Go to / search range stays marked, and so does every watch. */
void DebuggerWindow::refreshMem()
{
    if (!stopped()) {
        setText(m_mem, QStringLiteral("The machine is running: stop it (F5) to read memory."));
        m_mem->setExtraSelections({});
        return;
    }
    static uint8_t mem[MEM_ROWS_MAX * 16];
    static char text[MEM_ROWS_MAX * MEM_ROW_TEXT + 256];
    static pmd85debug_region map[REGION_MAX];
    const uint32_t total = 0x10000 / 16;
    const int vis = memVisibleRows();
    const uint32_t maxTop = total > (uint32_t)vis ? total - (uint32_t)vis : 0;
    const int prefix = 6;                 /* "C000  " */
    if (m_memTop > maxTop) m_memTop = maxTop;
    memset(mem, 0, sizeof mem);
    const int got = pmd85debug_mem_read(m_dbg, PMD85DEBUG_SPACE_CPU, m_memTop * 16, mem, vis * 16);
    const int regions = pmd85debug_memory_map(m_dbg, map, REGION_MAX);

    int len = snprintf(text, sizeof text, "%*s", prefix, "");
    for (int col = 0; col < 16; ++col) len += snprintf(text + len, sizeof text - (size_t)len, "%X  ", col);
    for (int row = 0; row < vis; ++row) {
        const uint8_t *bytes = mem + row * 16;
        const uint32_t addr = (m_memTop + (uint32_t)row) * 16;
        len += snprintf(text + len, sizeof text - (size_t)len, "\n%04X  ", addr);
        for (int col = 0; col < 16; ++col) {
            if (row * 16 + col < got) len += snprintf(text + len, sizeof text - (size_t)len, "%02X ", bytes[col]);
            else len += snprintf(text + len, sizeof text - (size_t)len, "-- ");
        }
        text[len++] = ' ';
        for (int col = 0; col < 16; ++col)
            text[len++] = row * 16 + col < got && bytes[col] >= 0x20 && bytes[col] < 0x7F ? (char)bytes[col] : '.';
        if (regions > 0) {
            char name[64];
            pmd85mem_region_name(map, regions, (uint16_t)addr, name, sizeof name);
            if (name[0]) len += snprintf(text + len, sizeof text - (size_t)len, "  %s", name);
        }
    }
    setText(m_mem, QString::fromLatin1(text, len));
    m_mem->verticalScrollBar()->setValue(0);

    m_memFilling = true;
    m_memBar->setRange(0, (int)maxTop);
    m_memBar->setPageStep(vis);
    m_memBar->setSingleStep(1);
    m_memBar->setValue((int)m_memTop);
    m_memFilling = false;

    /* the ranges marked: each row's bytes in the hex and in the text column,
     * the gap between two marked bytes filled so it reads as a bar */
    QList<QTextEdit::ExtraSelection> sel;
    auto mark = [&](uint32_t from, uint32_t to, const QTextCharFormat &fmt) {
        const uint32_t firstRow = qMax(from / 16, m_memTop), lastRow = qMin(to / 16, m_memTop + (uint32_t)vis - 1);
        for (uint32_t row = firstRow; row <= lastRow && row >= firstRow; ++row) {
            const int first = qMax((int)from - (int)(row * 16), 0), last = qMin((int)to - (int)(row * 16), 15);
            const int block = 1 + (int)(row - m_memTop);
            sel << spanSelection(m_mem, block, prefix + first * 3, (last - first) * 3 + 2, fmt);
            sel << spanSelection(m_mem, block, prefix + 48 + 1 + first, last - first + 1, fmt);
        }
    };
    for (int i = 0; i < pmd85watch_count(); ++i) {
        uint32_t lo, hi;
        if (pmd85watch_range(m_dbg, i, &lo, &hi)) mark(lo, hi, watchFormat());
    }
    if (m_hl) mark(m_hlLo, m_hlHi, accentFormat());
    m_mem->setExtraSelections(sel);
}

/* Memory scrolled so the row holding addr sits a few rows down. */
void DebuggerWindow::scrollMemory(uint32_t addr)
{
    const uint32_t row = addr / 16;
    m_memTop = row > 4 ? row - 4 : 0;
    refreshMem();
}

/* The disassembly lines that fit the view. */
int DebuggerWindow::visibleRows() const
{
    const int line = m_disasm->fontMetrics().lineSpacing();
    const int height = m_disasm->viewport()->height() - 2 * (int)m_disasm->document()->documentMargin();
    if (line <= 0 || height <= 0) return 32;
    return qBound(4, height / line, DISASM_WINDOW);
}

/* As many lines as fit, from the top address (following the PC, it sits a
 * third of the way down). A label gets a line of its own above its
 * instruction; the gutter has a filled dot for an enabled breakpoint, a
 * hollow one for a disabled one, then the PC's arrow. */
void DebuggerWindow::refreshDisasm()
{
    static pmd85debug_line lines[DISASM_WINDOW];
    pmd85debug_regs r;
    if (!pmd85debug_regs_get(m_dbg, &r)) {
        m_lineAddr.clear();
        setText(m_disasm, QStringLiteral("The machine is running: stop it (F5) to read the program."));
        m_disasm->setExtraSelections({});
        return;
    }
    const int rows = visibleRows();
    if (m_followPc->isChecked()) {
        int top = pmd85debug_row_address(m_dbg, r.pc, -(rows / 3));
        if (top > r.pc) top = 0;       /* near 0000h it wraps: start at the bottom */
        m_disasmTop = (uint16_t)top;
    }
    int pcIndex = -1;
    const int n = pmd85debug_disassemble_ex(m_dbg, m_disasmTop, lines, qMin(rows, DISASM_WINDOW), &pcIndex);

    struct Span { int line, from, length; };
    std::vector<Span> grays;
    std::vector<int> dots;              /* per line: 1 on, 2 off, 0 none */
    int pcLine = -1, selLine = -1;
    m_lineAddr.clear();
    QString text;
    char buf[160];
    for (int i = 0; i < n && (int)m_lineAddr.size() < rows; ++i) {
        if (lines[i].label[0]) {
            if (!m_lineAddr.empty()) text += QLatin1Char('\n');
            const QString label = QStringLiteral("      %1:").arg(stripControl(lines[i].label));
            grays.push_back({ (int)m_lineAddr.size(), 0, (int)label.size() });
            text += label;
            m_lineAddr.push_back(-1);
            dots.push_back(0);
            if ((int)m_lineAddr.size() >= rows) break;
        }
        if (!m_lineAddr.empty()) text += QLatin1Char('\n');
        QString ln = lines[i].has_breakpoint ? QStringLiteral("●") : lines[i].bp_disabled ? QStringLiteral("○")
                                                                                          : QStringLiteral(" ");
        snprintf(buf, sizeof buf, "%c %04X  %-11s %-18s", lines[i].is_pc ? '>' : ' ', lines[i].address,
                 lines[i].bytes, lines[i].disasm);
        ln += QString::fromUtf8(buf);
        if (lines[i].comment[0]) {
            const QString comment = QStringLiteral("; ") + stripControl(lines[i].comment);
            grays.push_back({ (int)m_lineAddr.size(), (int)ln.size(), (int)comment.size() });
            ln += comment;
        }
        text += ln;
        if (i == pcIndex) pcLine = (int)m_lineAddr.size();
        if (lines[i].address == m_selected) selLine = (int)m_lineAddr.size();
        dots.push_back(lines[i].has_breakpoint ? 1 : lines[i].bp_disabled ? 2 : 0);
        m_lineAddr.push_back(lines[i].address);
    }
    if (n == 0) text = QStringLiteral("(no disassembly)");
    m_disasm->setPlainText(text);
    m_disasm->verticalScrollBar()->setValue(0);

    /* The PC's line is the accent bar: the block's own background, not an
     * extra selection -- a full-width selection paints over the gutter's
     * red dot, a block background lies under it. */
    if (pcLine >= 0) {
        QTextCursor cur(m_disasm->document()->findBlockByNumber(pcLine));
        QTextBlockFormat bf;
        bf.setBackground(kAccent);
        cur.setBlockFormat(bf);
        cur.select(QTextCursor::LineUnderCursor);
        QTextCharFormat cf;
        cf.setForeground(kAccentInk);
        if (pcLine == selLine) {
            cf.setFontUnderline(true);
            cf.setFontWeight(QFont::Bold);
        }
        cur.mergeCharFormat(cf);
    }

    QList<QTextEdit::ExtraSelection> sel;
    /* labels and comments in the system's grey (on the PC's bar, its ink) */
    QTextCharFormat grey;
    grey.setForeground(m_disasm->palette().color(QPalette::Disabled, QPalette::Text));
    for (const Span &g : grays)
        if (g.line != pcLine) sel << spanSelection(m_disasm, g.line, g.from, g.length, grey);
    for (int i = 0; i < (int)dots.size(); ++i) {
        /* the gutter: a breakpoint red (dark on the PC's bar), a disabled one grey */
        if (dots[(size_t)i]) {
            QTextCharFormat f;
            if (dots[(size_t)i] == 1) {
                f.setForeground(i == pcLine ? QColor(0xa0, 0x10, 0x18) : QColor(0xe0, 0x1b, 0x24));
                f.setFontWeight(QFont::Bold);
            } else {
                f.setForeground(i == pcLine ? QColor(0x33, 0x33, 0x33) : QColor(0x9a, 0x99, 0x96));
            }
            sel << spanSelection(m_disasm, i, 0, 1, f);
        }
    }
    /* the selected line underlined (the PC's own is done above) */
    if (selLine >= 0 && selLine != pcLine) {
        QTextCharFormat f;
        f.setFontUnderline(true);
        f.setFontWeight(QFont::Bold);
        QTextEdit::ExtraSelection s;
        s.cursor = QTextCursor(m_disasm->document()->findBlockByNumber(selLine));
        s.cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        s.format = f;
        sel << s;
    }
    m_disasm->setExtraSelections(sel);
}

void DebuggerWindow::refreshBps()
{
    static pmd85debug_breakpoint bps[PMD85DEBUG_MAX_BREAKPOINTS];
    const int n = pmd85debug_breakpoints_list(m_dbg, bps, PMD85DEBUG_MAX_BREAKPOINTS);

    pmd85debug_stop snap;
    pmd85debug_stop_snapshot(m_dbg, &snap);
    m_bpStop->setText(snap.paused ? stoppedText(stripControl(snap.reason)) : QStringLiteral("Running."));

    /* rebuilt only when it changed (hit counts move while the machine runs),
     * so a click on a row is not pulled out from under the pointer */
    QString sig;
    for (int i = 0; i < n; ++i)
        sig += QStringLiteral("%1 %2 %3 %4 %5 %6 %7\n").arg(bps[i].id).arg(bps[i].enabled).arg(bps[i].hits)
                   .arg(bps[i].type).arg(bps[i].start).arg(bps[i].end).arg(QString::fromUtf8(bps[i].condition));
    if (sig == m_bpSig && m_bpTable->rowCount() == n) return;
    m_bpSig = sig;

    QFont mono = m_bpTable->font();
    mono.setFamily(QStringLiteral("monospace"));
    mono.setStyleHint(QFont::TypeWriter);
    m_bpFilling = true;
    m_bpTable->setRowCount(n);
    for (int i = 0; i < n; ++i) {
        auto *on = new QTableWidgetItem;
        on->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled);
        on->setCheckState(bps[i].enabled ? Qt::Checked : Qt::Unchecked);
        on->setData(Qt::UserRole, bps[i].id);
        on->setToolTip(QStringLiteral("Enabled"));
        m_bpTable->setItem(i, 0, on);
        char desc[256];
        pmd85bp_describe(m_dbg, &bps[i], desc, sizeof desc);
        m_bpTable->setItem(i, 1, new QTableWidgetItem(QStringLiteral("#%1  %2").arg(bps[i].id).arg(stripControl(desc))));
        m_bpTable->setItem(i, 2, new QTableWidgetItem(QString::number(bps[i].hits)));
        for (int col = 1; col < 3; ++col) m_bpTable->item(i, col)->setFont(mono);
        auto *rm = new QToolButton;
        rm->setIcon(QIcon::fromTheme(QStringLiteral("edit-delete"), QIcon::fromTheme(QStringLiteral("user-trash"))));
        if (rm->icon().isNull()) rm->setText(QStringLiteral("Remove"));
        rm->setAutoRaise(true);
        rm->setToolTip(QStringLiteral("Remove"));
        const int id = bps[i].id;
        connect(rm, &QToolButton::clicked, this, [this, id] {
            pmd85debug_breakpoint_remove(m_dbg, id);
            syncLater();
        });
        m_bpTable->setCellWidget(i, 3, rm);
    }
    m_bpFilling = false;
    m_bpEmpty->setVisible(n == 0);
}

/* An 8255's latches and buffers as two lines. */
static QString pioText(const char *name, const pmd85debug_pio &p)
{
    if (!p.valid) return QString();
    char buf[256];
    snprintf(buf, sizeof buf,
             "  %-8s CWR %02X   out PA %02X  PB %02X  PC %02X\n"
             "  %-8s INTE %X   in  PA %02X  PB %02X  PC %02X\n",
             name, p.cwr, p.a, p.b, p.c, "", p.inte, p.in_a, p.in_b, p.in_c);
    return QString::fromLatin1(buf);
}

/* The model and the memory map, then the chips. */
void DebuggerWindow::refreshIo()
{
    static pmd85debug_region reg[REGION_MAX];
    if (!stopped()) {
        setText(m_ioText, QStringLiteral("The machine is running: stop it (F5) to read the chips."));
        return;
    }
    pmd85debug_io io;
    if (!pmd85debug_io_get(m_dbg, &io)) {
        setText(m_ioText, QStringLiteral("(no machine)"));
        return;
    }
    char buf[512];
    QString s;
    snprintf(buf, sizeof buf, "%s   LEDs %02X%s%s%s\n\nMemory map (as mapped now)\n",
             pmd85session_model_name(io.model), io.led, io.allram ? "   ALLRAM" : "",
             io.remapped ? "   remapped" : "", io.in_reset ? "   (reset map)" : "");
    s += QString::fromUtf8(buf);
    const int n = pmd85debug_memory_map(m_dbg, reg, REGION_MAX);
    for (int i = 0; i < n; ++i) {
        snprintf(buf, sizeof buf, "  %04X-%04X  %s  %s\n", reg[i].lo, reg[i].hi, reg[i].writable ? "RW" : "R-",
                 reg[i].name);
        s += QString::fromUtf8(buf);
    }
    s += QStringLiteral("\n8255 PIOs\n");
    s += pioText("SYS PIO", io.sys);
    s += pioText("GPIO", io.gpio);
    s += pioText("ROM PIO", io.rom);
    if (io.pit[0].valid) {
        s += QStringLiteral("\n8253 timer\n");
        for (int i = 0; i < 3; ++i) {
            snprintf(buf, sizeof buf, "  CT%d  CWR %02X  init %04X  count %04X  G%d O%d%s\n", i, io.pit[i].cwr,
                     io.pit[i].init, io.pit[i].value, io.pit[i].gate, io.pit[i].out,
                     io.pit[i].counting ? "  run" : "");
            s += QString::fromLatin1(buf);
        }
    }
    if (io.usart_valid) {
        snprintf(buf, sizeof buf, "\n8251 USART (tape)\n  mode %02X  command %02X  status %02X\n", io.usart_mode,
                 io.usart_command, io.usart_status);
        s += QString::fromLatin1(buf);
    }
    s += QStringLiteral("\nModules and expansions\n");
    s += io.mega_page >= 0 ? QStringLiteral("  MegaModule        page %1\n").arg(io.mega_page)
                           : QStringLiteral("  MegaModule        -\n");
    s += io.mm256 >= 0 ? QStringLiteral("  256K mapper       page %1\n").arg(hx((unsigned)io.mm256, 2))
                       : QStringLiteral("  256K mapper       -\n");
    s += QStringLiteral("  MIF 85            %1\n  PMD 32            %2\n")
             .arg(io.mif85 ? QStringLiteral("fitted") : QStringLiteral("-"),
                  io.pmd32 ? QStringLiteral("fitted") : QStringLiteral("-"));
    if (io.becker)
        s += QStringLiteral("\nBecker (DriveWire) link   %1   %2 byte%3 waiting for the CPU\n")
                 .arg(io.becker_link ? QStringLiteral("up") : QStringLiteral("down"))
                 .arg(io.becker_rx)
                 .arg(io.becker_rx == 1 ? QString() : QStringLiteral("s"));
    else
        s += QStringLiteral("\nBecker port: not fitted (FujiNet is off)\n");
    {   /* the chips decode only some address bits: each register has mirrors */
        static char decode[2048];
        decode[0] = '\0';
        pmd85ports_describe(m_dbg, decode, sizeof decode);
        s += QStringLiteral("\nI/O decode (the first match answers; the other ports are mirrors)\n");
        s += stripControl(decode);
    }
    setText(m_ioText, s);
}

/* The newest accesses, oldest first. The port filter is what the engine
 * records from now on (so a quiet port is not pushed out by the keyboard
 * scan), and what is shown of what it recorded before. Rebuilt only when the
 * log moved on. */
void DebuggerWindow::refreshIoLog(bool force)
{
    static pmd85debug_io_access log[IOLOG_READ];
    static pmd85portfilter filter;
    const QByteArray ftext = m_ioFilter->text().toUtf8();
    int shown = 0, all = 1;
    uint64_t sig = 1469598103934665603ull;

    m_ioSync = true;
    m_ioOn->setChecked(pmd85debug_io_log_enabled(m_dbg) != 0);
    m_ioSync = false;
    /* a port or lo-hi (and their mirrors), =port (that number only), or a name */
    if (!pmd85portfilter_parse(m_dbg, ftext.constData(), &filter)) {
        m_ioNote->setText(QStringLiteral("Filter: a port (3E), a range (F4-F7), =86 for that number only, or a "
                                         "name (SYS PIO). Until then it records as before."));
        return;
    }
    for (int i = 0; i < 256; ++i) {
        sig = (sig ^ filter.hit[i]) * 1099511628211ull;
        all &= filter.hit[i];
    }
    if (sig != m_ioCapSig) {
        pmd85debug_io_log_set_ports(m_dbg, all ? nullptr : filter.hit);
        m_ioCapSig = sig;
    }
    const int count = pmd85debug_io_log(m_dbg, log, IOLOG_READ);
    sig ^= ((uint64_t)count << 48) ^ (count ? log[0].tstates : 0);
    if (!force && sig == m_ioSig) return;
    m_ioSig = sig;
    QString text;
    char line[160];
    for (int i = count - 1; i >= 0; --i) {
        if (!filter.hit[log[i].port]) continue;
        const char *name = pmd85debug_port_name(m_dbg, log[i].port);
        char port[16], value[16];
        pmd85debug_format_hex(m_dbg, log[i].port, 2, port, sizeof port);
        pmd85debug_format_hex(m_dbg, log[i].value, 2, value, sizeof value);
        snprintf(line, sizeof line, "%14llu  %04X  %-3s %-5s = %-5s  %s\n", (unsigned long long)log[i].tstates,
                 log[i].pc, log[i].out ? "OUT" : "IN", port, value, name ? name : "");
        text += QString::fromUtf8(line);
        shown++;
    }
    if (!shown)
        text = pmd85debug_io_log_enabled(m_dbg) ? QStringLiteral("(nothing yet: it records while the debugger is open)")
                                                : QStringLiteral("The I/O log is off.");
    setText(m_ioLog, text, true);
    m_ioNote->setText(all ? QStringLiteral("%1 access%2 (the newest %3 kept)")
                                .arg(shown).arg(shown == 1 ? QString() : QStringLiteral("es")).arg(IOLOG_READ)
                          : QStringLiteral("%1 access%2 (only these ports are recorded, the newest %3 kept)")
                                .arg(shown).arg(shown == 1 ? QString() : QStringLiteral("es")).arg(IOLOG_READ));
}

/* The symbols the engine holds, filtered. The table is rebuilt only when what
 * it would show changed: the engine's own index order is not stable, so the
 * entries are fetched anew each time and compared by content, and each row
 * keeps its own address for activation. */
void DebuggerWindow::refreshSymbols(bool force)
{
    static int indices[SYMBOLS_SHOWN + 1];
    const int total = pmd85debug_symbols_count(m_dbg);
    const QByteArray filter = m_symFilter->text().trimmed().toUtf8();
    const int matched = pmd85debug_symbols_filter(m_dbg, filter.constData(), indices, SYMBOLS_SHOWN + 1);
    const int shown = qMin(matched, SYMBOLS_SHOWN);

    struct Row { uint16_t addr; char name[96]; };
    std::vector<Row> rows;
    rows.reserve((size_t)qMax(shown, 0));
    QString sig = QStringLiteral("%1/%2/%3/%4:").arg(total).arg(matched).arg((int)pmd85debug_hex_style(m_dbg))
                      .arg(QString::fromUtf8(filter));
    for (int i = 0; i < shown; ++i) {
        Row row = {};
        if (!pmd85debug_symbols_get(m_dbg, indices[i], &row.addr, row.name, (int)sizeof row.name)) continue;
        rows.push_back(row);
        sig += QStringLiteral("%1 %2;").arg(row.addr).arg(QString::fromUtf8(row.name));
    }
    char info[160];
    info[0] = '\0';
    pmd85debug_monitor_symbols_info(m_dbg, info, sizeof info);
    QString infoText = stripControl(info);
    if (!infoText.isEmpty()) infoText[0] = infoText[0].toUpper();
    m_symInfo->setText(infoText);
    if (!force && sig == m_symSig) return;
    m_symSig = sig;

    if (matched > SYMBOLS_SHOWN)
        m_symCount->setText(QStringLiteral("%1 of %2 symbols match; the first %3 are shown (narrow the filter)")
                                .arg(matched).arg(total).arg(SYMBOLS_SHOWN));
    else
        m_symCount->setText(QStringLiteral("%1 of %2 symbol%3").arg(matched).arg(total)
                                .arg(total == 1 ? QString() : QStringLiteral("s")));
    const int top = m_symTable->verticalScrollBar()->value();
    m_symTable->setUpdatesEnabled(false);
    m_symTable->setRowCount((int)rows.size());
    for (int i = 0; i < (int)rows.size(); ++i) {
        auto *addr = new QTableWidgetItem(hexOf(rows[(size_t)i].addr, 4));
        addr->setData(Qt::UserRole, rows[(size_t)i].addr);
        m_symTable->setItem(i, 0, addr);
        m_symTable->setItem(i, 1, new QTableWidgetItem(QString::fromUtf8(rows[(size_t)i].name)));
    }
    m_symTable->setUpdatesEnabled(true);
    m_symTable->verticalScrollBar()->setValue(top);
}

void DebuggerWindow::addWatch(const QString &entry)
{
    const QByteArray text = entry.trimmed().toUtf8();
    if (text.isEmpty()) return;
    if (pmd85watch_add(text.constData(), PMD85DEBUG_SPACE_CPU) < 0) {
        message(QStringLiteral("Type an address, a symbol, an expression or a range"));
        return;
    }
    m_wtEntry->clear();
    refreshWatches(true);
    refreshMem();
}

/* Break on change: stop after a write over the watch that alters a byte. */
void DebuggerWindow::watchBreak(int index)
{
    uint32_t lo, hi;
    if (!pmd85watch_range(m_dbg, index, &lo, &hi)) {
        message(QStringLiteral("That watch does not resolve to an address yet"));
        return;
    }
    if (pmd85debug_breakpoint_add(m_dbg, PMD85DEBUG_BP_WRITE, lo, hi, "value != old") < 0)
        message(QStringLiteral("The breakpoint was refused"));
    else
        message(QStringLiteral("Breaking when it changes"));
    resync();
}

/* One row a watch, its value live. The rows are rebuilt when the list
 * changed; otherwise only their text moves, so a click on a row's button is
 * never pulled from under the pointer. */
void DebuggerWindow::refreshWatches(bool force)
{
    const int n = pmd85watch_count();
    const unsigned gen = pmd85watch_generation();
    QFont mono = m_wtTable->font();
    mono.setFamily(QStringLiteral("monospace"));
    mono.setStyleHint(QFont::TypeWriter);
    if (force || gen != m_wtGen || m_wtTable->rowCount() != n) {
        m_wtGen = gen;
        m_wtTable->setRowCount(n);
        for (int i = 0; i < n; ++i) {
            auto *item = new QTableWidgetItem;
            item->setFont(mono);
            m_wtTable->setItem(i, 0, item);
            auto *box = new QWidget;
            auto *h = new QHBoxLayout(box);
            h->setContentsMargins(2, 0, 2, 0);
            auto *mem = new QPushButton(QStringLiteral("Memory"));
            mem->setToolTip(QStringLiteral("Show it in the Memory tab"));
            connect(mem, &QPushButton::clicked, this, [this, i] {
                uint32_t lo, hi;
                if (!pmd85watch_range(m_dbg, i, &lo, &hi)) {
                    message(QStringLiteral("That watch does not resolve to an address yet"));
                    return;
                }
                showTab(TAB_MEMORY);
                showInMemory(lo, hi);
            });
            auto *brk = new QPushButton(QStringLiteral("Break on change"));
            brk->setToolTip(QStringLiteral("Stop when a write changes it"));
            connect(brk, &QPushButton::clicked, this, [this, i] { watchBreak(i); });
            auto *rm = new QPushButton(QStringLiteral("Remove"));
            rm->setToolTip(QStringLiteral("Forget this watch"));
            connect(rm, &QPushButton::clicked, this, [this, i] {
                pmd85watch_remove(i);
                QTimer::singleShot(0, this, [this] { refreshWatches(true); });
            });
            for (QPushButton *b : { mem, brk, rm }) {
                b->setFocusPolicy(Qt::NoFocus);
                h->addWidget(b);
            }
            m_wtTable->setCellWidget(i, 1, box);
        }
    }
    for (int i = 0; i < n; ++i) {
        char line[256];
        pmd85watch_format(m_dbg, i, line, sizeof line);
        const QString text = stripControl(line);
        if (m_wtTable->item(i, 0)->text() != text) m_wtTable->item(i, 0)->setText(text);
    }
}

/* The engine's instruction ring: followed while the machine runs, and read
 * whole at a stop. The newest HIST_SHOWN matches are shown, oldest first. */
void DebuggerWindow::refreshTrace(bool force)
{
    static pmd85debug_trace_entry buf[HIST_READ];
    static int hit[HIST_SHOWN];
    const bool recording = pmd85debug_trace_enabled(m_dbg) != 0;
    const int count = pmd85debug_trace_count(m_dbg);

    m_hSync = true;                     /* the Record button follows the engine */
    if (m_hRec->isChecked() != recording) m_hRec->setChecked(recording);
    m_hSync = false;

    pmd85debug_trace_entry newest;
    memset(&newest, 0, sizeof newest);
    pmd85debug_trace_read(m_dbg, &newest, 1);
    const uint64_t sig = ((uint64_t)count << 40) ^ newest.tstates ^ (recording ? 1 : 0);
    if (!force && sig == m_hSig) return;

    uint32_t lo = 0, hi = 0xFFFF;
    int filter = PMD85DEBUG_TRACE_ALL;
    switch (m_hFilter->currentIndex()) {
    case 1: filter = PMD85DEBUG_TRACE_BRANCHES; break;
    case 3: filter = PMD85DEBUG_TRACE_IO; break;
    case 2:
        if (!pmd85sym_parse_range(m_dbg, PMD85DEBUG_SPACE_CPU, m_hRange->text().toUtf8().constData(), &lo, &hi)) {
            m_hNote->setText(QStringLiteral("Type a range: 8000-8FFF, a symbol, symbol..symbol"));
            return;
        }
        filter = PMD85DEBUG_TRACE_RANGE;
        break;
    default: break;
    }
    m_hSig = sig;
    const int n = pmd85debug_trace_read(m_dbg, buf, filter == PMD85DEBUG_TRACE_ALL ? HIST_SHOWN : HIST_READ);
    int shown = 0, matched = 0;
    for (int i = 0; i < n; ++i)         /* newest first: take the newest matches */
        if (pmd85debug_trace_match(&buf[i], filter, (uint16_t)lo, (uint16_t)hi)) {
            matched++;
            if (shown < HIST_SHOWN) hit[shown++] = i;
        }
    QString t;
    if (shown == 0)
        t = recording ? (count > 0 ? QStringLiteral("(no recorded instruction matches this filter)")
                                   : QStringLiteral("(nothing recorded yet: let the machine run)"))
                      : QStringLiteral("Recording is off. Press Record, then let the machine run.");
    char line[256];
    for (int k = shown - 1; k >= 0; --k) {   /* oldest first */
        pmd85debug_trace_format(m_dbg, &buf[hit[k]], line, sizeof line);
        t += QString::fromUtf8(line);
        if (k) t += QLatin1Char('\n');
    }
    setText(m_hText, t, true);
    m_hNote->setText(QStringLiteral("%1, %2 instruction%3%4")
                              .arg(recording ? QStringLiteral("recording") : QStringLiteral("recording off"))
                              .arg(count)
                              .arg(count == 1 ? QString() : QStringLiteral("s"))
                              .arg(matched > shown ? QStringLiteral(", newest %1 shown").arg(HIST_SHOWN) : QString()));
}

/* An exchange's bytes as the Becker port's own debug dump has them: a line
 * per 16 bytes in one direction, OUT: (PMD to FujiNet) or IN: (back), a gap
 * after the eighth, then the bytes as text. A direction up to 16 bytes past
 * PMD85_FUJI_DIR (a 256-byte payload and its command) is shown whole; a
 * longer one stops there with a count of the rest. */
static void dumpPacket(QString &text, const pmd85_fuji_packet &p)
{
    const int inTotal = p.length > 0 ? p.length : 0;
    const int total[2] = { inTotal, p.nbytes - inTotal };   /* [1]: out */
    int limit[2], shown[2] = { 0, 0 }, at = 0;
    for (int d = 0; d < 2; d++) limit[d] = total[d] <= PMD85_FUJI_KEEP ? total[d] : PMD85_FUJI_DIR;
    auto outAt = [&p](int i) { return (p.out_bits[i / 8] >> (i % 8)) & 1; };
    while (at < p.nkept) {
        const int out = outAt(at);
        int run = 0;
        uint8_t line[16];
        /* one line: up to 16 bytes that went the same way */
        while (at < p.nkept && run < 16 && outAt(at) == out) {
            if (shown[out] < limit[out]) {
                line[run++] = p.data[at];
                shown[out]++;
            }
            at++;
            if (shown[out] == limit[out]) break;
        }
        if (run) {
            QString ascii;
            text += out ? QStringLiteral("  OUT: ") : QStringLiteral("  IN:  ");
            for (int col = 0; col < 16; col++) {
                if (col == 8) text += QLatin1Char(' ');
                if (col < run) {
                    text += hx(line[col], 2) + QLatin1Char(' ');
                    ascii += line[col] >= 0x20 && line[col] < 0x7F ? QChar(line[col]) : QChar('.');
                } else {
                    text += QStringLiteral("   ");   /* keeps the text column in line */
                }
            }
            text += QLatin1Char(' ') + ascii + QLatin1Char('\n');
        }
        if (shown[out] == limit[out] && total[out] > limit[out]) {
            const int more = total[out] - limit[out];
            text += QStringLiteral("        … %1 more %2 byte%3\n").arg(more)
                        .arg(out ? QStringLiteral("OUT") : QStringLiteral("IN"))
                        .arg(more == 1 ? QString() : QStringLiteral("s"));
            limit[out] = -1;   /* said once; nothing more of it is shown */
        }
    }
}

/* The packet log is rebuilt only when it changed: a new packet, or a repeat
 * (which moves the newest serial on). */
void DebuggerWindow::refreshFujinet(bool force)
{
    static pmd85_fuji_packet p[TRACE_MAX];
    static char state[2048];
    const int n = pmd85debug_fujinet_trace(m_dbg, p, TRACE_MAX);
    const bool hide = m_fujiHideReady->isChecked();

    if (!pmd85session_fujinet_running(m_session) && !pmd85session_fujinet_external(m_session))
        m_fujiNote->setText(QStringLiteral("FujiNet is off (Settings ▸ Preferences ▸ FujiNet)."));
    else
        m_fujiNote->setText(QStringLiteral("%1 FujiNet on the Becker port %2, %3.")
                                .arg(pmd85session_fujinet_external(m_session) ? QStringLiteral("External")
                                                                               : QStringLiteral("Built-in"),
                                     QString::fromUtf8(pmd85session_becker_endpoint(m_session)),
                                     pmd85session_fujinet_link(m_session) ? QStringLiteral("connected")
                                                                          : QStringLiteral("not connected")));
    state[0] = '\0';
    pmd85debug_fujinet_state(m_dbg, state, sizeof state);
    setText(m_fujiState, stripControl(state));

    if (!force && n == m_fujiCount && (n == 0 || p[n - 1].serial == m_fujiLast)) return;
    const bool follow = force || m_fujiCount < 0 || atEnd(m_fujiText);
    m_fujiCount = n;
    m_fujiLast = n > 0 ? p[n - 1].serial : 0;
    QString t;
    int shown = 0;
    for (int i = 0; i < n; ++i) {
        if (hide && pmd85debug_fujinet_is_ready(&p[i])) continue;
        if (shown++) t += QLatin1Char('\n');
        t += stripControl(p[i].text);
        if (p[i].repeat > 1) t += QStringLiteral(" ×%1").arg(p[i].repeat);
        t += QLatin1Char('\n');
        dumpPacket(t, p[i]);
    }
    if (shown == 0)
        t = n ? QStringLiteral("(only READY probes since the trace was cleared)")
              : QStringLiteral("(no DriveWire traffic since the trace was cleared)");
    setText(m_fujiText, t, follow);
}

/* One tab; live is the twice-a-second refresh while the machine runs, which
 * leaves out what only changes at a stop. */
void DebuggerWindow::refreshPage(int page, bool live)
{
    if (m_closing) return;
    switch (page) {
    case TAB_DISASM: if (!live) refreshDisasm(); break;
    case TAB_MEMORY: if (!live) refreshMem(); break;
    case TAB_BREAKS: refreshBps(); break;
    case TAB_WATCHES: refreshWatches(false); break;
    case TAB_IO:
        if (!live) refreshIo();
        refreshIoLog(false);
        break;
    case TAB_TRACE: refreshTrace(false); break;
    case TAB_SYMBOLS: refreshSymbols(false); break;
    case TAB_FUJINET: refreshFujinet(false); break;
    default: break;
    }
}

/* The registers show everywhere; then the tab showing and any in a window of
 * its own. */
void DebuggerWindow::refreshAll()
{
    if (m_closing) return;
    refreshStatus();
    refreshCpu();
    for (int t = 0; t < TAB_COUNT; ++t)
        if (tabVisible(t)) refreshPage(t, false);
}

/* A page's number, whichever place it holds in the tab widget now. */
int DebuggerWindow::currentTab() const
{
    QWidget *w = m_tabs->currentWidget();
    return w ? w->property("tab").toInt() : -1;
}

/* On screen: the tab widget's page, or a window of its own. */
bool DebuggerWindow::tabVisible(int tab) const
{
    return currentTab() == tab || m_popped[tab] != nullptr;
}

void DebuggerWindow::showTab(int tab)
{
    if (m_popped[tab]) {
        m_popped[tab]->raise();
        m_popped[tab]->activateWindow();
    } else {
        m_tabs->setCurrentWidget(m_pages[tab]);
    }
}

/* A new mnemonic or hex style: every view that formats numbers redraws. */
void DebuggerWindow::styleChanged()
{
    m_hSig = ~(uint64_t)0;
    m_ioSig = ~(uint64_t)0;
    m_bpSig.clear();
    m_symSig.clear();
    refreshAll();
}

/* A new stop brings every view to the spot, whatever the reader had
 * scrolled to: the Disassembly to the PC, Memory to the range it marks, the
 * Trace to its newest line. */
void DebuggerWindow::recentreOnStop()
{
    m_followPc->setChecked(true);
    m_disasm->verticalScrollBar()->setValue(0);
    m_hSig = ~(uint64_t)0;
    refreshAll();
    if (m_hl) scrollMemory(m_hlLo);
    m_hText->verticalScrollBar()->setValue(m_hText->verticalScrollBar()->maximum());
}

/* After anything that may have moved the engine: the console notes a new
 * stop, then every view follows it. */
void DebuggerWindow::resync()
{
    if (m_closing) return;
    pmd85debug_stop snap;
    pmd85debug_stop_snapshot(m_dbg, &snap);
    const bool stop = snap.paused != 0;
    const bool newStop = stop && snap.serial != m_seenSerial;
    m_seenSerial = snap.serial;
    m_wasStopped = stop;
    m_seenGen = pmd85debug_generation(m_dbg);
    m_runningTicks = 0;
    if (newStop) recentreOnStop();
    else refreshAll();
}

/* From inside a table row's own signal: the table rebuilds after. */
void DebuggerWindow::syncLater()
{
    QTimer::singleShot(0, this, [this] { resync(); });
}

/* A step takes microseconds: a moment's wait for the stop keeps the window
 * from flashing "Running" in between. */
void DebuggerWindow::settleAndSync()
{
    for (int i = 0; i < 40 && !stopped(); ++i) QThread::msleep(1);
    resync();
}

/* Shown, or the session restarted under a window that was: the engine
 * engages and stops the machine (a user opening a debugger expects it
 * stopped). */
void DebuggerWindow::engage()
{
    pmd85debug_set_engaged(m_dbg, 1);
    pmd85debug_pause(m_dbg);
    m_bpSig.clear();
    m_wasStopped = false;
    m_runningTicks = 0;
}

/* The engine reports a stop through the generation and the stop serial, so
 * this polls them: a refresh when they moved, and the live values twice a
 * second while the machine runs (the I/O log and the Trace follow sooner). */
void DebuggerWindow::tick()
{
    if (!isVisible()) return;
    if (!pmd85debug_is_engaged(m_dbg) && pmd85session_is_running(m_session)) {
        engage();
        settleAndSync();
        return;
    }
    pmd85debug_stop snap;
    pmd85debug_stop_snapshot(m_dbg, &snap);
    const unsigned gen = pmd85debug_generation(m_dbg);
    const bool stop = snap.paused != 0;
    if (gen != m_seenGen || stop != m_wasStopped || snap.serial != m_seenSerial) {
        resync();
        return;
    }
    if (!stop && tabVisible(TAB_IO)) refreshIoLog(false);
    if (!stop && tabVisible(TAB_TRACE) && ++m_traceTicks >= 4) {
        m_traceTicks = 0;
        refreshTrace(false);
    }
    if (tabVisible(TAB_WATCHES) && pmd85watch_generation() != m_wtGen) {
        refreshWatches(false);          /* the list changed elsewhere (the console) */
    } else if (!stop && ++m_runningTicks >= 5) {
        m_runningTicks = 0;
        refreshStatus();
        refreshCpu();
        for (int t = 0; t < TAB_COUNT; ++t)
            if (tabVisible(t)) refreshPage(t, true);
    }
}

/* ---- the console ---------------------------------------------------------- */

/* Onto the transcript, which follows its end while the reader is there. */
void DebuggerWindow::consoleAppend(const QString &text)
{
    const bool follow = atEnd(m_conOut);
    QTextCursor cur(m_conOut->document());
    cur.movePosition(QTextCursor::End);
    cur.insertText(text);
    if (follow) m_conOut->verticalScrollBar()->setValue(m_conOut->verticalScrollBar()->maximum());
}

void DebuggerWindow::runConsole()
{
    static char out[65536];
    const QString cmd = m_conIn->text().trimmed();
    if (cmd.isEmpty()) return;
    /* the history keeps each command once in a row */
    if (m_history.isEmpty() || m_history.last() != cmd) m_history << cmd;
    m_historyPos = (int)m_history.size();
    /* a command brings the reader back down */
    m_conOut->verticalScrollBar()->setValue(m_conOut->verticalScrollBar()->maximum());
    consoleAppend(QStringLiteral("> %1\n").arg(cmd));
    m_conIn->clear();

    out[0] = '\0';
    pmd85debug_command(m_dbg, cmd.toUtf8().constData(), out, sizeof out);
    const QString text = stripControl(out);
    if (!text.isEmpty()) consoleAppend(text.endsWith(QLatin1Char('\n')) ? text : text + QLatin1Char('\n'));
    m_conOut->verticalScrollBar()->setValue(m_conOut->verticalScrollBar()->maximum());
    settleAndSync();
}

/* Tab: the engine completes the end of the whole line (a command, then its
 * arguments). One match replaces the last word; several are listed and the
 * line extends to what they share. */
void DebuggerWindow::completeConsole()
{
    char comps[4096];
    const QString text = m_conIn->text();
    comps[0] = '\0';
    const int n = pmd85debug_completions(m_dbg, text.toUtf8().constData(), comps, sizeof comps);
    if (n <= 0) return;
    const QStringList words = stripControl(comps).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    if (words.isEmpty()) return;
    const int sp = text.lastIndexOf(QLatin1Char(' '));
    const QString head = text.left(sp + 1);
    if (words.size() == 1) {
        m_conIn->setText(head + words[0] + QLatin1Char(' '));
        return;
    }
    QString common = words[0];
    for (const QString &w : words)
        while (!w.startsWith(common)) common.chop(1);
    consoleAppend(words.join(QStringLiteral("  ")) + QLatin1Char('\n'));
    if (common.size() > text.size() - sp - 1) m_conIn->setText(head + common);
}

/* Messages from Load Symbols land in the console and, since it may not be
 * the tab showing, in the status bar. */
void DebuggerWindow::say(const QString &msg)
{
    consoleAppend(msg + QLatin1Char('\n'));
    message(msg);
}

void DebuggerWindow::message(const QString &msg)
{
    statusBar()->showMessage(msg, 6000);
}

/* ---- the rest of the handlers ----------------------------------------------- */

void DebuggerWindow::toggleRun()
{
    if (stopped()) {
        pmd85debug_resume(m_dbg);
        resync();
    } else {
        pmd85debug_pause(m_dbg);
        settleAndSync();
    }
}

void DebuggerWindow::stepAnd(const std::function<void()> &fn)
{
    if (!stopped()) {
        message(QStringLiteral("Pause the machine first (F5)"));
        return;
    }
    fn();
    settleAndSync();
}

void DebuggerWindow::runToCursor()
{
    if (m_selected < 0) {
        message(QStringLiteral("Select a disassembly line to run to"));
        return;
    }
    stepAnd([this] { pmd85debug_run_to(m_dbg, (uint16_t)m_selected); });
}

void DebuggerWindow::clearBreakpoints()
{
    pmd85debug_breakpoint_clear_all(m_dbg);
}

/* The gutter and F9: a click on a breakpoint that is switched off (the hollow
 * dot) switches it back on; otherwise the breakpoint is set or removed. */
void DebuggerWindow::toggleBreakpoint(int addr)
{
    static pmd85debug_breakpoint list[PMD85DEBUG_MAX_BREAKPOINTS];
    const int n = pmd85debug_breakpoints_list(m_dbg, list, PMD85DEBUG_MAX_BREAKPOINTS);
    for (int i = 0; i < n; ++i)
        if (list[i].type == PMD85DEBUG_BP_EXEC && !list[i].enabled && (uint32_t)addr >= list[i].start &&
            (uint32_t)addr <= list[i].end) {
            pmd85debug_breakpoint_enable(m_dbg, list[i].id, 1);
            resync();
            return;
        }
    pmd85debug_breakpoint_toggle(m_dbg, (uint16_t)addr);
    resync();
}

void DebuggerWindow::toggleSelected()
{
    if (m_selected < 0) {
        message(QStringLiteral("Select a disassembly line first"));
        return;
    }
    toggleBreakpoint(m_selected);
}

/* The toolbar's Break at: a symbol, a hex address or an expression, an
 * execute breakpoint there (one already set stays). */
void DebuggerWindow::breakAt()
{
    long addr;
    QString why;
    if (!addressOf(m_breakAt->text(), &addr, &why)) {
        message(why);
        return;
    }
    if (pmd85debug_breakpoint_is_set(m_dbg, (uint16_t)addr)) {
        message(QStringLiteral("A breakpoint is already set at %1").arg(hexOf((unsigned)addr, 4)));
    } else {
        pmd85debug_breakpoint_toggle(m_dbg, (uint16_t)addr);
        message(QStringLiteral("Breakpoint at %1").arg(hexOf((unsigned)addr, 4)));
    }
    m_breakAt->clear();
    resync();
}

/* An address box: a symbol (as the engine does, a name wins over a hex
 * literal), bare hex, or any expression the console takes (C000h+4, pc, hl,
 * [sp], label+2). The reason goes to *why, or to the status bar without. */
bool DebuggerWindow::addressOf(const QString &text, long *out, QString *why)
{
    const QString t = text.trimmed();
    const QByteArray utf8 = t.toUtf8();
    QString reason;
    long v = 0;
    uint16_t sym;
    char err[160] = "";
    if (t.isEmpty()) {
        reason = QStringLiteral("Enter an address, a symbol or an expression");
    } else if (pmd85debug_symbol_find(m_dbg, utf8.constData(), &sym)) {
        v = sym;
    } else if (parseNum(t, &v) || pmd85debug_eval(m_dbg, utf8.constData(), &v, err, sizeof err) == 0) {
        if (v < 0 || v > 0xFFFF) reason = QStringLiteral("Out of range (0 to FFFFh)");
    } else {
        reason = err[0] ? QString::fromUtf8(err) : QStringLiteral("Not an address, a symbol or an expression");
    }
    if (reason.isEmpty()) {
        *out = v;
        return true;
    }
    if (why) *why = reason;
    else message(reason);
    return false;
}

/* Edits go in only while the machine is stopped. A register entry shows hex
 * digits, so bare digits there are hex; anything else is an expression. */
void DebuggerWindow::setReg(int index)
{
    QLineEdit *e = m_reg[index];
    long v = 0;
    char err[160] = "";
    const QByteArray utf8 = e->text().trimmed().toUtf8();
    const bool ok = parseNum(e->text(), &v) || pmd85debug_eval(m_dbg, utf8.constData(), &v, err, sizeof err) == 0;
    if (!stopped()) message(QStringLiteral("Stop the machine to edit the registers"));
    else if (!ok) message(err[0] ? QString::fromUtf8(err) : QStringLiteral("Not a number"));
    else if (!pmd85debug_regs_set(m_dbg, kRegs[index].reg, (unsigned)v)) message(QStringLiteral("The register was not set"));
    e->clearFocus();
    resync();
}

void DebuggerWindow::setFlag(unsigned mask, bool on)
{
    if (m_regFilling) return;
    if (!stopped()) message(QStringLiteral("Stop the machine to edit the flags"));
    else pmd85debug_flag_set(m_dbg, mask, on ? 1 : 0);
    resync();
}

/* Shows a range in the dump, from just above it, marked and scrolled to. */
void DebuggerWindow::showInMemory(uint32_t lo, uint32_t hi)
{
    m_hl = true;
    m_hlLo = lo;
    m_hlHi = hi;
    scrollMemory(lo);
}

/* Opens an address in the Disassembly (the tab, or its window), the PC no
 * longer followed, the line selected. */
void DebuggerWindow::showInDisassembly(uint16_t addr)
{
    showTab(TAB_DISASM);
    m_followPc->setChecked(false);
    m_selected = addr;
    m_disasmTop = (uint16_t)pmd85debug_row_address(m_dbg, addr, -(visibleRows() / 3));
    refreshDisasm();
}

/* Go to: an address, a symbol, an expression or a range (lo-hi), which is
 * marked. */
void DebuggerWindow::memGoto()
{
    const QString text = m_memGoto->text().trimmed();
    if (text.isEmpty()) return;
    uint32_t lo, hi;
    if (!pmd85sym_parse_range(m_dbg, PMD85DEBUG_SPACE_CPU, text.toUtf8().constData(), &lo, &hi)) {
        message(QStringLiteral("Not an address, a symbol or a range: %1").arg(text));
        return;
    }
    showInMemory(lo, hi);
}

/* Find Next / Previous from the marked range (else the top of the view); the
 * hit is marked. */
void DebuggerWindow::memSearch(bool backward)
{
    uint8_t pat[PMD85SEARCH_MAX], mask = 0xFF;
    int n = 0, flags = 0;
    if (!pmd85search_parse(m_srchKind->currentIndex(), m_srchEntry->text().toUtf8().constData(), pat, &n, &mask,
                           &flags) || n <= 0) {
        m_srchNote->setText(QStringLiteral("Type hex bytes (86 41) or some text"));
        return;
    }
    if (!stopped()) {
        m_srchNote->setText(QStringLiteral("Stop the machine first"));
        return;
    }
    uint32_t from, found = 0;
    const uint32_t top = m_memTop * 16;
    if (m_hl) from = m_hlLo;
    else if (backward) from = top;
    else from = top ? top - 1 : 0xFFFF;
    const int r = pmd85debug_search_next(m_dbg, PMD85DEBUG_SPACE_CPU, pat, n, mask, flags, from, backward ? 1 : 0, &found);
    if (r > 0) {
        m_srchNote->setText(QStringLiteral("Found at %1").arg(hexOf(found, 4)));
        showInMemory(found, found + (uint32_t)n - 1);
    } else if (r == 0) {
        m_srchNote->setText(QStringLiteral("Not found"));
    } else {
        m_srchNote->setText(QStringLiteral("Stop the machine first"));
    }
}

/* "address value...": bytes written from there. */
void DebuggerWindow::memWrite()
{
    const QStringList parts = m_memPoke->text().split(QRegularExpression(QStringLiteral("[\\s:=,]+")), Qt::SkipEmptyParts);
    uint8_t bytes[POKE_MAX];
    int count = 0;
    bool valid = parts.size() >= 2;
    for (int i = 1; valid && i < parts.size(); ++i) {
        long v;
        if (count < POKE_MAX && parseNum(parts[i], &v) && v >= 0 && v <= 255) bytes[count++] = (uint8_t)v;
        else valid = false;
    }
    long addr = 0;
    QString why;
    if (!valid) {
        message(QStringLiteral("Poke takes an address and hex bytes, e.g. 0100 41 42"));
        return;
    }
    if (!addressOf(parts[0], &addr, &why)) {
        message(why);
        return;
    }
    if (!stopped()) {
        message(QStringLiteral("Stop the machine to poke memory"));
        return;
    }
    if (pmd85debug_mem_write(m_dbg, PMD85DEBUG_SPACE_CPU, (uint32_t)addr, bytes, count) < count)
        message(QStringLiteral("Only RAM takes a poke: ROM was skipped"));
    m_memPoke->clear();
    resync();
}

void DebuggerWindow::jumpTo()
{
    long a;
    if (!addressOf(m_jump->text(), &a)) return;
    m_followPc->setChecked(false);
    m_selected = (int)a;
    m_disasmTop = (uint16_t)a;
    refreshDisasm();
}

/* The type takes an address, a symbol or a port; the end is optional; the
 * condition is an expression the engine checks. Exact applies to the port
 * types only. */
void DebuggerWindow::addBreakpoint()
{
    int type = kBpTypes[qBound(0, m_bpType->currentIndex(), 6)].type;
    long start, finish;
    QString why;
    if (!addressOf(m_bpStart->text(), &start, &why)) {
        m_bpMsg->setText(why);
        return;
    }
    finish = start;
    if (!m_bpEnd->text().trimmed().isEmpty() && !addressOf(m_bpEnd->text(), &finish, &why)) {
        m_bpMsg->setText(why);
        return;
    }
    if (finish < start) {
        m_bpMsg->setText(QStringLiteral("The end comes before the start"));
        return;
    }
    if ((type & PMD85DEBUG_BP_IO) && m_bpExact->isChecked()) type |= PMD85DEBUG_BP_EXACT;
    const QByteArray cond = m_bpCond->text().trimmed().toUtf8();
    if (pmd85debug_breakpoint_add(m_dbg, type, (uint32_t)start, (uint32_t)finish, cond.constData()) < 0) {
        m_bpMsg->setText((type & PMD85DEBUG_BP_IO)
                             ? QStringLiteral("The breakpoint was refused (a port is 0-FF; does the condition parse?)")
                             : QStringLiteral("The breakpoint was refused (does the condition parse?)"));
        return;
    }
    m_bpMsg->clear();
    m_bpStart->clear();
    m_bpEnd->clear();
    m_bpCond->clear();
    resync();
}

/* A symbol file the user picks. */
void DebuggerWindow::loadSymbols()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Load Symbols (NAME EQU addr, z88dk .map, or NAME ADDR lines)"), QString(),
        QStringLiteral("Symbol files (*.sym *.map *.txt);;All files (*)"));
    if (path.isEmpty()) return;
    const int n = pmd85debug_symbols_load(m_dbg, path.toUtf8().constData());
    say(n < 0 ? QStringLiteral("Could not open the symbol file %1").arg(path)
              : QStringLiteral("Loaded %1 symbol%2 from %3").arg(n).arg(n == 1 ? QString() : QStringLiteral("s"), path));
    refreshSymbols(true);
    resync();
}

void DebuggerWindow::clearSymbols()
{
    pmd85debug_symbols_clear(m_dbg);
    say(QStringLiteral("Symbols cleared (the built-ins stay)"));
    refreshSymbols(true);
    resync();
}

/* ---- tabs in windows of their own ----------------------------------------- */

void DebuggerWindow::popOut(int tab)
{
    if (tab < 0 || tab >= TAB_COUNT || m_popped[tab]) return;
    if (m_tabs->count() <= 1) {
        message(QStringLiteral("One tab always stays in the debugger"));
        return;
    }
    QWidget *page = m_pages[tab];
    m_tabs->removeTab(m_tabs->indexOf(page));

    auto *win = new PopWindow;
    win->setAttribute(Qt::WA_DeleteOnClose);
    win->setObjectName(QStringLiteral("debugger-pop-%1").arg(tab));
    win->setWindowTitle(QStringLiteral("PMD 85 Debugger - %1").arg(QString::fromUtf8(kTabNames[tab])));
    auto *layout = new QVBoxLayout(win);
    auto *bar = new QHBoxLayout;
    auto *dockBtn = new QPushButton(QStringLiteral("Dock"));
    dockBtn->setToolTip(QStringLiteral("Put this tab back in the debugger"));
    bar->addWidget(dockBtn);
    bar->addStretch(1);
    layout->addLayout(bar);
    layout->addWidget(page, 1);
    page->show();
    win->resize(800, 560);
    m_popped[tab] = win;
    win->onClose = [this, tab] {
        if (!m_closing) dock(tab);
    };
    connect(dockBtn, &QPushButton::clicked, win, &QWidget::close);
    /* the stepping keys work in the window too */
    new QShortcut(QKeySequence(Qt::Key_F5), win, [this] { toggleRun(); });
    new QShortcut(QKeySequence(Qt::Key_F7), win, [this] { stepAnd([this] { pmd85debug_step(m_dbg); }); });
    new QShortcut(QKeySequence(Qt::Key_F8), win, [this] { stepAnd([this] { pmd85debug_step_over(m_dbg); }); });
    new QShortcut(QKeySequence(Qt::SHIFT | Qt::Key_F8), win, [this] { stepAnd([this] { pmd85debug_step_out(m_dbg); }); });
    new QShortcut(QKeySequence(Qt::Key_F9), win, [this] { toggleSelected(); });
    new QShortcut(QKeySequence(Qt::Key_F12), win, [this] { hide(); });
    new QShortcut(QKeySequence(Qt::ALT | Qt::Key_F12), win, [this] { hide(); });
    if (isVisible()) win->show();
    refreshPage(tab, false);
}

void DebuggerWindow::dock(int tab)
{
    QWidget *win = m_popped[tab];
    if (!win) return;
    QWidget *page = m_pages[tab];
    m_popped[tab] = nullptr;
    int pos = 0;
    for (int t = 0; t < tab; ++t)       /* back where it was in the order */
        if (!m_popped[t]) ++pos;
    page->setParent(nullptr);
    m_tabs->insertTab(pos, page, QString::fromUtf8(kTabNames[tab]).replace(QLatin1Char('&'), QLatin1String("&&")));
    m_tabs->setCurrentIndex(pos);
    refreshPage(tab, false);
}

/* ---- events --------------------------------------------------------------- */

bool DebuggerWindow::eventFilter(QObject *obj, QEvent *e)
{
    /* Tab completes; Up and Down walk the history */
    if (obj == m_conIn && e->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(e);
        if (ke->key() == Qt::Key_Tab) {
            completeConsole();
            return true;
        }
        if (ke->key() == Qt::Key_Up || ke->key() == Qt::Key_Down) {
            if (ke->key() == Qt::Key_Up && m_historyPos > 0) --m_historyPos;
            else if (ke->key() == Qt::Key_Down && m_historyPos < m_history.size()) ++m_historyPos;
            m_conIn->setText(m_historyPos < m_history.size() ? m_history.at(m_historyPos) : QString());
            return true;
        }
    }
    if (m_mem && obj == m_mem->viewport()) {
        /* the wheel moves the window of rows, three to a notch */
        if (e->type() == QEvent::Wheel) {
            m_wheelMem += static_cast<QWheelEvent *>(e)->angleDelta().y();
            const int rows = -m_wheelMem / 40;
            if (rows != 0) {
                m_wheelMem += rows * 40;
                m_memBar->setValue(m_memBar->value() + rows);
            }
            return true;
        }
        if (e->type() == QEvent::Resize && isVisible()) QTimer::singleShot(0, this, [this] { refreshMem(); });
        return QMainWindow::eventFilter(obj, e);
    }
    if (m_disasm && obj == m_disasm->viewport()) {
        /* A click selects a line (Run to Cursor); a click on the gutter, or a
         * double-click, toggles its breakpoint. A label line has no address,
         * so it selects nothing. */
        if (e->type() == QEvent::MouseButtonPress || e->type() == QEvent::MouseButtonDblClick) {
            auto *me = static_cast<QMouseEvent *>(e);
            if (me->button() != Qt::LeftButton) return true;
            const QTextCursor cur = m_disasm->cursorForPosition(me->position().toPoint());
            const int line = cur.blockNumber();
            if (line < 0 || line >= (int)m_lineAddr.size() || m_lineAddr[(size_t)line] < 0) return true;
            const bool gutter = cur.positionInBlock() <= 1;
            const bool dbl = e->type() == QEvent::MouseButtonDblClick;
            m_selected = m_lineAddr[(size_t)line];
            if (gutter ? !dbl : dbl) toggleBreakpoint(m_selected);
            else refreshDisasm();
            return true;
        }
        if (e->type() == QEvent::MouseButtonRelease || e->type() == QEvent::MouseMove) return true;
        if (e->type() == QEvent::Wheel) {
            m_wheel += static_cast<QWheelEvent *>(e)->angleDelta().y();
            const int rows = -m_wheel / 40;     /* a notch is three rows */
            if (rows != 0) {
                m_wheel += rows * 40;
                m_followPc->setChecked(false);
                m_disasmTop = (uint16_t)pmd85debug_row_address(m_dbg, m_disasmTop, rows);
                refreshDisasm();
            }
            return true;
        }
        if (e->type() == QEvent::Resize && isVisible()) refreshDisasm();
    }
    return QMainWindow::eventFilter(obj, e);
}

/* These keys are the debugger's here, taken as plain key presses ahead of
 * any application-wide shortcut. */
bool DebuggerWindow::event(QEvent *e)
{
    if (e->type() == QEvent::ShortcutOverride && isDebuggerKey(static_cast<QKeyEvent *>(e))) {
        e->accept();
        return true;
    }
    return QMainWindow::event(e);
}

void DebuggerWindow::keyPressEvent(QKeyEvent *e)
{
    if (!isDebuggerKey(e)) {
        QMainWindow::keyPressEvent(e);
        return;
    }
    const bool shift = e->modifiers() & Qt::ShiftModifier;
    /* held, the steps repeat; the others do not */
    if (e->isAutoRepeat() && (e->key() == Qt::Key_F5 || e->key() == Qt::Key_F9 || e->key() == Qt::Key_F12)) return;
    switch (e->key()) {
    case Qt::Key_F5: toggleRun(); break;
    case Qt::Key_F7: stepAnd([this] { pmd85debug_step(m_dbg); }); break;
    case Qt::Key_F8:
        stepAnd(shift ? std::function<void()>([this] { pmd85debug_step_out(m_dbg); })
                      : std::function<void()>([this] { pmd85debug_step_over(m_dbg); }));
        break;
    case Qt::Key_F9: toggleSelected(); break;
    default: hide(); break;     /* F12 */
    }
}

/* Shown: the engine engages and pauses, which stops the machine. The tabs
 * have no size until the window is up, so the first refresh waits for the
 * event loop. A restore from the taskbar is not a show. */
void DebuggerWindow::showEvent(QShowEvent *e)
{
    QMainWindow::showEvent(e);
    m_timer.start(100);
    if (e->spontaneous()) return;
    for (QWidget *win : m_popped)
        if (win) win->show();
    engage();
    static bool historyOnce = true;     /* PMD85_HISTORY: record from the first show */
    if (historyOnce && qEnvironmentVariableIsSet("PMD85_HISTORY")) pmd85debug_trace_enable(m_dbg, 1);
    historyOnce = false;
    QTimer::singleShot(0, this, [this] {
        if (!isVisible()) return;
        if (currentTab() == TAB_CONSOLE) m_conIn->setFocus();
        settleAndSync();
    });
}

/* Hidden by F12, the close button or the main window: the engine is released
 * and the machine runs on. The close button is a plain close, which only
 * hides the window (it is not deleted, so it comes back as it was); ignoring
 * the close instead would make QApplication's quit, which closes every
 * window first, give up whenever it reached this one. A minimised window's
 * spontaneous hide is not a release. */
void DebuggerWindow::hideEvent(QHideEvent *e)
{
    m_timer.stop();
    if (!e->spontaneous()) {
        for (QWidget *win : m_popped)
            if (win) win->hide();
        pmd85debug_set_engaged(m_dbg, 0);     /* releasing resumes the machine */
    }
    QMainWindow::hideEvent(e);
}
