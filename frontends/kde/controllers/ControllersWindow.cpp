/*
 * The Controllers window -- the PMD 85's controls as a player sees them:
 * the two Irisa K20 joysticks (the 4004/482's, GPIO A and B) and, below
 * them when the Keyboard check is on, the PMD 85's keyboard in its case.
 * Both are the core's pictures (pmd85controls.h): a display list painted
 * here with QPainter (ArtPainter), hit-tested by the core, so every frontend
 * shows the same thing.
 *
 * Mouse: a press on a K20's dome tilts the stick towards the pointer (eight
 * ways) and a drag follows it; the fire button answers on the front of the
 * case round it; the right button anywhere on a K20 fires. Each button holds
 * its own part, so the right button fires while the left one keeps the
 * stick over. A press on a key holds it; Shift and STOP latch for the next
 * key (the core does that: a mouse holds one key at a time); RST with Shift
 * is the machine's RESET, and lets go of a latched Shift when it comes up.
 * Losing the focus or hiding lets go of whatever the mouse holds.
 *
 * What the machine sees -- the joysticks from every source, the keyboard
 * matrix, the LEDs -- is polled every frame and painted, so the window is a
 * gamepad and keyboard tester as well.
 *
 * Under each K20, the gamepad that drives it (Automatic, or a pad put on
 * it: the same assignment as Preferences > Input).
 *
 * MAP MODE: Map arms it -- a click on a direction of a stick or on a fire
 * button picks the target, then the next key or gamepad button is bound to
 * it (the hint line names what it took that from). Escape backs out a step,
 * Clear takes the picked target's key and button away, Defaults puts every
 * binding back.
 *
 * Keys typed here go through the main window (MainWindow::key), so the PMD,
 * the Alt shortcuts and Alt+F9 (which hides this again) behave the same
 * whichever window has the focus -- except in Map mode, where the next key is
 * the binding.
 *
 * FIXED SIZE: the window changes size only with the Keyboard check and the
 * model. SINGLETON, hidden rather than destroyed; its timer runs only while
 * it is on screen.
 *
 * As the GNOME app's controllers_window.c, after
 * fujinet-go-atari800-desktop's Controllers window (Thomas Cherryhomes): its
 * shell, Map mode and pad pickers.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "ControllersWindow.h"

#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QResizeEvent>
#include <QTimer>
#include <QVBoxLayout>
#include <cmath>
#include <cstring>

#include "ArtPainter.h"
#include "KeyForward.h"
#include "MainWindow.h"

static const double SCALE = PMD85_ART_SCALE;
static const int MAX_PADS = 8;

class ControllersWindow;

/* ---- a scene: the joysticks or the keyboard ------------------------------------- */

class SceneWidget : public QWidget {
public:
    SceneWidget(ControllersWindow *w, int scene);
    void fit(int model);

protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void leaveEvent(QEvent *e) override;

private:
    ControllersWindow *m_win;
    int m_scene;
};

/* ---- the window ------------------------------------------------------------------- */

class ControllersWindow : public QWidget {
public:
    ControllersWindow(MainWindow *main, pmd85session *session);

    /* what the scenes paint */
    pmd85_controls_state st{};
    pmd85_controls_view view{};    /* the joysticks' (hover, Map mode) */
    pmd85_controls_view kview{};   /* the keyboard's (hover) */

    void joysPress(int which, QPointF p);
    void joysDrag(QPointF p);
    void joysRelease(int which);
    void kbdPress(QPointF p);
    void kbdRelease();
    void hover(int scene, QPointF p, bool inside);
    void letGo();

protected:
    bool event(QEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override { key(e, true); }
    void keyReleaseEvent(QKeyEvent *e) override { key(e, false); }
    void showEvent(QShowEvent *e) override;
    void hideEvent(QHideEvent *e) override;
    void closeEvent(QCloseEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;
    int m_sizeRetries = 0;
    QSize m_sizeWanted;

private:
    void key(QKeyEvent *e, bool down);
    void tick();
    void syncPads();
    void padChosen(int port, int index);
    void updateHint();
    void mapSet(int state, int target);
    void bound(const QString &what, const char *stolen);
    void say(const QString &msg);
    void ptrApply(int port);
    void fireApply(int port);

    MainWindow *m_main;
    pmd85session *m_session;
    SceneWidget *m_joys, *m_kbd;
    QComboBox *m_padPopup[PMD85_JOYSTICKS];
    QLabel *m_padNote[PMD85_JOYSTICKS];
    QCheckBox *m_keyboardCheck, *m_bindingsCheck;
    QPushButton *m_mapButton, *m_clearButton;
    QLabel *m_hint;
    QTimer m_timer, m_sayTimer;

    pmd85_controls_state m_drawnSt[2]{};
    pmd85_controls_view m_drawnView[2]{};
    bool m_dirty[2] = { true, true };

    /* what the mouse holds */
    unsigned m_ptr[PMD85_JOYSTICKS] = {};  /* the bits it holds on each joystick */
    int m_dragPort = -1;                   /* a stick the primary button drags */
    double m_dragCx = 0, m_dragCy = 0, m_dragR = 0;
    int m_firePort[2] = { -1, -1 };        /* the K20 each button fires */
    int m_keyHeld = -1;                    /* the cap the mouse holds */

    unsigned m_swallow = 0;                /* the key Map took (scan code + 1) */
    unsigned m_padGen = 0;
    int m_npadsListed = -1;      /* -1: the first sync fills the pickers */
    QStringList m_padNames;
};

static QPointer<ControllersWindow> g_ctl;

/* ---- SceneWidget ------------------------------------------------------------------ */

SceneWidget::SceneWidget(ControllersWindow *w, int scene) : QWidget(w), m_win(w), m_scene(scene)
{
    setMouseTracking(true);
    setFocusPolicy(Qt::NoFocus);
}

void SceneWidget::fit(int model)
{
    float w = 0, h = 0;
    pmd85_controls_size(m_scene, model, &w, &h);
    setFixedSize((int)std::ceil(w * SCALE), (int)std::ceil(h * SCALE));
}

void SceneWidget::paintEvent(QPaintEvent *)
{
    static pmd85_art art[PMD85_ART_MAX];
    const int n = pmd85_controls_art(m_scene, &m_win->st,
                                     m_scene == PMD85_SCENE_KEYBOARD ? &m_win->kview : &m_win->view,
                                     art, PMD85_ART_MAX);
    QPainter p(this);
    p.scale(SCALE, SCALE);
    pmdPaintArt(p, art, n, palette().color(QPalette::WindowText));
}

void SceneWidget::mousePressEvent(QMouseEvent *e)
{
    if (m_scene == PMD85_SCENE_KEYBOARD) {
        if (e->button() == Qt::LeftButton || e->button() == Qt::RightButton)
            m_win->kbdPress(e->position());
        return;
    }
    if (e->button() == Qt::LeftButton)
        m_win->joysPress(0, e->position());
    else if (e->button() == Qt::RightButton)
        m_win->joysPress(1, e->position());
}

void SceneWidget::mouseReleaseEvent(QMouseEvent *e)
{
    if (m_scene == PMD85_SCENE_KEYBOARD) {
        if (!(e->buttons() & (Qt::LeftButton | Qt::RightButton)))
            m_win->kbdRelease();
        return;
    }
    if (e->button() == Qt::LeftButton)
        m_win->joysRelease(0);
    else if (e->button() == Qt::RightButton)
        m_win->joysRelease(1);
}

void SceneWidget::mouseMoveEvent(QMouseEvent *e)
{
    m_win->hover(m_scene, e->position(), true);
    if (m_scene == PMD85_SCENE_JOYSTICKS && (e->buttons() & Qt::LeftButton))
        m_win->joysDrag(e->position());
}

void SceneWidget::leaveEvent(QEvent *)
{
    m_win->hover(m_scene, QPointF(), false);
}

/* ---- the mouse ---------------------------------------------------------------------- */

void ControllersWindow::hover(int scene, QPointF p, bool inside)
{
    pmd85_hit *h = scene == PMD85_SCENE_KEYBOARD ? &kview.hover : &view.hover;
    if (!inside) {
        memset(h, 0, sizeof *h);
        return;
    }
    pmd85_controls_hit(scene, st.model, (float)(p.x() / SCALE), (float)(p.y() / SCALE), h);
}

void ControllersWindow::ptrApply(int port)
{
    pmd85session_set_joystick(m_session, port, m_ptr[port]);
}

/* Fire is held while either button holds it on that K20. */
void ControllersWindow::fireApply(int port)
{
    const unsigned f = (m_firePort[0] == port || m_firePort[1] == port) ? PMD85SESSION_JOY_FIRE : 0;
    m_ptr[port] = (m_ptr[port] & ~(unsigned)PMD85SESSION_JOY_FIRE) | f;
    ptrApply(port);
}

void ControllersWindow::letGo()
{
    for (int p = 0; p < PMD85_JOYSTICKS; p++)
        if (m_ptr[p]) {
            m_ptr[p] = 0;
            ptrApply(p);
        }
    m_dragPort = -1;
    m_firePort[0] = m_firePort[1] = -1;
    if (m_keyHeld >= 0) {
        pmd85session_keyboard_press(m_session, m_keyHeld, 0);
        m_keyHeld = -1;
    }
    pmd85session_keyboard_release(m_session);
}

/* which: 0 the primary button, 1 the secondary. */
void ControllersWindow::joysPress(int which, QPointF pt)
{
    const float x = (float)(pt.x() / SCALE), y = (float)(pt.y() / SCALE);
    pmd85_hit h;
    pmd85_controls_hit(PMD85_SCENE_JOYSTICKS, st.model, x, y, &h);
    if (h.kind == PMD85_HIT_NONE || !((st.joysticks >> h.port) & 1))
        return;
    if (view.map) {
        int t = -1;
        if (h.kind == PMD85_HIT_STICK)
            t = pmd85_stick_target(h.port, x - h.cx, y - h.cy, h.r);
        else if (h.kind == PMD85_HIT_FIRE)
            t = PMD85_TARGET_JOY(h.port, PMD85_ACT_FIRE);
        if (t >= 0)
            mapSet(2, t);
        return;
    }
    if (which == 1 || h.kind == PMD85_HIT_FIRE) {
        if (m_firePort[which] < 0) {
            m_firePort[which] = h.port;
            fireApply(h.port);
        }
    } else if (h.kind == PMD85_HIT_STICK && m_dragPort < 0) {
        m_dragPort = h.port;
        m_dragCx = h.cx;
        m_dragCy = h.cy;
        m_dragR = h.r;
        m_ptr[h.port] = (m_ptr[h.port] & PMD85SESSION_JOY_FIRE) |
                        pmd85_stick_from_vector(x - h.cx, y - h.cy, h.r);
        ptrApply(h.port);
    }
}

void ControllersWindow::joysDrag(QPointF pt)
{
    if (m_dragPort < 0)
        return;
    m_ptr[m_dragPort] = (m_ptr[m_dragPort] & PMD85SESSION_JOY_FIRE) |
        pmd85_stick_from_vector((float)(pt.x() / SCALE - m_dragCx), (float)(pt.y() / SCALE - m_dragCy),
                                (float)m_dragR);
    ptrApply(m_dragPort);
}

void ControllersWindow::joysRelease(int which)
{
    if (which == 0 && m_dragPort >= 0) {
        m_ptr[m_dragPort] &= PMD85SESSION_JOY_FIRE;
        ptrApply(m_dragPort);
        m_dragPort = -1;
    }
    if (m_firePort[which] >= 0) {
        const int p = m_firePort[which];
        m_firePort[which] = -1;
        fireApply(p);
    }
}

void ControllersWindow::kbdPress(QPointF pt)
{
    pmd85_hit h;
    pmd85_controls_hit(PMD85_SCENE_KEYBOARD, st.model, (float)(pt.x() / SCALE),
                       (float)(pt.y() / SCALE), &h);
    if (view.map || m_keyHeld >= 0 || (h.kind != PMD85_HIT_KEY && h.kind != PMD85_HIT_RESET))
        return;
    m_keyHeld = h.key;
    if (pmd85session_keyboard_press(m_session, h.key, 1))   /* Shift + RST */
        m_main->reset();
}

void ControllersWindow::kbdRelease()
{
    if (m_keyHeld >= 0) {
        pmd85session_keyboard_press(m_session, m_keyHeld, 0);
        m_keyHeld = -1;
    }
}

/* ---- Map mode -------------------------------------------------------------------- */

void ControllersWindow::updateHint()
{
    if (m_sayTimer.isActive())
        return;
    if (view.map == 0)
        m_hint->setText(QStringLiteral("Drag a stick, click fire or a key; Shift, then RST resets. "
                                       "Right click on a joystick fires."));
    else if (view.map == 1)
        m_hint->setText(QStringLiteral("Map: click a direction of a stick, or a fire button."));
    else
        m_hint->setText(QStringLiteral("%1: press a key or a gamepad button (Esc goes back)")
                            .arg(QString::fromUtf8(pmd85_target_name(view.map_target))));
}

void ControllersWindow::say(const QString &msg)
{
    m_hint->setText(msg);
    m_sayTimer.start(3000);
}

void ControllersWindow::mapSet(int state, int target)
{
    if (state == 2) {
        view.map_target = target;
        pmd85session_gamepad_capture_begin(m_session);
    } else {
        pmd85session_gamepad_capture_cancel(m_session);
    }
    view.map = state;
    {
        const QSignalBlocker b(m_mapButton);
        m_mapButton->setChecked(state != 0);
    }
    m_clearButton->setEnabled(state == 2);
    m_sayTimer.stop();   /* a pending message gives way */
    updateHint();
    m_dirty[0] = true;
}

void ControllersWindow::bound(const QString &what, const char *stolen)
{
    const QString target = QString::fromUtf8(pmd85_target_name(view.map_target));
    mapSet(1, -1);   /* armed again for the next one */
    if (stolen && stolen[0])
        say(QStringLiteral("%1 \u2192 %2 (taken from %3)").arg(what, target, QString::fromUtf8(stolen)));
    else
        say(QStringLiteral("%1 \u2192 %2").arg(what, target));
}

/* ---- keys ---------------------------------------------------------------------------- */

bool ControllersWindow::event(QEvent *e)
{
    if (pmdClaimShortcut(e))
        return true;
    if (e->type() == QEvent::WindowDeactivate) {
        letGo();
        pmd85session_release_all(m_session);
    }
    return QWidget::event(e);
}

void ControllersWindow::key(QKeyEvent *e, bool down)
{
    const unsigned code = e->nativeScanCode() ? e->nativeScanCode() + 1u : (unsigned)e->key() | 0x80000000u;
    if (m_swallow && code == m_swallow) {
        if (!down && !e->isAutoRepeat())
            m_swallow = 0;
        e->accept();
        return;
    }
    if (view.map && down && !e->isAutoRepeat()) {
        if (e->key() == Qt::Key_Escape) {
            mapSet(view.map == 2 ? 1 : 0, -1);
            m_swallow = code;
            e->accept();
            return;
        }
        if (view.map == 2) {
            const uint32_t usage = pmdKeyUsage(e);
            m_swallow = code;
            e->accept();
            if (!usage) {
                say(QStringLiteral("That key can't be bound: pick another"));
                return;
            }
            if (!pmd85session_key_bindable(usage)) {
                say(QStringLiteral("Alt and Super stay the shortcuts' keys: pick another"));
                return;
            }
            char stolen[128], name[32];
            pmd85session_binding_set_key(m_session, view.map_target, usage, stolen, sizeof stolen);
            pmd85session_key_name(usage, name, sizeof name);
            bound(QString::fromUtf8(name), stolen);
            return;
        }
    }
    pmdRouteKey(e, down);
}

/* ---- the gamepads under the K20s ------------------------------------------------------- */

/* The pickers from the session's pads. A picker's list is rebuilt only when
 * the pads themselves changed: a pick changes the selections only (as on
 * GNOME, where a new list under an open popup can wedge the toolkit). */
void ControllersWindow::syncPads()
{
    const int n = qMin(pmd85session_gamepad_count(m_session), MAX_PADS);
    QStringList names;
    for (int i = 0; i < n; i++) {
        char name[96];
        pmd85session_gamepad_name(m_session, i, name, sizeof name);
        names << QString::fromUtf8(name);
    }
    const bool relist = n != m_npadsListed || names != m_padNames;
    for (int p = 0; p < PMD85_JOYSTICKS; p++) {
        QComboBox *c = m_padPopup[p];
        const QSignalBlocker b(c);
        int selected = 0;
        QString note;
        if (relist) {
            c->clear();
            c->addItem(QStringLiteral("Automatic"));
            c->addItems(names);
        }
        for (int i = 0; i < n; i++) {
            if (pmd85session_gamepad_assignment(m_session, i) == p)
                selected = i + 1;
            if (pmd85session_gamepad_effective_port(m_session, i) == p && note.isEmpty())
                note = QStringLiteral("Driven by %1").arg(names[i]);
        }
        if (c->currentIndex() != selected) c->setCurrentIndex(selected);
        m_padNote[p]->setText(!note.isEmpty() ? note
                              : n ? QStringLiteral("No gamepad on it") : QStringLiteral("No gamepad connected"));
    }
    m_npadsListed = n;
    m_padNames = names;
    m_padGen = pmd85session_gamepad_generation(m_session);
}

void ControllersWindow::padChosen(int port, int sel)
{
    if (sel == 0) {
        /* Automatic: the pads put on this joystick go back to automatic */
        for (int i = 0; i < m_npadsListed; i++)
            if (pmd85session_gamepad_assignment(m_session, i) == port)
                pmd85session_gamepad_assign(m_session, i, -1);
    } else if (sel - 1 < m_npadsListed) {
        pmd85session_gamepad_assign(m_session, sel - 1, port);
    }
    /* the other picker follows once this one's popup is done with the pick */
    QTimer::singleShot(0, this, [this] { syncPads(); });
}

/* ---- the frame timer ------------------------------------------------------------------- */

static bool joysChanged(const pmd85_controls_state &a, const pmd85_controls_state &b)
{
    return memcmp(a.held, b.held, sizeof a.held) || a.joysticks != b.joysticks ||
           a.joystick_interface != b.joystick_interface || a.pmd32 != b.pmd32 ||
           memcmp(a.bind, b.bind, sizeof a.bind);
}

void ControllersWindow::tick()
{
    pmd85_controls_state s;
    int button;

    pmd85session_controls_state(m_session, &s);
    if (s.model != st.model) {
        st = s;
        m_kbd->fit(s.model);
        m_dirty[1] = true;
    }
    st = s;
    if (view.map == 2 && pmd85session_gamepad_capture_poll(m_session, &button)) {
        char stolen[128];
        pmd85session_binding_set_button(m_session, view.map_target, button, stolen, sizeof stolen);
        bound(QString::fromUtf8(pmd85_pad_button_name(button)), stolen);
    }
    if (pmd85session_gamepad_generation(m_session) != m_padGen)
        syncPads();
    /* repaint only what changed */
    if (m_dirty[0] || joysChanged(s, m_drawnSt[0]) || memcmp(&view, &m_drawnView[0], sizeof view)) {
        m_drawnSt[0] = s;
        m_drawnView[0] = view;
        m_dirty[0] = false;
        m_joys->update();
    }
    if (m_kbd->isVisible() &&
        (m_dirty[1] || memcmp(s.keys, m_drawnSt[1].keys, sizeof s.keys) || s.leds != m_drawnSt[1].leds ||
         s.running != m_drawnSt[1].running || s.model != m_drawnSt[1].model ||
         memcmp(&kview, &m_drawnView[1], sizeof kview))) {
        m_drawnSt[1] = s;
        m_drawnView[1] = kview;
        m_dirty[1] = false;
        m_kbd->update();
    }
}

void ControllersWindow::showEvent(QShowEvent *e)
{
    QWidget::showEvent(e);
    m_timer.start(20);
    m_dirty[0] = m_dirty[1] = true;
    syncPads();
    setFocus();
}

void ControllersWindow::hideEvent(QHideEvent *e)
{
    QWidget::hideEvent(e);
    m_timer.stop();
    letGo();
    if (view.map)
        mapSet(0, -1);
}

void ControllersWindow::closeEvent(QCloseEvent *e)
{
    hide();
    e->ignore();
}

/* Its size is fixed (the layout's SetFixedSize), but on Wayland the
 * compositor may still put the old one back: a click on the Keyboard check
 * that also activates this window (the Preferences window had the focus)
 * brings a configure with the size from before, which lands after the
 * layout's own resize -- the scenes then overlap, or float in empty space.
 * Put the fixed size back, a few times at most, never fighting a compositor
 * that insists (a tiling one). */
void ControllersWindow::resizeEvent(QResizeEvent *e)
{
    QWidget::resizeEvent(e);
    const QSize want = minimumSize();
    if (want != maximumSize() || size() == want) {
        m_sizeRetries = 0;
        return;
    }
    if (want != m_sizeWanted) {   /* a new size (the Keyboard check, the model): try again */
        m_sizeWanted = want;
        m_sizeRetries = 0;
    }
    if (m_sizeRetries++ < 3)
        QTimer::singleShot(0, this, [this] {
            if (minimumSize() == maximumSize() && size() != minimumSize())
                resize(minimumSize());
        });
}

/* ---- building it ------------------------------------------------------------------------- */

ControllersWindow::ControllersWindow(MainWindow *main, pmd85session *session)
    : QWidget(main, Qt::Window), m_main(main), m_session(session)
{
    setWindowTitle(QStringLiteral("Controllers"));
    setFocusPolicy(Qt::StrongFocus);
    pmd85session_controls_state(session, &st);
    view.show_bindings = pmd85session_get_int(session, "controllers_show_bindings", 0) > 0;

    auto *v = new QVBoxLayout(this);
    v->setSizeConstraint(QLayout::SetFixedSize);
    v->setContentsMargins(12, 8, 12, 12);
    v->setSpacing(6);

    /* the bar: Map and Clear, Defaults */
    {
        auto *bar = new QHBoxLayout;
        m_mapButton = new QPushButton(QStringLiteral("Map"), this);
        m_mapButton->setCheckable(true);
        m_mapButton->setToolTip(QStringLiteral("Bind a key or a gamepad button to a joystick's direction or fire"));
        m_clearButton = new QPushButton(QStringLiteral("Clear"), this);
        m_clearButton->setToolTip(QStringLiteral("Take the picked target's key and button away"));
        m_clearButton->setEnabled(false);
        auto *defaults = new QPushButton(QStringLiteral("Defaults"), this);
        defaults->setToolTip(QStringLiteral("Put every binding back"));
        for (QPushButton *b : { m_mapButton, m_clearButton, defaults })
            b->setFocusPolicy(Qt::NoFocus);
        bar->addWidget(m_mapButton);
        bar->addWidget(m_clearButton);
        bar->addStretch(1);
        bar->addWidget(defaults);
        v->addLayout(bar);
        connect(m_mapButton, &QPushButton::toggled, this, [this](bool on) {
            if (on && view.map == 0)
                mapSet(1, -1);
            else if (!on && view.map)
                mapSet(0, -1);
        });
        connect(m_clearButton, &QPushButton::clicked, this, [this] {
            if (view.map != 2) return;
            pmd85session_binding_clear(m_session, view.map_target);
            mapSet(1, -1);
            say(QStringLiteral("Cleared"));
        });
        connect(defaults, &QPushButton::clicked, this, [this] {
            pmd85session_bindings_reset(m_session);
            if (view.map == 2) mapSet(1, -1);
            say(QStringLiteral("Every binding is back to its default"));
        });
    }

    m_joys = new SceneWidget(this, PMD85_SCENE_JOYSTICKS);
    m_joys->fit(st.model);
    v->addWidget(m_joys, 0, Qt::AlignHCenter);

    /* a gamepad picker under each K20, as wide as the K20's column */
    {
        auto *pads = new QWidget(this);
        pads->setFixedWidth(m_joys->width());
        auto *h = new QHBoxLayout(pads);
        h->setContentsMargins(0, 0, 0, 0);
        for (int p = 0; p < PMD85_JOYSTICKS; p++) {
            auto *col = new QVBoxLayout;
            col->setSpacing(2);
            m_padPopup[p] = new QComboBox(pads);
            m_padPopup[p]->setFocusPolicy(Qt::NoFocus);
            m_padPopup[p]->setToolTip(QStringLiteral("The gamepad that drives this joystick"));
            m_padPopup[p]->setSizeAdjustPolicy(QComboBox::AdjustToContents);
            m_padPopup[p]->setMaximumWidth(m_joys->width() / 2 - 8);
            m_padNote[p] = new QLabel(pads);
            m_padNote[p]->setAlignment(Qt::AlignHCenter);
            m_padNote[p]->setForegroundRole(QPalette::PlaceholderText);
            QFont f = m_padNote[p]->font();
            f.setPointSizeF(f.pointSizeF() * 0.85);
            m_padNote[p]->setFont(f);
            col->addWidget(m_padPopup[p], 0, Qt::AlignHCenter);
            col->addWidget(m_padNote[p], 0, Qt::AlignHCenter);
            h->addLayout(col, 1);
            connect(m_padPopup[p], &QComboBox::activated, this, [this, p](int i) { padChosen(p, i); });
        }
        v->addWidget(pads, 0, Qt::AlignHCenter);
    }

    {
        auto *row = new QHBoxLayout;
        m_keyboardCheck = new QCheckBox(QStringLiteral("Keyboard"), this);
        m_bindingsCheck = new QCheckBox(QStringLiteral("Show bindings"), this);
        m_keyboardCheck->setFocusPolicy(Qt::NoFocus);
        m_bindingsCheck->setFocusPolicy(Qt::NoFocus);
        row->addStretch(1);
        row->addWidget(m_keyboardCheck);
        row->addSpacing(12);
        row->addWidget(m_bindingsCheck);
        row->addStretch(1);
        v->addSpacing(6);
        v->addLayout(row);
    }

    m_hint = new QLabel(this);
    m_hint->setWordWrap(true);
    m_hint->setAlignment(Qt::AlignHCenter);
    m_hint->setForegroundRole(QPalette::PlaceholderText);
    m_hint->setFixedWidth(qMax(m_joys->width(), 360));
    /* two lines: the longest hint wraps (a fixed-size window does not ask
     * a label for its height at its width) */
    m_hint->setFixedHeight(m_hint->fontMetrics().lineSpacing() * 2 + 4);
    v->addWidget(m_hint, 0, Qt::AlignHCenter);

    m_kbd = new SceneWidget(this, PMD85_SCENE_KEYBOARD);
    m_kbd->fit(st.model);
    v->addSpacing(6);
    v->addWidget(m_kbd, 0, Qt::AlignHCenter);

    m_keyboardCheck->setChecked(pmd85session_get_int(session, "controllers_keyboard", 0) > 0);
    m_kbd->setVisible(m_keyboardCheck->isChecked());
    m_bindingsCheck->setChecked(view.show_bindings);
    connect(m_keyboardCheck, &QCheckBox::toggled, this, [this](bool on) {
        pmd85session_set_int(m_session, "controllers_keyboard", on ? 1 : 0);
        m_kbd->setVisible(on);
        m_dirty[1] = true;
    });
    connect(m_bindingsCheck, &QCheckBox::toggled, this, [this](bool on) {
        pmd85session_set_int(m_session, "controllers_show_bindings", on ? 1 : 0);
        view.show_bindings = on;
    });

    m_sayTimer.setSingleShot(true);
    connect(&m_sayTimer, &QTimer::timeout, this, &ControllersWindow::updateHint);
    connect(&m_timer, &QTimer::timeout, this, &ControllersWindow::tick);
    updateHint();
}

/* ---- the entry points ------------------------------------------------------------------- */

void pmdControllersToggle(MainWindow *main, pmd85session *session)
{
    if (!g_ctl)
        g_ctl = new ControllersWindow(main, session);
    if (g_ctl->isVisible()) {
        g_ctl->hide();
        main->activateWindow();
        return;
    }
    g_ctl->show();
    g_ctl->raise();
    g_ctl->activateWindow();
}

void pmdControllersShow(MainWindow *main, pmd85session *session)
{
    if (!g_ctl)
        g_ctl = new ControllersWindow(main, session);
    g_ctl->show();
    g_ctl->raise();
    g_ctl->activateWindow();
}

void pmdControllersRefresh()
{
    if (g_ctl && g_ctl->isVisible()) {
        g_ctl->letGo();
        g_ctl->update();
    }
}
