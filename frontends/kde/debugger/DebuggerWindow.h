/*
 * Debugger window (Qt6 Widgets) over the session's 8080 debugger engine,
 * core/include/pmd85debug.h. The GNOME window's tabs and behaviour
 * (frontends/gnome/debugger/dbg_window.c) in the shape of
 * fujinet-go-coco-desktop's KDE debugger: a QTabWidget under a toolbar, the
 * registers in a strip under the tabs.
 *
 * The engine is engaged while the window is shown (which stops the machine)
 * and released when it is hidden, which lets the machine run on. The window
 * is never deleted by its close button: it is hidden, and comes back as it
 * was.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QStringList>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <cstdint>
#include <functional>
#include <vector>

extern "C" {
#include "pmd85debug.h"
#include "pmd85session.h"
}

class DebuggerWindow : public QMainWindow {
    Q_OBJECT
public:
    /* Shows the window (engaging, so the machine stops). */
    static void show(QWidget *parent, pmd85session *session);
    /* Alt+F12: shows it, or hides it (releasing) when it is already up. */
    static void toggle(QWidget *parent, pmd85session *session);
    /* The window, if one was made (for the tests). */
    static DebuggerWindow *instance();

protected:
    bool event(QEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;
    void showEvent(QShowEvent *e) override;
    void hideEvent(QHideEvent *e) override;
    bool eventFilter(QObject *obj, QEvent *e) override;

private:
    explicit DebuggerWindow(pmd85session *session, QWidget *parent);
    ~DebuggerWindow() override;
    QWidget *buildToolbar();
    QWidget *buildConsole();
    QWidget *buildRegs();
    QWidget *buildDisasm();
    QWidget *buildMemory();
    QWidget *buildSearchBar();
    QWidget *buildBreaks();
    QWidget *buildWatches();
    QWidget *buildIo();
    QWidget *buildTrace();
    QWidget *buildSymbols();
    QWidget *buildFujinet();

    void refreshStatus();
    void refreshCpu();
    void refreshMem();
    void refreshDisasm();
    void refreshBps();
    void refreshWatches(bool force);
    void refreshIo();
    void refreshIoLog(bool force);
    void refreshTrace(bool force);
    void refreshSymbols(bool force);
    void refreshFujinet(bool force);
    void refreshPage(int page, bool live);
    void refreshAll();
    void resync();
    void syncLater();
    void settleAndSync();
    void engage();
    void tick();
    void recentreOnStop();
    void styleChanged();

    void consoleAppend(const QString &text);
    void runConsole();
    void completeConsole();
    void say(const QString &msg);
    void message(const QString &msg);

    bool stopped();
    void toggleRun();
    void stepAnd(const std::function<void()> &fn);
    void runToCursor();
    void clearBreakpoints();
    void toggleBreakpoint(int addr);
    void toggleSelected();
    void addBreakpoint();
    void breakAt();
    void setReg(int index);
    void setFlag(unsigned mask, bool on);
    void memGoto();
    void memSearch(bool backward);
    void showInMemory(uint32_t lo, uint32_t hi);
    void showInDisassembly(uint16_t addr);
    void scrollMemory(uint32_t addr);
    int memVisibleRows() const;
    void popOut(int tab);
    void dock(int tab);
    void showTab(int tab);
    int currentTab() const;
    bool tabVisible(int tab) const;
    void addWatch(const QString &text);
    void watchBreak(int index);
    void memWrite();
    void jumpTo();
    void loadSymbols();
    void clearSymbols();
    int visibleRows() const;
    QString hexOf(unsigned value, int digits);
    bool addressOf(const QString &text, long *out, QString *why = nullptr);
    void setEntry(QLineEdit *e, const QString &text);

    pmd85session *m_session;
    pmd85debug *m_dbg;
    unsigned m_seenGen = 0;
    bool m_wasStopped = false;
    int m_runningTicks = 0;
    int m_traceTicks = 0;
    QTimer m_timer;
    QTabWidget *m_tabs = nullptr;

    QLabel *m_status = nullptr;
    QPushButton *m_runBtn = nullptr;
    QLineEdit *m_breakAt = nullptr;
    QComboBox *m_syntax = nullptr, *m_hexStyle = nullptr;

    /* console */
    QPlainTextEdit *m_conOut = nullptr;
    QLineEdit *m_conIn = nullptr;
    QStringList m_history;
    int m_historyPos = 0;

    /* the registers strip: PC SP A F BC DE HL, the flags S Z AC P CY */
    QLineEdit *m_reg[7] = {};
    QCheckBox *m_flag[5] = {};
    QLabel *m_machine = nullptr;
    bool m_regFilling = false;

    /* memory: a window of rows the scroll bar moves over the 64K */
    QPlainTextEdit *m_mem = nullptr;
    QScrollBar *m_memBar = nullptr;
    QLineEdit *m_memGoto = nullptr, *m_memPoke = nullptr;
    uint32_t m_memTop = 0;              /* the first row shown (16 bytes a row) */
    bool m_hl = false;                  /* a range is highlighted in the dump */
    uint32_t m_hlLo = 0, m_hlHi = 0;
    int m_wheelMem = 0;
    bool m_memFilling = false;
    QComboBox *m_srchKind = nullptr;
    QLineEdit *m_srchEntry = nullptr;
    QLabel *m_srchNote = nullptr;

    /* disassembly */
    QPlainTextEdit *m_disasm = nullptr;
    QCheckBox *m_followPc = nullptr;
    QLineEdit *m_jump = nullptr;
    uint16_t m_disasmTop = 0;
    uint64_t m_seenSerial = 0;          /* the stop serial last followed */
    int m_selected = -1;                /* the selected line's address, or -1 */
    int m_wheel = 0;                    /* wheel travel not yet a row */
    std::vector<int> m_lineAddr;        /* per line: its address, -1 a label line */

    /* breakpoints */
    QTableWidget *m_bpTable = nullptr;
    QString m_bpSig;                    /* what the table shows, to rebuild on change */
    bool m_bpFilling = false;
    QLabel *m_bpEmpty = nullptr, *m_bpMsg = nullptr;
    QComboBox *m_bpType = nullptr;
    QCheckBox *m_bpExact = nullptr;
    QLineEdit *m_bpStart = nullptr, *m_bpEnd = nullptr, *m_bpCond = nullptr;
    QLabel *m_bpStop = nullptr;

    /* watches */
    QLineEdit *m_wtEntry = nullptr;
    QTableWidget *m_wtTable = nullptr;
    unsigned m_wtGen = ~0u;

    /* i/o: the chips and the map, the I/O log */
    QPlainTextEdit *m_ioText = nullptr, *m_ioLog = nullptr;
    QCheckBox *m_ioOn = nullptr;
    QLineEdit *m_ioFilter = nullptr;
    QLabel *m_ioNote = nullptr;
    uint64_t m_ioCapSig = 0;            /* the port set last given to the engine */
    uint64_t m_ioSig = ~(uint64_t)0;
    bool m_ioSync = false;

    /* symbols */
    QLineEdit *m_symFilter = nullptr;
    QLineEdit *m_symAddr = nullptr, *m_symName = nullptr;
    QTableWidget *m_symTable = nullptr;
    QLabel *m_symCount = nullptr, *m_symInfo = nullptr;
    QString m_symSig;

    /* trace: the engine's instruction ring */
    QPushButton *m_hRec = nullptr;
    QComboBox *m_hFilter = nullptr;
    QLineEdit *m_hRange = nullptr;
    QPlainTextEdit *m_hText = nullptr;
    QLabel *m_hNote = nullptr;
    uint64_t m_hSig = ~(uint64_t)0;
    bool m_hSync = false;

    /* tabs peeled off into windows of their own */
    QWidget *m_pages[16] = {};
    QWidget *m_popped[16] = {};
    bool m_closing = false;

    /* fujinet */
    QLabel *m_fujiNote = nullptr;
    QCheckBox *m_fujiHideReady = nullptr;
    QPlainTextEdit *m_fujiText = nullptr, *m_fujiState = nullptr;
    uint64_t m_fujiLast = 0;
    int m_fujiCount = -1;
};
