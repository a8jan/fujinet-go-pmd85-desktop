/*
 * FujiNetWindows -- see FujiNetWindows.h.
 *
 * The log is appended to as FujiNet writes (the Atari 800 app's scheme, as
 * the GNOME app's fujilog.c): the view is never rebuilt, so the reader's
 * scroll position and selection stay where they are, and only a reader
 * already at the bottom follows new text. A restart of FujiNet (a new log)
 * clears the view.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "FujiNetWindows.h"

#include <QDesktopServices>
#include <QFontDatabase>
#include <QPlainTextEdit>
#include <QPointer>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextCursor>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

void pmdFujinetConfigShow(pmd85session *session)
{
    QDesktopServices::openUrl(QUrl(QString::fromUtf8(pmd85session_fujinet_webui_url(session))));
}

/* a long session keeps the last LOG_KEEP characters, whole lines */
static const int LOG_KEEP = 256 * 1024;

void pmdFujinetLogShow(QWidget *parent, pmd85session *session)
{
    static QPointer<QWidget> win;
    if (win) {
        win->show();
        win->raise();
        win->activateWindow();
        return;
    }
    win = new QWidget(parent, Qt::Window);
    win->setAttribute(Qt::WA_DeleteOnClose);
    win->setWindowTitle(QStringLiteral("FujiNet Console Log"));
    win->resize(820, 560);

    auto *view = new QPlainTextEdit(win);
    view->setReadOnly(true);
    view->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    view->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    view->setPlainText(QStringLiteral("(no FujiNet output yet)"));

    auto *layout = new QVBoxLayout(win);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(view);

    struct State {
        pmd85_log_cursor cursor{};
        bool placeholder = true;
    };
    auto *st = new State;
    QObject::connect(view, &QObject::destroyed, [st] { delete st; });

    auto *timer = new QTimer(view);
    auto refresh = [view, session, st]() {
        static char buf[64 * 1024];
        QScrollBar *bar = view->verticalScrollBar();
        for (int rounds = 0; rounds < 16; rounds++) {
            int reset = 0;
            const int n = pmd85session_fujinet_read_log(session, &st->cursor, buf, sizeof buf, &reset);
            if (n <= 0 && !reset)
                break;
            /* follow the tail only while the reader is at the bottom */
            bool follow = bar->value() >= bar->maximum() - 2;
            if (reset || st->placeholder) {
                view->clear();
                st->placeholder = false;
                follow = true;
            }
            const int keep = bar->value();
            QTextCursor c(view->document());
            c.movePosition(QTextCursor::End);
            c.insertText(QString::fromUtf8(buf, n));
            if (view->document()->characterCount() > LOG_KEEP) {
                QTextCursor cut(view->document());
                cut.setPosition(view->document()->characterCount() - LOG_KEEP * 3 / 4);
                cut.movePosition(QTextCursor::EndOfBlock);
                cut.movePosition(QTextCursor::Start, QTextCursor::KeepAnchor);
                cut.removeSelectedText();
                cut.deleteChar();   /* the line end */
            }
            bar->setValue(follow ? bar->maximum() : keep);
            if (n < (int)sizeof buf - 1)
                break;
        }
    };
    /* 10 Hz while the window is open: reads with nothing new are only an
     * offset check */
    QObject::connect(timer, &QTimer::timeout, view, refresh);
    timer->start(100);
    refresh();
    win->show();
}
