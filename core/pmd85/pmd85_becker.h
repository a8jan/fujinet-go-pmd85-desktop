/*
 * Becker port for the PMD 85: DriveWire over TCP to FujiNet.
 *
 * Two I/O ports, decoded as 3Eh/3Fh (address 3Eh, mask FEh -- nothing else on
 * the PMD 85 bus lives there):
 *
 *   3Eh  read: status   bit 0 (01h) a byte can be sent (the link is up)
 *                       bit 1 (02h) a received byte is waiting
 *        write: control bit 0 (01h) discard what the CPU sent that has not
 *                                   gone out yet
 *                       bit 1 (02h) discard what FujiNet sent that the CPU
 *                                   has not read
 *                       (1 discards; 00h does nothing, 03h both; bits 2-7
 *                       reserved, write 0)
 *   3Fh  data    read: the next received byte; write: send a byte
 *
 * The same layout as pmd85pico's card (its examples/term/README.md), so the
 * same 8080 code runs on both. A program resets both directions (OUT 3Eh,
 * 03h) before its first exchange: a reset in the middle of one can leave a
 * reply on its way that would put every later one a byte out of step.
 *
 * The PMD connects *out* to FujiNet, which runs the DriveWire server on the
 * loopback port (65505 for this app). Like XRoar's patched becker.c in the
 * CoCo app, the connection is lazy: a FujiNet that is not up yet (or is
 * restarted) is retried in the background, and the machine simply sees no data
 * until it is.
 *
 * ROM modules are pushed by FujiNet (DBC). When a ROM module image
 * (.rmm/.mrm) is mounted -- by CONFIG, or by FujiNet's own mount-all -- FujiNet
 * pushes it to the cartridge companion on this same link: SLIP-framed FujiBus
 * packets interleaved with the DriveWire replies, each answered with an ACK or
 * a NAK (dbc.h has the protocol). The device splits the frames out of the
 * stream, so the CPU never sees them, stages the image and loads it into the
 * MegaModule on the final CLOSE. The CPU runs on meanwhile; nothing takes the
 * link over. While a push is open, FramePoll() keeps answering within a
 * per-frame budget, so a push goes at socket speed whether or not the CPU is
 * polling the port. A machine reset cancels a push in progress: its next
 * WRITE (or the CLOSE) is NAKed, and FujiNet gives up on it.
 *
 * Emulator thread only, except LinkUp()/RxPending()/RomLoads(), which are
 * atomics.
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

#ifndef PMD85_BECKER_H
#define PMD85_BECKER_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "PeripheralDevice.h"
#include "pmd85_mega.h"
#include "dbc.h"

#define PMD85_BECKER_ADR    0x3E
#define PMD85_BECKER_MASK   0xFE
#define PMD85_BECKER_STATUS 0x3E
#define PMD85_BECKER_DATA   0x3F
/* 3Eh read */
#define PMD85_BECKER_ST_TXRDY  0x01
#define PMD85_BECKER_ST_RXRDY  0x02
/* 3Eh write */
#define PMD85_BECKER_CTL_DISCARD_TX 0x01
#define PMD85_BECKER_CTL_DISCARD_RX 0x02

class PmdBecker : public PeripheralDevice
{
public:
    typedef void (*TraceFn)(int dir, const uint8_t *buf, size_t len);
    /* A DBC frame FujiNet sent (C0 to C0) and the reply it got. */
    typedef void (*DbcTraceFn)(const uint8_t *frame, size_t n,
                               const uint8_t *reply, size_t rn);

    PmdBecker(const char *host, int port);
    virtual ~PmdBecker();

    virtual void ResetDevice(int ticks) override;
    virtual void WriteToDevice(BYTE port, BYTE value, int ticks) override;
    virtual BYTE ReadFromDevice(BYTE port, int ticks) override;

    /* Where a pushed ROM module goes; NULL when no MegaModule is in (FujiNet's
     * pushes are then refused). */
    void SetMegaModule(PmdMegaModule *mega) { megaModule = mega; }

    /* Once per frame, before the frame runs: connect/retry, flush, receive,
     * and keep an open ROM push moving; also refills the per-frame wait
     * budget. */
    void FramePoll();

    bool LinkUp() const { return linkUp.load(std::memory_order_relaxed); }
    int  RxPending() const { return rxPending.load(std::memory_order_relaxed); }
    int  RomLoads(int *lastSize) const {
        if (lastSize) *lastSize = romLastSize.load(std::memory_order_relaxed);
        return romLoads.load(std::memory_order_relaxed);
    }

    static void SetTrace(TraceFn fn);
    static void SetDbcTrace(DbcTraceFn fn);

private:
    enum State { ST_DOWN, ST_CONNECTING, ST_UP };

    std::string host;
    int port;
    State state;
    long long fd;            /* socket handle (SOCKET on Windows) */
    long long retryAtMs;

    /* PMD -> FujiNet, not yet sent: the CPU's bytes and our DBC replies, in
     * the order they go out; txFrame marks the reply bytes (1), which are
     * queued whole, so no CPU byte can land inside one, and are not traced
     * as the CPU's */
    std::vector<uint8_t> tx;
    std::vector<uint8_t> txFrame;
    std::vector<uint8_t> rx;       /* FujiNet -> CPU, not yet read */
    size_t rxPos;

    int  emptyPolls;         /* status reads with nothing to read, since a pump */
    bool awaitingReply;      /* sent something, nothing back yet */
    long long waitBudgetUs;  /* how long the CPU may stall on replies this frame */

    /* the ROM push: the frames split out of the stream, the protocol, and
     * the image being staged */
    dbc_demux demux;
    dbc_rx dbcRx;
    std::vector<uint8_t> romData;
    PmdMegaModule *megaModule;
    bool pushCancelled;      /* the machine was reset during this push */

    std::atomic<bool> linkUp;
    std::atomic<int>  rxPending;
    std::atomic<int>  romLoads;
    std::atomic<int>  romLastSize;

    void StartConnect();
    void CheckConnect();
    void Drop(const char *why);
    bool Flush();
    bool Receive(int waitMs);
    void Pump(bool mayWait);
    void ServicePush(int budgetMs);
    long ReadSock(uint8_t *buf, size_t len, int waitMs);
    long WriteSock(const uint8_t *buf, size_t len);
    void UpdatePending();
    void DiscardTx();
    void DiscardRx();

    /* dbc_demux / dbc_sink callbacks */
    static void OnCpuBytes(void *ctx, const uint8_t *bytes, size_t n);
    static void OnFrame(void *ctx, const dbc_packet *pkt, const uint8_t *wire, size_t n);
    static bool SinkCanOpen(void *ctx);
    static bool SinkBegin(void *ctx, uint32_t size);
    static bool SinkAppend(void *ctx, const uint8_t *data, size_t n);
    static bool SinkCommit(void *ctx);
    static void SinkDiscard(void *ctx);
};

#endif /* PMD85_BECKER_H */
