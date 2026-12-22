/*
 * The Becker port device against a fake DriveWire server on loopback:
 *
 *   1. it connects out (lazily, retrying) and reports the link;
 *   2. bytes the CPU writes to 3Fh reach the server, and the server's reply
 *      is visible through the status port (3Eh bit 1) and readable from 3Fh
 *      -- within the same "frame", thanks to the reply wait;
 *   3. FujiNet pushing a ROM module (DBC frames: OPEN, 128 WRITEs, CLOSE)
 *      in among its DriveWire bytes, some frames split across send()s: every
 *      frame is answered with exactly the ACK bytes, the CPU's bytes go out
 *      before a reply and never inside one, the CPU reads only the DriveWire
 *      bytes, in order, and the MegaModule ends up with exactly the image --
 *      all from FramePoll alone, the CPU not polling the port. Then a
 *      refused OPEN (exactly the NAK bytes), a push with no MegaModule, and
 *      an aborted push, which leave the module as it was;
 *   4. port 3Eh: TX ready (status bit 0) while linked; OUT 3Eh 02h drops
 *      what FujiNet sent and the CPU has not read, the bytes still in the
 *      socket too, 01h the CPU's bytes not sent yet, 00h nothing; a reset
 *      during a push gets its next WRITE NAKed, the abort ACKed, and leaves
 *      the module as it was;
 *   5. a server that goes away is reconnected to.
 *
 * Exit 77 (skip) when loopback sockets are unavailable.
 *
 * Copyright (C) 2026 FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

/* Winsock first on Windows: GPMD85Emulator's globals.h (through the
 * headers below) makes BYTE, WORD and DWORD macros, which the Windows
 * headers' typedefs would then clash with. The socket calls go through the
 * net_* helpers, which take the byte and option pointers both APIs want. */
#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#undef LoadImage
#undef MAX_PATH   /* globals.h defines it again, to the same 260 */
#define close closesocket
#define poll WSAPoll
#define SHUT_RDWR SD_BOTH
static void net_init() { WSADATA w; WSAStartup(MAKEWORD(2, 2), &w); }
#else
#include <arpa/inet.h>
#include <poll.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
static void net_init() {}
#endif

static long net_recv(int fd, void *b, size_t n) { return (long)recv(fd, (char *)b, (int)n, 0); }
static long net_send(int fd, const void *b, size_t n) { return (long)send(fd, (const char *)b, (int)n, 0); }
static void net_setopt(int fd, int level, int opt, int on)
{
    setsockopt(fd, level, opt, (const char *)&on, sizeof on);
}

#include "pmd85_becker.h"
#include "pmd85_mega.h"

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { std::fprintf(stderr, "FAIL: " __VA_ARGS__); std::fputc('\n', stderr); failures++; } } while (0)

static int listen_on(int *port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    net_setopt(fd, SOL_SOCKET, SO_REUSEADDR, 1);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons((uint16_t)*port);
    if (bind(fd, (sockaddr *)&a, sizeof a) != 0 || listen(fd, 1) != 0) {
        close(fd);
        return -1;
    }
    socklen_t len = sizeof a;
    getsockname(fd, (sockaddr *)&a, &len);
    *port = ntohs(a.sin_port);
    return fd;
}

static bool read_n(int fd, uint8_t *buf, size_t n)
{
    size_t got = 0;
    while (got < n) {
        long r = net_recv(fd, buf + got, n - got);
        if (r <= 0) return false;
        got += (size_t)r;
    }
    return true;
}

/* Drive the device the way the emulator thread does: a frame poll, then the
 * CPU spinning on the status port until data is there (bounded). */
static bool cpu_wait_data(PmdBecker &b, int frames)
{
    for (int f = 0; f < frames; f++) {
        b.FramePoll();
        for (int i = 0; i < 2000; i++)
            if (b.ReadFromDevice(PMD85_BECKER_STATUS, 0) & 0x02)
                return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return false;
}

static void send_all(int fd, const uint8_t *b, size_t n)
{
    while (n > 0) {
        long w = net_send(fd, b, n);
        if (w <= 0) return;
        b += w;
        n -= (size_t)w;
    }
}

/* One DBC reply from the device; any CPU bytes ahead of it into cpu. */
static bool read_reply(int fd, uint8_t reply[DBC_REPLY_LEN], std::vector<uint8_t> &cpu)
{
    uint8_t b;
    for (;;) {
        if (!read_n(fd, &b, 1)) return false;
        if (b == 0xC0) break;
        cpu.push_back(b);
    }
    reply[0] = b;
    return read_n(fd, reply + 1, DBC_REPLY_LEN - 1);
}

/* A byte of the MegaModule through its 8255, as the PMD reads it: B the low
 * address, C the high, A the data. */
static uint8_t mega_peek(PmdMegaModule &m, int page, unsigned addr)
{
    m.WriteToDevice(MEGA_MODULE_ADR, (BYTE)page, 0);
    m.WriteToDevice(ROM_MODULE_REG_CWR, 0x90, 0);   /* A in, B and C out */
    m.WriteToDevice(ROM_MODULE_REG_B, (BYTE)addr, 0);
    m.WriteToDevice(ROM_MODULE_REG_C, (BYTE)(addr >> 8), 0);
    return m.ReadFromDevice(ROM_MODULE_REG_A, 0);
}

/* Readable on fd within ms. */
static bool readable(int fd, int ms)
{
    pollfd p{};
    p.fd = fd;
    p.events = POLLIN;
    return poll(&p, 1, ms) > 0;
}

/* A DBC frame from the server, answered by the device on its frame polls. */
static bool push_frame(PmdBecker &b, int fd, const uint8_t *w, int n,
                       uint8_t reply[DBC_REPLY_LEN])
{
    std::vector<uint8_t> cpu;
    send_all(fd, w, (size_t)n);
    for (int f = 0; f < 100; f++) {
        b.FramePoll();
        if (readable(fd, 5))
            return read_reply(fd, reply, cpu) && cpu.empty();
    }
    return false;
}

static bool wait_link(PmdBecker &b, int frames)
{
    for (int f = 0; f < frames && !b.LinkUp(); f++) {
        b.FramePoll();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return b.LinkUp();
}

int main()
{
    net_init();
    int port = 0;
    int lfd = listen_on(&port);
    if (lfd < 0) {
        std::fprintf(stderr, "no loopback sockets\n");
        return 77;
    }

    PmdMegaModule mega;
    PmdBecker becker("127.0.0.1", port);
    becker.SetMegaModule(&mega);

    /* ---- 1. connect ---- */
    int cfd = -1;
    std::thread acceptor([&] { cfd = accept(lfd, nullptr, nullptr); });
    CHECK(wait_link(becker, 100), "no link to the fake server");
    acceptor.join();
    CHECK(cfd >= 0, "server accept failed");

    /* ---- 2. a request and its reply ---- */
    {
        const uint8_t req[] = { 0x23, 0x01, 0x02 };  /* any DriveWire-ish bytes */
        std::thread server([&] {
            uint8_t got[3];
            if (read_n(cfd, got, 3) && memcmp(got, req, 3) == 0) {
                const uint8_t reply[] = { 0xAA, 0x55 };
                net_send(cfd, reply, sizeof reply);
            }
        });
        for (uint8_t v : req) becker.WriteToDevice(PMD85_BECKER_DATA, v, 0);
        /* no FramePoll here on purpose: the status read must flush the
         * request and wait for the reply itself */
        bool ready = false;
        for (int i = 0; i < 50 && !ready; i++)
            ready = becker.ReadFromDevice(PMD85_BECKER_STATUS, 0) & 0x02;
        CHECK(ready, "reply not visible within the frame (no reply wait?)");
        if (!ready) ready = cpu_wait_data(becker, 50);
        uint8_t a = becker.ReadFromDevice(PMD85_BECKER_DATA, 0);
        if (!(becker.ReadFromDevice(PMD85_BECKER_STATUS, 0) & 0x02))
            cpu_wait_data(becker, 50);
        uint8_t b = becker.ReadFromDevice(PMD85_BECKER_DATA, 0);
        CHECK(a == 0xAA && b == 0x55, "reply bytes %02X %02X", a, b);
        CHECK(!(becker.ReadFromDevice(PMD85_BECKER_STATUS, 0) & 0x02), "phantom data");
        server.join();
    }

    /* ---- 3. FujiNet pushes a ROM module ---- */
    {
        const size_t SIZE = 65536;
        std::vector<uint8_t> img(SIZE);
        for (size_t i = 0; i < SIZE; i++)
            img[i] = (uint8_t)(i * 7 + (i >> 15));   /* has C0 and DB in it */

        std::atomic<bool> done{false};
        std::atomic<int> bad_replies{0}, replies{0};
        std::vector<uint8_t> cpu_seen;
        uint8_t nak_reply[DBC_REPLY_LEN] = {0}, nomod_reply[DBC_REPLY_LEN] = {0};
        uint8_t abort_reply[3][DBC_REPLY_LEN] = {{0}};
        /* the server's progress: 1 pushed, 2 the size-0 OPEN answered, 3 the
         * no-module OPEN answered, 4 the abort answered, 5 a smaller
         * image pushed; go lets it on to the no-module step once the module
         * is out, go2 to the smaller image once the abort is checked */
        std::atomic<int> stage{0};
        std::atomic<bool> go{false}, go2{false};
        uint8_t small_reply[3][DBC_REPLY_LEN] = {{0}};

        std::thread server([&] {
            uint8_t w[DBC_MAX_WIRE], r[DBC_REPLY_LEN];
            const uint8_t dw_before[] = { 0x31, 0x32 }, dw_mid = 0x33, dw_after = 0x34;
            auto frame = [&](int n, bool split) {
                if (split) {
                    send_all(cfd, w, (size_t)n / 2);
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                    send_all(cfd, w + n / 2, (size_t)(n - n / 2));
                } else {
                    send_all(cfd, w, (size_t)n);
                }
                if (!read_reply(cfd, r, cpu_seen)) { bad_replies++; return false; }
                replies++;
                return true;
            };
            auto ack = [&] { if (memcmp(r, DBC_ACK, DBC_REPLY_LEN)) bad_replies++; };
            uint32_t seg = 0;
            uint8_t od[5];
            auto set_size = [&](uint32_t s) {
                od[0] = 0;   /* an image, not mapper info */
                for (int i = 0; i < 4; i++) od[1 + i] = (uint8_t)(s >> (8 * i));
            };
            /* FujiNet writes each frame whole; the split halves below must
             * not sit in Nagle's buffer waiting for a delayed ACK */
            net_setopt(cfd, IPPROTO_TCP, TCP_NODELAY, 1);
            set_size((uint32_t)SIZE);

            send_all(cfd, dw_before, sizeof dw_before);
            int n = dbc_encode(DBC_SEGMENT_OPEN, &seg, 1, 2, od, 5, w, sizeof w);
            if (!frame(n, true)) return;
            ack();
            for (size_t b = 0; b < SIZE / 512; b++) {
                n = dbc_encode(DBC_SEGMENT_WRITE, nullptr, 0, 0, img.data() + b * 512, 512,
                               w, sizeof w);
                if (b == 10) {
                    /* a DriveWire byte for the CPU right in front of a frame */
                    memmove(w + 1, w, (size_t)n);
                    w[0] = dw_mid;
                    n++;
                }
                if (!frame(n, b % 16 == 3)) return;
                ack();
            }
            n = dbc_encode(DBC_SEGMENT_CLOSE, nullptr, 0, 0, nullptr, 0, w, sizeof w);
            if (!frame(n, true)) return;
            ack();
            send_all(cfd, &dw_after, 1);
            stage = 1;

            /* refused: size 0 */
            set_size(0);
            n = dbc_encode(DBC_SEGMENT_OPEN, &seg, 1, 2, od, 5, w, sizeof w);
            if (!frame(n, false)) return;
            memcpy(nak_reply, r, sizeof r);
            stage = 2;

            /* refused: no MegaModule (the main thread takes it out) */
            while (!go) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            set_size(32768);
            n = dbc_encode(DBC_SEGMENT_OPEN, &seg, 1, 2, od, 5, w, sizeof w);
            if (!frame(n, false)) return;
            memcpy(nomod_reply, r, sizeof r);
            stage = 3;
            while (go) std::this_thread::sleep_for(std::chrono::milliseconds(1));

            /* aborted: OPEN 32 KB, one block of zeros, CLOSE 01 */
            n = dbc_encode(DBC_SEGMENT_OPEN, &seg, 1, 2, od, 5, w, sizeof w);
            if (!frame(n, false)) return;
            memcpy(abort_reply[0], r, sizeof r);
            std::vector<uint8_t> zeros(512, 0);
            n = dbc_encode(DBC_SEGMENT_WRITE, nullptr, 0, 0, zeros.data(), 512, w, sizeof w);
            if (!frame(n, false)) return;
            memcpy(abort_reply[1], r, sizeof r);
            const uint8_t one = 0x01;
            n = dbc_encode(DBC_SEGMENT_CLOSE, nullptr, 0, 0, &one, 1, w, sizeof w);
            if (!frame(n, false)) return;
            memcpy(abort_reply[2], r, sizeof r);
            stage = 4;

            /* a smaller image after the 64 KB one: 32 KB of 77h */
            while (!go2) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            set_size(32768);
            n = dbc_encode(DBC_SEGMENT_OPEN, &seg, 1, 2, od, 5, w, sizeof w);
            if (!frame(n, false)) return;
            memcpy(small_reply[0], r, sizeof r);
            std::vector<uint8_t> sevens(512, 0x77);
            for (int b = 0; b < 64; b++) {
                n = dbc_encode(DBC_SEGMENT_WRITE, nullptr, 0, 0, sevens.data(), 512, w, sizeof w);
                if (!frame(n, false)) return;
                if (memcmp(r, DBC_ACK, DBC_REPLY_LEN)) memcpy(small_reply[1], r, sizeof r);
            }
            n = dbc_encode(DBC_SEGMENT_CLOSE, nullptr, 0, 0, nullptr, 0, w, sizeof w);
            if (!frame(n, false)) return;
            memcpy(small_reply[2], r, sizeof r);
            done = true;
            stage = 5;
        });

        /* the CPU has something on its way out as the push starts */
        becker.WriteToDevice(PMD85_BECKER_DATA, 0x51, 0);
        becker.WriteToDevice(PMD85_BECKER_DATA, 0x52, 0);

        /* only FramePoll, as when FujiNet pushes at its startup mount-all: a
         * frame poll, then the ~5 ms the emulator would spend elsewhere */
        int frames = 0, loads = 0, last = 0, busy = 0;
        auto t0 = std::chrono::steady_clock::now();
        for (; frames < 2000 && stage < 1; frames++) {
            auto f0 = std::chrono::steady_clock::now();
            becker.FramePoll();
            if (std::chrono::steady_clock::now() - f0 > std::chrono::milliseconds(1))
                busy++;   /* the poll spent time on the push */
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        loads = becker.RomLoads(&last);
        CHECK(stage >= 1, "the push did not finish in %d frames", frames);
        CHECK(busy <= 20, "the push took %d frames of servicing", busy);
        CHECK(bad_replies == 0, "%d replies were not exactly ACK", bad_replies.load());
        CHECK(loads == 1 && last == (int)SIZE, "loads %d, last %d", loads, last);
        CHECK(cpu_seen.size() == 2 && cpu_seen[0] == 0x51 && cpu_seen[1] == 0x52,
              "the CPU's bytes did not reach FujiNet before the replies (%zu)", cpu_seen.size());
        std::fprintf(stderr, "becker: 64 KB pushed in %d frame polls (%d busy), %.2f s\n",
                     frames, busy, secs);

        /* the CPU reads exactly the DriveWire bytes, in order */
        {
            const uint8_t want[] = { 0x31, 0x32, 0x33, 0x34 };
            std::vector<uint8_t> got;
            for (int i = 0; i < 4; i++) {
                if (!(becker.ReadFromDevice(PMD85_BECKER_STATUS, 0) & 0x02))
                    cpu_wait_data(becker, 50);
                got.push_back(becker.ReadFromDevice(PMD85_BECKER_DATA, 0));
            }
            CHECK(memcmp(got.data(), want, 4) == 0, "the CPU read %02X %02X %02X %02X",
                  got[0], got[1], got[2], got[3]);
            CHECK(!(becker.ReadFromDevice(PMD85_BECKER_STATUS, 0) & 0x02),
                  "the CPU has more than the DriveWire bytes");
        }

        /* the image, through the module's 8255 */
        {
            bool same = true;
            for (unsigned a = 0; a < 32768 && same; a += 97)
                same = mega_peek(mega, 0, a) == img[a] && mega_peek(mega, 1, a) == img[32768 + a];
            same = same && mega_peek(mega, 1, 32767) == img[65535];
            CHECK(same, "the MegaModule does not hold the pushed image");
        }

        /* refused, no module, aborted */
        auto poll_until = [&](int want) {
            for (int f = 0; f < 500 && stage < want; f++) {
                becker.FramePoll();
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        };
        poll_until(2);
        becker.SetMegaModule(nullptr);
        go = true;
        poll_until(3);
        becker.SetMegaModule(&mega);
        go = false;
        poll_until(4);
        CHECK(mega_peek(mega, 0, 0) == img[0] && mega_peek(mega, 1, 0) == img[32768],
              "an aborted push changed the module");
        go2 = true;
        poll_until(5);
        if (stage < 5) shutdown(cfd, SHUT_RDWR);   /* unblock the server */
        server.join();
        CHECK(memcmp(nak_reply, DBC_NAK, DBC_REPLY_LEN) == 0, "OPEN of size 0 not answered with NAK");
        CHECK(memcmp(nomod_reply, DBC_NAK, DBC_REPLY_LEN) == 0, "OPEN with no MegaModule not NAKed");
        CHECK(done && !memcmp(abort_reply[0], DBC_ACK, DBC_REPLY_LEN) &&
              !memcmp(abort_reply[1], DBC_ACK, DBC_REPLY_LEN) &&
              !memcmp(abort_reply[2], DBC_ACK, DBC_REPLY_LEN), "the aborted push was not ACKed");
        CHECK(becker.RomLoads(&last) == 2 && last == 32768,
              "a refused or aborted push loaded something, or the smaller one did not");
        CHECK(!memcmp(small_reply[0], DBC_ACK, DBC_REPLY_LEN) &&
              small_reply[1][0] == 0 && !memcmp(small_reply[2], DBC_ACK, DBC_REPLY_LEN),
              "the smaller push was not ACKed");
        /* the smaller image is all there is: page 1 is gone, not the old one */
        CHECK(mega_peek(mega, 0, 0) == 0x77 && mega_peek(mega, 0, 32767) == 0x77,
              "the smaller image is not in page 0");
        CHECK(mega_peek(mega, 1, 0) == 0xFF && mega_peek(mega, 1, 1000) == 0xFF,
              "page 1 still holds the previous image (%02X)", mega_peek(mega, 1, 0));
        CHECK(!(becker.ReadFromDevice(PMD85_BECKER_STATUS, 0) & 0x02),
              "frame bytes reached the CPU");
    }

    /* ---- 4. port 3Eh: status, control, and a reset ---- */
    {
        auto st = [&] { return becker.ReadFromDevice(PMD85_BECKER_STATUS, 0); };
        auto rd = [&] { return becker.ReadFromDevice(PMD85_BECKER_DATA, 0); };
        auto ctl = [&](uint8_t v) { becker.WriteToDevice(PMD85_BECKER_STATUS, v, 0); };
        auto srv_send = [&](std::initializer_list<uint8_t> b) {
            std::vector<uint8_t> v(b);
            send_all(cfd, v.data(), v.size());
        };

        CHECK(st() & PMD85_BECKER_ST_TXRDY, "no TX ready on a live link");

        /* 02h: one byte taken in, one still in the socket -- both go */
        srv_send({ 0xA1, 0xA2 });
        cpu_wait_data(becker, 50);
        CHECK(rd() == 0xA1, "the first byte");
        srv_send({ 0xA3 });
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        ctl(PMD85_BECKER_CTL_DISCARD_RX);
        CHECK(!(st() & PMD85_BECKER_ST_RXRDY), "data after discarding the input");
        srv_send({ 0xB1 });
        cpu_wait_data(becker, 50);
        uint8_t v = rd();
        CHECK(v == 0xB1, "after the discard the CPU read %02X, not B1", v);

        /* 00h: nothing goes */
        srv_send({ 0xC1 });
        cpu_wait_data(becker, 50);
        ctl(0x00);
        CHECK((st() & PMD85_BECKER_ST_RXRDY) && rd() == 0xC1, "00h discarded the input");

        /* 01h: the CPU's bytes not sent yet go, the next ones are sent */
        becker.WriteToDevice(PMD85_BECKER_DATA, 0xD1, 0);
        becker.WriteToDevice(PMD85_BECKER_DATA, 0xD2, 0);
        ctl(PMD85_BECKER_CTL_DISCARD_TX);
        becker.WriteToDevice(PMD85_BECKER_DATA, 0xD3, 0);
        st();   /* flushes */
        uint8_t got[4];
        size_t ngot = 0;
        while (ngot < sizeof got && readable(cfd, 50) && net_recv(cfd, got + ngot, 1) == 1)
            ngot++;
        CHECK(ngot == 1 && got[0] == 0xD3, "the server got %zu byte(s), first %02X", ngot,
              ngot ? got[0] : 0);

        /* a reset during a push: the next WRITE is refused, the abort is
         * ACKed, and the module is as it was (32 KB of 77h from 3.) */
        uint8_t w[DBC_MAX_WIRE], r[DBC_REPLY_LEN];
        uint32_t seg = 0;
        const uint8_t od[5] = { 0, 0x00, 0x80, 0x00, 0x00 };   /* 32 KB */
        std::vector<uint8_t> blk(512, 0x11);
        int loads_before = becker.RomLoads(nullptr);
        int n = dbc_encode(DBC_SEGMENT_OPEN, &seg, 1, 2, od, 5, w, sizeof w);
        CHECK(push_frame(becker, cfd, w, n, r) && !memcmp(r, DBC_ACK, DBC_REPLY_LEN), "reset test: OPEN");
        n = dbc_encode(DBC_SEGMENT_WRITE, nullptr, 0, 0, blk.data(), 512, w, sizeof w);
        CHECK(push_frame(becker, cfd, w, n, r) && !memcmp(r, DBC_ACK, DBC_REPLY_LEN), "reset test: WRITE");
        becker.ResetDevice(0);
        CHECK(push_frame(becker, cfd, w, n, r) && !memcmp(r, DBC_NAK, DBC_REPLY_LEN),
              "a WRITE after a reset was not NAKed");
        const uint8_t one = 0x01;
        n = dbc_encode(DBC_SEGMENT_CLOSE, nullptr, 0, 0, &one, 1, w, sizeof w);
        CHECK(push_frame(becker, cfd, w, n, r) && !memcmp(r, DBC_ACK, DBC_REPLY_LEN),
              "the abort after a reset was not ACKed");
        CHECK(becker.RomLoads(nullptr) == loads_before && mega_peek(mega, 0, 0) == 0x77,
              "a push cut by a reset loaded something");
        /* and the next push goes in as usual */
        n = dbc_encode(DBC_SEGMENT_OPEN, &seg, 1, 2, od, 5, w, sizeof w);
        bool ok = push_frame(becker, cfd, w, n, r) && !memcmp(r, DBC_ACK, DBC_REPLY_LEN);
        n = dbc_encode(DBC_SEGMENT_WRITE, nullptr, 0, 0, blk.data(), 512, w, sizeof w);
        for (int b = 0; b < 64 && ok; b++)
            ok = push_frame(becker, cfd, w, n, r) && !memcmp(r, DBC_ACK, DBC_REPLY_LEN);
        n = dbc_encode(DBC_SEGMENT_CLOSE, nullptr, 0, 0, nullptr, 0, w, sizeof w);
        ok = ok && push_frame(becker, cfd, w, n, r) && !memcmp(r, DBC_ACK, DBC_REPLY_LEN);
        CHECK(ok && becker.RomLoads(nullptr) == loads_before + 1 && mega_peek(mega, 0, 0) == 0x11,
              "the push after the reset did not load");
        CHECK(!(st() & PMD85_BECKER_ST_RXRDY), "frame bytes reached the CPU");
    }

    /* ---- 5. the server goes away and comes back ---- */
    close(cfd);
    {
        uint8_t v = 0x00;
        /* the device notices on its next receive */
        for (int f = 0; f < 50 && becker.LinkUp(); f++) {
            becker.FramePoll();
            becker.WriteToDevice(PMD85_BECKER_DATA, v, 0);
            becker.ReadFromDevice(PMD85_BECKER_STATUS, 0);
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        CHECK(!becker.LinkUp(), "a closed server still looks linked");
        std::thread acceptor2([&] { cfd = accept(lfd, nullptr, nullptr); });
        CHECK(wait_link(becker, 150), "did not reconnect");
        acceptor2.join();
        if (cfd >= 0) close(cfd);
    }

    close(lfd);
    if (failures) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    std::printf("becker: ok\n");
    return 0;
}
