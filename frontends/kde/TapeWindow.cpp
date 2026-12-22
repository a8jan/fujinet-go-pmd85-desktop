/*
 * TapeWindow -- see TapeWindow.h.
 *
 * Copyright (C) 2026 FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "TapeWindow.h"

#include <QAction>
#include <QActionGroup>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QShortcut>
#include <QStackedWidget>
#include <QStyle>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <algorithm>
#include <cstring>

#include "MainWindow.h"

static QPointer<TapeWindow> g_tape;

enum { COL_MARKER, COL_NAME, COL_START, COL_LENGTH, COL_BAD, COL_COUNT };

static QIcon themed(const char *name, QStyle::StandardPixmap fallback, const QWidget *w)
{
    return QIcon::fromTheme(QString::fromLatin1(name), w->style()->standardIcon(fallback));
}

/* A cassette for the empty deck: no icon theme the KDE runtime has carries
 * one (Breeze has none), so it is drawn, in the text colour. */
static QPixmap cassette(const QWidget *w, int size)
{
    const qreal dpr = w->devicePixelRatioF();
    QPixmap pm(QSize(size, size) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(size / 64.0, size / 64.0);
    QColor ink = w->palette().color(QPalette::WindowText);
    ink.setAlphaF(0.55);
    QPen pen(ink, 3);
    pen.setJoinStyle(Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(QRectF(4, 12, 56, 40), 4, 4);       /* the shell */
    p.drawRoundedRect(QRectF(14, 20, 36, 16), 3, 3);      /* the window */
    p.drawEllipse(QPointF(22, 28), 4, 4);                 /* the reels */
    p.drawEllipse(QPointF(42, 28), 4, 4);
    p.drawLine(QPointF(26, 28), QPointF(38, 28));         /* the tape between */
    QPolygonF head;                                       /* the head opening */
    head << QPointF(16, 52) << QPointF(20, 44) << QPointF(44, 44) << QPointF(48, 52);
    p.drawPolyline(head);
    return pm;
}

void TapeWindow::show(MainWindow *main, pmd85session *session)
{
    if (!g_tape)
        g_tape = new TapeWindow(main, session);
    g_tape->QWidget::show();
    g_tape->raise();
    g_tape->activateWindow();
}

TapeWindow::TapeWindow(MainWindow *main, pmd85session *session)
    : QWidget(main, Qt::Window), m_main(main), m_session(session)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(QStringLiteral("Tape"));
    resize(460, 560);
    m_hexOn = pmd85session_get_int(session, "tape_hex", 1) != 0;   /* as the monitor */

    auto tool = [this](const QIcon &icon, const QString &tip) {
        auto *b = new QToolButton(this);
        b->setIcon(icon);
        b->setToolTip(tip);
        b->setAutoRaise(true);
        b->setIconSize(QSize(20, 20));
        return b;
    };

    /* ---- the actions (menus and keys) ---- */
    m_seek = new QAction(QStringLiteral("Set Tape Position"), this);
    m_mark = new QAction(QStringLiteral("Set STOP Marker"), this);
    m_unmark = new QAction(QStringLiteral("Clear STOP Marker"), this);
    m_up = new QAction(QStringLiteral("Move Up"), this);
    m_down = new QAction(QStringLiteral("Move Down"), this);
    m_delete = new QAction(QStringLiteral("Delete"), this);
    m_selectAll = new QAction(QStringLiteral("Select All"), this);
    m_up->setShortcut(QKeySequence(QStringLiteral("Alt+Up")));
    m_down->setShortcut(QKeySequence(QStringLiteral("Alt+Down")));
    m_delete->setShortcut(QKeySequence::Delete);
    m_selectAll->setShortcut(QKeySequence::SelectAll);
    for (QAction *a : { m_up, m_down, m_delete, m_selectAll })
        addAction(a);   /* the keys work without the menu */
    connect(m_seek, &QAction::triggered, this,
            [this] { result(pmd85session_tape_seek(m_session, targetRow())); });
    connect(m_mark, &QAction::triggered, this,
            [this] { result(pmd85session_tape_mark(m_session, targetRow())); });
    connect(m_unmark, &QAction::triggered, this,
            [this] { result(pmd85session_tape_mark(m_session, -1)); });
    connect(m_up, &QAction::triggered, this, [this] { moveRows(true); });
    connect(m_down, &QAction::triggered, this, [this] { moveRows(false); });
    connect(m_delete, &QAction::triggered, this, &TapeWindow::deleteRows);

    QAction *load = new QAction(QStringLiteral("Load Tape\u2026"), this);
    load->setShortcut(QKeySequence::Open);
    addAction(load);
    connect(load, &QAction::triggered, this, [this] { m_main->tapeOpen(this, false); refresh(); });
    QAction *append = new QAction(QStringLiteral("Append Tape\u2026"), this);
    connect(append, &QAction::triggered, this, [this] { m_main->tapeOpen(this, true); refresh(); });
    m_save = new QAction(QStringLiteral("Save Tape As\u2026"), this);
    m_save->setShortcut(QKeySequence::Save);
    addAction(m_save);
    connect(m_save, &QAction::triggered, this, [this] { m_main->tapeSave(this); refresh(); });
    m_eject = new QAction(QStringLiteral("Eject"), this);
    connect(m_eject, &QAction::triggered, this, [this] { m_main->tapeEject(this); refresh(); });
    m_hex = new QAction(QStringLiteral("Hexadecimal Numbers"), this);
    m_hex->setCheckable(true);
    m_hex->setChecked(m_hexOn);
    connect(m_hex, &QAction::toggled, this, &TapeWindow::setHex);
    new QShortcut(QKeySequence(Qt::Key_Escape), this, [this] { close(); });

    /* ---- the header row: Load, the menu ---- */
    auto *loadButton = tool(themed("document-open", QStyle::SP_DialogOpenButton, this),
                            QStringLiteral("Load Tape\u2026 (Ctrl+O)"));
    connect(loadButton, &QToolButton::clicked, load, &QAction::trigger);
    auto *menuButton = tool(QIcon::fromTheme(QStringLiteral("application-menu"),
                                             QIcon::fromTheme(QStringLiteral("open-menu"))),
                            QStringLiteral("Menu"));
    if (menuButton->icon().isNull())
        menuButton->setText(QStringLiteral("\u2630"));
    menuButton->setPopupMode(QToolButton::InstantPopup);
    {
        auto *menu = new QMenu(menuButton);
        menu->addAction(append);
        menu->addAction(m_save);
        menu->addAction(m_eject);
        menu->addSeparator();
        QMenu *stops = menu->addMenu(QStringLiteral("Playing Stops"));
        m_autostop = new QActionGroup(this);
        const struct { const char *label; int mode; } modes[] = {
            { "At the Next File", PMD85SESSION_TAPE_STOP_HEADER },
            { "At the STOP Marker", PMD85SESSION_TAPE_STOP_MARKER },
            { "At the Tape's End", PMD85SESSION_TAPE_STOP_END },
        };
        for (const auto &m : modes) {
            QAction *a = stops->addAction(QString::fromUtf8(m.label));
            a->setCheckable(true);
            a->setChecked(pmd85session_tape_autostop(session) == m.mode);
            m_autostop->addAction(a);
            const int mode = m.mode;
            connect(a, &QAction::triggered, this,
                    [this, mode] { pmd85session_set_tape_autostop(m_session, mode); });
        }
        menu->addAction(m_hex);
        menuButton->setMenu(menu);
    }

    /* ---- transport: Play/Stop, Rewind, previous/next file, the progress ---- */
    m_play = tool(themed("media-playback-start", QStyle::SP_MediaPlay, this), QStringLiteral("Play"));
    m_play->setAutoRaise(false);
    /* the PMD's key blue, as the debugger's Run (white on it at 4.6:1) */
    m_play->setStyleSheet(QStringLiteral(
        "QToolButton { background: #557992; border: none; border-radius: 4px; padding: 4px; }"
        "QToolButton:hover { background: #6894b2; }"
        "QToolButton:disabled { background: rgba(85,121,146,128); }"));
    connect(m_play, &QToolButton::clicked, this, [this] {
        result(m_info.playing ? pmd85session_tape_stop(m_session) : pmd85session_tape_play(m_session));
    });
    m_rewind = tool(themed("media-seek-backward", QStyle::SP_MediaSeekBackward, this),
                    QStringLiteral("Rewind to the first file"));
    connect(m_rewind, &QToolButton::clicked, this, [this] { result(pmd85session_tape_rewind(m_session)); });
    m_prev = tool(themed("media-skip-backward", QStyle::SP_MediaSkipBackward, this),
                  QStringLiteral("Previous file (data blocks passed over)"));
    connect(m_prev, &QToolButton::clicked, this, [this] { result(m_main->tapeStep(-1)); });
    m_next = tool(themed("media-skip-forward", QStyle::SP_MediaSkipForward, this),
                  QStringLiteral("Next file (data blocks passed over)"));
    connect(m_next, &QToolButton::clicked, this, [this] { result(m_main->tapeStep(1)); });
    m_progress = new QProgressBar(this);
    m_progress->setRange(0, 1000);
    m_progress->setTextVisible(true);
    m_progress->setFormat(QString());
    m_flash = new QToolButton(this);
    m_flash->setText(QStringLiteral("Flash"));
    m_flash->setCheckable(true);
    m_flash->setToolTip(QStringLiteral("Flash load: a file's body goes into memory at once (its "
                                       "header still plays in real time)"));
    m_sound = tool(themed("audio-volume-muted", QStyle::SP_MediaVolumeMuted, this),
                   QStringLiteral("Tape sound: the tape's signal on the speaker while it plays"));
    m_sound->setCheckable(true);
    auto option = [this](bool flash, bool on) {
        int f = pmd85session_get_int(m_session, "tape_flash", 1);
        int s = pmd85session_get_int(m_session, "tape_sound", 0);
        (flash ? f : s) = on ? 1 : 0;
        pmd85session_set_tape_options(m_session, f, s);
        syncOptions();
    };
    connect(m_flash, &QToolButton::toggled, this, [option](bool on) { option(true, on); });
    connect(m_sound, &QToolButton::toggled, this, [option](bool on) { option(false, on); });

    auto *bar = new QHBoxLayout;
    bar->setContentsMargins(8, 6, 8, 6);
    bar->addWidget(loadButton);
    bar->addSpacing(6);
    bar->addWidget(m_play);
    bar->addWidget(m_rewind);
    bar->addWidget(m_prev);
    bar->addWidget(m_next);
    bar->addWidget(m_progress, 1);
    bar->addWidget(m_flash);
    bar->addWidget(m_sound);
    bar->addWidget(menuButton);

    /* ---- the files ---- */
    m_list = new QTreeWidget(this);
    m_list->setColumnCount(COL_COUNT);
    m_list->setHeaderLabels({ QString(), QStringLiteral("File"), QStringLiteral("Start"),
                              QStringLiteral("Length"), QString() });
    m_list->setRootIsDecorated(false);
    m_list->setUniformRowHeights(true);
    m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_list->setAllColumnsShowFocus(true);
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionResizeMode(COL_NAME, QHeaderView::Stretch);
    for (int c : { COL_MARKER, COL_START, COL_LENGTH, COL_BAD })
        m_list->header()->setSectionResizeMode(c, QHeaderView::ResizeToContents);
    connect(m_list, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem *it) {
        /* double-click or Enter: the tape's position to that file */
        if (m_info.playing)
            pmd85session_tape_stop(m_session);
        result(pmd85session_tape_seek(m_session, m_list->indexOfTopLevelItem(it)));
    });
    connect(m_list, &QTreeWidget::itemSelectionChanged, this, &TapeWindow::updateActions);
    connect(m_list, &QWidget::customContextMenuRequested, this, [this](const QPoint &at) {
        QTreeWidgetItem *it = m_list->itemAt(at);
        if (!it)
            return;
        if (!it->isSelected()) {
            m_list->clearSelection();
            it->setSelected(true);
        }
        m_menuRow = m_list->indexOfTopLevelItem(it);
        updateActions();
        QMenu menu(this);
        menu.addAction(m_seek);
        menu.addAction(m_mark);
        menu.addAction(m_unmark);
        menu.addSeparator();
        menu.addAction(m_up);
        menu.addAction(m_down);
        menu.addAction(m_delete);
        menu.addSeparator();
        menu.addAction(m_selectAll);
        menu.exec(m_list->viewport()->mapToGlobal(at));
        m_menuRow = -1;
        updateActions();
    });
    connect(m_selectAll, &QAction::triggered, m_list, &QTreeWidget::selectAll);

    auto *empty = new QWidget(this);
    {
        auto *v = new QVBoxLayout(empty);
        v->addStretch(1);
        auto *icon = new QLabel(empty);
        icon->setPixmap(QIcon::hasThemeIcon(QStringLiteral("media-tape"))
                            ? QIcon::fromTheme(QStringLiteral("media-tape")).pixmap(64, 64)
                            : cassette(this, 64));
        icon->setAlignment(Qt::AlignCenter);
        auto *title = new QLabel(QStringLiteral("No Tape"), empty);
        QFont tf = title->font();
        tf.setPointSizeF(tf.pointSizeF() * 1.6);
        tf.setBold(true);
        title->setFont(tf);
        title->setAlignment(Qt::AlignCenter);
        auto *body = new QLabel(QStringLiteral("Load a .ptp or .pmd tape, or save to tape on the PMD "
                                               "(MGSV) to record one."), empty);
        body->setWordWrap(true);
        body->setAlignment(Qt::AlignCenter);
        auto *b = new QPushButton(QStringLiteral("Load Tape\u2026"), empty);
        connect(b, &QPushButton::clicked, load, &QAction::trigger);
        v->addWidget(icon);
        v->addWidget(title);
        v->addWidget(body);
        v->addSpacing(8);
        v->addWidget(b, 0, Qt::AlignHCenter);
        v->addStretch(1);
    }
    m_stack = new QStackedWidget(this);
    m_stack->addWidget(m_list);
    m_stack->addWidget(empty);

    m_message = new QLabel(this);
    m_message->setContentsMargins(8, 2, 8, 4);
    m_message->setVisible(false);
    m_sayTimer.setSingleShot(true);
    connect(&m_sayTimer, &QTimer::timeout, m_message, &QWidget::hide);

    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    v->addLayout(bar);
    v->addWidget(m_stack, 1);
    v->addWidget(m_message);

    connect(&m_timer, &QTimer::timeout, this, &TapeWindow::refresh);
    m_timer.start(100);
    refresh();
}

void TapeWindow::say(const QString &message)
{
    m_message->setText(message);
    m_message->show();
    m_sayTimer.start(3000);
}

void TapeWindow::result(int rc)
{
    if (rc != 0)
        say(QString::fromUtf8(pmd85session_last_error(m_session)));
    refresh();
}

QString TapeWindow::fmt(int v, bool start) const
{
    if (start && v < 0)
        return QString();
    return m_hexOn ? QStringLiteral("%1").arg(v, 4, 16, QLatin1Char('0')).toUpper() : QString::number(v);
}

std::vector<int> TapeWindow::selectedRows() const
{
    std::vector<int> rows;
    for (QTreeWidgetItem *it : m_list->selectedItems())
        rows.push_back(m_list->indexOfTopLevelItem(it));
    std::sort(rows.begin(), rows.end());
    return rows;
}

/* the row the menu's position/marker items are for */
int TapeWindow::targetRow() const
{
    if (m_menuRow >= 0 && m_menuRow < m_list->topLevelItemCount())
        return m_menuRow;
    if (QTreeWidgetItem *cur = m_list->currentItem())
        if (cur->isSelected())
            return m_list->indexOfTopLevelItem(cur);
    const std::vector<int> sel = selectedRows();
    return sel.empty() ? -1 : sel[0];
}

void TapeWindow::selectRange(int first, int last)
{
    m_list->clearSelection();
    if (first < 0 || last < first || last >= m_list->topLevelItemCount())
        return;
    for (int i = first; i <= last; i++)
        m_list->topLevelItem(i)->setSelected(true);
    m_list->setCurrentItem(m_list->topLevelItem(first), 0, QItemSelectionModel::NoUpdate);
}

/* The rows anew from the deck's list. The selection stays when the list
 * kept its length (an edit that moved blocks re-selects them itself). */
void TapeWindow::rebuild()
{
    int n = pmd85session_tape_blocks(m_session, nullptr, 0, nullptr);
    std::vector<pmd85session_tape_block> b((size_t)std::max(n, 1));
    n = std::min(pmd85session_tape_blocks(m_session, b.data(), n, nullptr), n);
    const std::vector<int> sel = selectedRows();
    const bool keep = n == m_list->topLevelItemCount();
    const QIcon warn = themed("dialog-warning", QStyle::SP_MessageBoxWarning, this);
    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);

    m_list->clear();
    for (int i = 0; i < n; i++) {
        auto *it = new QTreeWidgetItem;
        it->setText(COL_NAME, QString::fromUtf8(b[(size_t)i].name));
        it->setText(COL_START, fmt(b[(size_t)i].start, true));
        it->setText(COL_LENGTH, fmt(b[(size_t)i].length, false));
        it->setData(COL_START, Qt::UserRole, b[(size_t)i].start);
        it->setData(COL_LENGTH, Qt::UserRole, b[(size_t)i].length);
        for (int c : { COL_NAME, COL_START, COL_LENGTH })
            it->setFont(c, mono);
        it->setTextAlignment(COL_START, Qt::AlignRight | Qt::AlignVCenter);
        it->setTextAlignment(COL_LENGTH, Qt::AlignRight | Qt::AlignVCenter);
        if (b[(size_t)i].bad) {
            it->setIcon(COL_BAD, warn);
            it->setToolTip(COL_BAD, QStringLiteral("CRC or length error"));
        }
        m_list->addTopLevelItem(it);
    }
    if (keep)
        for (int r : sel)
            if (r < n) m_list->topLevelItem(r)->setSelected(true);
    m_haveList = true;
}

void TapeWindow::setHex(bool hex)
{
    m_hexOn = hex;
    pmd85session_set_int(m_session, "tape_hex", hex ? 1 : 0);
    for (int i = 0; i < m_list->topLevelItemCount(); i++) {
        QTreeWidgetItem *it = m_list->topLevelItem(i);
        it->setText(COL_START, fmt(it->data(COL_START, Qt::UserRole).toInt(), true));
        it->setText(COL_LENGTH, fmt(it->data(COL_LENGTH, Qt::UserRole).toInt(), false));
    }
    refresh();
}

void TapeWindow::updateActions()
{
    const pmd85session_tape_info &t = m_info;
    const bool have = t.blocks > 0, idle = have && !t.playing;
    const int row = targetRow();
    const std::vector<int> sel = selectedRows();
    const int n = (int)sel.size();
    const int first = n ? sel.front() : row, last = n ? sel.back() : row;
    const bool run = n == 0 || last - first + 1 == n;

    m_seek->setEnabled(idle && row >= 0 && row != t.current);
    m_mark->setEnabled(idle && row > t.current && row != t.marker);
    m_unmark->setEnabled(idle && t.marker >= 0);
    m_delete->setEnabled(idle && (n > 0 || row >= 0));
    m_up->setEnabled(idle && run && first > 0);
    m_down->setEnabled(idle && run && last >= 0 && last < t.blocks - 1);
    m_selectAll->setEnabled(have);
    m_save->setEnabled(have);
    m_eject->setEnabled(have);
    m_play->setEnabled(have);
    m_prev->setEnabled(m_main->tapeFile(-1) >= 0);
    m_next->setEnabled(m_main->tapeFile(1) >= 0);
    m_rewind->setEnabled(have);
}

/* the option buttons as the settings are (Preferences may change them) */
void TapeWindow::syncOptions()
{
    const bool flash = pmd85session_get_int(m_session, "tape_flash", 1) != 0;
    const bool sound = pmd85session_get_int(m_session, "tape_sound", 0) != 0;
    {
        const QSignalBlocker b1(m_flash), b2(m_sound);
        m_flash->setChecked(flash);
        m_sound->setChecked(sound);
    }
    m_sound->setIcon(sound ? themed("audio-volume-high", QStyle::SP_MediaVolume, this)
                           : themed("audio-volume-muted", QStyle::SP_MediaVolumeMuted, this));
}

void TapeWindow::refresh()
{
    pmd85session_tape_info t;
    pmd85session_tape_get_info(m_session, &t);
    if (!m_haveList || t.list_serial != m_info.list_serial)
        rebuild();
    m_info = t;

    const QIcon playing = themed("media-playback-start", QStyle::SP_MediaPlay, this);
    const QIcon position = themed("go-next", QStyle::SP_ArrowRight, this);
    const QIcon marker = themed("media-playback-stop", QStyle::SP_MediaStop, this);
    for (int i = 0; i < m_list->topLevelItemCount(); i++) {
        QTreeWidgetItem *it = m_list->topLevelItem(i);
        const int kind = i == t.current ? (t.playing ? 1 : 2) : i == t.marker ? 3 : 0;
        if (it->data(COL_MARKER, Qt::UserRole).toInt() == kind)
            continue;
        it->setData(COL_MARKER, Qt::UserRole, kind);
        it->setIcon(COL_MARKER, kind == 1 ? playing : kind == 2 ? position : kind == 3 ? marker : QIcon());
    }
    m_stack->setCurrentIndex(t.blocks > 0 ? 0 : 1);

    const char *slash = strrchr(t.path, '/');
    const QString name = QString::fromUtf8(slash ? slash + 1 : t.path);
    setWindowTitle(QStringLiteral("Tape \u2014 %1%2")
                       .arg(t.blocks == 0 ? QStringLiteral("No tape") : !name.isEmpty() ? name : QStringLiteral("New tape"))
                       .arg(t.recorded ? QStringLiteral(" \u2022 not saved") : QString()));

    m_play->setIcon(t.playing ? themed("media-playback-stop", QStyle::SP_MediaStop, this) : playing);
    m_play->setToolTip(t.playing ? QStringLiteral("Stop") : QStringLiteral("Play"));
    if (t.playing && t.progress_max > 0) {
        m_progress->setValue((int)(1000LL * t.progress / t.progress_max));
        m_progress->setFormat(m_hexOn ? QStringLiteral("%1  %2 / %3").arg(QString::fromUtf8(t.block))
                                            .arg(t.progress, 4, 16, QLatin1Char('0')).arg(t.progress_max, 4, 16, QLatin1Char('0')).toUpper()
                                      : QStringLiteral("%1  %2 / %3").arg(QString::fromUtf8(t.block))
                                            .arg(t.progress).arg(t.progress_max));
    } else {
        m_progress->setValue(0);
        m_progress->setFormat(t.blocks > 0 ? QStringLiteral("%1  (%2 of %3)").arg(QString::fromUtf8(t.block))
                                                 .arg(t.current + 1).arg(t.blocks)
                                           : QString());
    }
    syncOptions();
    updateActions();
}

void TapeWindow::deleteRows()
{
    const std::vector<int> sel = selectedRows();
    const int row = targetRow();
    const int rc = pmd85session_tape_delete(m_session, row, sel.data(), (int)sel.size());
    m_list->clearSelection();
    result(rc);
    if (rc == 0) {
        /* the row after the deleted ones, ready for the next */
        const int at = sel.empty() ? row : sel.front();
        const int rows = m_list->topLevelItemCount();
        if (rows > 0)
            selectRange(std::min(at, rows - 1), std::min(at, rows - 1));
    }
}

void TapeWindow::moveRows(bool up)
{
    const std::vector<int> sel = selectedRows();
    const int row = targetRow();
    const int first = sel.empty() ? row : sel.front(), last = sel.empty() ? row : sel.back();
    const int rc = pmd85session_tape_move(m_session, up ? 1 : 0, row, sel.data(), (int)sel.size());
    result(rc);
    if (rc == 0) {
        const int d = up ? -1 : 1;
        selectRange(first + d, last + d);
        m_menuRow = -1;
        if (QTreeWidgetItem *it = m_list->topLevelItem(up ? first + d : last + d))
            m_list->scrollToItem(it);
    }
}
