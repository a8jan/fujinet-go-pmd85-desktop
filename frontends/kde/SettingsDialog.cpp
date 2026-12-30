/*
 * SettingsDialog -- see SettingsDialog.h. Values persist through the shared
 * settings store, so every frontend sees the same configuration.
 *
 * Shape from fujinet-go-coco-desktop's SettingsDialog.cpp; the pages are the
 * GNOME app's.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "SettingsDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QStyle>
#include <QTabWidget>
#include <QVBoxLayout>

#include "DisplayView.h"
#include "MainWindow.h"
#include "controllers/ControllersWindow.h"

static QStringList names(const char *(*name_at)(int))
{
    QStringList l;
    for (int i = 0; const char *s = name_at(i); i++)
        l << QString::fromUtf8(s);
    return l;
}

/* a page: groups stacked, scrolling when the screen is short */
static QWidget *page(QVBoxLayout **out)
{
    auto *inner = new QWidget;
    auto *v = new QVBoxLayout(inner);
    v->setContentsMargins(12, 12, 12, 12);
    v->setSpacing(12);
    *out = v;
    auto *scroll = new QScrollArea;
    scroll->setWidget(inner);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    return scroll;
}

/* An (i) whose tooltip is the whole of a hint cut short. */
static QLabel *infoIcon(const QString &text)
{
    auto *l = new QLabel;
    const int size = l->style()->pixelMetric(QStyle::PM_SmallIconSize, nullptr, l);
    const QIcon icon = QIcon::fromTheme(QStringLiteral("dialog-information"),
                                        l->style()->standardIcon(QStyle::SP_MessageBoxInformation));
    l->setPixmap(icon.pixmap(size, size));
    /* as rich text: Qt wraps that (at about 80 characters), never plain text */
    l->setToolTip(QStringLiteral("<p>%1</p>").arg(text.toHtmlEscaped()));
    l->setAlignment(Qt::AlignTop);
    return l;
}

/* A text and the (i) after it, when there is more to say. */
static QWidget *withInfo(QLabel *text, const QString &info)
{
    if (info.isEmpty())
        return text;
    auto *both = new QWidget;
    auto *h = new QHBoxLayout(both);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(4);
    h->addWidget(text, 1);
    h->addWidget(infoIcon(info), 0, Qt::AlignTop);
    return both;
}

static QFormLayout *group(QVBoxLayout *v, const QString &title, const QString &desc = QString(),
                          const QString &info = QString())
{
    auto *box = new QGroupBox(title);
    auto *form = new QFormLayout(box);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    if (!desc.isEmpty()) {
        auto *l = new QLabel(desc);
        l->setWordWrap(true);
        form->addRow(withInfo(l, info));
    }
    v->addWidget(box);
    return form;
}

/* the small explanatory line under an option */
static QLabel *noteLabel(const QString &text)
{
    auto *l = new QLabel(text);
    l->setWordWrap(true);
    QFont f = l->font();
    f.setPointSizeF(f.pointSizeF() * 0.9);
    l->setFont(f);
    l->setForegroundRole(QPalette::PlaceholderText);
    return l;
}

/* an option with its note right under it */
static QWidget *withNote(QWidget *w, const QString &text, int indent = 0,
                         const QString &info = QString())
{
    if (text.isEmpty())
        return w;
    auto *box = new QWidget;
    auto *v = new QVBoxLayout(box);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(1);
    v->addWidget(w);
    QLabel *l = noteLabel(text);
    l->setContentsMargins(indent, 0, 0, 0);
    v->addWidget(withInfo(l, info));
    return box;
}

static void note(QFormLayout *form, const QString &text)
{
    if (!text.isEmpty())
        form->addRow(QString(), noteLabel(text));
}

QCheckBox *SettingsDialog::check(QFormLayout *form, const QString &title, const QString &n, bool on)
{
    auto *box = new QCheckBox(title);
    box->setChecked(on);
    /* the note lines up with the check's text */
    const int indent = box->style()->pixelMetric(QStyle::PM_IndicatorWidth, nullptr, box) +
                       box->style()->pixelMetric(QStyle::PM_CheckBoxLabelSpacing, nullptr, box);
    form->addRow(withNote(box, n, indent));
    return box;
}

QComboBox *SettingsDialog::combo(QFormLayout *form, const QString &title, const QString &n,
                                 const QStringList &items, int selected, const QString &info)
{
    auto *c = new QComboBox;
    c->addItems(items);
    c->setCurrentIndex(selected);
    form->addRow(title, withNote(c, n, 0, info));
    return c;
}

QSlider *SettingsDialog::level(QFormLayout *form, const QString &title, int value)
{
    auto *row = new QWidget;
    auto *h = new QHBoxLayout(row);
    h->setContentsMargins(0, 0, 0, 0);
    auto *s = new QSlider(Qt::Horizontal);
    s->setRange(0, PMD85SESSION_LEVEL_MAX);
    s->setSingleStep(5);
    s->setPageStep(25);
    s->setTickPosition(QSlider::TicksBelow);
    s->setTickInterval(100);   /* 100 % marked: the two sound about as loud */
    s->setValue(value);
    auto *v = new QLabel(QStringLiteral("%1 %").arg(value));
    v->setMinimumWidth(v->fontMetrics().horizontalAdvance(QStringLiteral("200 %")));
    connect(s, &QSlider::valueChanged, v, [v](int x) { v->setText(QStringLiteral("%1 %").arg(x)); });
    h->addWidget(s, 1);
    h->addWidget(v);
    form->addRow(title, row);
    return s;
}

SettingsDialog::SettingsDialog(MainWindow *main, pmd85session *session)
    : QDialog(main), m_main(main), m_session(session)
{
    setWindowTitle(QStringLiteral("Preferences"));
    resize(640, 620);

    auto *tabs = new QTabWidget(this);
    tabs->addTab(machinePage(), QStringLiteral("Machine"));
    tabs->addTab(videoPage(), QStringLiteral("Video"));
    tabs->addTab(audioPage(), QStringLiteral("Audio"));
    tabs->addTab(inputPage(), QStringLiteral("Input"));
    tabs->addTab(fujinetPage(), QStringLiteral("FujiNet"));
    {   /* PMD85_PREFS_PAGE=input: open on that page (development) */
        const QString pg = qEnvironmentVariable("PMD85_PREFS_PAGE");
        for (int i = 0; i < tabs->count(); i++)
            if (!pg.isEmpty() && tabs->tabText(i).compare(pg, Qt::CaseInsensitive) == 0)
                tabs->setCurrentIndex(i);
    }

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *v = new QVBoxLayout(this);
    v->addWidget(tabs);
    v->addWidget(buttons);

    connect(&m_padTimer, &QTimer::timeout, this, [this] {
        if (pmd85session_gamepad_generation(m_session) != m_padGen)
            fillPads();
        refreshWebUi();
    });
    m_padTimer.start(500);
}

/* ---- Machine ---------------------------------------------------------------------- */

void SettingsDialog::refreshModule()
{
    const QSignalBlocker block(m_module);
    m_module->setCurrentIndex(pmd85session_module(m_session));
    const char *path = pmd85session_module_file(m_session);
    m_moduleFile->setText(!*path ? QStringLiteral("None chosen: .rmm (32 KB ROM pack) or .mrm (MegaModule)")
                          : pmd85session_module_file_ok(m_session) ? QFileInfo(QString::fromUtf8(path)).fileName()
                          : QStringLiteral("Missing: choose it again"));
}

QWidget *SettingsDialog::machinePage()
{
    pmd85session *s = m_session;
    QVBoxLayout *v;
    QWidget *pg = page(&v);

    QFormLayout *m = group(v, QStringLiteral("Machine"),
                           QStringLiteral("Changing these restarts the PMD (FujiNet keeps running)."));
    m_model = combo(m, QStringLiteral("Model"), QString(), names(pmd85session_model_name),
                    pmd85session_model(s));
    connect(m_model, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (i == pmd85session_model(m_session)) return;
        pmd85session_set_model(m_session, i);
        m_main->syncMenu();
    });
    m_module = combo(m, QStringLiteral("ROM module"),
                     QStringLiteral("FujiNet boots FujiNet CONFIG on a PMD 85-2 or 85-2A; other "
                                    "models start it from the monitor"),
                     names(pmd85session_module_name), pmd85session_module(s));
    {
        auto *row = new QWidget;
        auto *h = new QHBoxLayout(row);
        h->setContentsMargins(0, 0, 0, 0);
        m_moduleFile = new QLabel;
        m_moduleFile->setWordWrap(true);
        auto *choose = new QPushButton(QStringLiteral("Choose\u2026"));
        h->addWidget(m_moduleFile, 1);
        h->addWidget(choose);
        m->addRow(QStringLiteral("Module file"), row);
        connect(choose, &QPushButton::clicked, this, [this] {
            m_main->chooseModuleFile(this);
            refreshModule();
        });
    }
    refreshModule();
    connect(m_module, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (i == pmd85session_module(m_session)) return;
        if (i == PMD85SESSION_MODULE_FILE && !pmd85session_module_file_ok(m_session)) {
            m_main->chooseModuleFile(this);   /* switches, or the combo goes back */
            refreshModule();
            return;
        }
        pmd85session_set_module(m_session, i);
        m_main->syncMenu();
    });
    auto peripheral = [this](QCheckBox *box, const char *key) {
        connect(box, &QCheckBox::toggled, this, [this, key](bool on) {
            pmd85session_set_peripheral(m_session, key, on ? 1 : 0);
        });
    };
    peripheral(check(m, QStringLiteral("256 KB RAM expansion"), QStringLiteral("PMD 85-2A and 85-3"),
                     pmd85session_get_int(s, "ram256k", 0)), "ram256k");
    peripheral(check(m, QStringLiteral("PMD 85-2 compatibility"),
                     QStringLiteral("PMD 85-3: starts in the 85-2 mode, which auto-runs the ROM module"),
                     pmd85session_get_int(s, "compat_mode", 0)), "compat_mode");

    QFormLayout *p = group(v, QStringLiteral("Peripherals"));
    peripheral(check(p, QStringLiteral("PMD 32 disk drive"),
                     QStringLiteral("On the GPIO port (takes joystick port A)"),
                     pmd85session_get_int(s, "pmd32", 0)), "pmd32");
    auto tape = [this](QCheckBox *box, bool flash) {
        connect(box, &QCheckBox::toggled, this, [this, flash](bool on) {
            int f = pmd85session_get_int(m_session, "tape_flash", 1);
            int snd = pmd85session_get_int(m_session, "tape_sound", 0);
            (flash ? f : snd) = on ? 1 : 0;
            pmd85session_set_tape_options(m_session, f, snd);
        });
    };
    tape(check(p, QStringLiteral("Tape flash load"),
               QStringLiteral("A program's body goes into memory at once; off loads in real time at 1200 Bd"),
               pmd85session_get_int(s, "tape_flash", 1)), true);
    tape(check(p, QStringLiteral("Tape sound"), QStringLiteral("Hear the tape while it plays"),
               pmd85session_get_int(s, "tape_sound", 0)), false);
    v->addStretch(1);
    return pg;
}

/* ---- Video ------------------------------------------------------------------------ */

QWidget *SettingsDialog::videoPage()
{
    pmd85session *s = m_session;
    QVBoxLayout *v;
    QWidget *pg = page(&v);
    QFormLayout *g = group(v, QStringLiteral("Picture"));

    m_signal = combo(g, QStringLiteral("Colors"),
                     QStringLiteral("The computer's output: black-and-white, RGBM or ColorACE (Alt+C)"),
                     names(pmd85session_signal_name), pmd85session_video_signal(s),
                     QStringLiteral("What the computer puts out: the stock black-and-white picture (full "
                                    "and half bright, blinking), or the RGBM or ColorACE color "
                                    "modification. Alt+C steps through them."));
    connect(m_signal, &QComboBox::currentIndexChanged, this, [this](int i) {
        pmd85session_set_video_signal(m_session, i);
        m_main->syncMenu();
    });
    m_monitor = combo(g, QStringLiteral("Monitor"),
                      QStringLiteral("What it is shown on: a black-and-white or green monitor shows "
                                     "colors as brightness"),
                      names(pmd85session_monitor_name), pmd85session_monitor(s));
    connect(m_monitor, &QComboBox::currentIndexChanged, this, [this](int i) {
        pmd85session_set_monitor(m_session, i);
        m_main->syncMenu();
    });
    QComboBox *aspect = combo(g, QStringLiteral("Aspect ratio"), QString(),
                              { QStringLiteral("TV (4:3)"), QStringLiteral("Square pixels"),
                                QStringLiteral("Integer scale") },
                              pmd85session_get_int(s, "aspect_mode", Pmd85AspectTv43));
    connect(aspect, &QComboBox::currentIndexChanged, this, [this](int i) {
        pmd85session_set_int(m_session, "aspect_mode", i);
        m_main->applyDisplay();
    });
    QComboBox *scaling = combo(g, QStringLiteral("Scaling"),
                               QStringLiteral("Sharp: even, crisp pixels at any size"),
                               { QStringLiteral("Sharp"), QStringLiteral("Nearest"), QStringLiteral("Smooth") },
                               pmd85session_get_int(s, "scaling", Pmd85ScalingSharp),
                               QStringLiteral("Sharp: even, crisp pixels at any size. Nearest: crisp, "
                                              "uneven. Smooth: soft. (Integer scale is always crisp.)"));
    connect(scaling, &QComboBox::currentIndexChanged, this, [this](int i) {
        pmd85session_set_int(m_session, "scaling", i);
        m_main->applyDisplay();
    });
    v->addStretch(1);
    return pg;
}

/* ---- Audio ------------------------------------------------------------------------ */

QWidget *SettingsDialog::audioPage()
{
    pmd85session *s = m_session;
    QVBoxLayout *v;
    QWidget *pg = page(&v);
    const bool mifOn = pmd85session_get_int(s, "mif85", 0) != 0;

    QFormLayout *g = group(v, QStringLiteral("Sound"),
                           QStringLiteral("The levels are balanced: at 100 % the beeper and the MIF 85 "
                                          "sound about as loud."));
    QCheckBox *sound = check(g, QStringLiteral("Sound"), QStringLiteral("All of the PMD's sound, and FujiNet's"),
                             pmd85session_audio_enabled(s));
    connect(sound, &QCheckBox::toggled, this, [this](bool on) {
        if (pmd85session_set_audio_enabled(m_session, on ? 1 : 0) != 0)
            m_main->toast(QString::fromUtf8(pmd85session_last_error(m_session)));
    });
    m_beeper = level(g, QStringLiteral("Beeper"), pmd85session_beeper_level(s));
    note(g, QStringLiteral("The speaker, and the tape"));

    QFormLayout *mif = group(v, QStringLiteral("MIF 85"));
    QCheckBox *mifBox = check(mif, QStringLiteral("MIF 85 music interface"),
                              QStringLiteral("SAA1099 sound on ports ECh-EFh (the machine restarts)"), mifOn);
    m_mif85 = level(mif, QStringLiteral("MIF 85"), pmd85session_mif85_level(s));
    m_mif85->setEnabled(mifOn);
    connect(mifBox, &QCheckBox::toggled, this, [this](bool on) {
        pmd85session_set_peripheral(m_session, "mif85", on ? 1 : 0);
        m_mif85->setEnabled(on);
    });
    auto levels = [this] {
        pmd85session_set_audio_levels(m_session, m_beeper->value(), m_mif85->value());
    };
    connect(m_beeper, &QSlider::valueChanged, this, levels);
    connect(m_mif85, &QSlider::valueChanged, this, levels);
    v->addStretch(1);
    return pg;
}

/* ---- Input ------------------------------------------------------------------------ */

/* The pad list anew from the session's pads, "Name (joystick 1)": on open, and
 * from the timer when the pads or their joysticks changed -- never from the
 * list's own signal. */
void SettingsDialog::fillPads()
{
    const int n = pmd85session_gamepad_count(m_session);
    const int keep = m_padList->currentIndex();

    m_padGen = pmd85session_gamepad_generation(m_session);
    {
        const QSignalBlocker block(m_padList);
        m_padList->clear();
        for (int i = 0; i < n; i++) {
            char name[96] = "";
            const int port = pmd85session_gamepad_effective_port(m_session, i);
            pmd85session_gamepad_name(m_session, i, name, sizeof name);
            const QString title = *name ? QString::fromUtf8(name) : QStringLiteral("Gamepad");
            m_padList->addItem(port >= 0 ? QStringLiteral("%1 (joystick %2)").arg(title).arg(port + 1)
                                         : QStringLiteral("%1 (unused)").arg(title));
        }
        if (n == 0)
            m_padList->addItem(QStringLiteral("No gamepads connected"));
        m_padList->setCurrentIndex(keep >= 0 && keep < n ? keep : 0);
    }
    m_padList->setEnabled(n > 0);
    m_padPlays->setEnabled(n > 0);
    padShowPlays();
}

/* Drives shows what the chosen pad is set to. */
void SettingsDialog::padShowPlays()
{
    const int pad = m_padList->currentIndex();
    int port = pad >= 0 && pad < pmd85session_gamepad_count(m_session)
             ? pmd85session_gamepad_assignment(m_session, pad) : -1;
    if (port > 1)
        port = -1;
    const QSignalBlocker block(m_padPlays);
    m_padPlays->setCurrentIndex(port + 1);
}

QWidget *SettingsDialog::inputPage()
{
    pmd85session *s = m_session;
    QVBoxLayout *v;
    QWidget *pg = page(&v);

    QFormLayout *k = group(v, QStringLiteral("Keyboard"),
        QStringLiteral("F1\u2013F12 are K0\u2013K11; Esc and Ctrl are STOP."),
        QStringLiteral("F1\u2013F12 are K0\u2013K11, Esc and Ctrl are STOP, Tab is C-D, ` is WRK, "
                       "PgUp/PgDn are RCL/CLR. The app's keys: Alt+F fullscreen, Alt+C colors, "
                       "Alt+T tape browser, Alt+P tape play/stop, Alt+V paste, Alt+F5 RESET, "
                       "Alt+Shift+F5 cold restart, Alt+F9 Controllers, Alt+F12 debugger."));
    QComboBox *mode = combo(k, QStringLiteral("Keys"),
        QStringLiteral("Positional: keys by their place. Natural: by the character they type."),
        { QStringLiteral("Positional"), QStringLiteral("Natural") }, pmd85session_key_mode(s),
        QStringLiteral("Positional: each key is the PMD key in its place, on any layout. Natural: a "
                       "key types the character it types here (the PMD's Shift as that needs); keys "
                       "with no character go by place. Alt+V types the clipboard; any key stops it."));
    connect(mode, &QComboBox::currentIndexChanged, this,
            [this](int i) { pmd85session_set_key_mode(m_session, i); });
    /* read when the machine is built: stored, and a cold restart */
    auto keyboard = [this](QCheckBox *box, const char *key) {
        connect(box, &QCheckBox::toggled, this, [this, key](bool on) {
            pmd85session_set_int(m_session, key, on ? 1 : 0);
            pmd85session_hard_reset(m_session);
        });
    };
    keyboard(check(k, QStringLiteral("Swap Z and Y"),
                   QStringLiteral("Positional keys: on for a QWERTY keyboard, off for QWERTZ"),
                   pmd85session_get_int(s, "exchange_zy", 1)), "exchange_zy");
    keyboard(check(k, QStringLiteral("Numeric keypad"),
                   QStringLiteral("Type digits and operators from the keypad"),
                   pmd85session_get_int(s, "numpad", 1)), "numpad");

    QFormLayout *pads = group(v, QStringLiteral("Gamepads"),
        QStringLiteral("The D-pad steers; A, B, the shoulders and the triggers fire."),
        QStringLiteral("Each gamepad drives a 4004/482 joystick: the D-pad steers; A, B, the "
                       "shoulders and the triggers fire. Joystick 1 is GPIO port A (not while the "
                       "PMD 32 is connected), joystick 2 port B. A gamepad plugged in takes the "
                       "first free joystick; Drives puts it on one for good."));
    QCheckBox *joy = check(pads, QStringLiteral("Joystick 4004/482"),
                           QStringLiteral("The interface on the GPIO ports (the machine restarts)"),
                           pmd85session_get_int(s, "joystick", 1));
    m_padList = new QComboBox;
    pads->addRow(QStringLiteral("Gamepad"), m_padList);
    m_padPlays = new QComboBox;
    m_padPlays->addItems({ QStringLiteral("Automatic"), QStringLiteral("Joystick 1"),
                           QStringLiteral("Joystick 2") });
    pads->addRow(QStringLiteral("Drives"), m_padPlays);
    fillPads();
    connect(m_padList, &QComboBox::currentIndexChanged, this, [this] { padShowPlays(); });
    connect(m_padPlays, &QComboBox::currentIndexChanged, this, [this](int sel) {
        const int pad = m_padList->currentIndex();
        if (pad < 0 || pad >= pmd85session_gamepad_count(m_session))
            return;
        /* Automatic = -1, Joystick N = N - 1; the list follows at the next tick */
        pmd85session_gamepad_assign(m_session, pad, sel - 1);
    });
    QCheckBox *analog = check(pads, QStringLiteral("Left stick steers"),
                              QStringLiteral("The analog stick works as the joystick too, besides the D-pad"),
                              pmd85session_get_int(s, "analog_stick", 1));
    connect(analog, &QCheckBox::toggled, this,
            [this](bool on) { pmd85session_set_int(m_session, "analog_stick", on ? 1 : 0); });
    {
        auto *open = new QPushButton(QStringLiteral("Open Controllers"));
        auto *reset = new QPushButton(QStringLiteral("Reset Controls"));
        reset->setToolTip(QStringLiteral("Every key and button back to its default"));
        auto *row = new QWidget;
        auto *h = new QHBoxLayout(row);
        h->setContentsMargins(0, 0, 0, 0);
        h->addWidget(open);
        h->addWidget(reset);
        h->addStretch(1);
        pads->addRow(withNote(row, QStringLiteral("Keys and gamepad buttons are mapped in the "
                                                  "Controllers window.")));
        connect(open, &QPushButton::clicked, this, [this] { pmdControllersShow(m_main, m_session); });
        connect(reset, &QPushButton::clicked, this, [this] {
            pmd85session_bindings_reset(m_session);
            pmdControllersRefresh();
        });
    }
    connect(joy, &QCheckBox::toggled, this, [this](bool on) {
        pmd85session_set_peripheral(m_session, "joystick", on ? 1 : 0);
        fillPads();
    });

    QFormLayout *m = group(v, QStringLiteral("Mouse 602"),
        QStringLiteral("The pointer over the PMD's screen moves the mouse."),
        QStringLiteral("The pointer over the PMD's screen moves the mouse and its buttons are the "
                       "mouse's (the middle one presses both). PMD 85-1, -2, -2A, -3 and Consul 2717."));
    QCheckBox *mouse = check(m, QStringLiteral("Mouse 602"),
                             QStringLiteral("On port 8Ch (the machine restarts)"),
                             pmd85session_get_int(s, "mouse602", 0));
    connect(mouse, &QCheckBox::toggled, this, [this](bool on) {
        pmd85session_set_peripheral(m_session, "mouse602", on ? 1 : 0);
        fillPads();
    });
    QCheckBox *hide = check(m, QStringLiteral("Hide the pointer over the screen"),
                            QStringLiteral("PMD software draws its own"),
                            pmd85session_get_int(s, "mouse_hide_pointer", 1));
    connect(hide, &QCheckBox::toggled, this,
            [this](bool on) { pmd85session_set_int(m_session, "mouse_hide_pointer", on ? 1 : 0); });
    v->addStretch(1);
    return pg;
}

/* ---- FujiNet ------------------------------------------------------------------------ */

QWidget *SettingsDialog::fujinetPage()
{
    pmd85session *s = m_session;
    QVBoxLayout *v;
    QWidget *pg = page(&v);
    QFormLayout *g = group(v, QStringLiteral("FujiNet"),
        QStringLiteral("The PMD talks DriveWire to FujiNet through a Becker port, now %1. These apply "
                       "when this dialog closes.")
            .arg(QString::fromUtf8(pmd85session_becker_endpoint(s))));
    auto session = [this](QCheckBox *box, const char *key) {
        connect(box, &QCheckBox::toggled, this, [this, key](bool on) {
            pmd85session_set_int(m_session, key, on ? 1 : 0);
            m_sessionDirty = true;
        });
    };
    session(check(g, QStringLiteral("Built-in FujiNet"), QString(),
                  pmd85session_get_int(s, "enable_fujinet", 1)), "enable_fujinet");
    QCheckBox *ext = check(g, QStringLiteral("Use external FujiNet"),
                           QStringLiteral("A FujiNet running elsewhere, e.g. fujinet-pc on another machine"),
                           pmd85session_get_int(s, "fujinet_external", 0));
    session(ext, "fujinet_external");
    m_addr = new QLineEdit(QString::fromUtf8(pmd85session_get_str(s, "fujinet_external_addr", "")));
    m_addr->setPlaceholderText(QStringLiteral("host:port"));
    m_addr->setEnabled(ext->isChecked());
    g->addRow(QStringLiteral("Address:port"), m_addr);
    connect(ext, &QCheckBox::toggled, m_addr, &QWidget::setEnabled);
    connect(m_addr, &QLineEdit::textChanged, this, [this](const QString &text) {
        char host[64];
        int port;
        const QByteArray t = text.toUtf8();
        if (pmd85session_parse_hostport(t.constData(), host, sizeof host, &port) != 0) {
            m_addr->setStyleSheet(QStringLiteral("color: #c01c28;"));
            return;
        }
        m_addr->setStyleSheet(QString());
        if (t == pmd85session_get_str(m_session, "fujinet_external_addr", ""))
            return;
        pmd85session_set_str(m_session, "fujinet_external_addr", t.constData());
        if (pmd85session_get_int(m_session, "fujinet_external", 0))
            m_sessionDirty = true;
    });

    /* what the FujiNet menu has: its Web UI and its SD card's folder */
    QFormLayout *more = group(v, QString());
    {
        auto *open = new QPushButton(QStringLiteral("Open"));
        m_webState = noteLabel(QString());
        auto *row = new QWidget;
        auto *h = new QHBoxLayout(row);
        h->setContentsMargins(0, 0, 0, 0);
        h->addWidget(open);
        h->addWidget(m_webState, 1);
        more->addRow(QStringLiteral("Web UI"), row);
        connect(open, &QPushButton::clicked, m_main, &MainWindow::openWebUi);
        refreshWebUi();
    }
    if (const char *sd = pmd85session_sd_path(s); sd && *sd) {
        auto *open = new QPushButton(QStringLiteral("Open SD Folder"));
        auto *row = new QWidget;
        auto *h = new QHBoxLayout(row);
        h->setContentsMargins(0, 0, 0, 0);
        h->addWidget(open);
        h->addStretch(1);
        more->addRow(QStringLiteral("SD folder"), withNote(row, QString::fromUtf8(sd)));
        connect(open, &QPushButton::clicked, m_main, &MainWindow::openSdFolder);
    }
    v->addStretch(1);
    return pg;
}

void SettingsDialog::refreshWebUi()
{
    if (!m_webState)
        return;
    const char *url = pmd85session_fujinet_webui_url(m_session);
    m_webState->setText(pmd85session_fujinet_external(m_session) ? QStringLiteral("The FujiNet is external.")
                        : pmd85session_fujinet_running(m_session) && url && *url ? QString::fromUtf8(url)
                        : QStringLiteral("The FujiNet is not running."));
}
