/*
 * MainWindow -- see MainWindow.h. The same surface as the GNOME app
 * (frontends/gnome/window.c) in Qt's terms: every key goes to the PMD but
 * the Alt hotkeys (upstream GPMD85's, and the family's):
 *
 *   Alt+F fullscreen, Alt+C colors, Alt+T tape browser, Alt+P tape
 *   play/stop, Alt+V paste, Alt+F5 RESET, Alt+Shift+F5 cold restart,
 *   Alt+F9 Controllers, Alt+F12 debugger.
 *
 * The PMD keeps more of the keyboard than the other family apps: its function
 * keys K0..K11 are F1..F12, and Ctrl is its STOP, so the menus carry no
 * function-key or Ctrl shortcuts and no mnemonics (the display claims every
 * key: KeyForward's pmdClaimShortcut). The menus name the Alt keys after a
 * tab, as text only: key() is what acts on them, from any window. The menu bar does not take a lone Alt
 * either (main.cpp's style).
 *
 * Structure from fujinet-go-coco-desktop's MainWindow.cpp.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "MainWindow.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QStatusBar>
#include <QUrl>
#include <QStyle>
#include <cstring>
#include <thread>
#include <vector>

#include "DisplayWidget.h"
#include "FujiNetWindows.h"
#include "KeyForward.h"
#include "SettingsDialog.h"
#include "SoftDisplayWidget.h"
#include "TapeWindow.h"
#include "controllers/ControllersWindow.h"
#include "debugger/DebuggerWindow.h"

#ifndef PMD85_VERSION_STRING
#define PMD85_VERSION_STRING "0.0.0"
#endif

static MainWindow *g_main;

MainWindow *MainWindow::instance() { return g_main; }

/* ---- the PMD 85's keyboard LEDs ----------------------------------------------
 * As in GPMD85Emulator's status bar: yellow, red, blue; dim when off. */
class LedWidget : public QWidget {
public:
    explicit LedWidget(const QColor &c, QWidget *parent = nullptr) : QWidget(parent), m_colour(c)
    {
        setFixedSize(14, 14);
    }
    void setOn(bool on)
    {
        if (on == m_on) return;
        m_on = on;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QColor c = m_colour;
        c.setAlphaF(m_on ? 1.0 : 0.18);
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawEllipse(QRectF(2, 2, 10, 10));
    }

private:
    QColor m_colour;
    bool m_on = false;
};

/* ---- construction ------------------------------------------------------------ */

MainWindow::MainWindow(pmd85session *session, QWidget *parent)
    : QMainWindow(parent), m_session(session)
{
    g_main = this;
    setWindowTitle(QStringLiteral("FujiNet Go PMD 85"));
    resize(960, 800);

    auto *gpu = new DisplayWidget(session, this);
    m_display = gpu;
    setCentralWidget(gpu);
    /* No usable GPU device: fall back to painting in software */
    connect(gpu, &QRhiWidget::renderFailed, this, &MainWindow::useSoftwareDisplay,
            Qt::QueuedConnection);

    m_status = new QLabel(this);
    statusBar()->addWidget(m_status, 1);
    /* A toast hides the status text while it shows. QStatusBar does that
     * itself only for a widget already on screen: a toast before the window
     * is (a gamepad found at start) would leave the two drawn over each
     * other. */
    connect(statusBar(), &QStatusBar::messageChanged, m_status,
            [this](const QString &message) { m_status->setVisible(message.isEmpty()); });
    {
        auto *leds = new QWidget(this);
        auto *row = new QHBoxLayout(leds);
        row->setContentsMargins(0, 0, 4, 0);
        row->setSpacing(2);
        m_diskLight = new QLabel(leds);
        m_diskLight->setVisible(false);
        row->addWidget(m_diskLight);
        static const QColor colours[3] = { QColor(0xe8, 0xc8, 0x32), QColor(0xe0, 0x40, 0x40),
                                           QColor(0x40, 0x80, 0xf0) };
        for (int i = 0; i < 3; i++) {
            m_led[i] = new LedWidget(colours[i], leds);
            row->addWidget(m_led[i]);
        }
        leds->setToolTip(QStringLiteral("The PMD 85 keyboard LEDs"));
        statusBar()->addPermanentWidget(leds);
    }

    buildMenus();
    applyDisplay();

    m_lastRomLoads = pmd85session_rom_loads(session, nullptr);
    connect(&m_tick, &QTimer::timeout, this, &MainWindow::statusTick);
    m_tick.start(250);
    statusTick();
    showStartWarnings();
    gpu->setFocus();

    /* Developer affordances: open a window alongside the main one. */
    if (qEnvironmentVariableIsSet("PMD85_OPEN_SETTINGS"))
        QTimer::singleShot(500, this, &MainWindow::openPreferences);
    if (qEnvironmentVariableIsSet("PMD85_OPEN_CONTROLLERS"))
        QTimer::singleShot(0, this, [this] { pmdControllersToggle(this, m_session); });
    if (qEnvironmentVariableIsSet("PMD85_OPEN_TAPE"))
        QTimer::singleShot(0, this, [this] { TapeWindow::show(this, m_session); });
    if (qEnvironmentVariableIsSet("PMD85_OPEN_DEBUGGER"))
        QTimer::singleShot(0, this, [this] {
            DebuggerWindow::show(this, m_session);
            /* "run": open it, but leave the machine running */
            if (qEnvironmentVariable("PMD85_OPEN_DEBUGGER") == QLatin1String("run"))
                QTimer::singleShot(200, this, [this] { pmd85debug_resume(pmd85session_debugger(m_session)); });
        });
}

MainWindow::~MainWindow()
{
    m_tick.stop();
    if (g_main == this)
        g_main = nullptr;
}

void MainWindow::toast(const QString &message)
{
    statusBar()->showMessage(message, 4000);
}

void MainWindow::applyDisplay()
{
    m_display->setAspectMode(pmd85session_get_int(m_session, "aspect_mode", Pmd85AspectTv43));
    m_display->setScaling(pmd85session_get_int(m_session, "scaling", Pmd85ScalingSharp));
}

void MainWindow::useSoftwareDisplay()
{
    if (dynamic_cast<SoftDisplayWidget *>(m_display))
        return;
    QWidget *old = m_display->widget();
    auto *soft = new SoftDisplayWidget(m_session, this);
    m_display = soft;
    takeCentralWidget();
    setCentralWidget(soft);
    old->deleteLater();   /* stops its feed */
    applyDisplay();
    soft->setFocus();
}

void MainWindow::showStartWarnings()
{
    const char *w = pmd85session_fujinet_warning(m_session);
    if (!pmd85session_is_running(m_session))
        toast(QString::fromUtf8(pmd85session_last_error(m_session)));
    else if (w && *w)
        toast(QString::fromUtf8(w));
}

void MainWindow::restartSession()
{
    pmd85session_start_opts opts;
    pmd85session_stop(m_session);
    pmd85session_default_opts(m_session, &opts);
    pmd85session_start(m_session, &opts);
    showStartWarnings();
    syncMenu();
    pmdControllersRefresh();
}

/* Losing the focus lets go of the keys the host keyboard holds (a key
 * released in another window would never be seen to go up). */
bool MainWindow::event(QEvent *event)
{
    if (event->type() == QEvent::WindowDeactivate)
        pmd85session_release_all(m_session);
    return QMainWindow::event(event);
}

/* Closing the main window is quitting, as in the GNOME app: the log, tape
 * and Controllers windows would otherwise keep the app running. */
void MainWindow::closeEvent(QCloseEvent *event)
{
    m_tick.stop();
    QMainWindow::closeEvent(event);
    if (event->isAccepted())
        QTimer::singleShot(0, qApp, &QApplication::quit);
}

/* ---- keys ---------------------------------------------------------------------
 * Both press and release go to the session: the machine's keyboard matrix
 * tracks held keys, and a missed release leaves that key down inside the PMD.
 * A key goes by position (the scan code through the session's table, the
 * same on any layout) with the character it typed for the Natural key mode.
 * Qt's auto-repeat comes as release + press pairs: the presses are passed on
 * (the session knows a held key), the releases are not. */

bool MainWindow::hotkey(QKeyEvent *e)
{
    switch (e->key()) {
    case Qt::Key_F:
        toggleFullscreen();
        return true;
    case Qt::Key_C: {
        const int next = (pmd85session_video_signal(m_session) + 1) % PMD85SESSION_SIGNAL_COUNT;
        pmd85session_set_video_signal(m_session, next);
        syncMenu();
        return true;   /* the status line shows it */
    }
    case Qt::Key_T:
        TapeWindow::show(this, m_session);
        return true;
    case Qt::Key_P: {
        pmd85session_tape_info t;
        pmd85session_tape_get_info(m_session, &t);
        tapeResult(t.playing ? pmd85session_tape_stop(m_session) : pmd85session_tape_play(m_session),
                   QString());
        return true;
    }
    case Qt::Key_F5:
        if (e->modifiers() & Qt::ShiftModifier) {
            pmd85session_hard_reset(m_session);
            toast(QStringLiteral("Cold restart"));
        } else {
            reset();
        }
        return true;
    case Qt::Key_F9:   /* the family's F9; plain F9 is the PMD's K8 */
        pmdControllersToggle(this, m_session);
        return true;
    case Qt::Key_F12:
        DebuggerWindow::toggle(this, m_session);
        return true;
    case Qt::Key_V:
        paste();
        return true;
    }
    return false;
}

void MainWindow::key(QKeyEvent *e, bool down)
{
    if (m_hotKey && e->key() == m_hotKey) {
        /* its auto-repeat and its release */
        if (!down && !e->isAutoRepeat())
            m_hotKey = 0;
        return;
    }
    if (down && (e->modifiers() & Qt::AltModifier) && !e->isAutoRepeat() && hotkey(e)) {
        m_hotKey = e->key();
        return;
    }
    if (!down && e->isAutoRepeat())
        return;
    const uint32_t usage = pmdKeyUsage(e);
    pmd85session_key_event(m_session, down ? 1 : 0, usage, usage ? 0 : pmdKeyKeysym(e),
                           pmdKeyUnicode(e));
}

/* ---- the machine ------------------------------------------------------------------- */

void MainWindow::reset()
{
    pmd85session_reset(m_session);
    toast(QStringLiteral("RESET"));
}

void MainWindow::syncMenu()
{
    auto check = [](QActionGroup *g, int value) {
        if (!g) return;
        for (QAction *a : g->actions())
            a->setChecked(a->data().toInt() == value);
    };
    check(m_modelGroup, pmd85session_model(m_session));
    check(m_moduleGroup, pmd85session_module(m_session));
    check(m_signalGroup, pmd85session_video_signal(m_session));
    check(m_monitorGroup, pmd85session_monitor(m_session));
}

bool MainWindow::chooseModuleFile(QWidget *parent)
{
    const char *cur = pmd85session_module_file(m_session);
    const QString path = QFileDialog::getOpenFileName(
        parent ? parent : this, QStringLiteral("Choose ROM Module File"),
        QString::fromUtf8(cur),
        QStringLiteral("ROM modules (*.rmm *.mrm *.RMM *.MRM);;All files (*)"));
    bool chosen = false;
    if (!path.isEmpty()) {
        if (pmd85session_set_module_file(m_session, path.toUtf8().constData()) == 0) {
            toast(QStringLiteral("ROM module: %1").arg(QFileInfo(path).fileName()));
            chosen = true;
        } else {
            toast(QString::fromUtf8(pmd85session_last_error(m_session)));
        }
    }
    syncMenu();
    return chosen;
}

void MainWindow::paste()
{
    const QString text = QGuiApplication::clipboard()->text();
    if (text.isEmpty())
        toast(QStringLiteral("No text to paste"));
    else if (pmd85session_paste(m_session, text.toUtf8().constData()) == 0)
        toast(QStringLiteral("Nothing the PMD can type"));
    else
        toast(QStringLiteral("Typing the clipboard \u2014 any key stops it"));
}

void MainWindow::toggleFullscreen()
{
    const bool full = !isFullScreen();
    menuBar()->setVisible(!full);
    statusBar()->setVisible(!full);
    if (full)
        showFullScreen();
    else
        showNormal();
    m_display->widget()->setFocus();
}

/* ---- status: what runs, the FujiNet link, the tape, the LEDs ------------------ */

void MainWindow::statusTick()
{
    pmd85session *s = m_session;
    const int leds = pmd85session_leds(s);
    const int page = pmd85session_mega_page(s);
    int last = 0;
    const int loads = pmd85session_rom_loads(s, &last);
    const char *link;

    if (!pmd85session_is_running(s))
        link = "stopped";
    else if (pmd85session_fujinet_link(s))
        link = pmd85session_fujinet_external(s) ? "external FujiNet" : "FujiNet linked";
    else if (pmd85session_fujinet_running(s) || pmd85session_fujinet_external(s))
        link = "FujiNet not linked";
    else
        link = "no FujiNet";

    QString sub = QString::fromUtf8(pmd85session_model_name(pmd85session_model(s)));
    {
        /* the signal; its monitor too when that changes the picture (a B&W
         * signal looks the same on a colour monitor) */
        const int sig = pmd85session_video_signal(s), mon = pmd85session_monitor(s);
        const bool plain = sig == PMD85SESSION_SIGNAL_BW ? mon != PMD85SESSION_MONITOR_GREEN
                                                         : mon == PMD85SESSION_MONITOR_COLOR;
        sub += QStringLiteral(" \u00b7 ") + QString::fromUtf8(pmd85session_signal_name(sig));
        if (!plain)
            sub += QStringLiteral(" on ") + QString::fromUtf8(pmd85session_monitor_name(mon));
    }
    sub += QStringLiteral(" \u00b7 ") + QString::fromUtf8(link);
    /* the page only when there are pages: an image over 32 KB */
    if (page >= 0 && pmd85session_mega_size(s) > 32 * 1024)
        sub += QStringLiteral(" \u00b7 MRM #%1").arg(page);

    pmd85session_tape_info t;
    pmd85session_tape_get_info(s, &t);
    if (t.blocks > 0) {
        const QString blk = strcmp(t.block, "..") ? QString::fromUtf8(t.block) : QStringLiteral("data");
        if (t.playing && t.progress_max > 0)
            sub += QStringLiteral(" \u00b7 Tape \u25b6 %1 %2%").arg(blk).arg(t.progress * 100 / t.progress_max);
        else
            sub += QStringLiteral(" \u00b7 Tape %1 (%2/%3)%4")
                       .arg(blk).arg(t.current + 1).arg(t.blocks)
                       .arg(t.recorded ? QStringLiteral(", recorded") : QString());
    }
    m_status->setText(sub);

    m_tapePlay->setEnabled(t.blocks > 0 && !t.playing);
    m_tapeStop->setEnabled(t.playing);
    m_tapeRewind->setEnabled(t.blocks > 0);
    m_tapePrev->setEnabled(tapeFile(-1) >= 0);
    m_tapeNext->setEnabled(tapeFile(1) >= 0);
    m_tapeEject->setEnabled(t.blocks > 0);
    m_tapeSave->setEnabled(t.blocks > 0);

    for (int i = 0; i < 3; i++)
        m_led[i]->setOn(leds & (1 << i));

    {   /* the PMD 32's light */
        pmd85session_disk_info info;
        pmd85session_disk_get_info(s, &info);
        m_diskLight->setVisible(info.present);
        if (info.present) {
            const QIcon icon = QIcon::fromTheme(QStringLiteral("media-floppy"),
                                                style()->standardIcon(QStyle::SP_DriveFDIcon));
            m_diskLight->setPixmap(icon.pixmap(16, 16, info.activity ? QIcon::Normal : QIcon::Disabled));
            m_diskLight->setToolTip(info.activity
                ? QStringLiteral("PMD 32: drive %1 %2").arg(QChar('A' + (info.activity - 1) % 4))
                      .arg(info.activity > 4 ? QStringLiteral("writing") : QStringLiteral("busy"))
                : QStringLiteral("PMD 32"));
        }
    }

    {   /* a gamepad plugged in or out */
        char msg[160];
        const unsigned serial = pmd85session_gamepad_last_event(s, msg, sizeof msg);
        if (serial != m_padEvent) {
            m_padEvent = serial;
            if (msg[0])
                toast(QString::fromUtf8(msg));
        }
    }

    if (loads != m_lastRomLoads) {
        m_lastRomLoads = loads;
        toast(QStringLiteral("ROM module loaded from FujiNet (%1 KB)").arg((last + 1023) / 1024));
    }
}

/* ---- the tape deck ------------------------------------------------------------------ */

static const char *const TAPE_FILTER = "PMD 85 tapes (*.ptp *.pmd *.PTP *.PMD);;All files (*)";

void MainWindow::tapeOpen(QWidget *parent, bool append)
{
    pmd85session_tape_info t;
    pmd85session_tape_get_info(m_session, &t);
    const QString path = QFileDialog::getOpenFileName(
        parent ? parent : this, append ? QStringLiteral("Append Tape") : QStringLiteral("Load Tape"),
        QString::fromUtf8(t.path), QString::fromLatin1(TAPE_FILTER));
    if (path.isEmpty())
        return;
    const int before = t.blocks;
    const QByteArray p = path.toUtf8();
    const int rc = append ? pmd85session_tape_append(m_session, p.constData())
                          : pmd85session_tape_load(m_session, p.constData());
    if (rc < 0) {
        toast(QString::fromUtf8(pmd85session_last_error(m_session)));
        return;
    }
    pmd85session_tape_get_info(m_session, &t);
    const QString base = QFileInfo(path).fileName();
    if (rc > 0)
        toast(QStringLiteral("%1: %2").arg(base, QString::fromUtf8(pmd85session_last_error(m_session))));
    else if (append && before > 0)
        toast(QStringLiteral("%1: %2 file%3 added to the tape").arg(base).arg(t.blocks - before)
                  .arg(t.blocks - before == 1 ? "" : "s"));
    else
        toast(QStringLiteral("Tape: %1, %2 file%3. Load it on the PMD (e.g. MGLD nn), then Play")
                  .arg(base).arg(t.blocks).arg(t.blocks == 1 ? "" : "s"));
}

void MainWindow::tapeSave(QWidget *parent)
{
    pmd85session_tape_info t;
    pmd85session_tape_get_info(m_session, &t);
    QString path = QFileDialog::getSaveFileName(
        parent ? parent : this, QStringLiteral("Save Tape As"),
        t.path[0] ? QString::fromUtf8(t.path) : QStringLiteral("tape.ptp"),
        QString::fromLatin1(TAPE_FILTER));
    if (path.isEmpty())
        return;
    /* a tape without an extension gets .ptp, the format it is written in */
    const QString lower = path.toLower();
    if (!lower.endsWith(QLatin1String(".ptp")) && !lower.endsWith(QLatin1String(".pmd")))
        path += QStringLiteral(".ptp");
    if (pmd85session_tape_save(m_session, path.toUtf8().constData()) != 0) {
        toast(QString::fromUtf8(pmd85session_last_error(m_session)));
        return;
    }
    toast(QStringLiteral("Tape saved as %1").arg(QFileInfo(path).fileName()));
}

void MainWindow::tapeResult(int rc, const QString &done)
{
    if (rc != 0)
        toast(QString::fromUtf8(pmd85session_last_error(m_session)));
    else if (!done.isEmpty())
        toast(done);
}

void MainWindow::tapeEject(QWidget *parent)
{
    pmd85session_tape_info t;
    pmd85session_tape_get_info(m_session, &t);
    if (t.recorded) {
        /* what the PMD saved to tape is only in the deck so far */
        QMessageBox box(QMessageBox::Warning, QStringLiteral("Eject the Tape?"),
                        QStringLiteral("The tape has recordings or changes that are not saved to a file."),
                        QMessageBox::NoButton, parent ? parent : this);
        QPushButton *cancel = box.addButton(QMessageBox::Cancel);
        QPushButton *save = box.addButton(QStringLiteral("Save As\u2026"), QMessageBox::AcceptRole);
        QPushButton *eject = box.addButton(QStringLiteral("Eject"), QMessageBox::DestructiveRole);
        box.setDefaultButton(cancel);
        box.exec();
        if (box.clickedButton() == save)
            tapeSave(parent);
        else if (box.clickedButton() == eject)
            tapeResult(pmd85session_tape_eject(m_session), QStringLiteral("Tape ejected"));
        return;
    }
    tapeResult(pmd85session_tape_eject(m_session), QStringLiteral("Tape ejected"));
}

/* The previous or next file on the tape (a header block; the data blocks a
 * program loads by itself are passed over), -1 none. */
int MainWindow::tapeFile(int delta)
{
    pmd85session_tape_info t;
    pmd85session_tape_get_info(m_session, &t);
    if (t.blocks == 0)
        return -1;
    std::vector<pmd85session_tape_block> b((size_t)t.blocks);
    int n = pmd85session_tape_blocks(m_session, b.data(), t.blocks, nullptr);
    if (n > t.blocks) n = t.blocks;
    for (int i = t.current + delta; i >= 0 && i < n; i += delta)
        if (b[(size_t)i].number >= 0)
            return i;
    return -1;
}

int MainWindow::tapeStep(int delta)
{
    const int to = tapeFile(delta);
    if (to < 0)
        return -1;
    pmd85session_tape_info t;
    pmd85session_tape_get_info(m_session, &t);
    if (t.playing)
        pmd85session_tape_stop(m_session);
    return pmd85session_tape_seek(m_session, to);
}

void MainWindow::tapeStepToast(int delta)
{
    if (tapeStep(delta) != 0)
        return;
    pmd85session_tape_info t;
    pmd85session_tape_get_info(m_session, &t);
    toast(QStringLiteral("Tape at %1 (%2 of %3)").arg(QString::fromUtf8(t.block))
              .arg(t.current + 1).arg(t.blocks));
}

/* ---- the PMD 32's disks ----------------------------------------------------------
 * Machine > PMD 32 Disks: connect or disconnect the drive, and a submenu per
 * drive titled with its image. Rebuilt each time it opens. */

void MainWindow::insertDisk(int d)
{
    pmd85session_disk_info info;
    pmd85session_disk_get_info(m_session, &info);
    /* start where this drive's disk, or another one, came from */
    QString near = QString::fromUtf8(info.path[d]);
    for (int k = 0; near.isEmpty() && k < 4; k++)
        if (info.path[k][0])
            near = QFileInfo(QString::fromUtf8(info.path[k])).absolutePath();
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Insert a Disk into Drive %1").arg(QChar('A' + d)), near,
        QStringLiteral("PMD 32 disks (*.p32 *.P32);;All files (*)"));
    if (path.isEmpty())
        return;
    if (pmd85session_disk_insert(m_session, d, path.toUtf8().constData(), info.wp[d]) != 0) {
        toast(QString::fromUtf8(pmd85session_last_error(m_session)));
        return;
    }
    const QString base = QFileInfo(path).fileName();
    toast(info.enabled
        ? QStringLiteral("Drive %1: %2").arg(QChar('A' + d)).arg(base)
        : QStringLiteral("Drive %1: %2 -- the PMD 32 is not connected "
                         "(PMD 32 Disks > Connect the PMD 32)").arg(QChar('A' + d)).arg(base));
}

void MainWindow::rebuildDiskMenu()
{
    pmd85session_disk_info info;
    pmd85session_disk_get_info(m_session, &info);
    m_diskMenu->clear();
    m_diskMenu->addSection(info.enabled ? QStringLiteral("Connected") : QStringLiteral("Not connected"));
    const bool on = info.enabled;
    m_diskMenu->addAction(on ? QStringLiteral("Disconnect the PMD 32") : QStringLiteral("Connect the PMD 32"),
                          this, [this, on] {
        pmd85session_set_peripheral(m_session, "pmd32", on ? 0 : 1);
        toast(on ? QStringLiteral("PMD 32 disconnected: the machine restarted without it")
                 : QStringLiteral("PMD 32 connected: the machine restarted with the disks in"));
    });
    m_diskMenu->addSeparator();
    for (int d = 0; d < 4; d++) {
        const QString base = info.path[d][0] ? QFileInfo(QString::fromUtf8(info.path[d])).fileName()
                                             : QString();
        QMenu *sub = m_diskMenu->addMenu(QStringLiteral("%1: %2").arg(QChar('A' + d))
                                             .arg(base.isEmpty() ? QStringLiteral("empty") : base));
        sub->addAction(QStringLiteral("Insert Disk\u2026"), this, [this, d] { insertDisk(d); });
        if (!base.isEmpty())
            sub->addAction(QStringLiteral("Eject"), this, [this, d] {
                if (pmd85session_disk_eject(m_session, d) != 0)
                    toast(QString::fromUtf8(pmd85session_last_error(m_session)));
                else
                    toast(QStringLiteral("Drive %1 ejected").arg(QChar('A' + d)));
            });
        QAction *wp = sub->addAction(QStringLiteral("Write Protected"));
        wp->setCheckable(true);
        wp->setChecked(info.wp[d] != 0);
        connect(wp, &QAction::toggled, this, [this, d](bool v) {
            if (pmd85session_disk_protect(m_session, d, v ? 1 : 0) != 0)
                toast(QString::fromUtf8(pmd85session_last_error(m_session)));
        });
    }
}

/* ---- FujiNet ------------------------------------------------------------------------ */

void MainWindow::importToSd()
{
    const QStringList files = QFileDialog::getOpenFileNames(
        this, QStringLiteral("Import to FujiNet's SD Card"), QString(),
        QStringLiteral("ROM modules (*.rmm *.mrm *.RMM *.MRM);;All files (*)"));
    if (files.isEmpty())
        return;
    int ok = 0, failed = 0;
    QString last;
    for (const QString &f : files) {
        char dest[1024];
        if (pmd85session_import_media(m_session, f.toUtf8().constData(), dest, sizeof dest) == 0) {
            last = QFileInfo(QString::fromUtf8(dest)).fileName();
            ok++;
        } else {
            failed++;
        }
    }
    if (failed && !ok)
        toast(QString::fromUtf8(pmd85session_last_error(m_session)));
    else if (failed)
        toast(QStringLiteral("%1 copied to FujiNet's SD card, %2 could not be").arg(ok).arg(failed));
    else if (ok == 1)
        toast(QStringLiteral("Copied %1 to FujiNet's SD card: mount it from CONFIG").arg(last));
    else
        toast(QStringLiteral("%1 copied to FujiNet's SD card: mount them from CONFIG").arg(ok));
}

/* The restart waits for FujiNet's listener (a second or so): off the UI
 * thread. */
void MainWindow::fujinetRestart()
{
    if (pmd85session_fujinet_external(m_session)) {
        toast(QStringLiteral("FujiNet is external: restart it where it runs"));
        return;
    }
    if (!pmd85session_get_int(m_session, "enable_fujinet", 1)) {
        toast(QStringLiteral("The built-in FujiNet is off (Preferences)"));
        return;
    }
    m_fujinetRestart->setEnabled(false);
    toast(QStringLiteral("Restarting FujiNet\u2026"));
    QPointer<MainWindow> self(this);
    pmd85session *s = m_session;
    std::thread([self, s] {
        const int rc = pmd85session_fujinet_restart(s);
        QMetaObject::invokeMethod(qApp, [self, rc] {
            if (!self) return;
            self->m_fujinetRestart->setEnabled(true);
            self->toast(rc == 0 ? QStringLiteral("FujiNet restarted")
                                : QString::fromUtf8(pmd85session_last_error(self->m_session)));
        }, Qt::QueuedConnection);
    }).detach();
}

/* ---- menus -------------------------------------------------------------------------- */

void MainWindow::openPreferences()
{
    /* not modal, as on the Mac: a modal dialog would shut every other window
     * out, the Controllers window its Open Controllers opens too */
    if (m_prefs) {
        m_prefs->raise();
        m_prefs->activateWindow();
        return;
    }
    auto *dlg = new SettingsDialog(this, m_session);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    m_prefs = dlg;
    connect(dlg, &QDialog::finished, this, [this, dlg] {
        pmd85session_settings_flush(m_session);
        if (dlg->sessionDirty())
            restartSession();
        m_display->widget()->setFocus();
    });
    dlg->show();
}

QAction *MainWindow::radio(QMenu *menu, QActionGroup *group, const QString &label, int value,
                           int current)
{
    /* the names come from the core: a "&" in one ("Black & White") is text, not
     * Qt's mnemonic mark */
    QAction *a = menu->addAction(QString(label).replace(QLatin1Char('&'), QStringLiteral("&&")));
    a->setCheckable(true);
    a->setChecked(value == current);
    a->setData(value);
    group->addAction(a);
    return a;
}

void MainWindow::openWebUi()
{
    if (pmd85session_fujinet_external(m_session))
        toast(QStringLiteral("FujiNet is external: use its own web UI"));
    else if (!pmd85session_fujinet_running(m_session))
        toast(QStringLiteral("The built-in FujiNet is not running"));
    else
        pmdFujinetConfigShow(m_session);
}

void MainWindow::openSdFolder()
{
    const char *path = pmd85session_sd_path(m_session);
    if (!path || !*path) {
        toast(QStringLiteral("No FujiNet SD folder"));
        return;
    }
    QDir().mkpath(QString::fromUtf8(path));
    QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromUtf8(path)));
}

void MainWindow::buildMenus()
{
    pmd85session *s = m_session;

    /* ---- Machine ---- */
    QMenu *machine = menuBar()->addMenu(QStringLiteral("Machine"));
    {
        QMenu *model = machine->addMenu(QStringLiteral("Model"));
        m_modelGroup = new QActionGroup(this);
        for (int i = 0; const char *name = pmd85session_model_name(i); i++)
            connect(radio(model, m_modelGroup, QString::fromUtf8(name), i, pmd85session_model(s)),
                    &QAction::triggered, this, [this, i] {
                pmd85session_set_model(m_session, i);
                syncMenu();
                const int mod = pmd85session_module(m_session);
                const QString name = QString::fromUtf8(pmd85session_model_name(i));
                const char *hint = pmd85session_module_hint(m_session, i, mod);
                if (!pmd85session_module_supported(i, mod))
                    toast(QStringLiteral("%1 (no %2 module on this model)").arg(name)
                              .arg(QString::fromUtf8(pmd85session_module_name(mod))));
                else if (hint)
                    toast(QStringLiteral("%1. %2").arg(name, QString::fromUtf8(hint)));
                else
                    toast(name);
                pmdControllersRefresh();
            });
    }
    {
        QMenu *module = machine->addMenu(QStringLiteral("ROM Module"));
        m_moduleGroup = new QActionGroup(this);
        for (int i = 0; const char *name = pmd85session_module_name(i); i++)
            connect(radio(module, m_moduleGroup, QString::fromUtf8(name), i, pmd85session_module(s)),
                    &QAction::triggered, this, [this, i] {
                /* "Module file" with nothing (left) to load asks for one first */
                if (i == PMD85SESSION_MODULE_FILE && !pmd85session_module_file_ok(m_session)) {
                    chooseModuleFile(this);
                    return;
                }
                pmd85session_set_module(m_session, i);
                syncMenu();
            });
        module->addSeparator();
        module->addAction(QStringLiteral("Choose Module File\u2026"), this,
                          [this] { chooseModuleFile(this); });
    }
    {
        QMenu *tape = machine->addMenu(QStringLiteral("Tape"));
        tape->addAction(QStringLiteral("Tape Browser\tAlt+T"), this,
                        [this] { TapeWindow::show(this, m_session); });
        tape->addAction(QStringLiteral("Load Tape\u2026"), this, [this] { tapeOpen(this, false); });
        m_tapeSave = tape->addAction(QStringLiteral("Save Tape As\u2026"), this,
                                     [this] { tapeSave(this); });
        tape->addSeparator();
        m_tapePlay = tape->addAction(QStringLiteral("Play\tAlt+P"), this,
                                     [this] { tapeResult(pmd85session_tape_play(m_session), QString()); });
        m_tapeStop = tape->addAction(QStringLiteral("Stop\tAlt+P"), this,
                                     [this] { tapeResult(pmd85session_tape_stop(m_session), QString()); });
        m_tapePrev = tape->addAction(QStringLiteral("Previous File"), this, [this] { tapeStepToast(-1); });
        m_tapeNext = tape->addAction(QStringLiteral("Next File"), this, [this] { tapeStepToast(1); });
        m_tapeRewind = tape->addAction(QStringLiteral("Rewind"), this, [this] {
            tapeResult(pmd85session_tape_rewind(m_session), QStringLiteral("Tape rewound"));
        });
        m_tapeEject = tape->addAction(QStringLiteral("Eject"), this, [this] { tapeEject(this); });
    }
    m_diskMenu = machine->addMenu(QStringLiteral("PMD 32 Disks"));
    connect(m_diskMenu, &QMenu::aboutToShow, this, &MainWindow::rebuildDiskMenu);
    rebuildDiskMenu();
    machine->addSeparator();
    machine->addAction(QStringLiteral("Paste Text\tAlt+V"), this, &MainWindow::paste);
    machine->addAction(QStringLiteral("Controllers\tAlt+F9"), this,
                       [this] { pmdControllersToggle(this, m_session); });
    machine->addAction(QStringLiteral("RESET\tAlt+F5"), this, &MainWindow::reset);
    machine->addAction(QStringLiteral("Cold Restart\tAlt+Shift+F5"), this, [this] {
        pmd85session_hard_reset(m_session);
        toast(QStringLiteral("Cold restart"));
    });
    machine->addSeparator();
    machine->addAction(QStringLiteral("Quit"), this, &QWidget::close);

    /* ---- View ---- */
    QMenu *view = menuBar()->addMenu(QStringLiteral("View"));
    {
        QMenu *colours = view->addMenu(QStringLiteral("Colors"));
        colours->addSection(QStringLiteral("Alt+C steps them"));
        m_signalGroup = new QActionGroup(this);
        for (int i = 0; const char *name = pmd85session_signal_name(i); i++) {
            QAction *a = radio(colours, m_signalGroup, QString::fromUtf8(name), i,
                               pmd85session_video_signal(s));
            connect(a, &QAction::triggered, this, [this, i] {
                pmd85session_set_video_signal(m_session, i);
                syncMenu();
            });
        }
        QMenu *monitor = view->addMenu(QStringLiteral("Monitor"));
        m_monitorGroup = new QActionGroup(this);
        for (int i = 0; const char *name = pmd85session_monitor_name(i); i++)
            connect(radio(monitor, m_monitorGroup, QString::fromUtf8(name), i, pmd85session_monitor(s)),
                    &QAction::triggered, this, [this, i] {
                pmd85session_set_monitor(m_session, i);
                syncMenu();
            });
    }
    view->addAction(QStringLiteral("Fullscreen\tAlt+F"), this, &MainWindow::toggleFullscreen);
    view->addSeparator();
    view->addAction(QStringLiteral("Debugger\tAlt+F12"), this, [this] { DebuggerWindow::show(this, m_session); });

    /* ---- FujiNet ---- */
    QMenu *fujinet = menuBar()->addMenu(QStringLiteral("FujiNet"));
    fujinet->addAction(QStringLiteral("FujiNet Web UI"), this, &MainWindow::openWebUi);
    fujinet->addAction(QStringLiteral("Console Log"), this, [this] {
        if (pmd85session_fujinet_external(m_session))
            toast(QStringLiteral("FujiNet is external: see its own console"));
        else
            pmdFujinetLogShow(this, m_session);
    });
    m_fujinetRestart = fujinet->addAction(QStringLiteral("Restart FujiNet"), this,
                                          &MainWindow::fujinetRestart);
    fujinet->addAction(QStringLiteral("Import to SD Card\u2026"), this, &MainWindow::importToSd);
    fujinet->addAction(QStringLiteral("Open SD Folder"), this, &MainWindow::openSdFolder);

    /* ---- Settings, Help ---- */
    QMenu *settings = menuBar()->addMenu(QStringLiteral("Settings"));
    settings->addAction(QStringLiteral("Preferences\u2026"), this, &MainWindow::openPreferences);

    QMenu *help = menuBar()->addMenu(QStringLiteral("Help"));
    help->addAction(QStringLiteral("About FujiNet Go PMD 85"), this, [this] {
        QMessageBox::about(
            this, QStringLiteral("About FujiNet Go PMD 85"),
            QStringLiteral("<b>FujiNet Go PMD 85</b> %1<br><br>"
                           "Self-contained Tesla PMD 85 with built-in FujiNet.<br>"
                           "Emulation by GPMD85Emulator (Roman and Martin Bor\u00edk).<br><br>"
                           "FujiNet Go contributors &middot; GPL-3.0-or-later &middot; "
                           "<a href=\"https://fujinet.online/\">fujinet.online</a>")
                .arg(QStringLiteral(PMD85_VERSION_STRING)));
    });
}
