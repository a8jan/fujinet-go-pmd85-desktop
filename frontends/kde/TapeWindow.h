/*
 * The tape browser: GPMD85Emulator's tape dialog (gui/TapeDialog.cpp) as the
 * GNOME app has it (frontends/gnome/tape.c), for Qt. The tape's files as a
 * list -- the position (where Play starts) and the STOP marker beside them
 * -- with Play/Stop, previous/next file and Rewind over it. Double-click (or
 * Enter) on a file moves the position there; the context menu also sets the
 * marker, deletes and moves files. Flash load and tape sound are toggles
 * beside them; Load is the first button, and Append, Save As, Eject, where
 * playing stops and hex/dec are in the menu.
 *
 * The deck is the emulator thread's: everything here goes through the
 * session, and the view follows the deck's published state (100 ms).
 *
 * Copyright (C) 2026 FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <QTimer>
#include <QWidget>
#include <vector>

#include "pmd85session.h"

class MainWindow;
class QAction;
class QActionGroup;
class QLabel;
class QProgressBar;
class QStackedWidget;
class QToolButton;
class QTreeWidget;

class TapeWindow : public QWidget {
    Q_OBJECT
public:
    /* The one tape window, made on first use. */
    static void show(MainWindow *main, pmd85session *session);

private:
    TapeWindow(MainWindow *main, pmd85session *session);
    void refresh();
    void rebuild();
    void updateActions();
    void syncOptions();
    void say(const QString &message);
    void result(int rc);
    std::vector<int> selectedRows() const;
    int targetRow() const;
    void selectRange(int first, int last);
    void moveRows(bool up);
    void deleteRows();
    void setHex(bool hex);
    QString fmt(int v, bool start) const;

    MainWindow *m_main;
    pmd85session *m_session;
    QTreeWidget *m_list;
    QStackedWidget *m_stack;
    QToolButton *m_play, *m_rewind, *m_prev, *m_next, *m_flash, *m_sound;
    QProgressBar *m_progress;
    QLabel *m_message;
    QAction *m_seek, *m_mark, *m_unmark, *m_delete, *m_up, *m_down, *m_selectAll,
            *m_save, *m_eject, *m_hex;
    QActionGroup *m_autostop;
    QTimer m_timer, m_sayTimer;
    pmd85session_tape_info m_info{};
    bool m_haveList = false;
    bool m_hexOn = true;
    int m_menuRow = -1;     /* the row the context menu is for, -1 none */
};
