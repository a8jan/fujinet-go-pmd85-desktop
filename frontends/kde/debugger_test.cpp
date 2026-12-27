/*
 * debugger_test -- the Debugger window (debugger/DebuggerWindow.cpp) driven
 * with synthetic events on the offscreen platform against a running PMD 85
 * session (FujiNet and audio off) whose RAM holds a hand-assembled 8080 loop
 * written through the debugger:
 *   - the nine tabs, the environment hooks read at creation, engage on show
 *     and release on hide, F12 and Alt+F12 from the main window;
 *   - F5, F7, F8, Shift+F8 and the toolbar's Step;
 *   - the console: the transcript, Tab completion, the history;
 *   - the disassembly: the PC's accent bar, a gutter click, a double-click
 *     and F9 for a breakpoint, a disabled one switched back on, Run to
 *     Cursor, the wheel, the jump box;
 *   - the register strip: an entry, a flag box;
 *   - Memory: Go to (marked), Poke, search;
 *   - Breakpoints: execute, write (a stop at the write), an IN/OUT port one
 *     with Exact, a bad condition refused, enable and remove from the table;
 *   - Watches (and Break on change), Trace, Symbols, I/O, FujiNet;
 *   - a tab popped out and docked.
 * DBG_TEST_SHOTS=<dir> also grabs a PNG of each tab. Exits 77 (skipped)
 * when the machine cannot start.
 *
 * Copyright (C) 2026 FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <cstring>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QtTest>

extern "C" {
#include "pmd85debug.h"
#include "pmd85memtools.h"
#include "pmd85session.h"
}
#include "MainWindow.h"
#include "debugger/DebuggerWindow.h"

namespace {

/* The test subject, in RAM at 7000h:
 *   7000  LDA 7050h      reads the counter
 *   7003  INR A
 *   7004  STA 7050h      writes it
 *   7007  CALL 700Eh     the call
 *   700A  JMP 7000h
 *   700D  NOP
 *   700E  RET            the subroutine */
const uint8_t kProg[] = { 0x3A, 0x50, 0x70, 0x3C, 0x32, 0x50, 0x70, 0xCD, 0x0E, 0x70, 0xC3, 0x00, 0x70, 0x00, 0xC9 };
const int kStart = 0x7000, kInc = 0x7003, kStore = 0x7004, kCall = 0x7007, kAfter = 0x700A, kSub = 0x700E,
          kCounter = 0x7050;

const QColor kAccent(0x55, 0x79, 0x92);

pmd85session *g_s;

} // namespace

class DebuggerTest : public QObject {
    Q_OBJECT
    pmd85debug *m_d = nullptr;
    MainWindow *m_main = nullptr;
    QMainWindow *m_win = nullptr;
    QTabWidget *m_tabs = nullptr;
    QString m_shots;

    QPushButton *button(const QString &textStart, QWidget *in = nullptr)
    {
        for (QPushButton *b : (in ? in : m_win)->findChildren<QPushButton *>())
            if (b->text().startsWith(textStart)) return b;
        return nullptr;
    }
    QLineEdit *entry(const QString &placeholderStart, QWidget *in = nullptr)
    {
        for (QLineEdit *e : (in ? in : m_win)->findChildren<QLineEdit *>())
            if (e->placeholderText().startsWith(placeholderStart)) return e;
        return nullptr;
    }
    QWidget *page(int tab)
    {
        for (int i = 0; i < m_tabs->count(); ++i)
            if (m_tabs->widget(i)->property("tab").toInt() == tab) return m_tabs->widget(i);
        return nullptr;
    }
    void showPage(int tab)
    {
        QWidget *p = page(tab);
        QVERIFY(p);
        m_tabs->setCurrentWidget(p);
        QTest::qWait(50);
    }
    QPlainTextEdit *view(int tab, int index = 0)
    {
        const QList<QPlainTextEdit *> views = page(tab)->findChildren<QPlainTextEdit *>();
        return index < views.size() ? views[index] : nullptr;
    }
    QPlainTextEdit *ioView(const char *name) { return page(5)->findChild<QPlainTextEdit *>(QLatin1String(name)); }
    QPlainTextEdit *disasmView() { return view(1); }
    QPlainTextEdit *memView() { return view(2); }
    QPlainTextEdit *consoleView() { return view(0); }
    QLabel *statusLabel()
    {
        for (QLabel *l : m_win->findChildren<QLabel *>())
            if (l->text().startsWith(QLatin1String("Stopped")) || l->text() == QLatin1String("Running")) return l;
        return nullptr;
    }
    QCheckBox *check(const QString &text, QWidget *in = nullptr)
    {
        for (QCheckBox *c : (in ? in : m_win)->findChildren<QCheckBox *>())
            if (c->text() == text) return c;
        return nullptr;
    }
    QLineEdit *regEntry(int index)
    {
        QList<QLineEdit *> regs;
        for (QLineEdit *e : m_win->findChildren<QLineEdit *>())
            if (e->toolTip().contains(QLatin1String("Enter sets it"))) regs << e;
        return index < regs.size() ? regs[index] : nullptr;
    }

    bool stopped()
    {
        pmd85debug_stop s;
        pmd85debug_stop_snapshot(m_d, &s);
        return s.paused != 0;
    }
    void waitStopped()
    {
        QTRY_VERIFY_WITH_TIMEOUT(stopped(), 3000);
        /* the window follows within its poll */
        QTRY_VERIFY_WITH_TIMEOUT(statusLabel() && statusLabel()->text().startsWith(QLatin1String("Stopped")), 2000);
    }
    int pc()
    {
        pmd85debug_regs r;
        return pmd85debug_regs_get(m_d, &r) ? r.pc : -1;
    }
    int byteAt(int addr)
    {
        uint8_t b = 0;
        pmd85debug_mem_read(m_d, PMD85DEBUG_SPACE_CPU, (uint32_t)addr, &b, 1);
        return b;
    }
    int bpCount()
    {
        pmd85debug_breakpoint list[64];
        return pmd85debug_breakpoints_list(m_d, list, 64);
    }
    bool bpSet(int addr) { return pmd85debug_breakpoint_is_set(m_d, (uint16_t)addr) != 0; }
    void shot(const QString &name)
    {
        if (!m_shots.isEmpty()) m_win->grab().save(m_shots + QLatin1Char('/') + name + QStringLiteral(".png"));
    }

    /* With the machine stopped: the program in place, PC at its INR A. NOPs
     * around it keep the disassembly's backward guess in step. */
    void loadProgram()
    {
        uint8_t nops[0x100];
        memset(nops, 0x00, sizeof nops);
        pmd85debug_mem_write(m_d, PMD85DEBUG_SPACE_CPU, kStart - 0x80, nops, 0x80);
        pmd85debug_mem_write(m_d, PMD85DEBUG_SPACE_CPU, kStart + (int)sizeof kProg, nops, 0x80);
        pmd85debug_mem_write(m_d, PMD85DEBUG_SPACE_CPU, kStart, kProg, (int)sizeof kProg);
        pmd85debug_regs_set(m_d, PMD85DEBUG_REG_SP, 0x7F00);
        pmd85debug_regs_set(m_d, PMD85DEBUG_REG_PC, kInc);
    }

    /* The line of the disassembly that shows an address, or -1. */
    int lineOf(int addr)
    {
        const QString want = QStringLiteral("%1").arg(addr, 4, 16, QLatin1Char('0')).toUpper();
        int n = 0;
        for (QTextBlock b = disasmView()->document()->begin(); b.isValid(); b = b.next(), ++n)
            if (b.text().mid(3, 4) == want) return n;
        return -1;
    }
    void clickLine(int addr, int column, bool dbl = false)
    {
        QPlainTextEdit *v = disasmView();
        const int line = lineOf(addr);
        QVERIFY2(line >= 0, qPrintable(QStringLiteral("line for %1").arg(addr, 0, 16)));
        QTextCursor c(v->document()->findBlockByNumber(line));
        c.setPosition(c.block().position() + column);
        const QRect r = v->cursorRect(c);
        const QPoint p(r.left() + 1, r.center().y());
        if (dbl) QTest::mouseDClick(v->viewport(), Qt::LeftButton, {}, p);
        else QTest::mouseClick(v->viewport(), Qt::LeftButton, {}, p);
    }
    void typeInto(QLineEdit *e, const QString &text)
    {
        e->clear();
        e->setFocus();
        QTest::keyClicks(e, text);
        QTest::keyClick(e, Qt::Key_Return);
    }
    void key(int k, Qt::KeyboardModifiers mods = Qt::NoModifier)
    {
        QTest::keyClick(m_win, (Qt::Key)k, mods);
    }

private slots:
    void initTestCase()
    {
        m_d = pmd85session_debugger(g_s);
        QVERIFY(m_d);
        if (qEnvironmentVariableIsSet("DBG_TEST_SHOTS")) m_shots = qEnvironmentVariable("DBG_TEST_SHOTS");
        m_main = new MainWindow(g_s);
        m_main->show();
        QVERIFY(QTest::qWaitForWindowExposed(m_main));
        QTest::qWait(1500);     /* the monitor past its reset map */

        /* the window opens on the tab PMD85_DEBUGGER_TAB names, and
         * PMD85_WATCH, PMD85_WATCH_BREAK and PMD85_MEM_GOTO are read at creation */
        qputenv("PMD85_DEBUGGER_TAB", "io");
        qputenv("PMD85_WATCH", "7060, 7070-707F");
        qputenv("PMD85_WATCH_BREAK", "7090");
        qputenv("PMD85_MEM_GOTO", "70A0-70AF");
        DebuggerWindow::show(m_main, g_s);
        qunsetenv("PMD85_DEBUGGER_TAB");
        qunsetenv("PMD85_WATCH");
        qunsetenv("PMD85_WATCH_BREAK");
        qunsetenv("PMD85_MEM_GOTO");
        m_win = DebuggerWindow::instance();
        QVERIFY(m_win);
        QVERIFY(QTest::qWaitForWindowExposed(m_win));
        m_tabs = m_win->findChild<QTabWidget *>();
        QVERIFY(m_tabs);
        QCOMPARE(m_tabs->currentIndex(), 5);
        QCOMPARE(pmd85watch_count(), 2);
        pmd85debug_breakpoint list[4];
        QCOMPARE(pmd85debug_breakpoints_list(m_d, list, 4), 1);
        QCOMPARE((int)list[0].start, 0x7090);
        QCOMPARE(list[0].type, (int)PMD85DEBUG_BP_WRITE);
        QVERIFY(QString::fromUtf8(list[0].condition).contains(QStringLiteral("old")));
        pmd85watch_clear();
        pmd85debug_breakpoint_clear_all(m_d);
        m_tabs->setCurrentIndex(0);
        waitStopped();
    }

    void cleanupTestCase()
    {
        delete m_main;      /* takes the debugger with it, which releases */
    }

    void init()
    {
        if (!m_win->isVisible()) DebuggerWindow::toggle(m_main, g_s);
        QTRY_VERIFY_WITH_TIMEOUT(pmd85debug_is_engaged(m_d), 2000);
        if (!stopped()) pmd85debug_pause(m_d);
        waitStopped();
        pmd85debug_breakpoint_clear_all(m_d);
        loadProgram();
        m_win->activateWindow();
        QTest::qWait(150);
    }

    void tabsAndEngage()
    {
        QStringList names;
        for (int i = 0; i < m_tabs->count(); ++i) names << m_tabs->tabText(i);
        QCOMPARE(names, (QStringList{ QStringLiteral("Console"), QStringLiteral("Disassembly"),
                                      QStringLiteral("Memory"), QStringLiteral("Breakpoints"),
                                      QStringLiteral("Watches"), QStringLiteral("I/O"), QStringLiteral("Trace"),
                                      QStringLiteral("Symbols"),
                                      QStringLiteral("FujiNet") }));
        QVERIFY(pmd85debug_is_engaged(m_d));
        QVERIFY(stopped());
        for (int i = 0; i < m_tabs->count(); ++i) {
            m_tabs->setCurrentIndex(i);
            QTest::qWait(120);
            shot(QStringLiteral("tab%1").arg(i));
        }
        m_tabs->setCurrentIndex(0);

        /* F12 hides and releases; the machine runs on */
        key(Qt::Key_F12);
        QTRY_VERIFY(!m_win->isVisible());
        QVERIFY(!pmd85debug_is_engaged(m_d));
        QTRY_VERIFY(!stopped());
        /* Alt+F12 in the main window brings it back, stopped */
        m_main->activateWindow();
        QTest::qWait(100);
        QKeyEvent press(QEvent::KeyPress, Qt::Key_F12, Qt::AltModifier);
        m_main->key(&press, true);
        QKeyEvent release(QEvent::KeyRelease, Qt::Key_F12, Qt::AltModifier);
        m_main->key(&release, false);
        QTRY_VERIFY(m_win->isVisible());
        QTRY_VERIFY(pmd85debug_is_engaged(m_d));
        waitStopped();
        /* and Alt+F12 in the debugger hides it */
        m_win->activateWindow();
        QTest::qWait(100);
        key(Qt::Key_F12, Qt::AltModifier);
        QTRY_VERIFY(!m_win->isVisible());
        QVERIFY(!pmd85debug_is_engaged(m_d));
    }

    void runAndSteppingKeys()
    {
        QCOMPARE(pc(), kInc);
        key(Qt::Key_F7);
        QTRY_COMPARE(pc(), kStore);
        key(Qt::Key_F7);
        QTRY_COMPARE(pc(), kCall);
        key(Qt::Key_F8);        /* over the call */
        QTRY_COMPARE(pc(), kAfter);
        key(Qt::Key_F7);        /* JMP */
        QTRY_COMPARE(pc(), kStart);
        key(Qt::Key_F7);
        key(Qt::Key_F7);
        key(Qt::Key_F7);
        QTRY_COMPARE(pc(), kCall);
        key(Qt::Key_F7);        /* into the call */
        QTRY_COMPARE(pc(), kSub);
        key(Qt::Key_F8, Qt::ShiftModifier);     /* out of it */
        QTRY_COMPARE(pc(), kAfter);
        /* the toolbar's Step, and the counter the loop keeps */
        const int before = byteAt(kCounter);
        button(QStringLiteral("Step"))->click();
        QTRY_COMPARE(pc(), kStart);
        QCOMPARE(byteAt(kCounter), before);
        /* F5 runs, F5 stops; the Run button carries the accent when stopped */
        key(Qt::Key_F5);
        QTRY_VERIFY(!stopped());
        QTRY_COMPARE(statusLabel() ? statusLabel()->text() : QString(), QStringLiteral("Running"));
        QTRY_VERIFY(button(QStringLiteral("Pause (F5)")));
        QTest::qWait(100);
        key(Qt::Key_F5);
        waitStopped();
        QVERIFY(byteAt(kCounter) != before);
        QVERIFY(button(QStringLiteral("Run (F5)"))->isChecked());
    }

    void console()
    {
        showPage(0);
        QLineEdit *in = entry(QStringLiteral("Command"));
        QVERIFY(in);
        typeInto(in, QStringLiteral("print 2+3"));
        QTRY_VERIFY(consoleView()->toPlainText().contains(QStringLiteral("> print 2+3")));
        /* Tab completes a command */
        in->clear();
        in->setFocus();
        QTest::keyClicks(in, QStringLiteral("hel"));
        QTest::keyClick(in, Qt::Key_Tab);
        QCOMPARE(in->text(), QStringLiteral("help "));
        QCOMPARE(m_win->focusWidget(), in);     /* Tab did not move the focus on */
        in->clear();
        /* Up recalls the last command */
        QTest::keyClick(in, Qt::Key_Up);
        QCOMPARE(in->text(), QStringLiteral("print 2+3"));
        QTest::keyClick(in, Qt::Key_Down);
        QCOMPARE(in->text(), QString());
        /* a step from the console moves the PC, and the strip follows */
        typeInto(in, QStringLiteral("step"));
        QTRY_COMPARE(pc(), kStore);
        QTRY_COMPARE(regEntry(0)->text(), QStringLiteral("7004"));
    }

    void disassembly()
    {
        showPage(1);
        QTRY_VERIFY(lineOf(kInc) >= 0);
        /* the PC's line: the accent bar, and the arrow */
        const int pcLine = lineOf(kInc);
        const QTextBlock pcBlock = disasmView()->document()->findBlockByNumber(pcLine);
        QCOMPARE(pcBlock.blockFormat().background().color(), kAccent);
        QCOMPARE(pcBlock.text().at(1), QLatin1Char('>'));
        QVERIFY(pcBlock.text().contains(QStringLiteral("INR")));
        /* a gutter click sets a breakpoint, and the dot shows */
        clickLine(kStore, 0);
        QTRY_VERIFY(bpSet(kStore));
        QTRY_COMPARE(disasmView()->document()->findBlockByNumber(lineOf(kStore)).text().at(0), QChar(0x25CF));
        /* a click on the code selects; a double-click toggles */
        clickLine(kCall, 10, true);
        QTRY_VERIFY(bpSet(kCall));
        clickLine(kCall, 10, true);
        QTRY_VERIFY(!bpSet(kCall));
        /* F9 on the selected line */
        clickLine(kSub, 10);
        key(Qt::Key_F9);
        QTRY_VERIFY(bpSet(kSub));
        /* a disabled breakpoint shows hollow, and a gutter click turns it on */
        pmd85debug_breakpoint list[8];
        int n = pmd85debug_breakpoints_list(m_d, list, 8);
        for (int i = 0; i < n; ++i)
            if (list[i].start == (uint32_t)kStore) pmd85debug_breakpoint_enable(m_d, list[i].id, 0);
        button(QStringLiteral("Step"))->click();   /* the PC to 7004 refreshes the view */
        QTRY_COMPARE(pc(), kStore);
        QTRY_COMPARE(disasmView()->document()->findBlockByNumber(lineOf(kStore)).text().at(0), QChar(0x25CB));
        clickLine(kStore, 0);
        QTRY_VERIFY(bpSet(kStore));
        QCOMPARE(bpCount(), 2);
        /* Run to Cursor: to the selected line */
        pmd85debug_breakpoint_clear_all(m_d);
        clickLine(kAfter, 10);
        button(QStringLiteral("To Cursor"))->click();
        QTRY_COMPARE(pc(), kAfter);
        /* the jump box, and the wheel away from the PC */
        QLineEdit *jump = entry(QStringLiteral("8000h"));
        typeInto(jump, QStringLiteral("7050h"));
        QTRY_VERIFY(!check(QStringLiteral("Follow PC"))->isChecked());
        QTRY_COMPARE(disasmView()->document()->firstBlock().text().mid(3, 4), QStringLiteral("7050"));
        QWheelEvent wheel(QPointF(20, 20), disasmView()->viewport()->mapToGlobal(QPointF(20, 20)), QPoint(),
                          QPoint(0, -120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(disasmView()->viewport(), &wheel);
        QTRY_VERIFY(disasmView()->document()->firstBlock().text().mid(3, 4) != QStringLiteral("7050"));
        /* Follow PC brings it back */
        check(QStringLiteral("Follow PC"))->click();
        QTRY_VERIFY(lineOf(kAfter) >= 0);
    }

    void registers()
    {
        QLineEdit *hl = regEntry(6);
        QVERIFY(hl);
        typeInto(hl, QStringLiteral("1234"));
        pmd85debug_regs r;
        QTRY_VERIFY(pmd85debug_regs_get(m_d, &r) && r.h == 0x12 && r.l == 0x34);
        QCheckBox *cy = check(QStringLiteral("CY"));
        QVERIFY(cy);
        const bool was = cy->isChecked();
        cy->click();
        QTRY_VERIFY(pmd85debug_regs_get(m_d, &r) && ((r.f & PMD85DEBUG_F_CY) != 0) != was);
        QTRY_COMPARE(cy->isChecked(), !was);
        /* the PC entry runs from there */
        typeInto(regEntry(0), QStringLiteral("700E"));
        QTRY_COMPARE(pc(), kSub);
    }

    void memory()
    {
        showPage(2);
        typeInto(entry(QStringLiteral("C000h / symbol / lo-hi")), QStringLiteral("7000-7003"));
        QTRY_VERIFY(memView()->toPlainText().contains(QStringLiteral("7000  3A 50 70 3C")));
        QVERIFY(!memView()->extraSelections().isEmpty());
        /* a poke of two bytes */
        typeInto(entry(QStringLiteral("0100 41 42")), QStringLiteral("7060 41 42"));
        QTRY_COMPARE(byteAt(0x7060), 0x41);
        QCOMPARE(byteAt(0x7061), 0x42);
        /* a text search finds them */
        QLineEdit *find = entry(QStringLiteral("search the 64K"));
        page(2)->findChild<QComboBox *>()->setCurrentIndex(1);
        typeInto(find, QStringLiteral("AB"));
        QLabel *note = nullptr;
        for (QLabel *l : page(2)->findChildren<QLabel *>())
            if (l->text().startsWith(QLatin1String("Found")) || l->text() == QLatin1String("Not found")) note = l;
        QVERIFY(note);
        QVERIFY2(note->text().startsWith(QLatin1String("Found at")), qPrintable(note->text()));
        page(2)->findChild<QComboBox *>()->setCurrentIndex(0);
    }

    void breakpoints()
    {
        showPage(3);
        QComboBox *type = page(3)->findChild<QComboBox *>();
        QLineEdit *start = entry(QStringLiteral("C000h / symbol / port")), *cond = entry(QStringLiteral("condition"));
        QVERIFY(type && start && cond);
        /* a write breakpoint on the counter stops right after the write */
        type->setCurrentIndex(2);
        typeInto(start, QStringLiteral("7050"));
        QTRY_COMPARE(bpCount(), 1);
        key(Qt::Key_F5);
        waitStopped();
        QCOMPARE(pc(), kCall);
        QVERIFY(statusLabel()->text().contains(QStringLiteral("7050")));
        QTableWidget *table = page(3)->findChild<QTableWidget *>();
        QTRY_COMPARE(table->rowCount(), 1);
        QVERIFY(table->item(0, 1)->text().contains(QStringLiteral("7050")));
        QCOMPARE(table->item(0, 2)->text(), QStringLiteral("1"));
        /* switched off from the table */
        table->item(0, 0)->setCheckState(Qt::Unchecked);
        pmd85debug_breakpoint list[4];
        QTRY_VERIFY(pmd85debug_breakpoints_list(m_d, list, 4) == 1 && !list[0].enabled);
        /* a port breakpoint: Exact only for the port types */
        QCheckBox *exact = check(QStringLiteral("Exact"));
        QVERIFY(!exact->isEnabled());
        type->setCurrentIndex(6);
        QVERIFY(exact->isEnabled());
        exact->setChecked(true);
        typeInto(start, QStringLiteral("3E"));
        QTRY_COMPARE(bpCount(), 2);
        pmd85debug_breakpoints_list(m_d, list, 4);
        QCOMPARE(list[1].type, PMD85DEBUG_BP_IO | PMD85DEBUG_BP_EXACT);
        exact->setChecked(false);
        /* a condition that does not parse is refused, with a message */
        type->setCurrentIndex(0);
        cond->setText(QStringLiteral("a ==== 1"));
        typeInto(start, QStringLiteral("7000"));
        QCOMPARE(bpCount(), 2);
        bool said = false;
        for (QLabel *l : page(3)->findChildren<QLabel *>()) said |= l->text().contains(QStringLiteral("refused"));
        QVERIFY(said);
        cond->clear();
        /* removed from the table, then Clear All */
        QTRY_COMPARE(table->rowCount(), 2);
        qobject_cast<QAbstractButton *>(table->cellWidget(1, 3))->click();
        QTRY_COMPARE(bpCount(), 1);
        button(QStringLiteral("Clear All"))->click();
        QTRY_COMPARE(bpCount(), 0);
        QTRY_COMPARE(table->rowCount(), 0);
    }

    void breakAtAndSymbols()
    {
        typeInto(entry(QStringLiteral("symbol or hex")), QStringLiteral("700E"));
        QTRY_VERIFY(bpSet(kSub));
        pmd85debug_breakpoint_clear_all(m_d);
        /* a symbol added in the Symbols tab, filtered, opened in the disassembly */
        showPage(7);
        entry(QStringLiteral("address"), page(7))->setText(QStringLiteral("700E"));
        typeInto(entry(QStringLiteral("name"), page(7)), QStringLiteral("TESTSUB"));
        uint16_t addr = 0;
        QVERIFY(pmd85debug_symbol_find(m_d, "TESTSUB", &addr));
        QCOMPARE((int)addr, kSub);
        QLineEdit *filter = entry(QStringLiteral("filter by name"));
        filter->setText(QStringLiteral("TESTSUB"));
        QTableWidget *table = page(7)->findChild<QTableWidget *>();
        QTRY_COMPARE(table->rowCount(), 1);
        QCOMPARE(table->item(0, 1)->text(), QStringLiteral("TESTSUB"));
        table->setCurrentCell(0, 0);
        button(QStringLiteral("Break at"), page(7))->click();
        QTRY_VERIFY(bpSet(kSub));
        emit table->cellDoubleClicked(0, 0);
        QTRY_COMPARE(currentName(), QStringLiteral("Disassembly"));
        QTRY_VERIFY(disasmView()->toPlainText().contains(QStringLiteral("TESTSUB:")));
        filter->clear();
        pmd85debug_breakpoint_clear_all(m_d);
    }

    void watchesAndTrace()
    {
        showPage(4);
        typeInto(entry(QStringLiteral("address, symbol, symbol+3")), QStringLiteral("7050"));
        QTRY_COMPARE(pmd85watch_count(), 1);
        QTableWidget *table = page(4)->findChild<QTableWidget *>();
        QTRY_COMPARE(table->rowCount(), 1);
        QVERIFY(table->item(0, 0)->text().contains(QStringLiteral("7050")));
        /* Break on change from the row */
        button(QStringLiteral("Break on change"), table)->click();
        QTRY_COMPARE(bpCount(), 1);
        key(Qt::Key_F5);
        waitStopped();
        QCOMPARE(pc(), kCall);
        pmd85debug_breakpoint_clear_all(m_d);
        button(QStringLiteral("Remove"), table)->click();
        QTRY_COMPARE(pmd85watch_count(), 0);

        /* Record, run a moment, stop: the trace and history hold the loop */
        showPage(6);
        QPushButton *rec = button(QStringLiteral("Record"), page(6));
        rec->click();
        QTRY_VERIFY(pmd85debug_trace_enabled(m_d));
        key(Qt::Key_F5);
        QTRY_VERIFY(!stopped());
        QTest::qWait(300);
        key(Qt::Key_F5);
        waitStopped();
        QTRY_VERIFY(view(6)->toPlainText().contains(QStringLiteral("INR")));
        QVERIFY(view(6)->toPlainText().contains(QStringLiteral("STA")));
        /* the In range filter */
        QComboBox *filter = page(6)->findChild<QComboBox *>();
        typeInto(entry(QStringLiteral("range"), page(6)), QStringLiteral("700E-700E"));
        filter->setCurrentIndex(2);
        QTRY_VERIFY(!view(6)->toPlainText().contains(QStringLiteral("STA")));
        QVERIFY(view(6)->toPlainText().contains(QStringLiteral("RET")));
        filter->setCurrentIndex(0);
        rec->click();
        QTRY_VERIFY(!pmd85debug_trace_enabled(m_d));
    }

    void ioAndFujinet()
    {
        showPage(5);
        QTRY_VERIFY2(ioView("ioText")->toPlainText().contains(QStringLiteral("8255 PIOs")),
                     qPrintable(ioView("ioText")->toPlainText().left(300)));
        QVERIFY(ioView("ioText")->toPlainText().contains(QStringLiteral("SYS PIO")));
        QVERIFY(ioView("ioText")->toPlainText().contains(QStringLiteral("Memory map")));
        /* the log, on, filtered to the system PIO: the keyboard scan shows */
        QCheckBox *log = check(QStringLiteral("Log"));
        log->setChecked(true);
        QTRY_VERIFY(pmd85debug_io_log_enabled(m_d));
        entry(QStringLiteral("port, lo-hi or name"))->setText(QStringLiteral("SYS PIO"));
        pmd85debug_regs_set(m_d, PMD85DEBUG_REG_PC, 0x8000);   /* the monitor */
        key(Qt::Key_F5);
        QTRY_VERIFY(!stopped());
        QTRY_VERIFY_WITH_TIMEOUT(ioView("ioLog")->toPlainText().contains(QStringLiteral("SYS PIO")), 3000);
        key(Qt::Key_F5);
        waitStopped();
        log->setChecked(false);
        entry(QStringLiteral("port, lo-hi or name"))->clear();
        showPage(8);
        QTRY_VERIFY(page(8)->findChildren<QLabel *>().size() > 0);
        bool off = false;
        for (QLabel *l : page(8)->findChildren<QLabel *>()) off |= l->text().startsWith(QStringLiteral("FujiNet is off"));
        QVERIFY(off);
    }

    void popOutAndDock()
    {
        showPage(2);
        button(QStringLiteral("Pop Out"))->click();
        QTRY_COMPARE(m_tabs->count(), 8);
        QWidget *pop = nullptr;
        for (QWidget *w : QApplication::topLevelWidgets())
            if (w->isVisible() && w->windowTitle() == QLatin1String("PMD 85 Debugger - Memory")) pop = w;
        QVERIFY(pop);
        /* its own keys step the machine */
        QVERIFY(QTest::qWaitForWindowExposed(pop));
        pop->activateWindow();
        QTest::qWait(100);
        const int before = pc();
        QTest::keyClick(pop, Qt::Key_F7);
        QTRY_VERIFY(pc() != before);
        button(QStringLiteral("Dock"), pop)->click();
        QTRY_COMPARE(m_tabs->count(), 9);
        QCOMPARE(m_tabs->tabText(2), QStringLiteral("Memory"));
        QCOMPARE(m_tabs->currentIndex(), 2);
    }

    void hexStyle()
    {
        QComboBox *hex = nullptr;
        for (QComboBox *c : m_win->findChildren<QComboBox *>())
            if (c->count() == 4 && c->itemText(1) == QLatin1String("$C000")) hex = c;
        QVERIFY(hex);
        const int was = hex->currentIndex();
        hex->setCurrentIndex(1);
        QCOMPARE((int)pmd85debug_hex_style(m_d), 1);
        showPage(1);
        QTRY_VERIFY(disasmView()->toPlainText().contains(QStringLiteral("$7000")));
        hex->setCurrentIndex(was);
    }

private:
    QString currentName() { return m_tabs->tabText(m_tabs->currentIndex()); }
};

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QTemporaryDir dir;
    if (!dir.isValid()) return 1;
    const QByteArray cfg = (dir.path() + QStringLiteral("/config")).toUtf8();
    const QByteArray data = (dir.path() + QStringLiteral("/data")).toUtf8();
    QDir().mkpath(QString::fromUtf8(cfg));
    QDir().mkpath(QString::fromUtf8(data));
    pmd85session_paths paths{};
    paths.config_dir = cfg.constData();
    paths.data_dir = data.constData();
    paths.fujinet_lib = "";   /* no FujiNet */
    g_s = pmd85session_new(&paths);
    if (!g_s) return 1;
    pmd85session_set_int(g_s, "enable_audio", 0);
    pmd85session_set_int(g_s, "enable_gamepad", 0);
    pmd85session_start_opts opts;
    pmd85session_default_opts(g_s, &opts);
    opts.enable_fujinet = 0;
    opts.enable_audio = 0;
    opts.enable_gamepad = 0;
    if (pmd85session_start(g_s, &opts) != 0) {
        fprintf(stderr, "skip: %s\n", pmd85session_last_error(g_s));
        pmd85session_free(g_s);
        return 77;
    }
    DebuggerTest t;
    const int rc = QTest::qExec(&t, argc, argv);
    pmd85session_free(g_s);
    return rc;
}

#include "debugger_test.moc"
