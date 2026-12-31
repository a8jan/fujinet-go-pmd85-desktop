/*
 * Desktop host for the GPMD85Emulator machine core -- see pmd85_host.h.
 *
 * What this replaces, from the GPMD85Emulator application:
 *
 *   TEmulator      SetComputerModel/ProcessSettings/Connect*: PmdMachine::Build
 *                  CpuTimerCallback + BaseTimerCallback:      PmdMachine::RunFrame
 *   ScreenPMD85    FillBuffer + the palette/colour profiles:  PmdMachine::Render
 *   SoundDriver    the speaker/tape/MIF 85 mixer:             PmdMixer
 *   Joy4004482     reading the joystick into the GPIO ports:  PmdJoystick
 *
 * with the same machine wiring (devices, ports and signal connections) as
 * upstream's Emulator.cpp, so a staged tree from a newer GPMD85Emulator keeps
 * working as long as the chip classes keep their interfaces.
 *
 * Copyright (C) 2006-2026 Roman Borik, Martin Borik (the logic ported here)
 * Copyright (C) 2026 FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "pmd85_host.h"
#include "pmd85_host_internal.h"

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <condition_variable>
#include <chrono>
#include <vector>

#include "CommonUtils.h"
#include "ChipCpu8080P.h"
#include "ChipMemory12.h"
#include "ChipMemory2A.h"
#include "ChipMemory2AEx.h"
#include "ChipMemory3.h"
#include "ChipMemory3Ex.h"
#include "ChipMemoryC2717.h"
#include "ChipMemoryMato.h"
#include "SystemPIO.h"
#include "IifTimer.h"
#include "IifTape.h"
#include "IifTapePMD85.h"
#include "IifTapeMato.h"
#include "IifGPIO.h"
#include "Mif85.h"
#include "Mouse602.h"
#include "Pmd32.h"
#include "RomModule.h"
#include "pmd85_mega.h"
#include "TapeBrowser.h"
#include "Emulator.h"   /* the shim's TSettings: the deck's four settings */
#include "macros8080.h" /* FLAG_Z, FLAG_CY for the flash-load traps */

#include "pmd85_becker.h"

/* ---- log ------------------------------------------------------------------- */

static Pmd85LogSink g_log_sink = nullptr;
static void *g_log_user = nullptr;
static char g_last_error[512];

void pmd85host_set_log_sink(Pmd85LogSink sink, void *user)
{
    g_log_sink = sink;
    g_log_user = user;
}

static void host_log(int level, const char *fmt, ...)
{
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    if (level >= 2)
        snprintf(g_last_error, sizeof g_last_error, "%s", msg);
    if (g_log_sink) {
        g_log_sink(level, msg, g_log_user);
    } else {
        static const char *const tag[] = { "info", "warning", "error" };
        fprintf(stderr, "pmd85host: %s: %s\n",
                tag[level < 0 ? 0 : (level > 2 ? 2 : level)], msg);
    }
}

const char *pmd85host_last_error(void) { return g_last_error; }

/* ---- frame sink -------------------------------------------------------------- */

static Pmd85FrameSink g_frame_sink = nullptr;
static void *g_frame_user = nullptr;

void pmd85host_set_frame_sink(Pmd85FrameSink sink, void *user)
{
    g_frame_sink = sink;
    g_frame_user = user;
}

/* ---- audio ring ----------------------------------------------------------- */

#define AUDIO_RING_SAMPLES (PMD85HOST_AUDIO_RATE * 2 / 4)  /* 250 ms stereo */
static std::mutex g_audio_mtx;
static std::condition_variable g_audio_cv;
static int16_t g_audio_ring[AUDIO_RING_SAMPLES];
static size_t g_audio_head, g_audio_tail, g_audio_count;
static std::atomic<int> g_audio_active{1};

static void push_audio(const int16_t *interleaved, int nframes)
{
    std::lock_guard<std::mutex> lk(g_audio_mtx);
    for (int i = 0; i < nframes * 2; i++) {
        if (g_audio_count >= AUDIO_RING_SAMPLES) {
            /* overflow: drop the oldest to keep latency bounded */
            g_audio_head = (g_audio_head + 1) % AUDIO_RING_SAMPLES;
            g_audio_count--;
        }
        g_audio_ring[g_audio_tail] = interleaved[i];
        g_audio_tail = (g_audio_tail + 1) % AUDIO_RING_SAMPLES;
        g_audio_count++;
    }
    g_audio_cv.notify_all();
}

int pmd85host_fill_audio(int16_t *out, int max_samples)
{
    if (!out || max_samples <= 0) return 0;
    std::unique_lock<std::mutex> lk(g_audio_mtx);
    g_audio_cv.wait_for(lk, std::chrono::milliseconds(50), [&] {
        return !g_audio_active.load() || g_audio_count >= (size_t)max_samples;
    });
    int produced = 0;
    while (produced < max_samples && g_audio_count > 0) {
        out[produced++] = g_audio_ring[g_audio_head];
        g_audio_head = (g_audio_head + 1) % AUDIO_RING_SAMPLES;
        g_audio_count--;
    }
    lk.unlock();
    for (int i = produced; i < max_samples; i++) out[i] = 0;
    return max_samples;
}

void pmd85host_audio_set_active(int active)
{
    std::lock_guard<std::mutex> lk(g_audio_mtx);
    g_audio_active.store(active ? 1 : 0);
    g_audio_cv.notify_all();
}

void pmd85host_clear_audio(void)
{
    std::lock_guard<std::mutex> lk(g_audio_mtx);
    g_audio_head = g_audio_tail = g_audio_count = 0;
    g_audio_cv.notify_all();
}

/* ---- key queue ------------------------------------------------------------ */

struct KeyEvent { int down; int usage; };
static std::mutex g_key_mtx;
static std::vector<KeyEvent> g_key_queue;
static uint8_t g_key_held_ui[256];   /* what the UI side believes is down */

void pmd85host_inject_key(int down, int usage)
{
    if (usage <= 0 || usage > 255) return;
    std::lock_guard<std::mutex> lk(g_key_mtx);
    g_key_held_ui[usage] = down ? 1 : 0;
    if (g_key_queue.size() < 1024)
        g_key_queue.push_back({ down ? 1 : 0, usage });
}

void pmd85host_release_all_keys(void)
{
    std::lock_guard<std::mutex> lk(g_key_mtx);
    for (int u = 1; u < 256; u++) {
        if (g_key_held_ui[u]) {
            g_key_held_ui[u] = 0;
            g_key_queue.push_back({ 0, u });
        }
    }
}

int pmd85host_drain_keys(void (*sink)(int down, int usage))
{
    std::vector<KeyEvent> now, later;
    {
        std::lock_guard<std::mutex> lk(g_key_mtx);
        now.swap(g_key_queue);
    }
    uint8_t pressed[256] = { 0 };
    int delivered = 0;
    for (size_t i = 0; i < now.size(); i++) {
        const KeyEvent &e = now[i];
        if (!e.down && pressed[e.usage]) {
            /* pressed in this same drain: keep the release for the next frame
             * so the machine's keyboard scan sees the key at least once --
             * and everything after it too, to keep the order */
            later.assign(now.begin() + (long)i, now.end());
            break;
        }
        if (e.down) pressed[e.usage] = 1;
        sink(e.down, e.usage);
        delivered++;
    }
    if (!later.empty()) {
        std::lock_guard<std::mutex> lk(g_key_mtx);
        later.insert(later.end(), g_key_queue.begin(), g_key_queue.end());
        g_key_queue.swap(later);
    }
    return delivered;
}

/* ---- typing (paste) ------------------------------------------------------- */

/* Played under g_key_mtx, onto the same queue as the keyboard's events, so
 * the drain's "a key is seen for at least one frame" holds for them too.
 * They are not g_key_held_ui's: a focus change (release_all) leaves a paste
 * alone. */
#define TYPE_MAX_TAPS 65536
static std::deque<pmd85host_tap> g_type_q;
static pmd85host_tap g_type_cur;
static bool g_type_holding;
static int g_type_wait;          /* frames left in the current hold or gap */

int pmd85host_type(const pmd85host_tap *taps, int n)
{
    std::lock_guard<std::mutex> lk(g_key_mtx);
    int took = 0;
    for (; took < n && g_type_q.size() < TYPE_MAX_TAPS; took++)
        g_type_q.push_back(taps[took]);
    return took;
}

int pmd85host_type_pending(void)
{
    std::lock_guard<std::mutex> lk(g_key_mtx);
    return (int)g_type_q.size() + (g_type_holding ? 1 : 0);
}

static void type_release_locked(void)
{
    if (!g_type_holding) return;
    for (int i = 0; i < 2; i++)
        if (g_type_cur.keys[i]) g_key_queue.push_back({ 0, g_type_cur.keys[i] });
    g_type_holding = false;
}

void pmd85host_type_cancel(void)
{
    std::lock_guard<std::mutex> lk(g_key_mtx);
    type_release_locked();
    g_type_q.clear();
    g_type_wait = 0;
}

void pmd85host_type_service(void)
{
    std::lock_guard<std::mutex> lk(g_key_mtx);
    if (g_type_wait > 0 && --g_type_wait > 0) return;
    if (g_type_holding) {
        type_release_locked();
        g_type_wait = g_type_cur.gap;
        if (g_type_wait > 0) return;
    }
    if (g_type_q.empty()) return;
    /* the machine ignores its keyboard while Alt or Super is held: the
     * shortcut that pasted (Alt+V, Cmd+V) is let go of first */
    if (g_key_held_ui[0xE2] || g_key_held_ui[0xE3] || g_key_held_ui[0xE6] ||
        g_key_held_ui[0xE7])
        return;
    g_type_cur = g_type_q.front();
    g_type_q.pop_front();
    /* Shift (a modifier) first, so the scan never sees the key without it */
    for (int i = 0; i < 2; i++)
        if (g_type_cur.keys[i]) g_key_queue.push_back({ 1, g_type_cur.keys[i] });
    g_type_holding = true;
    g_type_wait = g_type_cur.hold > 0 ? g_type_cur.hold : 1;
}

/* ---- joystick / state atomics --------------------------------------------- */

static std::atomic<unsigned> g_joy[2];

/* PMD pixels the pointer moves for one step of the mouse: upstream's is one
 * (its screen multiplier); two felt right with PMD software -- half the speed. */
#define MOUSE_PIXELS_PER_STEP 2

/* The host pointer for the Mouse 602: written by any thread, taken by the
 * emulator thread once a frame (mouse_service). */
static std::mutex g_mouse_mtx;
static struct {
    int x, y;
    unsigned buttons;
    int inside;
    unsigned serial;       /* bumped by every pmd85host_mouse */
} g_mouse;

void pmd85host_mouse(int x, int y, unsigned buttons, int inside)
{
    std::lock_guard<std::mutex> lk(g_mouse_mtx);
    g_mouse.x = x;
    g_mouse.y = y;
    g_mouse.buttons = buttons;
    g_mouse.inside = inside;
    g_mouse.serial++;
}
static std::atomic<int> g_led{0};
static std::atomic<int> g_mega_page{-1};

void pmd85host_set_joystick(int port, unsigned bits)
{
    if (port == 0 || port == 1) g_joy[port].store(bits & 0x1F);
}

int pmd85host_led_state(void) { return g_led.load(std::memory_order_relaxed); }

static std::mutex g_matrix_mtx;
static uint8_t g_matrix[17];   /* KeyColumns[16], then ShiftStopCtrl */

static void matrix_store(const uint8_t *cols, uint8_t ssc)
{
    std::lock_guard<std::mutex> lk(g_matrix_mtx);
    if (cols) memcpy(g_matrix, cols, 16);
    else memset(g_matrix, 0, 16);
    g_matrix[16] = ssc;
}

void pmd85host_key_matrix(uint8_t cols[16], uint8_t *shift_stop_ctrl)
{
    std::lock_guard<std::mutex> lk(g_matrix_mtx);
    if (cols) memcpy(cols, g_matrix, 16);
    if (shift_stop_ctrl) *shift_stop_ctrl = g_matrix[16];
}
static std::atomic<int> g_mega_size{0};
int pmd85host_mega_page(void) { return g_mega_page.load(std::memory_order_relaxed); }
int pmd85host_mega_size(void) { return g_mega_size.load(std::memory_order_relaxed); }

/* ---- pending commands (UI -> emulator thread) ------------------------------ */

static std::mutex g_cmd_mtx;
static std::atomic<int> g_cmd_video{-1};    /* signal << 8 | monitor */
static std::atomic<int> g_cmd_levels{-1};   /* beeper << 16 | mif85 */
static std::atomic<int> g_cmd_keyboard{-1}; /* exchange_zy << 1 | numpad */
static bool g_cmd_reset;
static bool g_cmd_reconfig;
static bool g_cmd_peripherals;   /* g_cmd_config's peripherals, machine kept */
static pmd85host_config g_cmd_config;

void pmd85host_core_reset(void)
{
    std::lock_guard<std::mutex> lk(g_cmd_mtx);
    g_cmd_reset = true;
}

void pmd85host_set_video(int signal, int monitor)
{
    if (signal >= 0 && signal < PMD85_SIGNAL_COUNT &&
        monitor >= 0 && monitor < PMD85_MONITOR_COUNT)
        g_cmd_video.store(signal << 8 | monitor);
}

static int clamp_level(int v) { return v < 0 ? 0 : v > 400 ? 400 : v; }

void pmd85host_set_audio_levels(int beeper, int mif85)
{
    g_cmd_levels.store(clamp_level(beeper) << 16 | clamp_level(mif85));
}

void pmd85host_set_keyboard(int exchange_zy, int numpad)
{
    g_cmd_keyboard.store((exchange_zy ? 2 : 0) | (numpad ? 1 : 0));
}

void pmd85host_set_peripherals(const pmd85host_config *cfg)
{
    if (!cfg) return;
    std::lock_guard<std::mutex> lk(g_cmd_mtx);
    if (!g_cmd_reconfig)   /* a rebuild pending takes the config whole */
        g_cmd_config = *cfg;
    g_cmd_peripherals = true;
}

void pmd85host_core_reconfigure(const pmd85host_config *cfg)
{
    if (!cfg) return;
    std::lock_guard<std::mutex> lk(g_cmd_mtx);
    g_cmd_config = *cfg;
    g_cmd_reconfig = true;
}

/* ---- config defaults ------------------------------------------------------- */

void pmd85host_config_defaults(pmd85host_config *c)
{
    memset(c, 0, sizeof *c);
    c->model = PMD85_MODEL_2A;
    c->rom_module = PMD85_ROMMOD_NONE;
    c->becker_port = 11532;
    snprintf(c->becker_host, sizeof c->becker_host, "127.0.0.1");
    c->signal = PMD85_SIGNAL_BW;
    c->video_monitor = PMD85_MONITOR_BW;
    /* upstream's default "rgb" palette for CP_COLOR */
    c->attr[0] = LIME;
    c->attr[1] = RED;
    c->attr[2] = BLUE;
    c->attr[3] = FUCHSIA;
    c->volume = 96;
    c->beeper_level = 100;
    c->mif85_level = 100;
    c->exchange_zy = 1;
    c->numpad = 1;
    c->mato_ctrl = 1;
}

/* ---- debugger hook ---------------------------------------------------------- */

static Pmd85InstrHook g_instr_hook = nullptr;
static void *g_instr_hook_ctx = nullptr;

void pmd85host_set_instr_hook(Pmd85InstrHook hook, void *ctx)
{
    g_instr_hook_ctx = ctx;
    g_instr_hook = hook;
}

/* ======================================================================== */
/* The mixer: SoundDriver without SDL                                       */
/* ======================================================================== */

/* Upstream's SoundDriver, keeping its sample placement and fade-out exactly
 * (the PMD's beeper and tape signals are square waves whose edges land at the
 * T-state they happened; the fade-out stops a held level from turning into a
 * DC offset), but writing S16 into the host's ring instead of queueing U8 to
 * SDL. */
class PmdMixer
{
public:
    PmdMixer(int volume, int beeperLevel, int mifLevel)
        : mif85(false)
    { SetVolume(volume); SetLevels(beeperLevel, mifLevel); Clear(); }

    /* Percent, balanced: at 100 both sound about as loud. Against the plain
     * volume/128 the beeper is at half and the MIF 85 at double (what
     * FujiBlast was tuned to: the beeper's square wave is full swing, the
     * SAA1099's channels a fraction of its range each). */
    void SetLevels(int beeperLevel, int mifLevel)
    {
        beepLevel = beeperLevel;
        saaLevel = mifLevel;
    }

    void SetVolume(int vol)
    {
        totalVolume = vol & 0x7F;
        channelVolume = totalVolume / AUDIO_BEEP_CHANNELS;
        if (channelVolume == 0 && totalVolume > 0)
            channelVolume = 1;
        channelFadeout = channelVolume == 0 ? FADEOUT_RATE
                                            : FADEOUT_RATE / channelVolume;
    }

    void EnableMIF85(bool on) { mif85 = on; }

    void Clear()
    {
        saaIn[0] = saaIn[1] = saaOut[0] = saaOut[1] = 0;
        for (int c = 0; c < AUDIO_BEEP_CHANNELS; c++) {
            memset(&ch[c], 0, sizeof ch[c]);
        }
    }

    /* upstream SoundDriver::PrepareSample, connected to the beeper (SystemPIO)
     * and tape (IifTape) PrepareSample signals */
    void PrepareSample(int chn, bool state, int ticks)
    {
        if (chn < 0 || chn >= AUDIO_BEEP_CHANNELS) return;
        Channel &c = ch[chn];
        int val = state ? channelVolume : -channelVolume;
        if (c.oldVal == val)
            return;

        int curPos = (int)(((long long)ticks * SAMPS_PER_CPU_FRAME) / TCYCLES_PER_FRAME);
        for (int i = c.fillPos; i < curPos && i < SAMPS_PER_CPU_FRAME; i++)
            c.buf[i] = Fadeout(c);
        if (curPos >= 0 && curPos < SAMPS_PER_CPU_FRAME)
            c.buf[curPos] = (int8_t)val;

        c.fillPos = curPos + 1;
        c.curVal = val;
        c.oldVal = val;
    }

    /* upstream SoundDriver::PrepareBuffer: finish the frame, mix, push */
    void EndFrame()
    {
        int16_t out[SAMPS_PER_CPU_FRAME * 2];
        uint8_t saa[SAMPS_PER_CPU_FRAME * 2];
        bool haveSaa = mif85 && SAA1099 != nullptr;

        for (int c = 0; c < AUDIO_BEEP_CHANNELS; c++) {
            for (int i = ch[c].fillPos; i < SAMPS_PER_CPU_FRAME; i++)
                ch[c].buf[i] = Fadeout(ch[c]);
            ch[c].fillPos = 0;
        }
        if (haveSaa)
            SAA1099->GenerateMany(saa, SAMPS_PER_CPU_FRAME);

        for (int i = 0; i < SAMPS_PER_CPU_FRAME; i++) {
            /* SDL_MixAudioFormat scales by volume/128 */
            /* x volume/128, x level/100, at half (SetLevels) */
            int beep = (ch[0].buf[i] + ch[1].buf[i]) * totalVolume * beepLevel / 25600;
            int l = beep, r = beep;
            if (haveSaa) {
                /* The SAA1099's output only rises from 0 (0x80 here); the
                 * MIF 85's jack is AC-coupled, so its DC goes, as a ~7 Hz
                 * high-pass (Q8 sample, pole 0.999), which also gives a
                 * raised mif85_level the headroom on both sides. */
                int s[2];
                for (int k = 0; k < 2; k++) {
                    int x = ((int)saa[i * 2 + k] - 128) << 8;
                    saaOut[k] = x - saaIn[k] + (int)((long long)saaOut[k] * 1023 / 1024);
                    saaIn[k] = x;
                    /* x volume/128, x level/100, at double (SetLevels) */
                    s[k] = (int)((long long)saaOut[k] * totalVolume * saaLevel / (6400LL << 8));
                }
                l += s[0];
                r += s[1];
            }
            if (l > 127) l = 127;
            if (l < -128) l = -128;
            if (r > 127) r = 127;
            if (r < -128) r = -128;
            out[i * 2] = (int16_t)(l * 256);
            out[i * 2 + 1] = (int16_t)(r * 256);
        }
        push_audio(out, SAMPS_PER_CPU_FRAME);
    }

private:
    struct Channel {
        int8_t buf[SAMPS_PER_CPU_FRAME];
        int curVal, oldVal, fillPos, tick;
    };

    int8_t Fadeout(Channel &c)
    {
        c.tick += SAMPLE_TICK_INC;
        if (c.tick >= channelFadeout) {
            c.tick -= channelFadeout;
            if (c.curVal > 0) c.curVal--;
            else if (c.curVal < 0) c.curVal++;
        }
        return (int8_t)c.curVal;
    }

    Channel ch[AUDIO_BEEP_CHANNELS];
    int totalVolume, channelVolume, channelFadeout;
    int beepLevel, saaLevel;    /* percent, balanced (SetLevels) */
    int saaIn[2], saaOut[2];    /* the DC blocker, Q8 */
    bool mif85;
};

/* ======================================================================== */
/* The joystick: Joy4004482's GPIO side                                     */
/* ======================================================================== */

/* The 4004/482 interface puts the stick on a GPIO port, active low, and is
 * read when the CPU reads the port with the strobe in port C set. */
class PmdJoystick
{
public:
    PmdJoystick(IifGPIO *p, bool a, bool b) : pio(p), onA(a), onB(b)
    {
        if (onA) pio->OnCpuReadA.connect(&PmdJoystick::ReadA, this);
        if (onB) pio->OnCpuReadB.connect(&PmdJoystick::ReadB, this);
    }
    ~PmdJoystick()
    {
        pio->OnCpuReadA.disconnect(this);
        pio->OnCpuReadB.disconnect(this);
    }
    void ReadA()
    {
        BYTE v = 0xFF;
        if (pio->ReadByte(PP_PortC) & 0x10) v = (BYTE)~g_joy[0].load();
        pio->WriteByte(PP_PortA, v);
    }
    void ReadB()
    {
        BYTE v = 0xFF;
        if (pio->ReadByte(PP_PortC) & 0x01) v = (BYTE)~g_joy[1].load();
        pio->WriteByte(PP_PortB, v);
    }

private:
    IifGPIO *pio;
    bool onA, onB;
};

/* ======================================================================== */
/* The machine                                                              */
/* ======================================================================== */

static const DWORD k_palette[17] = {
    /* ScreenPMD85::InitPalette, as XRGB8888 */
    0x000000, 0xA00000, 0x00A000, 0xA0A000, 0x0000A0, 0xA000A0, 0x00A0A0, 0xA0A0A0,
    0xBFBFBF, 0xFF5050, 0x50FF50, 0xFFFF50, 0x5050FF, 0xFF50FF, 0x50FFFF, 0xFFFFFF,
    /* ours: a green monitor's phosphor at full brightness (on_monitor
     * scales it by luma: SILVER gives 0x26BF26) */
    0x33FF33,
};
enum { PHOSPHOR = 16 };

class PmdMachine
{
public:
    explicit PmdMachine(const pmd85host_config &c);
    ~PmdMachine();

    bool ok() const { return built; }
    void RunFrame();
    void TapeTraps(WORD pc);
    void SetVideo(int signal, int monitor)
    {
        cfg.signal = signal;
        cfg.video_monitor = monitor;
        SetColors();
    }
    void Reset() { cpu->DoReset(); }
    void SetPeripherals(const pmd85host_config &c);
    void SetKeyboard(int exchange_zy, int numpad)
    {
        cfg.exchange_zy = exchange_zy;
        cfg.numpad = numpad;
        systemPIO->exchZY = exchange_zy != 0;
        systemPIO->numpad = numpad != 0;
    }

    /* the keyboard state the SystemPIO scan reads (SDL_NUM_SCANCODES wide) */
    BYTE keyBuffer[SDL_NUM_SCANCODES];

    pmd85host_config cfg;
    TComputerModel model;
    ChipCpu8080 *cpu;
    ChipMemory *memory;
    SystemPIO *systemPIO;
    IifTimer *ifTimer;
    IifTape *ifTape;
    IifGPIO *ifGpio;
    Mif85 *mif85;
    Mouse602 *mouse;
    CSAASound *saa;     /* the SAA1099 that mif85 made (see ~PmdMachine) */
    Pmd32 *pmd32;
    RomModule *romModule;
    PmdMegaModule *megaModule;
    PmdBecker *becker;
    PmdJoystick *joystick;
    PmdMixer mixer;

    bool width384;
    bool blinkState;
    int blinkFrames;
    uint64_t frames;
    uint32_t fb[PMD85HOST_FB_WIDTH_MAX * PMD85HOST_FB_HEIGHT];

private:
    bool built;
    uint32_t pal[8];      /* attribute -> XRGB, through the monitor */
    bool blinkingEnabled;

    bool Build();
    void SetColors();
    void Render();
    void InsertRomPack();
    void InsertMegaModule();
public:
    int megaSize = 0;     /* the image InsertMegaModule put in, bytes */
private:
};

PmdMachine::PmdMachine(const pmd85host_config &c)
    : cfg(c), model((TComputerModel)c.model), cpu(nullptr), memory(nullptr),
      systemPIO(nullptr), ifTimer(nullptr), ifTape(nullptr), ifGpio(nullptr),
      mif85(nullptr), mouse(nullptr), saa(nullptr), pmd32(nullptr), romModule(nullptr), megaModule(nullptr),
      becker(nullptr), joystick(nullptr), mixer(c.volume, c.beeper_level, c.mif85_level), width384(false),
      blinkState(false), blinkFrames(0), frames(0), built(false),
      blinkingEnabled(false)
{
    memset(keyBuffer, 0, sizeof keyBuffer);
    memset(fb, 0, sizeof fb);
    memset(pal, 0, sizeof pal);
    if (model < CM_V1 || model > CM_LAST) model = CM_V2A;
    built = Build();
}

PmdMachine::~PmdMachine()
{
    /* the reverse of Build, mirroring TEmulator's destructor order */
    delete joystick;
    delete pmd32;  /* before ifGpio, whose signals it is connected to */
    if (mouse) {
        if (ifTimer) ifTimer->EnableMouse602(false);
        cpu->TCyclesListeners.disconnect(mouse);
        delete mouse;
    }
    if (ifTimer) ifTimer->EnableMIF85(false, nullptr);
    if (mif85) {
        /* Upstream keeps the chip in the global SAA1099: each Mif85 makes
         * one and deletes "the" one. A rebuild makes the new machine before
         * this one goes, so the global is the new machine's by now -- point
         * it at ours for the delete and give theirs back after. */
        CSAASound *current = SAA1099;
        SAA1099 = saa;
        delete mif85;
        SAA1099 = (current == saa) ? nullptr : current;
    }
    delete becker;
    delete romModule;  /* megaModule is the same object when present */
    delete cpu;
    delete systemPIO;
    delete ifTimer;
    if (ifTape) {
        if (ifTape->GetModel() == CM_MATO)
            delete (IifTapeMato *)ifTape;
        else
            delete (IifTapePMD85 *)ifTape;
    }
    delete ifGpio;
    delete memory;
}

/* The MIF 85, the Mouse 602, the PMD 32 and the joystick interface plugged
 * in or out of the running machine, no reset: as TEmulator::ConnectMIF85,
 * ConnectMouse602 and ConnectPMD32 do (upstream then presses RESET; here
 * the software running goes on, and what looks for a device when it starts
 * sees it at its next start). Each as Build connects it; the PMD 32 gets
 * the disks in its drives back, and takes GPIO port A from joystick 1. On
 * the frame thread, between frames. */
void PmdMachine::SetPeripherals(const pmd85host_config &c)
{
    const bool mifOn = c.mif85 && model <= CM_V3;
    const bool mouseOn = c.mouse602 && (model <= CM_V3 || model == CM_C2717);
    const bool pmd32On = c.pmd32 && ifGpio && (model <= CM_V3 || model == CM_C2717);
    const bool hadPmd32 = pmd32 != nullptr;

    /* As the real one: plugged back, a new chip, silent until a program sets
     * it up again (the SAA1099's sound and channel enables) -- one that did
     * so only at its start needs a restart to be heard. */
    if (mifOn != (mif85 != nullptr)) {
        if (mif85) {
            if (ifTimer) ifTimer->EnableMIF85(false, nullptr);
            mixer.EnableMIF85(false);
            cpu->RemoveDevice(MIF85_ADR);
            CSAASound *current = SAA1099;   /* see ~PmdMachine */
            SAA1099 = saa;
            delete mif85;
            SAA1099 = (current == saa) ? nullptr : current;
            mif85 = nullptr;
            saa = nullptr;
        } else {
            mif85 = new Mif85();
            saa = SAA1099;
            cpu->AddDevice(MIF85_ADR, MIF85_MASK, mif85, true);
            mixer.EnableMIF85(true);
            if (ifTimer) ifTimer->EnableMIF85(true, mif85);
        }
    }
    cfg.mif85 = c.mif85;

    if (mouseOn != (mouse != nullptr)) {
        if (mouse) {
            if (ifTimer) ifTimer->EnableMouse602(false);
            cpu->RemoveDevice(MOUSE_ADR);
            cpu->TCyclesListeners.disconnect(mouse);
            delete mouse;
            mouse = nullptr;
        } else {
            mouse = new Mouse602(MOUSE_PIXELS_PER_STEP);
            cpu->AddDevice(MOUSE_ADR, MOUSE_MASK, mouse, true);
            cpu->TCyclesListeners.connect(&Mouse602::MouseService, mouse);
            if (ifTimer) ifTimer->EnableMouse602(true);
        }
    }
    cfg.mouse602 = c.mouse602;

    if (pmd32On != hadPmd32) {
        if (pmd32) {
            /* it does not let go of the GPIO's signals itself (upstream's
             * ConnectPMD32 disconnects them too): a reset would call it */
            cpu->TCyclesListeners.disconnect(pmd32);
            ifGpio->OnBeforeResetA.disconnect(pmd32);
            ifGpio->OnAfterResetA.disconnect(pmd32);
            ifGpio->OnCpuWriteCWR.disconnect(pmd32);
            ifGpio->OnCpuWriteCH.disconnect(pmd32);
            delete pmd32;
            pmd32 = nullptr;
        } else {
            pmd32 = new Pmd32(ifGpio);
            cpu->TCyclesListeners.connect(&Pmd32::Disk32Service, pmd32);
            if (cfg.pmd32_sdroot[0])
                pmd32->SetExtraCommands(cfg.pmd32_extra != 0, cfg.pmd32_sdroot);
            for (int d = 0; d < 4; d++)   /* the drives as the disk commands left them */
                if (cfg.pmd32_drive[d][0])
                    pmd32->InsertDisk(DRIVE_A + d, cfg.pmd32_drive[d], cfg.pmd32_wp[d] != 0);
        }
    }
    cfg.pmd32 = c.pmd32;

    if (pmd32On != hadPmd32 || c.joystick_gpio0 != cfg.joystick_gpio0 ||
        c.joystick_gpio1 != cfg.joystick_gpio1) {
        delete joystick;
        joystick = nullptr;
        cfg.joystick_gpio0 = c.joystick_gpio0;
        cfg.joystick_gpio1 = c.joystick_gpio1;
        if (ifGpio && (cfg.joystick_gpio0 || cfg.joystick_gpio1))
            joystick = new PmdJoystick(ifGpio, cfg.joystick_gpio0 && !pmd32,
                                       cfg.joystick_gpio1 != 0);
    }
}

bool PmdMachine::Build()
{
    /* ---- TEmulator::SetComputerModel ---- */
    TTapeIfType tapeIfType = TIT_V1;
    if (model == CM_V1 || model == CM_ALFA)
        tapeIfType = TIT_V1;
    else if (model < CM_MATO || model == CM_ALFA2 || model == CM_C2717)
        tapeIfType = TIT_V2;

    std::vector<BYTE> romBuff(16 * KB, 0xFF);
    int fileSize = cfg.monitor[0] ? ReadFromFile(cfg.monitor, 0, 16 * KB, romBuff.data()) : -1;
    if (fileSize <= 0) {
        host_log(2, "cannot read the monitor ROM \"%s\"", cfg.monitor);
        return false;
    }

    fileSize = (fileSize + KB - 1) & ~(KB - 1);
    BYTE romSize = (BYTE)(fileSize / KB);
    if (romSize < 4) romSize = 4;
    if (romSize > 16) romSize = 16;

    switch (model) {
    case CM_V1:
    case CM_ALFA:
    case CM_ALFA2:
    case CM_V2:
        memory = new ChipMemory12(romSize);
        break;
    case CM_V2A:
        memory = cfg.ram256k ? (ChipMemory *)new ChipMemory2AEx(romSize)
                             : (ChipMemory *)new ChipMemory2A(romSize);
        break;
    case CM_V3:
        romSize = 8;
        memory = cfg.ram256k ? (ChipMemory *)new ChipMemory3Ex(romSize)
                             : (ChipMemory *)new ChipMemory3(romSize);
        break;
    case CM_MATO:
        romSize = 16;
        memory = new ChipMemoryMato(romSize, cfg.mato_allram64k != 0);
        break;
    case CM_C2717:
        romSize = 16;
        memory = new ChipMemoryC2717(romSize);
        memory->SetRemapped(true);
        break;
    default:
        return false;
    }

    if (model <= CM_V2A)
        memory->SetSplit8k(cfg.split8k != 0);

    cpu = new ChipCpu8080P(memory);

    systemPIO = new SystemPIO(model, memory);
    systemPIO->PrepareSample.connect(&PmdMixer::PrepareSample, &mixer);
    cpu->AddDevice(SYSTEM_PIO_ADR, SYSTEM_PIO_MASK, systemPIO, true);

    if (model != CM_MATO) {
        cpu->TCyclesListeners.connect(&SystemPIO::SoundService, systemPIO);

        ifGpio = new IifGPIO();
        cpu->AddDevice(IIF_GPIO_ADR, IIF_GPIO_MASK, ifGpio, true);

        ifTimer = new IifTimer(model, cpu);
        cpu->AddDevice(IIF_TIMER_ADR, IIF_TIMER_MASK, ifTimer, false);
        cpu->TCyclesListeners.connect(&IifTimer::ITimerService, ifTimer);
    }

    if (model == CM_MATO)
        ifTape = new IifTapeMato(systemPIO);
    else
        ifTape = new IifTapePMD85(model, tapeIfType);
    ifTape->PrepareSample.connect(&PmdMixer::PrepareSample, &mixer);

    if (model != CM_MATO) {
        PeripheralDevice *tapeDevice = dynamic_cast<PeripheralDevice *>((IifTapePMD85 *)ifTape);
        if (model == CM_ALFA || model == CM_ALFA2)
            cpu->AddDevice(IIF_TAPE_ADR_A, IIF_TAPE_MASK_A, tapeDevice, true);
        else
            cpu->AddDevice(IIF_TAPE_ADR, IIF_TAPE_MASK, tapeDevice, true);
    }

    if (model == CM_MATO) {
        cpu->TCyclesListeners.connect(&IifTapeMato::TapeClockService, (IifTapeMato *)ifTape);
    } else {
        IifTapePMD85 *tapeDevice = (IifTapePMD85 *)ifTape;
        if (model != CM_V1 && model != CM_ALFA) {
            int cnt = (model == CM_C2717) ? 0 : 1;
            ifTimer->Counters[cnt].OnOutChange.connect(&IifTapePMD85::TapeClockService23, tapeDevice);
        }
        cpu->TCyclesListeners.connect(&IifTapePMD85::TapeClockService123, tapeDevice);
    }

    if ((model == CM_V2A || model == CM_V3) && cfg.ram256k)
        cpu->AddDevice(MM256_REG_ADR, MM256_REG_MASK,
                       dynamic_cast<PeripheralDevice *>(memory), true);

    if (model != CM_C2717)
        systemPIO->width384 = 1;

    memory->PutRom(romBuff.data(), romSize * KB);

    /* ---- TEmulator::ConnectMIF85 ---- */
    if (cfg.mif85 && model <= CM_V3) {
        mif85 = new Mif85();
        saa = SAA1099;
        cpu->AddDevice(MIF85_ADR, MIF85_MASK, mif85, true);
        mixer.EnableMIF85(true);
        if (ifTimer) ifTimer->EnableMIF85(true, mif85);
    }

    /* ---- TEmulator::ConnectMouse602 ---- (timer 0's interrupt goes to it
     * rather than to the MIF 85 then, as upstream) */
    if (cfg.mouse602 && (model <= CM_V3 || model == CM_C2717)) {
        mouse = new Mouse602(MOUSE_PIXELS_PER_STEP);   /* positions come in PMD pixels */
        cpu->AddDevice(MOUSE_ADR, MOUSE_MASK, mouse, true);
        cpu->TCyclesListeners.connect(&Mouse602::MouseService, mouse);
        if (ifTimer) ifTimer->EnableMouse602(true);
    }

    /* ---- TEmulator::ConnectPMD32 ---- */
    if (cfg.pmd32 && ifGpio && (model <= CM_V3 || model == CM_C2717)) {
        pmd32 = new Pmd32(ifGpio);
        cpu->TCyclesListeners.connect(&Pmd32::Disk32Service, pmd32);
        if (cfg.pmd32_sdroot[0])
            pmd32->SetExtraCommands(cfg.pmd32_extra != 0, cfg.pmd32_sdroot);
        for (int d = 0; d < 4; d++) {
            if (cfg.pmd32_drive[d][0])
                pmd32->InsertDisk(DRIVE_A + d, cfg.pmd32_drive[d], cfg.pmd32_wp[d] != 0);
        }
    }

    /* ---- the joystick (GPIO 0 is the PMD 32's when that is connected) ---- */
    if (ifGpio && (cfg.joystick_gpio0 || cfg.joystick_gpio1))
        joystick = new PmdJoystick(ifGpio, cfg.joystick_gpio0 && !pmd32,
                                   cfg.joystick_gpio1 != 0);

    /* ---- the ROM module ---- */
    if (cfg.rom_module == PMD85_ROMMOD_PACK)
        InsertRomPack();
    else if (cfg.rom_module == PMD85_ROMMOD_MEGA)
        InsertMegaModule();

    /* ---- the Becker port ---- */
    if (cfg.becker) {
        becker = new PmdBecker(cfg.becker_host, cfg.becker_port);
        becker->SetMegaModule(megaModule);
        cpu->AddDevice(PMD85_BECKER_ADR, PMD85_BECKER_MASK, becker, true);
    }

    /* ---- the keyboard options (TEmulator::ProcessSettings, PS_CONTROLS) ---- */
    systemPIO->exchZY = cfg.exchange_zy != 0;
    systemPIO->numpad = cfg.numpad != 0;
    systemPIO->extMato = cfg.mato_ctrl != 0;

    SetColors();
    cpu->DoReset();
    return true;
}

void PmdMachine::InsertRomPack()
{
    /* TEmulator::InsertRomModule */
    romModule = new RomModule();
    cpu->AddDevice(ROM_MODULE_ADR, ROM_MODULE_MASK, romModule, true);
    romModule->RemoveRomPack();

    std::vector<BYTE> buff(ROM_PACK_SIZE);
    DWORD kBadr = 0;
    for (int i = 0; i < cfg.rmm_count && i < PMD85HOST_RMM_MAX && kBadr < ROM_PACK_SIZE_KB; i++) {
        long size = FileSize(cfg.rmm[i]);
        if (size <= 0) {
            host_log(1, "ROM module file not found: \"%s\"", cfg.rmm[i]);
            continue;
        }
        int sizeKB = (int)((size + KB - 1) / KB);
        if (kBadr + sizeKB > ROM_PACK_SIZE_KB)
            sizeKB = ROM_PACK_SIZE_KB - kBadr;
        memset(buff.data(), 0xFF, (size_t)sizeKB * KB);
        if (ReadFromFile(cfg.rmm[i], 0, sizeKB * KB, buff.data()) > 0)
            romModule->InsertRom((BYTE)kBadr, (BYTE)sizeKB, buff.data());
        kBadr += sizeKB;
    }
}

void PmdMachine::InsertMegaModule()
{
    /* TEmulator::InsertRomMegaModule */
    megaModule = new PmdMegaModule();
    romModule = megaModule;
    cpu->AddDevice(ROM_MODULE_ADR, ROM_MODULE_MASK, romModule, true);
    cpu->AddDevice(MEGA_MODULE_ADR, MEGA_MODULE_MASK, romModule, false);

    if (!cfg.mrm[0])
        return;  /* an empty MegaModule, for FujiNet to fill */
    long size = FileSize(cfg.mrm);
    if (size <= 0) {
        host_log(1, "MegaModule image not found: \"%s\"", cfg.mrm);
        return;
    }
    if (size > 8L * KB * KB) {
        host_log(1, "MegaModule image too large, truncated: \"%s\"", cfg.mrm);
        size = 8L * KB * KB;
    }
    std::vector<BYTE> buff((size_t)size, 0xFF);
    if (ReadFromFile(cfg.mrm, 0, (int)size, buff.data()) > 0) {
        megaModule->LoadImage((unsigned)size, buff.data());
        megaSize = (int)size;
    }
    else
        host_log(1, "cannot read the MegaModule image \"%s\"", cfg.mrm);
}

/* What a monitor makes of a colour: B&W and green show its luma (Rec.601);
 * a colour monitor shows it as it is. The stock picture's WHITE and SILVER
 * come out unchanged on B&W, and as the phosphor's full and half bright on
 * green. */
static uint32_t on_monitor(uint32_t rgb, int monitor)
{
    unsigned r = rgb >> 16 & 0xFF, g = rgb >> 8 & 0xFF, b = rgb & 0xFF;
    unsigned y = (299 * r + 587 * g + 114 * b + 500) / 1000;
    if (monitor == PMD85_MONITOR_COLOR)
        return rgb;
    if (monitor == PMD85_MONITOR_GREEN) {
        const uint32_t ph = k_palette[PHOSPHOR];
        return ((ph >> 16 & 0xFF) * y / 255) << 16 | ((ph >> 8 & 0xFF) * y / 255) << 8 |
               (ph & 0xFF) * y / 255;
    }
    return y << 16 | y << 8 | y;
}

void PmdMachine::SetColors()
{
    /* ScreenPMD85::SetColorProfile + SetColorAttr, then the monitor */
    BYTE cAttr[4], idx[8];
    for (int i = 0; i < 4; i++)
        cAttr[i] = (BYTE)((cfg.attr[i] >= 0 && cfg.attr[i] <= WHITE) ? cfg.attr[i] : WHITE);

    memset(idx, BLACK, sizeof idx);
    switch (cfg.signal) {
    default:
    case PMD85_SIGNAL_BW:   /* upstream's CP_STANDARD */
        idx[0] = WHITE;
        idx[1] = SILVER;
        idx[2] = WHITE;
        idx[3] = SILVER;
        blinkingEnabled = true;
        break;
    case PMD85_SIGNAL_RGBM: /* CP_COLOR */
        for (int i = 0; i < 4; i++)
            idx[i] = idx[i + 4] = cAttr[i];
        blinkingEnabled = false;
        break;
    case PMD85_SIGNAL_COLORACE:
        idx[0] = BLACK;
        idx[1] = RED;
        idx[2] = BLUE;
        idx[3] = FUCHSIA;
        idx[4] = LIME;
        idx[5] = YELLOW;
        idx[6] = AQUA;
        idx[7] = WHITE;
        blinkingEnabled = false;
        break;
    }
    for (int i = 0; i < 8; i++)
        pal[i] = on_monitor(k_palette[idx[i]], cfg.video_monitor);
}

void PmdMachine::Render()
{
    /* ScreenPMD85::FillBuffer, into XRGB8888 */
    const BYTE *vram = memory->GetVramPointer();
    if (!vram) return;

    bool colorace = (cfg.signal == PMD85_SIGNAL_COLORACE);
    uint32_t a[4] = { pal[0], pal[1], pal[2], pal[3] };
    if (blinkingEnabled && blinkState)
        a[2] = a[3] = 0;

    uint32_t *dst = fb;
    for (int line = 0; line < PMD85HOST_FB_HEIGHT; line++) {
        const BYTE *row = vram + line * 64;
        /* upstream counts h down from 255 and pairs a line with the one below
         * on odd h, the one above on even h */
        int h = PMD85HOST_FB_HEIGHT - 1 - line;
        for (int i = 0; i < 48; i++) {
            BYTE b = row[i];
            BYTE d = (BYTE)((b & 0xC0) >> 6);
            uint32_t c;
            if (colorace) {
                const BYTE *pair = (h & 1) ? row + 64 : row - 64;
                BYTE e = (BYTE)((pair[i] & 0xC0) >> 6);
                c = pal[d | e | ((d & e) ? 0 : 4)];
            } else if (!width384) {
                c = a[d];
            } else {
                c = a[0];
            }
            int bits = width384 ? 8 : 6;
            for (int k = 0; k < bits; k++)
                *dst++ = (b & (1 << k)) ? c : 0;
        }
    }
}

/* TEmulator::CpuTimerCallback's "tape flash loading - ROM entry-point
 * mappings": with a block prepared for flash load, a monitor's read-block
 * (8DC4h, EDC4h on the 85-3) or read-byte (8B6Ch / EB6Ch) routine is done
 * here at once -- the bytes into memory, CRC, registers and flags as the
 * routine leaves them -- and execution goes on at its RET. The ROM bytes
 * checked first keep it to the monitors it was written for. And the Mato's
 * tape write (8D6Ch), which upstream catches the same way. */
void PmdMachine::TapeTraps(WORD pc)
{
    WORD byte, hl, de, bc, tapeBlockLen, len, crc;
    BYTE *tapeBlock, val1, val2, val3;
    bool cy;

    if (ifTape->IsFlashLoadOn()) {
        /* block */
        if (pc == 0x8DC4 || (pc == 0xEDC4 && model == CM_V3)) {
            val1 = memory->ReadByte((pc & 0xFF00) | 0xD3);
            val2 = memory->ReadByte((pc & 0xFF00) | 0xE1);
            val3 = memory->ReadByte(0x8F89);
            if (((model != CM_MATO && val1 == 0x23 && val2 == 0xC9) ||
                 (model == CM_MATO && val1 == 0xD6 && val2 == 0x8F && val3 == 0xC9)) &&
                ifTape->GetTapeBlock(&tapeBlock, &tapeBlockLen) == true) {

                hl = cpu->GetHL();  /* HL = start address */
                de = cpu->GetDE();  /* DE = block length - 1 */
                bc = cpu->GetBC();  /* C = 0 check, C != 0 load */
                cy = ((bc & 0xFF) != 0);
                if (tapeBlock != NULL && (de + 2) <= tapeBlockLen) {
                    tapeBlockLen = (WORD)(de + 1);
                    crc = 0;
                    for (len = 0; len < tapeBlockLen; len++) {
                        if (cy == true)
                            memory->WriteByte(hl, *tapeBlock);
                        crc += *tapeBlock;
                        hl++;
                        tapeBlock++;
                    }
                    if (model == CM_V1)
                        byte = *tapeBlock;
                    else {
                        byte = 0;
                        hl -= tapeBlockLen;
                    }
                    tapeBlockLen++;
                    crc &= 0xFF;

                    cpu->SetHL(hl);
                    cpu->SetDE(0xFFFF);
                    cpu->SetBC((WORD)((crc << 8) | (bc & 0xFF)));
                    if (crc == *tapeBlock)
                        cpu->SetAF((WORD)((byte << 8) | FLAG_Z));
                    else
                        cpu->SetAF((WORD)((byte << 8) | FLAG_CY));
                    if (model == CM_MATO)
                        cpu->SetPC((WORD)0x8F89);
                    else
                        cpu->SetPC((WORD)((pc & 0xFF00) | 0xE1));

                    ifTape->AcceptTapeBlock(tapeBlockLen);
                }
            }
        }
        /* byte */
        else if ((pc == 0x8B6C || (pc == 0xEB6C && model == CM_V3)) &&
                 (model != CM_V1 && model != CM_ALFA && model != CM_MATO)) {
            val1 = memory->ReadByte(pc);
            val2 = memory->ReadByte((pc & 0xFF00) | 0x9B);
            if (val1 == 0xC5 && val2 == 0xC9) {
                BYTE b = 0;
                cy = ifTape->GetTapeByte(&b);
                cpu->SetAF((WORD)((b << 8) | ((cy == true) ? FLAG_CY : 0)));
                cpu->SetPC((WORD)((pc & 0xFF00) | 0x9B));
            }
        }
    }

    /* the tape write on Mato */
    if (model == CM_MATO && pc == 0x8D6C) {
        hl = cpu->GetHL();  /* HL = start address */
        de = cpu->GetDE();  /* DE = length - 1 */
        tapeBlockLen = (WORD)(de + 1);
        int pos = ifTape->GetSavedBlock(&tapeBlock);
        tapeBlock += pos;

        if (ifTape->GetTxState() == TP_TX_WAIT_HEAD && tapeBlockLen == 14) {
            *((WORD *)tapeBlock) = (WORD)63;
            tapeBlock += 2;
            for (int i = 0; i < 16; i++) *tapeBlock++ = 0xFF;
            for (int i = 0; i < 16; i++) *tapeBlock++ = 0;
            for (int i = 0; i < 16; i++) *tapeBlock++ = 0x55;
        } else {
            *((WORD *)tapeBlock) = (WORD)(tapeBlockLen + 1);
            tapeBlock += 2;
        }

        crc = 0;
        for (len = 0; len < tapeBlockLen; len++) {
            val1 = memory->ReadByte(hl);
            *tapeBlock = val1;
            crc += val1;
            hl++;
            tapeBlock++;
        }
        *tapeBlock = (BYTE)crc;

        ifTape->SetTxState((ifTape->GetTxState() == TP_TX_WAIT_HEAD) ? TP_TX_HEAD
                                                                     : TP_TX_BODY);
        cpu->SetHL((WORD)(hl + tapeBlockLen));
        cpu->SetDE((WORD)0);
        cpu->SetBC((WORD)(crc << 8));
        cpu->SetAF((WORD)0x0056);
        cpu->SetPC((WORD)0x8D93);
    }
}

void PmdMachine::RunFrame()
{
    /* ---- BaseTimerCallback: keyboard, Consul 384 mode ---- */
    systemPIO->ScanKeyboard(keyBuffer);
    {   /* what the Controllers window lights */
        BYTE *ssc = nullptr;
        BYTE *cols = systemPIO->GetKeyState(ssc);
        matrix_store(cols, ssc ? *ssc : 0);
    }
    {
        BYTE flag = systemPIO->width384;
        if ((flag & 1) && (bool)(flag & 0xFE) != width384) {
            width384 = (flag & 0xFE) != 0;
            systemPIO->width384 = (flag & 0xFE);
        }
    }

    if (becker) becker->FramePoll();

    /* ---- CpuTimerCallback ---- */
    const int tcpf = TCYCLES_PER_FRAME;
    do {
        WORD pc = cpu->GetPC();

        /* switch PMD 85-3 to the compatibility mode */
        if (pc == 0xE04C && model == CM_V3 && cfg.compat_mode && !memory->IsAllRAM())
            cpu->SetPC(0xFFF0);

        /* tape flash load and the Mato's tape save: before the debugger's
         * hook, which then sees where execution really goes on */
        if (ifTape && (ifTape->IsFlashLoadOn() || model == CM_MATO))
            TapeTraps(cpu->GetPC());

        /* The debugger's hook may park this thread (a breakpoint, a step);
         * the frame simply resumes from here when it lets go. */
        if (g_instr_hook)
            g_instr_hook(g_instr_hook_ctx, cpu->GetPC());

        cpu->DoInstruction();
    } while (cpu->GetTCycles() < tcpf);
    cpu->SetTCycles(cpu->GetTCycles() - tcpf);

    /* ---- the rest of BaseTimerCallback ---- */
    mixer.EndFrame();
    /* the blink attribute toggles every 500 ms (upstream counts wall-clock
     * milliseconds; counting frames is the same at 50 Hz, and stays right
     * when the machine runs slower or faster than real time) */
    if (++blinkFrames >= 25) {
        blinkFrames = 0;
        blinkState = !blinkState;
    }
    Render();
    frames++;
    if (g_frame_sink)
        g_frame_sink(fb, width384 ? 384 : 288, PMD85HOST_FB_HEIGHT, g_frame_user);
}

/* ======================================================================== */
/* The C API                                                                */
/* ======================================================================== */

static PmdMachine *g_machine = nullptr;

/* ---- the tape deck ----------------------------------------------------------- */

/* The deck's settings, through the shim's Emulator.h (TapeBrowser.cpp reads
 * them as Settings->TapeBrowser->...). */
static TSettings::SetTapeBrowser g_tape_settings = { false, true, false, AS_NEXTHEAD, nullptr };
static TSettings g_settings_object = { &g_tape_settings };
TSettings *Settings = &g_settings_object;

static TTapeBrowser *g_deck;              /* the emulator thread's */
static std::string g_tape_path;           /* the emulator thread's */
static std::atomic<int> g_tape_flash{1}, g_tape_sound{0};
static std::atomic<int> g_tape_autostop{AS_NEXTHEAD};

static std::mutex g_tape_state_mtx;       /* these two: */
static pmd85host_tape_state g_tape_state;
static std::vector<pmd85host_tape_block> g_tape_list;
static int g_tape_list_total = -1;        /* the emulator thread's */

struct TapeRequest {
    int cmd = 0;
    std::string path;
    int idx = -1;
    std::vector<int> sel;
    bool pending = false, done = false;
    int rc = -1;
    std::string err;
};
static std::mutex g_tape_caller_mtx;      /* one command at a time */
static std::mutex g_tape_req_mtx;
static std::condition_variable g_tape_req_cv;
static TapeRequest g_tape_req;

void pmd85host_tape_options(int flash, int sound)
{
    g_tape_flash.store(flash ? 1 : 0);
    g_tape_sound.store(sound ? 1 : 0);
}

void pmd85host_tape_autostop(int mode)
{
    g_tape_autostop.store(mode == PMD85_TAPE_STOP_END ? AS_OFF
                          : mode == PMD85_TAPE_STOP_MARKER ? AS_CURSOR : AS_NEXTHEAD);
}

static int tape_request(int cmd, const char *path, int idx, const int *sel, int nsel,
                        char *err, int errsz)
{
    std::lock_guard<std::mutex> one(g_tape_caller_mtx);
    std::unique_lock<std::mutex> lk(g_tape_req_mtx);
    g_tape_req = TapeRequest();
    g_tape_req.cmd = cmd;
    g_tape_req.path = path ? path : "";
    g_tape_req.idx = idx;
    if (sel && nsel > 0)
        g_tape_req.sel.assign(sel, sel + nsel);
    g_tape_req.pending = true;
    if (!g_tape_req_cv.wait_for(lk, std::chrono::seconds(1),
                                [] { return g_tape_req.done; })) {
        g_tape_req.pending = false;
        if (err && errsz > 0)
            snprintf(err, (size_t)errsz, "The PMD is not running (stopped, or "
                     "held by the debugger)");
        return -1;
    }
    if (err && errsz > 0)
        snprintf(err, (size_t)errsz, "%s", g_tape_req.err.c_str());
    return g_tape_req.rc;
}

int pmd85host_tape_command(int cmd, const char *path, char *err, int errsz)
{
    return tape_request(cmd, path, -1, nullptr, 0, err, errsz);
}

int pmd85host_tape_edit(int cmd, int idx, const int *sel, int nsel, char *err, int errsz)
{
    return tape_request(cmd, nullptr, idx, sel, nsel, err, errsz);
}

int pmd85host_tape_blocks(pmd85host_tape_block *out, int max, unsigned *serial)
{
    std::lock_guard<std::mutex> lk(g_tape_state_mtx);
    const int n = (int)g_tape_list.size();
    for (int i = 0; out && i < n && i < max; i++)
        out[i] = g_tape_list[i];
    if (serial) *serial = g_tape_state.list_serial;
    return n;
}

/* ---- the PMD 32's disks ---------------------------------------------------- */

struct DiskRequest {
    int cmd = 0, drive = 0, wp = 0;
    std::string path;
    bool pending = false, done = false;
    int rc = -1;
    std::string err;
};
static std::mutex g_disk_caller_mtx;      /* one command at a time */
static std::mutex g_disk_req_mtx;
static std::condition_variable g_disk_req_cv;
static DiskRequest g_disk_req;
static std::mutex g_disk_state_mtx;
static pmd85host_disk_state g_disk_state;

int pmd85host_disk_command(int cmd, int drive, const char *path, int wp, char *err, int errsz)
{
    std::lock_guard<std::mutex> one(g_disk_caller_mtx);
    std::unique_lock<std::mutex> lk(g_disk_req_mtx);
    g_disk_req = DiskRequest();
    g_disk_req.cmd = cmd;
    g_disk_req.drive = drive;
    g_disk_req.path = path ? path : "";
    g_disk_req.wp = wp ? 1 : 0;
    g_disk_req.pending = true;
    if (!g_disk_req_cv.wait_for(lk, std::chrono::seconds(1), [] { return g_disk_req.done; })) {
        g_disk_req.pending = false;
        if (err && errsz > 0)
            snprintf(err, (size_t)errsz, "The PMD is not running (stopped, or held by the debugger)");
        return -1;
    }
    if (err && errsz > 0)
        snprintf(err, (size_t)errsz, "%s", g_disk_req.err.c_str());
    return g_disk_req.rc;
}

void pmd85host_disk_state_get(pmd85host_disk_state *out)
{
    if (!out) return;
    std::lock_guard<std::mutex> lk(g_disk_state_mtx);
    *out = g_disk_state;
}

static int disk_run(PmdMachine *m, const DiskRequest &req, std::string &err)
{
    const int d = req.drive;
    if (d < 0 || d > 3) {
        err = "No such drive";
        return -1;
    }
    /* the config is what a rebuilt machine starts with, and the names shown */
    char *cpath = m->cfg.pmd32_drive[d];
    const size_t cmax = sizeof m->cfg.pmd32_drive[d];
    switch (req.cmd) {
    case PMD85_DISK_INSERT: {
        const char *p = req.path.c_str();
        if (!FileExists(p)) {
            err = "Cannot open " + req.path;
            return -1;
        }
        {   /* upstream opens an image read and write, protected or not */
            FILE *t = fopen(p, "rb+");
            if (!t) {
                err = req.path + " is read-only: copy it somewhere writable";
                return -1;
            }
            fclose(t);
        }
        if (m->pmd32) {
            int r = m->pmd32->InsertDisk(DRIVE_A + d, p, req.wp != 0);
            if (r != RESULT_OK) {
                m->pmd32->RemoveDisk(DRIVE_A + d);
                cpath[0] = '\0';
                err = "Cannot use " + req.path + " as a PMD 32 disk";
                return -1;
            }
        }
        snprintf(cpath, cmax, "%s", p);
        m->cfg.pmd32_wp[d] = req.wp;
        return 0;
    }
    case PMD85_DISK_EJECT:
        if (m->pmd32) m->pmd32->RemoveDisk(DRIVE_A + d);
        cpath[0] = '\0';
        return 0;
    case PMD85_DISK_PROTECT:
        if (m->pmd32) m->pmd32->SetWpDisk(DRIVE_A + d, req.wp != 0);
        m->cfg.pmd32_wp[d] = req.wp;
        return 0;
    }
    err = "Unknown disk command";
    return -1;
}

static void disk_publish(PmdMachine *m)
{
    pmd85host_disk_state st;
    memset(&st, 0, sizeof st);
    if (m) {
        st.present = m->pmd32 != nullptr;
        for (int d = 0; d < 4; d++) {
            snprintf(st.path[d], sizeof st.path[d], "%s", m->cfg.pmd32_drive[d]);
            st.wp[d] = m->cfg.pmd32_wp[d];
        }
        st.activity = m->pmd32 ? m->pmd32->diskIcon : 0;
    }
    std::lock_guard<std::mutex> lk(g_disk_state_mtx);
    g_disk_state = st;
}

/* the pending command, if any (emulator thread, between frames) */
static void disk_service(PmdMachine *m)
{
    DiskRequest req;
    {
        std::lock_guard<std::mutex> lk(g_disk_req_mtx);
        if (!g_disk_req.pending) return;
        req = g_disk_req;
        g_disk_req.pending = false;
    }
    std::string err;
    const int rc = disk_run(m, req, err);
    disk_publish(m);
    {
        std::lock_guard<std::mutex> lk(g_disk_req_mtx);
        g_disk_req.rc = rc;
        g_disk_req.err = err;
        g_disk_req.done = true;
    }
    g_disk_req_cv.notify_all();
}

void pmd85host_tape_state_get(pmd85host_tape_state *out)
{
    if (!out) return;
    std::lock_guard<std::mutex> lk(g_tape_state_mtx);
    *out = g_tape_state;
}

/* The deck onto a (new) machine's tape interface. Whatever was playing
 * stops: the interface it played into is gone. */
static void tape_attach(PmdMachine *m)
{
    if (!g_deck)
        g_deck = new TTapeBrowser();
    g_deck->playing = false;
    if (m && m->ifTape)
        g_deck->SetIfTape(m->ifTape);
}

/* Upstream's block list works on blocks marked selected; the UI's selection
 * is the one that counts, so the marks are set for an edit and cleared
 * after it. */
static void tape_select(TTapeBrowser *d, const std::vector<int> &sel)
{
    for (int i = 0; i < d->totalBlocks; i++)
        d->GetBlock(i)->selected = false;
    for (int i : sel)
        if (i >= 0 && i < d->totalBlocks) d->DoSelection(i, true);
    if (d->totalBlocks > 0)
        d->DoSelection(0, d->GetBlock(0)->selected);   /* recounts */
}

static int tape_index(TTapeBrowser *d, const TTapeBrowser::TAPE_BLOCK *b)
{
    for (int i = 0; b && i < d->totalBlocks; i++)
        if (d->GetBlock(i) == b) return i;
    return -1;
}

/* After blocks moved: the position and the marker go with their blocks
 * (upstream keeps the position's block, not its index). */
static void tape_relocate(TTapeBrowser *d, const TTapeBrowser::TAPE_BLOCK *cur,
                          const TTapeBrowser::TAPE_BLOCK *mark)
{
    int c = tape_index(d, cur), m = tape_index(d, mark);
    d->SetCurrentBlock(-1);
    d->SetCurrentBlock(c >= 0 ? c : (d->totalBlocks > 0 ? 0 : -1));
    d->stopBlockIdx = (m > d->currBlockIdx) ? m : -1;
}

static int tape_edit(TTapeBrowser *d, const TapeRequest &req, std::string &err)
{
    const int idx = req.idx;
    if (d->playing) {
        err = "Stop the tape first";
        return -1;
    }
    if (req.cmd != PMD85_TAPE_MARK && req.sel.empty() &&
        (idx < 0 || idx >= d->totalBlocks)) {
        err = "No such block";
        return -1;
    }
    switch (req.cmd) {
    case PMD85_TAPE_SEEK:
        d->SetCurrentBlock(idx);
        return 0;
    case PMD85_TAPE_MARK:
        if (idx >= 0 && (idx <= d->currBlockIdx || idx >= d->totalBlocks)) {
            err = "The STOP marker goes after the tape's position";
            return -1;
        }
        d->stopBlockIdx = idx < 0 ? -1 : idx;
        return 0;
    case PMD85_TAPE_DELETE: {
        tape_select(d, req.sel);
        TTapeBrowser::TAPE_BLOCK *mark = d->GetBlock(d->stopBlockIdx);
        const bool markGoes = mark && (req.sel.empty() ? d->stopBlockIdx == idx
                                                       : mark->selected);
        if (markGoes) mark = nullptr;
        d->DeleteSelected(req.sel.empty() ? idx : -1);
        tape_select(d, {});
        if (d->currBlockIdx < 0 || d->currBlockIdx >= d->totalBlocks) {
            /* the last block went: back to the start */
            d->SetCurrentBlock(-1);
            if (d->totalBlocks > 0) d->SetCurrentBlock(0);
        }
        {
            const int m = tape_index(d, mark);
            d->stopBlockIdx = (m > d->currBlockIdx) ? m : -1;
        }
        return 0;
    }
    case PMD85_TAPE_MOVE_UP:
    case PMD85_TAPE_MOVE_DOWN: {
        const bool up = req.cmd == PMD85_TAPE_MOVE_UP;
        tape_select(d, req.sel);
        int first = idx, last = idx, cursor = idx;
        if (!req.sel.empty()) {
            if (!d->Selection->continuity) {
                tape_select(d, {});
                err = "Only blocks next to each other move together";
                return -1;
            }
            first = d->Selection->first;
            last = d->Selection->last;
        }
        if ((up && first == 0) || (!up && last >= d->totalBlocks - 1)) {
            tape_select(d, {});
            err = up ? "Already at the top" : "Already at the bottom";
            return -1;
        }
        const TTapeBrowser::TAPE_BLOCK *cur = d->GetBlock(d->currBlockIdx);
        const TTapeBrowser::TAPE_BLOCK *mark = d->GetBlock(d->stopBlockIdx);
        d->MoveSelected(up, &cursor);
        tape_relocate(d, cur, mark);
        tape_select(d, {});
        return 0;
    }
    }
    err = "Unknown tape command";
    return -1;
}

static int tape_run(const TapeRequest &req, std::string &err)
{
    TTapeBrowser *d = g_deck;
    const int cmd = req.cmd;
    const std::string &path = req.path;
    int r;

    switch (cmd) {
    case PMD85_TAPE_LOAD:
        r = d->SetTapeFileName(path.c_str());
        if (r < 0 || d->totalBlocks == 0) {
            if (r >= 0) d->SetNewTape();
            err = (r < 0 && !FileExists(path.c_str())) ? "Cannot open " + path
                                                         : path + " is not a PMD 85 tape";
            g_tape_path.clear();
            return -1;
        }
        g_tape_path = path;
        if (r > 0) {
            err = "The tape's end is damaged; the blocks before it are in";
            return 1;
        }
        return 0;
    case PMD85_TAPE_EJECT:
        d->SetNewTape();
        g_tape_path.clear();
        return 0;
    case PMD85_TAPE_PLAY:
        if (d->totalBlocks == 0) {
            err = "No tape in the deck";
            return -1;
        }
        d->ActionPlay();
        return 0;
    case PMD85_TAPE_STOP:
        d->ActionStop();
        return 0;
    case PMD85_TAPE_REWIND:
        d->ActionStop();
        if (d->totalBlocks > 0)
            d->SetCurrentBlock(0);
        return 0;
    case PMD85_TAPE_SAVE: {
        if (d->totalBlocks == 0) {
            err = "Nothing on the tape to save";
            return -1;
        }
        /* TEmulator::SaveTape: written whole, then it is the tape */
        const int curr = d->currBlockIdx;
        r = d->SaveTape(path.c_str());
        if (r != 0) {
            err = r < 0 ? "Cannot write " + path : "Error writing " + path;
            return -1;
        }
        if (d->SetTapeFileName(path.c_str()) == 0)
            d->SetCurrentBlock(curr);
        g_tape_path = path;
        return 0;
    }
    case PMD85_TAPE_APPEND: {
        if (d->totalBlocks == 0) {   /* onto no tape: that is a load */
            TapeRequest load = req;
            load.cmd = PMD85_TAPE_LOAD;
            return tape_run(load, err);
        }
        const int before = d->totalBlocks;
        r = d->ImportFileName(path.c_str());
        if (r < 0 || d->totalBlocks == before) {
            err = (r < 0 && !FileExists(path.c_str())) ? "Cannot open " + path
                                                         : path + " is not a PMD 85 tape";
            return -1;
        }
        if (r > 0) {
            err = "The tape's end is damaged; the blocks before it are in";
            return 1;
        }
        return 0;
    }
    case PMD85_TAPE_SEEK:
    case PMD85_TAPE_MARK:
    case PMD85_TAPE_DELETE:
    case PMD85_TAPE_MOVE_UP:
    case PMD85_TAPE_MOVE_DOWN:
        return tape_edit(d, req, err);
    }
    err = "Unknown tape command";
    return -1;
}

static void tape_publish(void);

/* The pending command, if any (emulator thread, between frames). */
static void tape_service(void)
{
    TapeRequest req;
    {
        std::lock_guard<std::mutex> lk(g_tape_req_mtx);
        if (!g_tape_req.pending)
            return;
        req = g_tape_req;
        g_tape_req.pending = false;
    }
    std::string err;
    const int rc = g_deck ? tape_run(req, err) : -1;
    if (!g_deck) err = "No tape deck";
    tape_publish();   /* the caller sees the result when it returns */
    {
        std::lock_guard<std::mutex> lk(g_tape_req_mtx);
        g_tape_req.rc = rc;
        g_tape_req.err = err;
        g_tape_req.done = true;
    }
    g_tape_req_cv.notify_all();
}

static void tape_publish(void)
{
    pmd85host_tape_state st;
    memset(&st, 0, sizeof st);
    st.current = -1;
    if (g_deck) {
        TTapeBrowser *d = g_deck;
        st.blocks = d->totalBlocks;
        st.current = d->totalBlocks > 0 ? d->currBlockIdx : -1;
        st.playing = d->playing ? 1 : 0;
        st.recorded = d->tapeChanged ? 1 : 0;
        if (d->ProgressBar) {
            st.progress = d->ProgressBar->Position;
            st.progress_max = d->ProgressBar->Max;
        }
        TTapeBrowser::TAPE_BLOCK *b = d->GetBlock(st.current);
        if (b && b->cType) {
            char name[9];
            int n = 8;
            memcpy(name, b->cName, 8);
            while (n > 0 && (name[n - 1] == ' ' || name[n - 1] == '\0')) n--;
            name[n] = '\0';
            for (int i = 0; i < n; i++)
                if ((unsigned char)name[i] < 0x20 || (unsigned char)name[i] > 0x7E) name[i] = '?';
            snprintf(st.block, sizeof st.block, "%03u/%c %s", (unsigned)b->bNumber,
                     (b->cType >= 0x20 && b->cType < 0x7F) ? b->cType : '?', name);
        } else if (b) {
            snprintf(st.block, sizeof st.block, "..");
        }
        snprintf(st.path, sizeof st.path, "%s", g_tape_path.c_str());
        st.marker = (d->stopBlockIdx > st.current && d->stopBlockIdx < d->totalBlocks)
                    ? d->stopBlockIdx : -1;
    }
    std::lock_guard<std::mutex> lk(g_tape_state_mtx);
    st.list_serial = g_tape_state.list_serial;
    if (g_deck && (g_deck->shouldUpdateEntries || g_deck->totalBlocks != g_tape_list_total)) {
        /* upstream's own list (FillFileList), which is what its dialog shows */
        std::vector<TTapeBrowser::TDialogItem> items;
        g_deck->FillFileList(items);
        g_tape_list.clear();
        for (size_t i = 0; i < items.size(); i++) {
            const TTapeBrowser::TAPE_BLOCK *b = g_deck->GetBlock((int)i);
            pmd85host_tape_block blk;
            memset(&blk, 0, sizeof blk);
            for (size_t k = 0; k + 1 < sizeof blk.name && items[i].name[k]; k++) {
                const unsigned char ch = (unsigned char)items[i].name[k];
                blk.name[k] = (ch < 0x20 || ch > 0x7E) ? '?' : (char)ch;
            }
            for (size_t k = strlen(blk.name); k > 0 && blk.name[k - 1] == ' '; k--)
                blk.name[k - 1] = '\0';
            blk.number = (b && b->cType) ? b->bNumber : -1;
            blk.start = items[i].start;
            /* a header holds the length less one (MGSV's start,end) */
            blk.length = items[i].length + (b && b->cType ? 1 : 0);
            blk.bad = items[i].headCrcError ? 1 : 0;
            g_tape_list.push_back(blk);
        }
        g_deck->shouldUpdateEntries = false;
        g_tape_list_total = g_deck->totalBlocks;
        st.list_serial++;
    }
    g_tape_state = st;
}

/* what other threads may ask about, refreshed by the emulator thread after
 * every frame (the machine itself is the emulator thread's alone, and may be
 * replaced by a reconfiguration at any frame boundary) */
static std::atomic<int> g_link_up{0};
static std::atomic<int> g_rx_pending{0};
static std::atomic<int> g_rom_loads{0};
static std::atomic<int> g_rom_last{0};
static int g_rom_loads_base;  /* loads counted by machines already gone */

static void publish_state(PmdMachine *m)
{
    if (!m) {
        g_led.store(0);
        matrix_store(nullptr, 0);
        g_mega_page.store(-1);
        g_mega_size.store(0);
        g_link_up.store(0);
        g_rx_pending.store(0);
        return;
    }
    g_led.store(m->systemPIO ? m->systemPIO->ledState : 0);
    g_mega_page.store(m->megaModule ? m->megaModule->GetCurrentPage() : -1);
    {   /* what FujiNet loaded last, else the file it started with */
        int last = 0;
        const int loads = m->becker ? m->becker->RomLoads(&last) : 0;
        g_mega_size.store(!m->megaModule ? 0 : loads > 0 ? last : m->megaSize);
    }
    if (m->becker) {
        int last = 0;
        int loads = m->becker->RomLoads(&last);
        g_link_up.store(m->becker->LinkUp() ? 1 : 0);
        g_rx_pending.store(m->becker->RxPending());
        if (loads) {
            /* cumulative across machine rebuilds */
            g_rom_loads.store(g_rom_loads_base + loads);
            g_rom_last.store(last);
        }
    } else {
        g_link_up.store(0);
        g_rx_pending.store(0);
    }
}

PmdMachine *pmd85host_machine(void) { return g_machine; }

static void key_sink(int down, int usage)
{
    if (g_machine && usage > 0 && usage < SDL_NUM_SCANCODES)
        g_machine->keyBuffer[usage] = down ? 1 : 0;
}

int pmd85host_core_start(const pmd85host_config *cfg)
{
    pmd85host_core_stop();
    g_last_error[0] = '\0';
    {
        std::lock_guard<std::mutex> lk(g_cmd_mtx);
        g_cmd_reset = g_cmd_reconfig = g_cmd_peripherals = false;
    }
    {
        std::lock_guard<std::mutex> lk(g_key_mtx);
        g_key_queue.clear();
        g_type_q.clear();
        g_type_holding = false;
        g_type_wait = 0;
        memset(g_key_held_ui, 0, sizeof g_key_held_ui);
    }
    pmd85host_clear_audio();
    g_machine = new PmdMachine(*cfg);
    if (!g_machine->ok()) {
        delete g_machine;
        g_machine = nullptr;
        if (!g_last_error[0])
            snprintf(g_last_error, sizeof g_last_error, "the machine could not be built");
        return 0;
    }
    g_rom_loads_base = 0;
    g_rom_loads.store(0);
    g_rom_last.store(0);
    tape_attach(g_machine);
    publish_state(g_machine);
    tape_publish();
    disk_publish(g_machine);
    return 1;
}

void pmd85host_core_stop(void)
{
    delete g_machine;
    g_machine = nullptr;
    publish_state(nullptr);
    disk_publish(nullptr);
}

/* The latest pointer into the Mouse 602 (emulator thread, between frames).
 * Upstream's GUI hands it the position every frame the pointer is over the
 * screen, with +1 / -1 for a button pressed / released; the device queues a
 * quadrature cycle per pixel moved. A pointer that left the screen starts
 * afresh where it comes back (SetMouseArea forgets the old position), so
 * the PMD's pointer does not jump by the way it went round outside. */
static void mouse_service(PmdMachine *m)
{
    static unsigned seen, held;
    static int was_inside, last_x, last_y;
    static PmdMachine *for_machine;
    int x, y, inside;
    unsigned buttons, serial;
    {
        std::lock_guard<std::mutex> lk(g_mouse_mtx);
        x = g_mouse.x;
        y = g_mouse.y;
        buttons = g_mouse.buttons;
        inside = g_mouse.inside;
        serial = g_mouse.serial;
    }
    if (!m->mouse) {
        for_machine = nullptr;
        return;
    }
    if (for_machine != m) {          /* a new machine: a new mouse */
        for_machine = m;
        held = 0;
        was_inside = 0;
        seen = serial - 1;
    }
    if (serial == seen) return;
    seen = serial;
    if (!inside) {
        /* buttons let go where the pointer last was: no move */
        if (held && was_inside)
            m->mouse->SetMouseState(last_x, last_y, (held & PMD85_MOUSE_LEFT) ? -1 : 0,
                                    (held & PMD85_MOUSE_RIGHT) ? -1 : 0, 0);
        held = 0;
        was_inside = 0;
        return;
    }
    if (!was_inside) {
        /* the first position is the start: SetMouseState only notes it
         * (buttons and all), so it is given once on its own */
        m->mouse->SetMouseArea(MOUSE_PIXELS_PER_STEP);
        m->mouse->SetMouseState(x, y, 0, 0, 0);
        was_inside = 1;
    }
    last_x = x;
    last_y = y;
    /* upstream: the middle button presses both */
    if (buttons & PMD85_MOUSE_MIDDLE) buttons |= PMD85_MOUSE_LEFT | PMD85_MOUSE_RIGHT;
    {
        const unsigned on = buttons & ~held, off = held & ~buttons;
        m->mouse->SetMouseState(x, y,
            (on & PMD85_MOUSE_LEFT) ? 1 : (off & PMD85_MOUSE_LEFT) ? -1 : 0,
            (on & PMD85_MOUSE_RIGHT) ? 1 : (off & PMD85_MOUSE_RIGHT) ? -1 : 0, 0);
    }
    held = buttons;
}

void pmd85host_core_run_frame(void)
{
    bool reset = false, reconfig = false, peripherals = false;
    pmd85host_config cfg;
    {
        std::lock_guard<std::mutex> lk(g_cmd_mtx);
        reset = g_cmd_reset;
        reconfig = g_cmd_reconfig;
        peripherals = g_cmd_peripherals && !reconfig;
        if (reconfig || peripherals) cfg = g_cmd_config;
        g_cmd_reset = g_cmd_reconfig = g_cmd_peripherals = false;
    }
    if (reconfig) {
        PmdMachine *m = new PmdMachine(cfg);
        if (m->ok()) {
            /* keep the keys the user is holding across the rebuild */
            memcpy(m->keyBuffer, g_machine ? g_machine->keyBuffer : m->keyBuffer,
                   sizeof m->keyBuffer);
            g_rom_loads_base = g_rom_loads.load();
            tape_attach(m);
            delete g_machine;
            g_machine = m;
        } else {
            delete m;
            host_log(2, "reconfiguration failed; keeping the running machine");
        }
    }
    if (!g_machine) return;
    if (peripherals) g_machine->SetPeripherals(cfg);
    if (reset) g_machine->Reset();
    {
        int video = g_cmd_video.exchange(-1);
        if (video >= 0) g_machine->SetVideo(video >> 8, video & 0xFF);
        int levels = g_cmd_levels.exchange(-1);
        if (levels >= 0) g_machine->mixer.SetLevels(levels >> 16, levels & 0xFFFF);
        int keyboard = g_cmd_keyboard.exchange(-1);
        if (keyboard >= 0) g_machine->SetKeyboard(keyboard >> 1, keyboard & 1);
    }

    mouse_service(g_machine);
    disk_service(g_machine);

    g_tape_settings.flash = g_tape_flash.load() != 0;
    g_tape_settings.monitoring = g_tape_sound.load() != 0;
    g_tape_settings.autoStop = (TAutoStopType)g_tape_autostop.load();
    tape_service();

    pmd85host_type_service();
    pmd85host_drain_keys(key_sink);
    g_machine->RunFrame();
    publish_state(g_machine);
    tape_publish();
    disk_publish(g_machine);
}

void pmd85host_set_becker_trace(Pmd85BeckerTrace fn) { PmdBecker::SetTrace(fn); }
void pmd85host_set_dbc_trace(Pmd85DbcTrace fn) { PmdBecker::SetDbcTrace(fn); }

int pmd85host_becker_link_up(void) { return g_link_up.load(); }

int pmd85host_becker_rx_pending(void) { return g_rx_pending.load(); }

int pmd85host_becker_rom_loads(int *last_size)
{
    if (last_size) *last_size = g_rom_last.load();
    return g_rom_loads.load();
}

/* ======================================================================== */
/* The debugger's view (pmd85_host_internal.h). Emulator thread, or parked. */

int pmd85host_dbg_cpu(pmd85host_cpu *out)
{
    PmdMachine *m = g_machine;
    BYTE st[16];
    if (!out) return 0;
    memset(out, 0, sizeof *out);
    if (!m || !m->cpu) return 0;
    m->cpu->GetChipState(st);
    out->iff = (st[0] & 1) != 0;
    out->halt = (st[0] & 8) != 0;
    out->inta = (st[0] & 16) != 0;
    out->af = m->cpu->GetAF();
    out->bc = m->cpu->GetBC();
    out->de = m->cpu->GetDE();
    out->hl = m->cpu->GetHL();
    out->sp = m->cpu->GetSP();
    out->pc = m->cpu->GetPC();
    return 1;
}

int pmd85host_dbg_cpu_set(const pmd85host_cpu *in)
{
    PmdMachine *m = g_machine;
    if (!m || !m->cpu || !in) return 0;
    m->cpu->SetAF(in->af);
    m->cpu->SetBC(in->bc);
    m->cpu->SetDE(in->de);
    m->cpu->SetHL(in->hl);
    m->cpu->SetSP(in->sp);
    m->cpu->SetPC(in->pc);
    return 1;
}

int pmd85host_dbg_peek(uint16_t addr)
{
    PmdMachine *m = g_machine;
    if (!m || !m->memory) return -1;
    return m->memory->ReadByte(addr);   /* a plain pointer read, no side effect */
}

/* Whether a read at addr is served from the ROM image. ChipMemory keeps
 * the answer behind protected members (GetMemState says "read/write" where
 * reads come from ROM and writes go to the RAM below, as on the 2A's
 * monitor), so this asks through a derived view of the same object -- the
 * memory classes stay unmodified. */
class PmdMemProbe : public ChipMemory {
public:
    static bool ReadsRom(ChipMemory *mem, int addr)
    {
        PmdMemProbe *m = static_cast<PmdMemProbe *>(mem);
        BYTE *p = nullptr;
        if (m->FindPointer(addr, 1, OP_READ, &p) < 1 || !p || !m->memROM)
            return false;
        return p >= m->memROM && p < m->memROM + m->sizeROM;
    }
};

int pmd85host_dbg_mem_state(uint16_t addr)
{
    PmdMachine *m = g_machine;
    BYTE st = 0;
    if (!m || !m->memory) return 0;
    m->memory->GetMemState(addr, &st, nullptr);
    return (st & MA_RO ? PMD85HOST_MEM_R : 0) | (st & MA_WO ? PMD85HOST_MEM_W : 0) |
           (st & MA_VRAM ? PMD85HOST_MEM_VRAM : 0) |
           (st & MA_VRAM_B ? PMD85HOST_MEM_VRAM_ASIDE : 0) |
           ((st & MA_RO) && PmdMemProbe::ReadsRom(m->memory, addr) ? PMD85HOST_MEM_ROM : 0);
}

int pmd85host_dbg_poke(uint16_t addr, uint8_t value)
{
    PmdMachine *m = g_machine;
    int st = pmd85host_dbg_mem_state(addr);
    /* where reads come from ROM a write would land unseen in the RAM below */
    if (!m || !m->memory || !(st & PMD85HOST_MEM_W) || (st & PMD85HOST_MEM_ROM)) return 0;
    m->memory->WriteByte(addr, value);
    return 1;
}

int pmd85host_dbg_clock(uint64_t *tstates, uint64_t *frame, int *in_frame)
{
    PmdMachine *m = g_machine;
    int t;
    if (!m || !m->cpu) return 0;
    t = m->cpu->GetTCycles();
    if (tstates) *tstates = m->frames * (uint64_t)TCYCLES_PER_FRAME + (uint64_t)(t > 0 ? t : 0);
    if (frame) *frame = m->frames;
    if (in_frame) *in_frame = t;
    return 1;
}

void *pmd85host_machine_ptr(void)
{
    return g_machine;
}

int pmd85host_dbg_model(void)
{
    PmdMachine *m = g_machine;
    return m ? (int)m->model : -1;
}

/* The decode table: the conditions of Build(), in the order it adds the
 * devices, which is the order the CPU's FindDevice walks them. */
int pmd85host_port_devs(pmd85host_port_dev *out, int max)
{
    static const char *const sys[4] = { "SYS PIO PA", "SYS PIO PB", "SYS PIO PC", "SYS PIO CWR" };
    static const char *const rom[4] = { "ROM PIO PA", "ROM PIO PB", "ROM PIO PC", "ROM PIO CWR" };
    static const char *const gpio[4] = { "GPIO PA", "GPIO PB", "GPIO PC", "GPIO CWR" };
    static const char *const pit[4] = { "PIT CT0", "PIT CT1", "PIT CT2", "PIT CWR" };
    static const char *const usart[2] = { "USART data", "USART cmd/status" };
    static const char *const mm256[1] = { "MM256 page" };
    static const char *const mif85[4] = { "MIF 85", "MIF 85", "MIF 85", "MIF 85" };
    static const char *const mouse[1] = { "Mouse 602" };
    static const char *const becker[2] = { "BECKER status", "BECKER data" };
    static const char *const mega[1] = { "MEGA page" };
    PmdMachine *m = g_machine;
    TComputerModel model;
    int n = 0;

    if (!m || !out || max <= 0) return 0;
    model = m->model;
#define DEV(nm, mk, ad, rg, names) do { \
        if (n < max) { \
            out[n].name = nm; out[n].mask = (uint8_t)(mk); out[n].adr = (uint8_t)(ad); \
            out[n].reg = (uint8_t)(rg); out[n].regs = names; n++; \
        } } while (0)
    /* the register bits: those the chip reads that its mask leaves free */
    DEV("SYS PIO", SYSTEM_PIO_MASK, SYSTEM_PIO_ADR, 3, sys);
    if (m->ifGpio) DEV("GPIO", IIF_GPIO_MASK, IIF_GPIO_ADR, 3, gpio);
    if (m->ifTimer) DEV("PIT", IIF_TIMER_MASK, IIF_TIMER_ADR, 3, pit);
    if (model != CM_MATO) {
        if (model == CM_ALFA || model == CM_ALFA2)
            DEV("USART", IIF_TAPE_MASK_A, IIF_TAPE_ADR_A, IIF_TAPE_REG_MASK_A & ~IIF_TAPE_MASK_A & 0xFF,
                usart);
        else
            DEV("USART", IIF_TAPE_MASK, IIF_TAPE_ADR, IIF_TAPE_REG_MASK & ~IIF_TAPE_MASK & 0xFF, usart);
    }
    if ((model == CM_V2A || model == CM_V3) && m->cfg.ram256k) DEV("MM256", 0xFF, MM256_REG_ADR, 0, mm256);
    if (m->mif85) DEV("MIF 85", MIF85_MASK, MIF85_ADR, MIF85_REG_MASK & ~MIF85_MASK & 0xFF, mif85);
    if (m->mouse) DEV("Mouse 602", MOUSE_MASK, MOUSE_ADR, 0, mouse);
    if (m->becker) DEV("BECKER", PMD85_BECKER_MASK, PMD85_BECKER_ADR, 1, becker);
    if (m->romModule) DEV("ROM PIO", ROM_MODULE_MASK, ROM_MODULE_ADR, 3, rom);
    if (m->megaModule) DEV("MEGA", 0xFF, MEGA_MODULE_ADR, 0, mega);
#undef DEV
    return n;
}

const char *pmd85host_port_name(uint8_t port)
{
    pmd85host_port_dev devs[PMD85HOST_PORT_DEVS_MAX];
    const int n = pmd85host_port_devs(devs, PMD85HOST_PORT_DEVS_MAX);
    for (int i = 0; i < n; i++)
        if ((port & devs[i].mask) == devs[i].adr)
            return devs[i].regs[port & devs[i].reg];
    return nullptr;
}

static void pio_state(ChipPIO8255 *pio, pmd85debug_pio *out)
{
    BYTE st[16];
    memset(out, 0, sizeof *out);
    if (!pio) return;
    pio->GetChipState(st, true);
    out->valid = 1;
    out->cwr = st[0];
    out->c = st[1];
    out->b = st[2];
    out->a = st[3];
    out->inte = st[4];
    out->in_c = st[5];
    out->in_b = st[6];
    out->in_a = st[8];
}

int pmd85host_dbg_io(pmd85debug_io *out)
{
    PmdMachine *m = g_machine;
    if (!out) return 0;
    memset(out, 0, sizeof *out);
    out->mm256 = -1;
    out->mega_page = -1;
    if (!m) return 0;
    out->model = (int)m->model;
    pio_state(m->systemPIO, &out->sys);
    pio_state(m->ifGpio, &out->gpio);
    pio_state(m->romModule, &out->rom);
    if (m->ifTimer)
        for (int i = 0; i < 3; i++) {
            const auto &c = m->ifTimer->Counters[i];
            out->pit[i].valid = 1;
            out->pit[i].cwr = c.CWR;
            out->pit[i].init = c.InitValue;
            out->pit[i].value = c.CounterValue;
            out->pit[i].gate = c.Gate;
            out->pit[i].out = c.Out;
            out->pit[i].counting = c.Counting;
        }
    if (m->ifTape && m->model != CM_MATO) {
        BYTE st[16];
        ((IifTapePMD85 *)m->ifTape)->GetChipState(st, true);
        out->usart_valid = 1;
        out->usart_mode = st[0];
        out->usart_command = st[3];
        out->usart_status = st[4];
    }
    if ((m->model == CM_V2A || m->model == CM_V3) && m->cfg.ram256k)
        out->mm256 = m->memory->GetPage();
    out->mega_page = m->megaModule ? m->megaModule->GetCurrentPage() : -1;
    out->allram = m->memory->IsAllRAM();
    out->remapped = m->memory->IsRemapped();
    out->in_reset = m->memory->IsInReset();
    out->led = m->systemPIO ? m->systemPIO->ledState : 0;
    out->becker = m->becker != nullptr;
    if (m->becker) {
        out->becker_link = m->becker->LinkUp() ? 1 : 0;
        out->becker_rx = m->becker->RxPending();
    }
    out->mif85 = m->mif85 != nullptr;
    out->pmd32 = m->pmd32 != nullptr;
    return 1;
}
