/*
 * FujiNet Go PMD 85 -- KDE/Qt frontend entry point.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QApplication>
#include <QIcon>
#include <QProxyStyle>
#include <QSocketNotifier>

#include <cstdio>

#include "MainWindow.h"
#include "pmd85session.h"

#ifdef Q_OS_UNIX
#include <csignal>
#include <sys/socket.h>
#include <unistd.h>
#endif

/* Alt is the app's hotkey modifier (Alt+F, Alt+F5...), pressed and released
 * all the time: the menu bar must not take the focus on a lone Alt, as it
 * does with some styles, or the next keys go to the menu instead of the PMD. */
class NoAltMenuStyle : public QProxyStyle {
public:
    int styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget,
                  QStyleHintReturn *ret) const override
    {
        if (hint == QStyle::SH_MenuBar_AltKeyNavigation)
            return 0;
        return QProxyStyle::styleHint(hint, option, widget, ret);
    }
};

#ifdef Q_OS_UNIX
/* SIGTERM (a logout, a service manager) and SIGINT (Ctrl+C in the terminal)
 * quit the way closing the window does, so the session stops the machine and
 * FujiNet and saves the settings instead of dying mid-write. The handler
 * only writes a byte; the event loop does the rest. */
static int g_sigfd[2] = { -1, -1 };

static void onSignal(int)
{
    const char b = 1;
    if (write(g_sigfd[0], &b, 1) < 0) { /* nothing to be done */ }
}

static void quitOnSignals(QApplication &app)
{
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, g_sigfd) != 0)
        return;
    auto *n = new QSocketNotifier(g_sigfd[1], QSocketNotifier::Read, &app);
    QObject::connect(n, &QSocketNotifier::activated, &app, [] {
        char b;
        if (read(g_sigfd[1], &b, 1) < 0) { /* drained */ }
        QApplication::quit();
    });
    struct sigaction sa = {};
    sa.sa_handler = onSignal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    sigaction(SIGTERM, &sa, nullptr);
    sigaction(SIGINT, &sa, nullptr);
}
#endif

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    app.setStyle(new NoAltMenuStyle);
    app.setApplicationName(QStringLiteral("FujiNet Go PMD 85"));
    app.setDesktopFileName(QStringLiteral(PMD85_APP_ID));
    /* the installed icon by the desktop-entry id, else the in-tree art */
    app.setWindowIcon(QIcon::fromTheme(QStringLiteral(PMD85_APP_ID),
                                       QIcon(QStringLiteral(PMD85_ICON_FILE))));
#ifdef Q_OS_UNIX
    quitOnSignals(app);
#endif

    pmd85session *session = pmd85session_new(nullptr);
    if (!session) {
        fprintf(stderr, "fatal: could not create the session\n");
        return 1;
    }
    pmd85session_start_opts opts;
    pmd85session_default_opts(session, &opts);
    if (pmd85session_start(session, &opts) != 0)
        fprintf(stderr, "session start: %s\n", pmd85session_last_error(session));

    int rc;
    {
        /* the windows go before the session does */
        MainWindow win(session);
        win.show();
        rc = app.exec();
    }
    pmd85session_free(session);
    return rc;
}
