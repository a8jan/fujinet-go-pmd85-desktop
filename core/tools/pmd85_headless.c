/*
 * pmd85-headless: a PMD 85 with no window, for scripted runs of a program
 * (rigs, profiling, soak tests). The machine runs in real time, with its own
 * in-process FujiNet on the Becker port (as the app's, on ports of its own),
 * so a networked program sees the network as it would in the app.
 *
 * Usage: the text of `usage` below (pmd85-headless --help). FujiNet: in a
 * macOS app bundle (Contents/MacOS/pmd85-headless) the bundle's own; else
 * the runtime a build made in the source tree (tools/fujinet/work/out);
 * else the installed one, found as the app finds it.
 *
 * Copyright (C) 2026 FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <sys/stat.h>
#if defined(_WIN32)
/* The Windows build (MinGW-w64): Winsock for the free-port probe, the temp
 * folder from GetTempPath, the runtime beside the exe as the app has it. */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <direct.h>
#include <windows.h>
#define getcwd _getcwd
#define sock_close closesocket
/* not in Microsoft's C runtime */
static char *strndup(const char *s, size_t n)
{
    size_t len = strnlen(s, n);
    char *d = malloc(len + 1);
    if (d) {
        memcpy(d, s, len);
        d[len] = 0;
    }
    return d;
}
#else
#include <unistd.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#define sock_close close
#endif
#include <pthread.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

#include "pmd85debug.h"
#include "pmd85session.h"

#ifndef PMD85_DEV_FUJINET_OUT
#define PMD85_DEV_FUJINET_OUT ""
#endif

static const char usage[] =
    "pmd85-headless: a PMD 85 with no window, in real time, with its own\n"
    "in-process FujiNet, for scripted runs of a program.\n"
    "\n"
    "  pmd85-headless [options] [events]\n"
    "\n"
    "  --model 1|2|2A|3|mato|alfa|alfa2|c2717  the machine (2A): the PMD 85s,\n"
    "                         Mato, Didaktik Alfa and Alfa 2, Consul 2717\n"
    "  --colors bw|green|rgbm|colorace  the picture (bw): the B&W signal on a\n"
    "                         B&W or green monitor, or a colour signal on a\n"
    "                         colour monitor\n"
    "  --monitor bw|green|color  then another monitor for that signal\n"
    "  --mif85                the MIF 85 music interface fitted (SAA1099, ports ECh-EFh)\n"
    "  --module none|basic|fujinet  the ROM module (none: the bare monitor):\n"
    "                         the model's BASIC-G, or the FujiNet CONFIG loader\n"
    "  --load FILE[@ADDR]     a raw image into RAM at ADDR (hex, 0000), once the\n"
    "                         monitor is up; several may be given\n"
    "  --pc ADDR [--sp ADDR]  where it starts (the first --load's address)\n"
    "  --symbols FILE         a z88dk .map / EQU listing for the debugger\n"
    "  --frames N             run N frames (20 ms each) after the start (500)\n"
    "  --no-fujinet           no FujiNet (the Becker port stays down)\n"
    "  --fujinet HOST:PORT    an external FujiNet instead of the in-process one\n"
    "  --fujinet-log FILE     the in-process FujiNet's log, at the end\n"
    "  --set KEY=VALUE        a setting (settings.ini's), before the start:\n"
    "                         beeper_level=50, mif85_level=150\n"
    "  --wav FILE             the sound, from the start to the end, as a WAV\n"
    "                         (44100 Hz, stereo, 16-bit)\n"
    "\n"
    "Events, at a frame counted from the program's start:\n"
    "\n"
    "  --key F:KEY[:HOLD]     press KEY for HOLD frames (3): a character, or\n"
    "                         LEFT RIGHT UP DOWN SPACE EOL (Return) DEL (BackSpace)\n"
    "                         HOME END INSERT ESC (STOP) SHIFT, F1..F12 (the\n"
    "                         PMD's K0..K11)\n"
    "  --type F:TEXT          type TEXT, a key each 6 frames\n"
    "  --paste F:TEXT         paste TEXT as the app's Paste does: each\n"
    "                         character on its PMD key, with Shift; \\n is\n"
    "                         a line end (EOL), \\\\ a backslash\n"
    "  --paste-file F:FILE    paste the text of FILE\n"
    "  --shot F:FILE          the screen as a PPM (P6, 288x256 or 384x256)\n"
    "  --cmd F:COMMAND        a debugger console command (the machine paused\n"
    "                         for it), its output on stdout: \"mem _counter 4\",\n"
    "                         \"regs\", \"profile 30\"...\n"
    "  --profile F            from frame F, count T-states by address (the\n"
    "                         debugger's profiler); --cmd \"profile N\" shows them,\n"
    "                         and the report is printed at the end\n"
    "  --trace-out F:FILE     the debugger's instruction trace (on from the\n"
    "                         start: the last 65536 instructions) as text,\n"
    "                         oldest first: \"T-STATES PC\" (decimal, hex)\n"
    "  --profile-out FILE     at the end, the raw profile: \"ADDR T-STATES\" (hex,\n"
    "                         decimal) for every address that ran\n"
    "\n"
    "Exits 0, or 1 with a message when the machine or FujiNet does not start.\n";

enum { EV_KEY_UP, EV_KEY_DOWN, EV_SHOT, EV_CMD, EV_PROFILE, EV_TRACE, EV_PASTE };

typedef struct {
    long frame;
    int kind;
    int order;              /* on the command line: ties keep it */
    uint32_t keysym, unicode;
    char *text;
} event;

static event *evs;
static int nev, cap;

static void die(const char *fmt, const char *arg);

/* --paste's TEXT: \n is a line end, \\ a backslash. */
static char *unescape(const char *t)
{
    char *out = malloc(strlen(t) + 1), *o = out;
    if (!out) die("%s", "out of memory");
    for (; *t; t++) {
        if (t[0] == '\\' && t[1] == 'n') { *o++ = '\n'; t++; }
        else if (t[0] == '\\' && t[1] == '\\') { *o++ = '\\'; t++; }
        else *o++ = *t;
    }
    *o = 0;
    return out;
}

static char *read_text(const char *path)
{
    FILE *f = fopen(path, "rb");
    char *buf;
    long n;
    if (!f) die("cannot read %s", path);
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = malloc((size_t)n + 1);
    if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n) die("cannot read %s", path);
    buf[n] = 0;
    fclose(f);
    return buf;
}

static void add_ev(long frame, int kind, uint32_t keysym, uint32_t unicode, const char *text)
{
    if (nev == cap) {
        cap = cap ? cap * 2 : 64;
        evs = realloc(evs, (size_t)cap * sizeof *evs);
        if (!evs) { perror("realloc"); exit(1); }
    }
    evs[nev] = (event){ frame, kind, nev, keysym, unicode, text ? strdup(text) : NULL };
    nev++;
}

static int ev_cmp(const void *left, const void *right)
{
    const event *a = left, *b = right;
    if (a->frame != b->frame)
        return a->frame < b->frame ? -1 : 1;
    if (a->kind != b->kind)     /* a release before a press at the same frame, */
        return a->kind - b->kind;
    return a->order - b->order; /* else as given (qsort is not stable) */
}

/* The in-process FujiNet takes over fds 1 and 2 for its console log (every
 * line comes back on stderr as "[fujinet] ..."), so the results and the
 * tool's own messages go through copies of the real ones, made before it
 * starts: results on stdout, messages on stderr, as a script expects. */
static FILE *out_f, *err_f;

static void keep_std_streams(void)
{
    int o = dup(STDOUT_FILENO), e = dup(STDERR_FILENO);
    out_f = o >= 0 ? fdopen(o, "w") : NULL;
    err_f = e >= 0 ? fdopen(e, "w") : NULL;
    if (!out_f)
        out_f = stdout;
    if (!err_f)
        err_f = stderr;
    setvbuf(out_f, NULL, _IOLBF, 0);
    setvbuf(err_f, NULL, _IONBF, 0);
}

static void die(const char *fmt, const char *arg);

/* the session may change directory: every path absolute first */
static const char *abs_path(const char *p)
{
    char cwd[1024], *r;
#if defined(_WIN32)
    if ((p[0] && p[1] == ':') || p[0] == '\\' || p[0] == '/')
        return p;
#else
    if (p[0] == '/')
        return p;
#endif
    if (!getcwd(cwd, sizeof cwd) || !(r = malloc(strlen(cwd) + strlen(p) + 2)))
        return p;
    sprintf(r, "%s/%s", cwd, p);
    return r;
}

static void die(const char *fmt, const char *arg)
{
    FILE *e = err_f ? err_f : stderr;
    fprintf(e, "pmd85-headless: ");
    fprintf(e, fmt, arg);
    fputc('\n', e);
    exit(1);
}

static void nap_ms(int ms)
{
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

/* "LEFT", "F3", "a" -> an X keysym and its unicode; 0 if unknown */
static int keysym_of(const char *name, uint32_t *sym, uint32_t *uni)
{
    static const struct { const char *name; uint32_t sym; } named[] = {
        { "LEFT", 0xFF51 }, { "UP", 0xFF52 }, { "RIGHT", 0xFF53 }, { "DOWN", 0xFF54 },
        { "SPACE", 0x20 }, { "EOL", 0xFF0D }, { "RETURN", 0xFF0D }, { "ENTER", 0xFF0D },
        { "DEL", 0xFF08 }, { "BACKSPACE", 0xFF08 }, { "HOME", 0xFF50 }, { "END", 0xFF57 },
        { "INSERT", 0xFF63 }, { "ESC", 0xFF1B },
        { "SHIFT", 0xFFE1 },   /* Shift_L: the PMD's SHF, held with another --key */
    };
    *uni = 0;
    for (size_t i = 0; i < sizeof named / sizeof named[0]; i++)
        if (!strcasecmp(name, named[i].name)) {
            *sym = named[i].sym;
            *uni = named[i].sym < 0x100 ? named[i].sym : 0;
            return 1;
        }
    if ((name[0] == 'F' || name[0] == 'f') && name[1] >= '1' && name[1] <= '9') {
        int n = atoi(name + 1);
        if (n >= 1 && n <= 12) {
            *sym = 0xFFBE + (uint32_t)(n - 1);
            return 1;
        }
    }
    if (name[0] && !name[1] && (unsigned char)name[0] >= 0x20 && (unsigned char)name[0] < 0x7F) {
        char c = name[0];
        if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');   /* the key, not the shifted character */
        *sym = (uint32_t)(unsigned char)c;
        *uni = *sym;
        return 1;
    }
    return 0;
}

/* "F:REST": the frame, and REST */
static long frame_arg(const char *arg, const char **rest)
{
    char *end;
    long f = strtol(arg, &end, 10);
    if (end == arg || *end != ':' || f < 0)
        die("expected FRAME:... in \"%s\"", arg);
    *rest = end + 1;
    return f;
}

static void add_key(long frame, const char *name, long hold)
{
    uint32_t sym, uni;
    if (!keysym_of(name, &sym, &uni))
        die("unknown key \"%s\"", name);
    add_ev(frame, EV_KEY_DOWN, sym, uni, NULL);
    add_ev(frame + (hold > 0 ? hold : 1), EV_KEY_UP, sym, uni, NULL);
}

/* The FujiNet runtime of the macOS app bundle this copy sits in
 * (Contents/MacOS/pmd85-headless, beside the app): Frameworks/libfujinet.dylib
 * and Resources/fujinet, as the app's main.m uses them. 1 when both are
 * there. */
static int bundle_runtime(char *lib, size_t libsz, char *src, size_t srcsz)
{
#ifdef __APPLE__
    static const char macos[] = "/Contents/MacOS";
    char exe[PATH_MAX], real[PATH_MAX], probe[PATH_MAX + 32], *slash;
    uint32_t n = sizeof exe;
    size_t len;
    FILE *f;
    if (_NSGetExecutablePath(exe, &n) != 0 || !realpath(exe, real))
        return 0;
    if (!(slash = strrchr(real, '/')))
        return 0;
    *slash = 0;                               /* .../Contents/MacOS */
    len = strlen(real);
    if (len < sizeof macos - 1 || strcmp(real + len - (sizeof macos - 1), macos) != 0)
        return 0;
    real[len - (sizeof "/MacOS" - 1)] = 0;    /* .../Contents */
    snprintf(lib, libsz, "%s/Frameworks/libfujinet.dylib", real);
    snprintf(src, srcsz, "%s/Resources/fujinet", real);
    snprintf(probe, sizeof probe, "%s/fnconfig.ini", src);
    if (!(f = fopen(lib, "rb")))
        return 0;
    fclose(f);
    if (!(f = fopen(probe, "rb")))
        return 0;
    fclose(f);
    return 1;
#else
    (void)lib;
    (void)libsz;
    (void)src;
    (void)srcsz;
    return 0;
#endif
}

static int free_port(int from, int to)
{
    for (int p = from; p < to; p++) {
#if defined(_WIN32)
        SOCKET fd = socket(AF_INET, SOCK_STREAM, 0);
        int ok;
        if (fd == INVALID_SOCKET)
            return 0;
#else
        int fd = socket(AF_INET, SOCK_STREAM, 0), ok;
        if (fd < 0)
            return 0;
#endif
        struct sockaddr_in a;
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET;
        a.sin_port = htons((uint16_t)p);
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        ok = bind(fd, (struct sockaddr *)&a, sizeof a) == 0;
        sock_close(fd);
        if (ok)
            return p;
    }
    return 0;
}

static int wait_stop(pmd85debug *d, uint64_t was)
{
    pmd85debug_stop st;
    for (int i = 0; i < 500; i++) {
        pmd85debug_stop_snapshot(d, &st);
        if (st.paused && st.serial != was)
            return 1;
        nap_ms(2);
    }
    return 0;
}

static int pause_machine(pmd85debug *d)
{
    uint64_t was = pmd85debug_stop_serial(d);
    pmd85debug_pause(d);
    return wait_stop(d, was);
}

static uint32_t fb[PMD85SESSION_FB_MAX_WIDTH * PMD85SESSION_FB_MAX_HEIGHT];

static void shot(pmd85session *s, const char *path)
{
    uint64_t serial = 0;
    int w = 0, h = 0;
    FILE *f;
    if (!pmd85session_copy_frame(s, fb, &serial, &w, &h) || !(f = fopen(path, "wb"))) {
        fprintf(err_f, "pmd85-headless: no screenshot %s\n", path);
        return;
    }
    fprintf(f, "P6 %d %d 255\n", w, h);
    for (int i = 0; i < w * h; i++) {
        unsigned char c[3] = { (unsigned char)(fb[i] >> 16), (unsigned char)(fb[i] >> 8),
                               (unsigned char)fb[i] };
        fwrite(c, 1, 3, f);
    }
    fclose(f);
}

typedef struct {
    const char *path;
    uint16_t at;
} load;

/* --wav: a thread draining the mixer's ring into a WAV, its header's sizes
 * filled in at the end */
static FILE *wav_f;
static volatile int wav_on;
static uint32_t wav_bytes;

static void wav_header(FILE *f, uint32_t n)
{
    uint8_t h[44] = { 'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E',
                      'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 2, 0,
                      0x44, 0xAC, 0, 0, 0x10, 0xB1, 2, 0, 4, 0, 16, 0,
                      'd', 'a', 't', 'a', 0, 0, 0, 0 };
    uint32_t r = n + 36;
    for (int k = 0; k < 4; k++) {
        h[4 + k] = (uint8_t)(r >> (8 * k));
        h[40 + k] = (uint8_t)(n >> (8 * k));
    }
    fseek(f, 0, SEEK_SET);
    fwrite(h, 1, sizeof h, f);
}

static void *wav_thread(void *arg)
{
    pmd85session *s = arg;
    int16_t buf[882 * 2];
    while (wav_on) {
        pmd85session_render_audio(s, buf, 882 * 2);
        fwrite(buf, sizeof buf[0], 882 * 2, wav_f);     /* (a little-endian host) */
        wav_bytes += sizeof buf;
    }
    return NULL;
}

int main(int argc, char **argv)
{
    const char *sets[16], *wav = NULL;
    int nset = 0;
    pthread_t wav_tid;
    static char outbuf[64 * 1024];
    char dir[1100] = "/tmp/pmd85-headless-XXXXXX", cfg[1200], data[1200], lib[1200], src[1200];
    const char *symbols = NULL, *fn_addr = NULL, *fn_log = NULL, *prof_out = NULL;
    long frames = 500, pc = -1, sp = -1;
    int signal = PMD85SESSION_SIGNAL_BW, monitor = PMD85SESSION_MONITOR_BW;
    int model = PMD85SESSION_MODEL_2A, module = PMD85SESSION_MODULE_NONE, fujinet = 1, nload = 0, profiling = 0, tracing = 0, mif85 = 0;
    load loads[8];
    pmd85session_paths paths;
    pmd85session_start_opts opts;
    pmd85session *s;
    pmd85debug *d;

    keep_std_streams();
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL, *rest;
#define NEED() do { if (!v) die("%s wants a value", a); i++; } while (0)
        if (!strcmp(a, "--model")) {
            NEED();
            model = !strcmp(v, "1") ? PMD85SESSION_MODEL_1 : !strcmp(v, "2") ? PMD85SESSION_MODEL_2
                  : !strcasecmp(v, "2A") ? PMD85SESSION_MODEL_2A : !strcmp(v, "3") ? PMD85SESSION_MODEL_3
                  : !strcasecmp(v, "mato") ? PMD85SESSION_MODEL_MATO
                  : !strcasecmp(v, "alfa") ? PMD85SESSION_MODEL_ALFA
                  : !strcasecmp(v, "alfa2") ? PMD85SESSION_MODEL_ALFA2
                  : !strcasecmp(v, "c2717") ? PMD85SESSION_MODEL_C2717
                  : -1;
            if (model < 0)
                die("unknown model %s", v);
        } else if (!strcmp(a, "--module")) {
            NEED();
            module = !strcmp(v, "none") ? PMD85SESSION_MODULE_NONE
                   : !strcmp(v, "basic") ? PMD85SESSION_MODULE_BASIC
                   : !strcmp(v, "fujinet") ? PMD85SESSION_MODULE_FUJINET : -1;
            if (module < 0)
                die("unknown module %s", v);
        } else if (!strcmp(a, "--load")) {
            const char *at;
            NEED();
            if (nload == 8)
                die("%s: too many", a);
            at = strchr(v, '@');
            loads[nload].path = abs_path(at ? strndup(v, (size_t)(at - v)) : v);
            loads[nload].at = at ? (uint16_t)strtol(at + 1, NULL, 16) : 0;
            nload++;
        } else if (!strcmp(a, "--pc")) {
            NEED();
            pc = strtol(v, NULL, 16);
        } else if (!strcmp(a, "--sp")) {
            NEED();
            sp = strtol(v, NULL, 16);
        } else if (!strcmp(a, "--symbols")) {
            NEED();
            symbols = abs_path(v);
        } else if (!strcmp(a, "--frames")) {
            NEED();
            frames = atol(v);
        } else if (!strcmp(a, "--colors")) {
            NEED();
            if (!strcmp(v, "bw") || !strcmp(v, "green")) {
                signal = PMD85SESSION_SIGNAL_BW;
                monitor = v[0] == 'g' ? PMD85SESSION_MONITOR_GREEN : PMD85SESSION_MONITOR_BW;
            } else if (!strcmp(v, "rgbm") || !strcmp(v, "colorace")) {
                signal = v[0] == 'r' ? PMD85SESSION_SIGNAL_RGBM : PMD85SESSION_SIGNAL_COLORACE;
                monitor = PMD85SESSION_MONITOR_COLOR;
            } else {
                die("unknown colors %s", v);
            }
        } else if (!strcmp(a, "--monitor")) {
            NEED();
            monitor = !strcmp(v, "bw") ? PMD85SESSION_MONITOR_BW
                    : !strcmp(v, "green") ? PMD85SESSION_MONITOR_GREEN
                    : !strcmp(v, "color") ? PMD85SESSION_MONITOR_COLOR : -1;
            if (monitor < 0)
                die("unknown monitor %s", v);
        } else if (!strcmp(a, "--mif85")) {
            mif85 = 1;
        } else if (!strcmp(a, "--set")) {
            NEED();
            if (nset < 16 && strchr(v, '='))
                sets[nset++] = v;
        } else if (!strcmp(a, "--wav")) {
            NEED();
            wav = v;
        } else if (!strcmp(a, "--no-fujinet")) {
            fujinet = 0;
        } else if (!strcmp(a, "--fujinet")) {
            NEED();
            fn_addr = v;
        } else if (!strcmp(a, "--fujinet-log")) {
            NEED();
            fn_log = abs_path(v);
        } else if (!strcmp(a, "--key")) {
            long f, hold = 3;
            char name[32], *colon;
            NEED();
            f = frame_arg(v, &rest);
            snprintf(name, sizeof name, "%s", rest);
            /* "F::" is the ':' key; "F:K:HOLD" holds K */
            colon = strchr(name + 1, ':');
            if (colon) {
                *colon = 0;
                hold = atol(colon + 1);
            }
            add_key(f, name, hold);
        } else if (!strcmp(a, "--type")) {
            long f;
            NEED();
            f = frame_arg(v, &rest);
            for (; *rest; rest++, f += 6) {
                char k[2] = { *rest, 0 };
                add_key(f, *rest == ' ' ? "SPACE" : k, 3);
            }
        } else if (!strcmp(a, "--paste")) {
            long f;
            NEED();
            f = frame_arg(v, &rest);
            add_ev(f, EV_PASTE, 0, 0, unescape(rest));
        } else if (!strcmp(a, "--paste-file")) {
            long f;
            NEED();
            f = frame_arg(v, &rest);
            add_ev(f, EV_PASTE, 0, 0, read_text(rest));
        } else if (!strcmp(a, "--shot")) {
            NEED();
            {
                long f = frame_arg(v, &rest);
                add_ev(f, EV_SHOT, 0, 0, abs_path(rest));
            }
        } else if (!strcmp(a, "--cmd")) {
            NEED();
            {
                long f = frame_arg(v, &rest);
                add_ev(f, EV_CMD, 0, 0, rest);
            }
        } else if (!strcmp(a, "--profile")) {
            NEED();
            add_ev(atol(v), EV_PROFILE, 0, 0, NULL);
            profiling = 1;
        } else if (!strcmp(a, "--trace-out")) {
            NEED();
            {
                long f = frame_arg(v, &rest);
                add_ev(f, EV_TRACE, 0, 0, abs_path(rest));
                tracing = 1;
            }
        } else if (!strcmp(a, "--profile-out")) {
            NEED();
            prof_out = abs_path(v);
        } else if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
            fputs(usage, stdout);
            return 0;
        } else {
            die("unknown option %s", a);
        }
    }
    if (!nload && module == PMD85SESSION_MODULE_NONE)
        die("%s", "nothing to run: --load FILE, or --module");
    if (pc < 0 && nload)
        pc = loads[0].at;
    qsort(evs, (size_t)nev, sizeof *evs, ev_cmp);

#if defined(_WIN32)
    {   /* %TEMP%\pmd85-headless-XXXXXX; and Winsock up for the port probe */
        WSADATA wsa;
        char tmp[MAX_PATH];
        DWORD n = GetTempPathA(sizeof tmp, tmp);
        WSAStartup(MAKEWORD(2, 2), &wsa);
        if (n > 0 && n < sizeof tmp)
            snprintf(dir, sizeof dir, "%spmd85-headless-XXXXXX", tmp);
    }
#endif
    if (!mkdtemp(dir))
        die("mkdtemp: %s", strerror(errno));
    snprintf(cfg, sizeof cfg, "%s/config", dir);
    snprintf(data, sizeof data, "%s/data", dir);
    memset(&paths, 0, sizeof paths);
    paths.config_dir = cfg;
    paths.data_dir = data;
    paths.fujinet_lib = "";
    if (fujinet && !fn_addr) {
        /* the app bundle's runtime when this copy is in one; else the
         * runtime a build made in the source tree, when there is one (a
         * developer's own FujiNet changes); else the session finds the
         * installed one, as the app does */
        static const char *const names[] = { "libfujinet.so", "libfujinet.dylib", "fujinet.dll" };
        paths.fujinet_lib = NULL;
        if (bundle_runtime(lib, sizeof lib, src, sizeof src)) {
            paths.fujinet_lib = lib;
            paths.fujinet_runtime_src = src;
        }
        for (size_t n = 0; n < sizeof names / sizeof names[0] && !paths.fujinet_lib; n++) {
            FILE *f;
            snprintf(lib, sizeof lib, "%s/%s", PMD85_DEV_FUJINET_OUT, names[n]);
            if (PMD85_DEV_FUJINET_OUT[0] && (f = fopen(lib, "rb"))) {
                fclose(f);
                paths.fujinet_lib = lib;
                paths.fujinet_runtime_src = PMD85_DEV_FUJINET_OUT;
            }
        }
        /* ports of its own: the app may be running with the defaults */
        {
            static char env1[40], env2[64];
            int bp = free_port(65405, 65500), wp = free_port(64100, 64200);
            if (!bp || !wp)
                die("%s", "no free ports for FujiNet");
            snprintf(env1, sizeof env1, "PMD85_BECKER_PORT=%d", bp);
            snprintf(env2, sizeof env2, "FUJINET_WEBUI_BIND=127.0.0.1:%d", wp);
            putenv(env1);
            putenv(env2);
        }
    }

    s = pmd85session_new(&paths);
    if (!s)
        die("%s", "no session");
    for (int k = 0; k < nset; k++) {
        char key[64];
        const char *eq = strchr(sets[k], '=');
        snprintf(key, sizeof key, "%.*s", (int)(eq - sets[k]), sets[k]);
        pmd85session_set_str(s, key, eq + 1);
    }
    pmd85session_default_opts(s, &opts);
    opts.model = model;
    opts.video_signal = signal;
    opts.monitor = monitor;
    opts.mif85 = mif85;
    opts.module = module;
    opts.enable_audio = 0;
    opts.enable_gamepad = 0;
    opts.enable_fujinet = fujinet;
    if (fn_addr) {
        opts.external_fujinet = 1;
        snprintf(opts.fujinet_addr, sizeof opts.fujinet_addr, "%s", fn_addr);
    }
    if (pmd85session_start(s, &opts) != 0)
        die("start: %s", pmd85session_last_error(s));
    if (fujinet && !fn_addr && !pmd85session_fujinet_running(s))
        die("no FujiNet runtime, neither built in the source tree nor installed "
            "(--no-fujinet runs without one)%s", "");
    if (fujinet) {
        int linked = 0;
        for (int i = 0; i < 100 && !linked; i++) {
            linked = pmd85session_fujinet_link(s);
            if (!linked)
                nap_ms(100);
        }
        if (!linked)
            die("the Becker port never linked to FujiNet on %s", pmd85session_becker_endpoint(s));
    }
    /* the monitor up (and its RAM test done) */
    while (pmd85session_frame_count(s) < 75)
        nap_ms(10);

    d = pmd85session_debugger(s);
    pmd85debug_set_engaged(d, 1);
    if (symbols && !pmd85debug_symbols_load(d, symbols))
        fprintf(err_f, "pmd85-headless: no symbols from %s\n", symbols);
    if (!pause_machine(d))
        die("%s", "the machine did not stop for the load");
    for (int i = 0; i < nload; i++) {
        static uint8_t img[0x10000];
        FILE *f = fopen(loads[i].path, "rb");
        size_t n;
        if (!f)
            die("cannot open %s", loads[i].path);
        n = fread(img, 1, sizeof img - loads[i].at, f);
        fclose(f);
        if (pmd85debug_mem_write(d, PMD85DEBUG_SPACE_CPU, loads[i].at, img, (int)n) != (int)n)
            die("%s did not go into RAM", loads[i].path);
    }
    if (pc >= 0)
        pmd85debug_regs_set(d, PMD85DEBUG_REG_PC, (unsigned)pc);
    if (tracing)
        pmd85debug_trace_enable(d, 1);
    if (sp >= 0)
        pmd85debug_regs_set(d, PMD85DEBUG_REG_SP, (unsigned)sp);
    {
        /* both: frames dropped while booting are not the program's */
        uint64_t start = pmd85session_frame_count(s) + pmd85session_frames_dropped(s), now;
        int next = 0;
        if (wav) {
            static const uint8_t none[44];
            wav_f = fopen(wav, "wb");
            if (!wav_f)
                die("cannot write %s", wav);
            fwrite(none, 1, sizeof none, wav_f);
            wav_on = 1;
            pthread_create(&wav_tid, NULL, wav_thread, s);
        }
        pmd85debug_resume(d);
        for (;;) {
            now = pmd85session_frame_count(s) + pmd85session_frames_dropped(s) - start;
            while (next < nev && evs[next].frame <= (long)now) {
                event *e = &evs[next++];
                switch (e->kind) {
                case EV_KEY_DOWN:
                case EV_KEY_UP:
                    pmd85session_key(s, e->kind == EV_KEY_DOWN, e->keysym, e->unicode, 0, 0);
                    break;
                case EV_PASTE:
                    pmd85session_paste(s, e->text);
                    break;
                case EV_SHOT:
                    shot(s, e->text);
                    break;
                case EV_PROFILE:
                    pmd85debug_profile_clear(d);
                    pmd85debug_profile_enable(d, 1);
                    break;
                case EV_TRACE:
                    if (pause_machine(d)) {
                        static pmd85debug_trace_entry ring[65536];
                        int n = pmd85debug_trace_read(d, ring, 65536);
                        FILE *f = fopen(e->text, "w");
                        if (f) {
                            for (int k = n - 1; k >= 0; k--)
                                fprintf(f, "%llu %04X\n", (unsigned long long)ring[k].tstates, ring[k].pc);
                            fclose(f);
                        }
                        pmd85debug_resume(d);
                    }
                    break;
                case EV_CMD:
                    if (pause_machine(d)) {
                        pmd85debug_command(d, e->text, outbuf, sizeof outbuf);
                        fprintf(out_f, "[%ld] (machine frame %llu, %llu dropped) %s\n%s", e->frame,
                               (unsigned long long)pmd85session_frame_count(s),
                               (unsigned long long)pmd85session_frames_dropped(s), e->text, outbuf);
                        fflush(out_f);
                        pmd85debug_resume(d);
                    }
                    break;
                }
            }
            if ((long)now >= frames || !pmd85session_is_running(s))
                break;
            nap_ms(2);
        }
    }
    if (profiling && pause_machine(d)) {
        pmd85debug_profile_report(d, 40, outbuf, sizeof outbuf);
        fprintf(out_f, "[end] profile\n%s", outbuf);
        if (prof_out) {
            static uint64_t by[0x10000];
            FILE *f = fopen(prof_out, "w");
            pmd85debug_profile_read(d, by);
            if (f) {
                for (int a = 0; a < 0x10000; a++)
                    if (by[a])
                        fprintf(f, "%04X %llu\n", a, (unsigned long long)by[a]);
                fclose(f);
            }
        }
    }
    if (wav_f) {
        wav_on = 0;
        pthread_join(wav_tid, NULL);
        wav_header(wav_f, wav_bytes);
        fclose(wav_f);
    }
    if (fn_log) {
        static char log[1024 * 1024];
        int n = pmd85session_fujinet_copy_log(s, log, sizeof log);
        FILE *f = fopen(fn_log, "wb");
        if (f) {
            if (n > 0)
                fwrite(log, 1, (size_t)n, f);
            fclose(f);
        }
    }
    /* No pmd85session_free: FujiNet's bus shutdown crashes deleting an N:
     * device whose TCP socket is open (~NetworkProtocol, fujinet-firmware),
     * which a networked program leaves behind. The process ends instead. */
    {
        char rm[128];
        snprintf(rm, sizeof rm, "rm -rf '%s'", dir);
        if (system(rm) != 0)
            fprintf(err_f, "pmd85-headless: %s left behind\n", dir);
    }
    fflush(out_f);
    fflush(err_f);
    (void)s;
    _exit(0);
}
