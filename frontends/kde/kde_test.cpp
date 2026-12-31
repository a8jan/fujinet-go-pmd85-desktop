/*
 * The KDE frontend on the offscreen platform against a running session
 * (no FujiNet, a scratch settings folder):
 *   - the Controllers art paints, both scenes, every model;
 *   - the mouse on a K20: fire, a stick dragged with the left button while
 *     the right one fires, and letting go;
 *   - the window keyboard: a cap held by the mouse shows in the matrix;
 *   - a host key by position reaches the PMD's matrix;
 *   - the Alt hotkeys: Alt+T the Tape window, Alt+F9 the Controllers window
 *     (and again to hide it), and neither reaches the PMD;
 *   - the Preferences dialog and the Tape window build and close.
 * Exits 77 (skipped) when the machine cannot start.
 *
 * Copyright (C) 2026 FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QImage>
#include <QKeyEvent>
#include <QPainter>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>

#include <cstring>

#include "MainWindow.h"
#include "SettingsDialog.h"
#include "TapeWindow.h"
#include "controllers/ArtPainter.h"
#include "controllers/ControllersWindow.h"
#include "pmd85session.h"

static pmd85session *g_s;

static QWidget *topLevel(const QString &titleStart)
{
    for (QWidget *w : QApplication::topLevelWidgets())
        if (w->isVisible() && w->windowTitle().startsWith(titleStart))
            return w;
    return nullptr;
}

/* the window's scenes, by their fixed size: the joysticks are the first */
static QList<QWidget *> scenes(QWidget *ctl)
{
    QList<QWidget *> out;
    for (QWidget *w : ctl->findChildren<QWidget *>())
        if (w->minimumSize() == w->maximumSize() && w->minimumWidth() > 200 &&
            QByteArray(w->metaObject()->className()) == "QWidget")
            out << w;
    return out;
}

/* PMD85_KDE_GRAB=<dir>: each window as a PNG there, for a look at the
 * layout without a desktop */
static void grab(QWidget *w, const char *name)
{
    const QString dir = qEnvironmentVariable("PMD85_KDE_GRAB");
    if (dir.isEmpty() || !w)
        return;
    QTest::qWait(300);
    w->grab().save(dir + QLatin1Char('/') + QLatin1String(name) + QStringLiteral(".png"));
}

static int capIndex(const char *label)
{
    const int model = pmd85session_model(g_s);
    for (int i = 0; i < pmd85_keycap_count(model); i++) {
        const char *l = nullptr, *sh = nullptr;
        pmd85_keycap_info(model, i, &l, &sh);
        if (l && !strcmp(l, label)) return i;
    }
    return -1;
}

static bool capHeld(int cap)
{
    pmd85_controls_state st;
    pmd85session_controls_state(g_s, &st);
    return cap >= 0 && (st.keys[cap] & 1);
}

class KdeTest : public QObject {
    Q_OBJECT
private slots:
    void artPaints();
    void joystickMouse();
    void keyboardMouse();
    void hostKey();
    void hotkeys();
    void dialogs();

private:
    MainWindow *main = nullptr;

private slots:
    void initTestCase()
    {
        main = new MainWindow(g_s);
        main->show();
        QVERIFY(QTest::qWaitForWindowExposed(main));
    }
    void cleanupTestCase() { delete main; }
};

void KdeTest::artPaints()
{
    static pmd85_art art[PMD85_ART_MAX];
    pmd85_controls_state st;
    pmd85_controls_view view{};
    pmd85session_controls_state(g_s, &st);
    for (int scene : { PMD85_SCENE_JOYSTICKS, PMD85_SCENE_KEYBOARD })
        for (int model = 0; pmd85session_model_name(model); model++) {
            float w, h;
            st.model = model;
            pmd85_controls_size(scene, model, &w, &h);
            const int n = pmd85_controls_art(scene, &st, &view, art, PMD85_ART_MAX);
            QVERIFY(n > 20);
            QImage img((int)(w * PMD85_ART_SCALE) + 1, (int)(h * PMD85_ART_SCALE) + 1,
                       QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::transparent);
            QPainter p(&img);
            p.scale(PMD85_ART_SCALE, PMD85_ART_SCALE);
            pmdPaintArt(p, art, n, Qt::black);
            p.end();
            int painted = 0;
            for (int y = 0; y < img.height(); y += 2)
                for (int x = 0; x < img.width(); x += 2)
                    painted += qAlpha(img.pixel(x, y)) != 0;
            /* the K20s and the keyboard case cover a good part of their extent */
            QVERIFY2(painted > img.width() * img.height() / 4 / 5,
                     qPrintable(QStringLiteral("scene %1 model %2: %3 px").arg(scene).arg(model).arg(painted)));
        }
}

void KdeTest::joystickMouse()
{
    pmdControllersToggle(main, g_s);
    QWidget *ctl = topLevel(QStringLiteral("Controllers"));
    QVERIFY(ctl);
    const QList<QWidget *> sc = scenes(ctl);
    QVERIFY(sc.size() >= 1);
    QWidget *joys = sc[0];
    QVERIFY(QTest::qWaitForWindowActive(ctl));
    QTest::qWait(200);
    QVERIFY((pmd85session_joysticks(g_s) & 1) != 0);

    /* the fire button on K20 1 (controls_test's spot) */
    const QPoint fire((int)(31 * PMD85_ART_SCALE), (int)(13 * PMD85_ART_SCALE));
    QTest::mousePress(joys, Qt::LeftButton, {}, fire);
    QVERIFY(pmd85session_joystick_held(g_s, 0) & PMD85SESSION_JOY_FIRE);
    QTest::mouseRelease(joys, Qt::LeftButton, {}, fire);
    QVERIFY(!(pmd85session_joystick_held(g_s, 0) & PMD85SESSION_JOY_FIRE));

    /* the dome: find it, drag up with the left button, fire with the right */
    pmd85_hit h{};
    bool found = false;
    for (float x = 0; x < 80 && !found; x += 1)
        for (float y = 0; y < 130 && !found; y += 1)
            found = pmd85_controls_hit(PMD85_SCENE_JOYSTICKS, pmd85session_model(g_s), x, y, &h) ==
                        PMD85_HIT_STICK && h.port == 0;
    QVERIFY(found);
    const QPoint up((int)(h.cx * PMD85_ART_SCALE), (int)((h.cy - h.r * 0.8f) * PMD85_ART_SCALE));
    QTest::mousePress(joys, Qt::LeftButton, {}, up);
    QCOMPARE(pmd85session_joystick_held(g_s, 0) & 0x0F, (unsigned)PMD85SESSION_JOY_UP);
    QTest::mousePress(joys, Qt::RightButton, Qt::NoModifier, up);
    QCOMPARE(pmd85session_joystick_held(g_s, 0),
             (unsigned)(PMD85SESSION_JOY_UP | PMD85SESSION_JOY_FIRE));
    grab(ctl, "controllers");
    QTest::mouseRelease(joys, Qt::RightButton, {}, up);
    QCOMPARE(pmd85session_joystick_held(g_s, 0), (unsigned)PMD85SESSION_JOY_UP);
    QTest::mouseRelease(joys, Qt::LeftButton, {}, up);
    QCOMPARE(pmd85session_joystick_held(g_s, 0), 0u);
    pmdControllersToggle(main, g_s);   /* hidden again */
    QVERIFY(!topLevel(QStringLiteral("Controllers")));
}

void KdeTest::keyboardMouse()
{
    pmd85session_set_int(g_s, "controllers_keyboard", 1);
    pmdControllersToggle(main, g_s);
    QWidget *ctl = topLevel(QStringLiteral("Controllers"));
    QVERIFY(ctl);
    const QList<QWidget *> sc = scenes(ctl);
    QWidget *kbd = nullptr;
    for (QWidget *w : sc)
        if (w->isVisible() && w != sc[0]) kbd = w;
    if (!kbd) {
        /* the check was off when the window was made: turn it on */
        for (QCheckBox *c : ctl->findChildren<QCheckBox *>())
            if (c->text() == QStringLiteral("Keyboard")) c->setChecked(true);
        for (QWidget *w : sc)
            if (w->isVisible() && w != sc[0]) kbd = w;
    }
    QVERIFY(kbd);
    /* settled: losing the focus lets go of what the mouse holds */
    QVERIFY(QTest::qWaitForWindowActive(ctl));
    QTest::qWait(200);
    /* the window grows to take the keyboard in (a layout pass later) */
    QTRY_VERIFY(ctl->rect().contains(kbd->geometry()));
    const int cap = capIndex("Q");
    QVERIFY(cap >= 0);
    /* the cap's centre, found through the core's hits */
    float w, hgt;
    pmd85_controls_size(PMD85_SCENE_KEYBOARD, pmd85session_model(g_s), &w, &hgt);
    QPoint at;
    for (float x = 0; x < w && at.isNull(); x += 1)
        for (float y = 0; y < hgt && at.isNull(); y += 1) {
            pmd85_hit h;
            if (pmd85_controls_hit(PMD85_SCENE_KEYBOARD, pmd85session_model(g_s), x, y, &h) ==
                    PMD85_HIT_KEY && h.key == cap)
                at = QPoint((int)((x + 3) * PMD85_ART_SCALE), (int)((y + 3) * PMD85_ART_SCALE));
        }
    QVERIFY(!at.isNull());
    QTest::mousePress(kbd, Qt::LeftButton, {}, at);
    QTRY_VERIFY_WITH_TIMEOUT(capHeld(cap), 2000);
    grab(ctl, "controllers-keyboard");
    QTest::mouseRelease(kbd, Qt::LeftButton, {}, at);
    QTRY_VERIFY_WITH_TIMEOUT(!capHeld(cap), 2000);
    pmdControllersToggle(main, g_s);
}

/* KEY_A is evdev 30: Qt reports it plus 8 */
static void sendKey(QWidget *to, int key, quint32 evdev, const QString &text, bool down,
                    Qt::KeyboardModifiers mods = Qt::NoModifier)
{
    QKeyEvent e(down ? QEvent::KeyPress : QEvent::KeyRelease, key, mods, evdev + 8, 0, 0, text);
    QApplication::sendEvent(to, &e);
}

void KdeTest::hostKey()
{
    QWidget *display = main->centralWidget();
    QVERIFY(display);
    const int cap = capIndex("A");
    QVERIFY(cap >= 0);
    sendKey(display, Qt::Key_A, 30, QStringLiteral("a"), true);
    QTRY_VERIFY_WITH_TIMEOUT(capHeld(cap), 2000);
    sendKey(display, Qt::Key_A, 30, QStringLiteral("a"), false);
    QTRY_VERIFY_WITH_TIMEOUT(!capHeld(cap), 2000);
}

void KdeTest::hotkeys()
{
    QWidget *display = main->centralWidget();
    const int capT = capIndex("T");
    /* Alt+T: the Tape window, and T never reaches the PMD */
    sendKey(display, Qt::Key_T, 20, QStringLiteral("t"), true, Qt::AltModifier);
    QVERIFY(topLevel(QStringLiteral("Tape")));
    QTest::qWait(100);
    QVERIFY(!capHeld(capT));
    sendKey(display, Qt::Key_T, 20, QStringLiteral("t"), false, Qt::AltModifier);
    topLevel(QStringLiteral("Tape"))->close();
    QTRY_VERIFY(!topLevel(QStringLiteral("Tape")));

    /* Alt+F9 toggles the Controllers window */
    sendKey(display, Qt::Key_F9, 75, QString(), true, Qt::AltModifier);
    sendKey(display, Qt::Key_F9, 75, QString(), false, Qt::AltModifier);
    QVERIFY(topLevel(QStringLiteral("Controllers")));
    QWidget *ctl = topLevel(QStringLiteral("Controllers"));
    /* from the Controllers window itself, as on GNOME */
    sendKey(ctl, Qt::Key_F9, 75, QString(), true, Qt::AltModifier);
    sendKey(ctl, Qt::Key_F9, 75, QString(), false, Qt::AltModifier);
    QVERIFY(!topLevel(QStringLiteral("Controllers")));
}

void KdeTest::dialogs()
{
    {
        SettingsDialog dlg(main, g_s);
        dlg.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dlg));
        grab(&dlg, "preferences");
        if (auto *tabs = dlg.findChild<QTabWidget *>()) {
            const char *const names[] = { "prefs-video", "prefs-audio", "prefs-input", "prefs-fujinet" };
            for (int i = 1; i < tabs->count() && i <= 4; i++) {
                tabs->setCurrentIndex(i);
                grab(&dlg, names[i - 1]);
            }
        }
        dlg.reject();
        QVERIFY(!dlg.sessionDirty());
    }
    TapeWindow::show(main, g_s);
    QWidget *tape = topLevel(QStringLiteral("Tape"));
    QVERIFY(tape);
    QVERIFY(tape->windowTitle().contains(QStringLiteral("No tape")));
    grab(tape, "tape");
    grab(main, "main");
    tape->close();
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QTemporaryDir dir;
    if (!dir.isValid())
        return 1;
    const QByteArray cfg = (dir.path() + QStringLiteral("/config")).toUtf8();
    const QByteArray data = (dir.path() + QStringLiteral("/data")).toUtf8();
    QDir().mkpath(QString::fromUtf8(cfg));
    QDir().mkpath(QString::fromUtf8(data));
    pmd85session_paths paths{};
    paths.config_dir = cfg.constData();
    paths.data_dir = data.constData();
    paths.fujinet_lib = "";   /* no FujiNet */
    g_s = pmd85session_new(&paths);
    if (!g_s)
        return 1;
    pmd85session_set_int(g_s, "enable_audio", 0);
    pmd85session_set_int(g_s, "enable_gamepad", 0);
    pmd85session_set_int(g_s, "joystick", 1);   /* the 4004/482 (off on a fresh install) */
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
    KdeTest t;
    const int rc = QTest::qExec(&t, argc, argv);
    pmd85session_free(g_s);
    return rc;
}

#include "kde_test.moc"
