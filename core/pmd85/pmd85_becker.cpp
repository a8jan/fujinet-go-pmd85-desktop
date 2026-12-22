/*
 * Becker port for the PMD 85 -- see pmd85_becker.h.
 *
 * Copyright (C) 2024-2026 Jan Krupa, FujiNet Go contributors
 * SPDX-License-Identifier: MIT
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to
 * deal in the Software without restriction, including without limitation the
 * rights to use, copy, modify, merge, publish, distribute, sublicense, and/or
 * sell copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
 * IN THE SOFTWARE.
 */

/* Winsock (and so <windows.h>) before anything of GPMD85Emulator's: its
 * globals.h makes BYTE, WORD and DWORD macros, which would turn the Windows
 * headers' own typedefs into conflicting ones. And <windows.h> maps
 * LoadImage to LoadImageA, the MegaModule's method of that name included. */
#if defined(_WIN32)
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  undef LoadImage
#  undef MAX_PATH   /* globals.h defines it again, to the same 260 */
#endif

#include "pmd85_becker.h"

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>

#if defined(_WIN32)
typedef SOCKET sock_t;
#  define SOCK_INVALID INVALID_SOCKET
#  define sock_close closesocket
#  define sock_errno() WSAGetLastError()
#  define SOCK_WOULDBLOCK(e) ((e) == WSAEWOULDBLOCK)
#  define SOCK_INPROGRESS(e) ((e) == WSAEWOULDBLOCK || (e) == WSAEINPROGRESS)
#  define poll WSAPoll
#else
#  include <arpa/inet.h>
#  include <fcntl.h>
#  include <netdb.h>
#  include <netinet/in.h>
#  include <netinet/tcp.h>
#  include <poll.h>
#  include <sys/socket.h>
#  include <unistd.h>
typedef int sock_t;
#  define SOCK_INVALID (-1)
#  define sock_close ::close
#  define sock_errno() errno
#  define SOCK_WOULDBLOCK(e) ((e) == EAGAIN || (e) == EWOULDBLOCK)
#  define SOCK_INPROGRESS(e) ((e) == EINPROGRESS)
#endif

#ifndef MSG_NOSIGNAL
#  define MSG_NOSIGNAL 0
#endif

/* Retry a refused/failed connection this often. FujiNet's DriveWire listener
 * comes up about a second after the runtime starts, and a restarted FujiNet
 * should be picked up promptly -- but not hammered. */
#define RETRY_MS          1000
/* Give up on a connect() that has neither succeeded nor failed by then. */
#define CONNECT_TIMEOUT_MS 2000
/* The CPU may stall this long per frame waiting for replies (see Pump). A
 * frame is 20 ms of wall-clock time and runs in about 1 ms, so this keeps the
 * machine at full speed while letting DriveWire transactions complete inside
 * the frame that started them instead of one frame later. */
#define WAIT_BUDGET_US    10000
/* Each single wait for a reply. */
#define REPLY_WAIT_MS     2
/* Status reads with an empty receive buffer between two non-waiting recv()s:
 * a polling loop (IN 3Eh / ANI 2 / JZ) is ~27 T-states, so 16 is ~0.2 ms of
 * emulated time -- cheap, and still prompt. */
#define EMPTY_POLLS_PER_RECV 16
/* While a ROM push is open, FramePoll answers it for up to this long per
 * frame, which leaves the frame's ~1 ms of emulation its time: a loopback
 * round trip is well under a millisecond, so a 512 KB module (1024 blocks)
 * goes in about a second. */
#define DBC_WAIT_MS       15
/* each wait for FujiNet's next frame inside that */
#define DBC_STEP_WAIT_MS  2
/* the most a ROM module can be: every page of the MegaModule */
#define DBC_MAX_IMAGE     ((uint32_t)MEGA_MODULE_MAX_PAGES * ROM_PACK_SIZE)

static std::atomic<PmdBecker::TraceFn> g_trace{nullptr};

void PmdBecker::SetTrace(TraceFn fn) { g_trace.store(fn); }

static std::atomic<PmdBecker::DbcTraceFn> g_dbc_trace{nullptr};

void PmdBecker::SetDbcTrace(DbcTraceFn fn) { g_dbc_trace.store(fn); }

static void trace(int dir, const uint8_t *buf, size_t len)
{
    PmdBecker::TraceFn fn = g_trace.load();
    if (fn) fn(dir, buf, len);
}

static long long now_ms()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

static long long now_us()
{
    using namespace std::chrono;
    return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

static void net_init_once()
{
#if defined(_WIN32)
    static bool done = false;
    if (!done) {
        WSADATA wsa;
        WSAStartup(MAKEWORD(2, 2), &wsa);
        done = true;
    }
#endif
}

static bool set_nonblocking(sock_t s)
{
#if defined(_WIN32)
    u_long on = 1;
    return ioctlsocket(s, FIONBIO, &on) == 0;
#else
    int fl = fcntl(s, F_GETFL, 0);
    return fl >= 0 && fcntl(s, F_SETFL, fl | O_NONBLOCK) == 0;
#endif
}

/* ---- construction ---------------------------------------------------------- */

PmdBecker::PmdBecker(const char *h, int p)
    : host(h && *h ? h : "127.0.0.1"), port(p > 0 ? p : 11532),
      state(ST_DOWN), fd((long long)SOCK_INVALID), retryAtMs(0),
      rxPos(0), emptyPolls(0), awaitingReply(false),
      waitBudgetUs(WAIT_BUDGET_US), megaModule(nullptr), pushCancelled(false),
      linkUp(false), rxPending(0), romLoads(0), romLastSize(0)
{
    const dbc_sink sink = { SinkCanOpen, SinkBegin, SinkAppend, SinkCommit,
                            SinkDiscard, this };
    dbc_demux_reset(&demux);
    dbc_rx_init(&dbcRx, &sink, DBC_MAX_IMAGE);
    net_init_once();
    StartConnect();
}

PmdBecker::~PmdBecker()
{
    if ((sock_t)fd != SOCK_INVALID)
        sock_close((sock_t)fd);
}

void PmdBecker::ResetDevice(int)
{
    /* A machine reset does not drop the link: FujiNet keeps its state across a
     * PMD reset exactly as it does across a real one. What the CPU had in
     * flight is forgotten, both ways -- not a DBC reply on its way out, which
     * FujiNet waits for.
     *
     * A ROM push in progress is cancelled: the next WRITE is refused, so
     * FujiNet gives up and closes it with an abort within one round trip,
     * instead of carrying on while the rebooted CPU is already talking.
     * Flagged before the discard below, which may take in that WRITE. */
    if (dbc_rx_open(&dbcRx) && !pushCancelled) {
        pushCancelled = true;
        fprintf(stderr, "pmd85 becker: ROM module push cancelled by a reset\n");
    }
    DiscardTx();
    DiscardRx();
    trace(1, nullptr, 0);   /* the exchange in progress will not finish */
}

/* The CPU's bytes not sent yet go; DBC replies stay, in order: FujiNet is
 * waiting for them. */
void PmdBecker::DiscardTx()
{
    size_t w = 0;
    for (size_t i = 0; i < tx.size(); i++)
        if (txFrame[i]) {
            tx[w] = tx[i];
            txFrame[w++] = 1;
        }
    tx.resize(w);
    txFrame.resize(w);
    awaitingReply = false;
}

/* What FujiNet sent that the CPU has not read goes -- what already reached
 * the socket too, which is just as stale. DBC frames in it are still
 * answered (Receive). */
void PmdBecker::DiscardRx()
{
    if (state == ST_UP)
        Receive(0);
    rx.clear();
    rxPos = 0;
    awaitingReply = false;
    UpdatePending();
}

void PmdBecker::UpdatePending()
{
    rxPending.store((int)(rx.size() - rxPos), std::memory_order_relaxed);
}

/* ---- connection ------------------------------------------------------------ */

void PmdBecker::StartConnect()
{
    char portstr[16];
    struct addrinfo hints, *res = nullptr;
    sock_t s;

    retryAtMs = now_ms() + RETRY_MS;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    snprintf(portstr, sizeof portstr, "%d", port);
    if (getaddrinfo(host.c_str(), portstr, &hints, &res) != 0 || !res) {
        state = ST_DOWN;
        return;
    }
    s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == SOCK_INVALID || !set_nonblocking(s)) {
        if (s != SOCK_INVALID) sock_close(s);
        freeaddrinfo(res);
        state = ST_DOWN;
        return;
    }
#if defined(__APPLE__)
    {
        int on = 1;
        setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
    }
#endif
    {
        int on = 1;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&on, sizeof on);
    }
    int rc = connect(s, res->ai_addr, (socklen_t)res->ai_addrlen);
    freeaddrinfo(res);
    fd = (long long)s;
    if (rc == 0) {
        state = ST_UP;
        linkUp.store(true);
        trace(1, nullptr, 0);
    } else if (SOCK_INPROGRESS(sock_errno())) {
        state = ST_CONNECTING;
        retryAtMs = now_ms() + CONNECT_TIMEOUT_MS;
    } else {
        sock_close(s);
        fd = (long long)SOCK_INVALID;
        state = ST_DOWN;
        retryAtMs = now_ms() + RETRY_MS;
    }
}

void PmdBecker::CheckConnect()
{
    struct pollfd p;
    p.fd = (sock_t)fd;
    p.events = POLLOUT;
    p.revents = 0;
    int n = poll(&p, 1, 0);
    if (n > 0) {
        int err = 0;
        socklen_t len = sizeof err;
        getsockopt((sock_t)fd, SOL_SOCKET, SO_ERROR, (char *)&err, &len);
        if (err == 0 && (p.revents & POLLOUT)) {
            state = ST_UP;
            linkUp.store(true);
            trace(1, nullptr, 0);
            return;
        }
        Drop(nullptr);
        return;
    }
    if (now_ms() >= retryAtMs)
        Drop(nullptr);
}

void PmdBecker::Drop(const char *why)
{
    if (why)
        fprintf(stderr, "pmd85 becker: %s\n", why);
    if ((sock_t)fd != SOCK_INVALID)
        sock_close((sock_t)fd);
    fd = (long long)SOCK_INVALID;
    state = ST_DOWN;
    linkUp.store(false);
    retryAtMs = now_ms() + RETRY_MS;
    tx.clear();
    txFrame.clear();
    rx.clear();
    rxPos = 0;
    awaitingReply = false;
    dbc_demux_reset(&demux);
    if (dbc_rx_open(&dbcRx))
        fprintf(stderr, "pmd85 becker: ROM module push cut off with the link\n");
    dbc_rx_reset(&dbcRx);
    UpdatePending();
}

/* ---- raw socket I/O --------------------------------------------------------
 * Both return the byte count, 0 for "nothing now", -1 after dropping the
 * link. */

long PmdBecker::ReadSock(uint8_t *buf, size_t len, int waitMs)
{
    if (waitMs > 0) {
        struct pollfd p;
        p.fd = (sock_t)fd;
        p.events = POLLIN;
        p.revents = 0;
        if (poll(&p, 1, waitMs) <= 0)
            return 0;
    }
    long n = (long)recv((sock_t)fd, (char *)buf, (int)len, 0);
    if (n > 0) return n;
    if (n == 0) {
        Drop("FujiNet closed the connection");
        return -1;
    }
    if (SOCK_WOULDBLOCK(sock_errno())) return 0;
    Drop("receive failed");
    return -1;
}

long PmdBecker::WriteSock(const uint8_t *buf, size_t len)
{
    long n = (long)send((sock_t)fd, (const char *)buf, (int)len, MSG_NOSIGNAL);
    if (n >= 0) return n;
    if (SOCK_WOULDBLOCK(sock_errno())) return 0;
    Drop("send failed");
    return -1;
}

/* Send what is queued: the CPU's bytes and our DBC replies, in order. True
 * when nothing is left to send. */
bool PmdBecker::Flush()
{
    if (state != ST_UP) return tx.empty();
    while (!tx.empty()) {
        long n = WriteSock(tx.data(), tx.size());
        if (n <= 0) return false;
        /* the trace is the CPU's DriveWire: leave the replies out */
        for (size_t i = 0; i < (size_t)n;) {
            size_t j = i;
            while (j < (size_t)n && txFrame[j] == txFrame[i]) j++;
            if (!txFrame[i]) trace(1, tx.data() + i, j - i);
            i = j;
        }
        tx.erase(tx.begin(), tx.begin() + n);
        txFrame.erase(txFrame.begin(), txFrame.begin() + n);
    }
    return true;
}

/* Pull what FujiNet has sent: its DriveWire bytes into rx for the CPU, its
 * DBC frames answered on the spot. True when the CPU got something. */
bool PmdBecker::Receive(int waitMs)
{
    uint8_t buf[4096];
    size_t before;
    if (state != ST_UP) return false;
    if (rxPos > 0 && rxPos == rx.size()) {
        rx.clear();
        rxPos = 0;
    }
    before = rx.size();
    for (;;) {
        long n = ReadSock(buf, sizeof buf, waitMs);
        if (n <= 0) break;
        dbc_demux_feed(&demux, buf, (size_t)n, now_ms(), OnCpuBytes, OnFrame, this);
        waitMs = 0;
        if ((size_t)n < sizeof buf) break;
    }
    if (state != ST_UP) return false;   /* dropped: rx is gone */
    dbc_demux_poll(&demux, now_ms(), OnCpuBytes, this);
    /* a reply goes straight out: FujiNet waits for it */
    if (!tx.empty() && txFrame.back())
        Flush();
    if (state != ST_UP) return false;
    bool got = rx.size() > before;
    if (got) awaitingReply = false;   /* a DBC frame is no reply for the CPU */
    UpdatePending();
    return got;
}

/* The CPU is asking for data and there is none buffered.
 *
 * The emulator runs a whole 20 ms frame in about a millisecond and sleeps
 * the rest, so a reply that arrives "immediately" in real time usually lands
 * after the burst -- and a CPU spinning on the status port would only see it
 * next frame, costing one frame per DriveWire transaction. When the CPU has
 * just sent something (a request), wait briefly for the reply right here, as
 * the real machine would; the per-frame budget bounds the damage when there
 * is no reply coming. */
void PmdBecker::Pump(bool mayWait)
{
    Flush();
    if (state != ST_UP) return;
    if (mayWait && awaitingReply && waitBudgetUs > 0) {
        long long t0 = now_us();
        bool got = Receive(REPLY_WAIT_MS);
        waitBudgetUs -= now_us() - t0;
        if (!got)
            awaitingReply = false;  /* no reply coming: stop waiting for it */
        return;
    }
    Receive(0);
}

/* ---- the CPU's side --------------------------------------------------------- */

void PmdBecker::WriteToDevice(BYTE p, BYTE value, int)
{
    if (p == PMD85_BECKER_STATUS) {
        /* control: each bit set discards one direction; 00h does nothing */
        if (value & PMD85_BECKER_CTL_DISCARD_TX)
            DiscardTx();
        if (value & PMD85_BECKER_CTL_DISCARD_RX)
            DiscardRx();
        if (value & (PMD85_BECKER_CTL_DISCARD_TX | PMD85_BECKER_CTL_DISCARD_RX))
            trace(1, nullptr, 0);   /* the exchange in progress will not finish */
        return;
    }
    if (p != PMD85_BECKER_DATA)
        return;
    if (state != ST_UP)
        return;  /* nothing on the other end: the byte is lost, as on a cable */
    tx.push_back(value);
    txFrame.push_back(0);
    awaitingReply = true;
    if (tx.size() >= 512)
        Flush();
}

BYTE PmdBecker::ReadFromDevice(BYTE p, int)
{
    if (p == PMD85_BECKER_STATUS) {
        /* TX ready while the link is up: the queue has no limit, and with no
         * link a byte written is lost */
        if (rxPos < rx.size())
            return PMD85_BECKER_ST_RXRDY | (state == ST_UP ? PMD85_BECKER_ST_TXRDY : 0);
        if (state == ST_DOWN) {
            if (now_ms() >= retryAtMs) StartConnect();
            return 0x00;
        }
        if (state == ST_CONNECTING) {
            CheckConnect();
            return state == ST_UP ? PMD85_BECKER_ST_TXRDY : 0x00;
        }
        if (awaitingReply || ++emptyPolls >= EMPTY_POLLS_PER_RECV) {
            emptyPolls = 0;
            Pump(true);
        }
        return (rxPos < rx.size() ? PMD85_BECKER_ST_RXRDY : 0) |
               (state == ST_UP ? PMD85_BECKER_ST_TXRDY : 0);
    }
    if (p == PMD85_BECKER_DATA) {
        if (rxPos >= rx.size() && state == ST_UP)
            Pump(true);
        if (rxPos < rx.size()) {
            uint8_t v = rx[rxPos++];
            trace(0, &v, 1);
            UpdatePending();
            return v;
        }
        return 0x00;
    }
    return 0xFF;
}

void PmdBecker::FramePoll()
{
    waitBudgetUs = WAIT_BUDGET_US;
    switch (state) {
    case ST_DOWN:
        if (now_ms() >= retryAtMs) StartConnect();
        break;
    case ST_CONNECTING:
        CheckConnect();
        break;
    case ST_UP:
        Flush();
        if (state == ST_UP) Receive(0);
        if (state == ST_UP && dbc_rx_open(&dbcRx))
            ServicePush(DBC_WAIT_MS);
        break;
    }
}

/* ---- ROM modules pushed by FujiNet (DBC) -------------------------------------
 * dbc_demux splits FujiNet's frames out of the stream (OnFrame), dbc_rx
 * answers them and stages the image through the Sink* callbacks. */

/* A push is open: keep answering FujiNet's frames for up to budgetMs, so the
 * push moves at socket speed and not at one block per video frame -- also
 * when the CPU is not polling the port (FujiNet's startup mount-all). */
void PmdBecker::ServicePush(int budgetMs)
{
    long long deadline = now_ms() + budgetMs;
    while (state == ST_UP && dbc_rx_open(&dbcRx)) {
        long long left = deadline - now_ms();
        if (left <= 0) break;
        Flush();
        if (state != ST_UP) break;
        Receive(left < DBC_STEP_WAIT_MS ? (int)left : DBC_STEP_WAIT_MS);
    }
}

void PmdBecker::OnCpuBytes(void *ctx, const uint8_t *bytes, size_t n)
{
    PmdBecker *b = static_cast<PmdBecker *>(ctx);
    b->rx.insert(b->rx.end(), bytes, bytes + n);
}

/* Queue the reply whole; Receive() flushes it before returning. */
void PmdBecker::OnFrame(void *ctx, const dbc_packet *pkt, const uint8_t *wire, size_t n)
{
    PmdBecker *b = static_cast<PmdBecker *>(ctx);
    const bool was_open = dbc_rx_open(&b->dbcRx);
    const uint8_t *reply = dbc_rx_handle(&b->dbcRx, pkt);
    const bool ack = reply == DBC_ACK;
    b->tx.insert(b->tx.end(), reply, reply + DBC_REPLY_LEN);
    b->txFrame.insert(b->txFrame.end(), DBC_REPLY_LEN, 1);
    {
        PmdBecker::DbcTraceFn fn = g_dbc_trace.load();
        if (fn) fn(wire, n, reply, DBC_REPLY_LEN);
    }
    if (pkt->command == DBC_SEGMENT_OPEN) {
        if (ack)
            fprintf(stderr, "pmd85 becker: ROM module push from FujiNet\n");
        else
            fprintf(stderr, "pmd85 becker: ROM module push refused%s\n",
                    b->megaModule ? "" : " (no MegaModule inserted)");
    } else if (pkt->command == DBC_SEGMENT_CLOSE && was_open && !ack) {
        fprintf(stderr, "pmd85 becker: ROM module push failed\n");
    } else if (pkt->command == DBC_SEGMENT_CLOSE && was_open && pkt->len > 0) {
        fprintf(stderr, "pmd85 becker: ROM module push aborted by FujiNet\n");
    }
}

bool PmdBecker::SinkCanOpen(void *ctx)
{
    return static_cast<PmdBecker *>(ctx)->megaModule != nullptr;
}

bool PmdBecker::SinkBegin(void *ctx, uint32_t size)
{
    PmdBecker *b = static_cast<PmdBecker *>(ctx);
    b->romData.clear();
    if (size) b->romData.reserve(size);
    b->pushCancelled = false;
    return true;
}

bool PmdBecker::SinkAppend(void *ctx, const uint8_t *data, size_t n)
{
    PmdBecker *b = static_cast<PmdBecker *>(ctx);
    if (b->pushCancelled)
        return false;   /* NAKed: FujiNet aborts the push */
    b->romData.insert(b->romData.end(), data, data + n);
    return true;
}

bool PmdBecker::SinkCommit(void *ctx)
{
    PmdBecker *b = static_cast<PmdBecker *>(ctx);
    if (b->pushCancelled || !b->megaModule || b->romData.empty() ||
        !b->megaModule->LoadImage((unsigned)b->romData.size(), b->romData.data()))
        return false;
    b->romLastSize.store((int)b->romData.size());
    b->romLoads.fetch_add(1);
    fprintf(stderr, "pmd85 becker: ROM module loaded (%zu bytes)\n", b->romData.size());
    return true;
}

void PmdBecker::SinkDiscard(void *ctx)
{
    PmdBecker *b = static_cast<PmdBecker *>(ctx);
    b->romData.clear();
    b->romData.shrink_to_fit();
}
