/*
 * The Preferences dialog: the Machine, Video, Audio, Input and FujiNet pages
 * of the GNOME app's (frontends/gnome/prefs.c), with its three kinds of
 * option, by when they take effect:
 *
 *   at once    how the display paints (aspect, scaling), the colours and the
 *              monitor, the sound on/off and its levels, the key mode;
 *   machine    model, ROM module, peripherals -- the machine is rebuilt and
 *              cold-started at once (FujiNet stays up, the link reconnects);
 *   session    the FujiNet choices decide what the session starts, so they
 *              apply when the dialog closes, by restarting it (sessionDirty).
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <QDialog>
#include <QTimer>
#include <vector>

#include "pmd85session.h"

class MainWindow;
class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QSlider;
class QVBoxLayout;
class QWidget;

class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    SettingsDialog(MainWindow *main, pmd85session *session);

    bool sessionDirty() const { return m_sessionDirty; }

private:
    QWidget *machinePage();
    QWidget *videoPage();
    QWidget *audioPage();
    QWidget *inputPage();
    QWidget *fujinetPage();
    void refreshModule();
    void fillPads();
    void padShowPlays();
    void refreshWebUi();

    QCheckBox *check(QFormLayout *form, const QString &title, const QString &note,
                     bool on);
    /* info: the whole hint behind an (i) after the note, empty for none */
    QComboBox *combo(QFormLayout *form, const QString &title, const QString &note,
                     const QStringList &items, int selected, const QString &info = QString());
    QSlider *level(QFormLayout *form, const QString &title, int value);

    MainWindow *m_main;
    pmd85session *m_session;
    bool m_sessionDirty = false;

    QComboBox *m_model = nullptr;
    QComboBox *m_module = nullptr;
    QLabel *m_moduleFile = nullptr;
    QComboBox *m_signal = nullptr;
    QComboBox *m_monitor = nullptr;
    QSlider *m_beeper = nullptr, *m_mif85 = nullptr;
    QLineEdit *m_addr = nullptr;
    QComboBox *m_padList = nullptr;    /* the gamepads, "Name (joystick 1)" */
    QComboBox *m_padPlays = nullptr;   /* what the chosen one drives */
    QLabel *m_webState = nullptr;      /* where the Web UI is, or why not */
    unsigned m_padGen = 0;
    QTimer m_padTimer;
};
