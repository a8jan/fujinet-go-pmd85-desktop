/*
 * MainWindow: the menu bar over the emulator display, the status line (what
 * runs, the FujiNet link, the tape) with the PMD's LEDs and the PMD 32's
 * light, and the one place every key goes (key()).
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QMainWindow>
#include <QPointer>
#include <QTimer>

#include "pmd85session.h"

class DisplayView;
class LedWidget;
class QAction;
class QActionGroup;
class QKeyEvent;
class QLabel;
class QMenu;
class SettingsDialog;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(pmd85session *session, QWidget *parent = nullptr);
    ~MainWindow() override;

    /* The one main window (key routing from the other windows). */
    static MainWindow *instance();
    pmd85session *session() const { return m_session; }

    /* A key from any of the app's windows: the Alt hotkeys, else the PMD. */
    void key(QKeyEvent *e, bool down);
    /* A message in the status line for a few seconds (GNOME's toast). */
    void toast(const QString &message);

    void applyDisplay();
    void restartSession();
    /* The menus' radio groups from the session. */
    void syncMenu();
    void reset();
    /* The FujiNet menu's Web UI and Open SD Folder (Preferences has them too). */
    void openWebUi();
    void openSdFolder();
    /* Asks for a ROM module image and switches to it; true when one was. */
    bool chooseModuleFile(QWidget *parent);

    /* The tape deck, shared with the Tape window. */
    void tapeOpen(QWidget *parent, bool append);
    void tapeSave(QWidget *parent);
    void tapeEject(QWidget *parent);
    /* The previous or next file (a header block), -1 none; and seeking it. */
    int tapeFile(int delta);
    int tapeStep(int delta);

protected:
    bool event(QEvent *event) override;
    void closeEvent(QCloseEvent *event) override;

private:
    bool hotkey(QKeyEvent *e);
    void statusTick();
    void buildMenus();
    void rebuildDiskMenu();
    void useSoftwareDisplay();
    void showStartWarnings();
    void tapeStepToast(int delta);
    void tapeResult(int rc, const QString &done);
    void paste();
    void toggleFullscreen();
    void openPreferences();
    void importToSd();
    void fujinetRestart();
    void insertDisk(int drive);
    QAction *radio(QMenu *menu, QActionGroup *group, const QString &label, int value,
                   int current);

    pmd85session *m_session;
    DisplayView *m_display = nullptr;
    QLabel *m_status = nullptr;
    LedWidget *m_led[3] = {};
    QLabel *m_diskLight = nullptr;
    QTimer m_tick;
    QPointer<SettingsDialog> m_prefs; /* open, not modal: the Controllers window works beside it */
    int m_lastRomLoads = 0;
    unsigned m_padEvent = 0;
    int m_hotKey = 0;          /* an Alt hotkey that went down: its release stays here */

    QActionGroup *m_modelGroup = nullptr;
    QActionGroup *m_moduleGroup = nullptr;
    QActionGroup *m_signalGroup = nullptr;
    QActionGroup *m_monitorGroup = nullptr;
    QMenu *m_diskMenu = nullptr;
    QAction *m_tapePlay = nullptr, *m_tapeStop = nullptr, *m_tapeRewind = nullptr,
            *m_tapePrev = nullptr, *m_tapeNext = nullptr, *m_tapeEject = nullptr,
            *m_tapeSave = nullptr, *m_fujinetRestart = nullptr;
};
