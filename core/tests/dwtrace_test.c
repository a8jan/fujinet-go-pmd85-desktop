/*
 * The FujiNet tab's trace (core/debugger/dwtrace.c) with made-up bytes: a
 * DriveWire exchange, then the frames of a ROM push (DBC) as the Becker port
 * hands them over -- each OPEN and CLOSE an entry of its own, the WRITEs
 * folded into one, a NAKed WRITE starting a new one -- and the bytes kept
 * for the dump: the frame IN, the reply OUT.
 *
 * Copyright (C) 2026 FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <string.h>

#include "dbc.h"
#include "dwtrace.h"

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { fprintf(stderr, "FAIL: " __VA_ARGS__); fputc('\n', stderr); failures++; } } while (0)

static pmd85_fuji_packet got[DWTRACE_MAX];

static int frame(uint8_t cmd, const uint32_t *params, int np, const uint8_t *data, size_t len,
                 uint8_t *w)
{
    return dbc_encode(cmd, params, np, np ? 2 : 0, data, len, w, DBC_MAX_WIRE);
}

int main(void)
{
    static uint8_t w[DBC_MAX_WIRE];
    dwtrace *t = dwtrace_create();
    uint8_t blk[512];
    uint32_t seg = 0;
    const uint8_t open_data[5] = { 0, 0x00, 0x08, 0x00, 0x00 };   /* 2048 B */
    int n, count;

    /* a DriveWire TIME, to have something before the push */
    {
        const uint8_t req = 0x23, reply[6] = { 126, 12, 8, 15, 0, 0 };
        dwtrace_feed(t, 1, &req, 1);
        dwtrace_feed(t, 0, reply, sizeof reply);
    }

    n = frame(DBC_SEGMENT_OPEN, &seg, 1, open_data, 5, w);
    dwtrace_dbc(t, w, (size_t)n, DBC_ACK, DBC_REPLY_LEN);
    memset(blk, 0xA5, sizeof blk);
    for (int b = 0; b < 3; b++) {
        n = frame(DBC_SEGMENT_WRITE, NULL, 0, blk, sizeof blk, w);
        dwtrace_dbc(t, w, (size_t)n, DBC_ACK, DBC_REPLY_LEN);
    }
    n = frame(DBC_SEGMENT_WRITE, NULL, 0, blk, sizeof blk, w);
    dwtrace_dbc(t, w, (size_t)n, DBC_NAK, DBC_REPLY_LEN);
    {
        const uint8_t abort = 0x01;
        n = frame(DBC_SEGMENT_CLOSE, NULL, 0, &abort, 1, w);
        dwtrace_dbc(t, w, (size_t)n, DBC_ACK, DBC_REPLY_LEN);
    }
    /* DriveWire again: the next exchange after the push */
    {
        const uint8_t req = 0x23, reply[6] = { 126, 12, 8, 15, 0, 1 };
        dwtrace_feed(t, 1, &req, 1);
        dwtrace_feed(t, 0, reply, sizeof reply);
    }

    count = dwtrace_get(t, got, DWTRACE_MAX);
    for (int i = 0; i < count; i++)
        printf("%s\n", got[i].text);
    CHECK(count == 6, "%d entries, want 6 (TIME, OPEN, WRITE x3, WRITE NAK, CLOSE, TIME)",
          count);
    if (count >= 5) {
        const pmd85_fuji_packet *o = &got[1], *wr = &got[2], *nak = &got[3], *cl = &got[4];
        CHECK(got[0].device == 0x23, "the first entry is not the TIME");
        CHECK(o->device == PMD85_FUJI_DEVICE_DBC && o->command == DBC_SEGMENT_OPEN && o->to_host,
              "OPEN entry: device %d command %d", o->device, o->command);
        CHECK(strstr(o->text, "OPEN segment 0, 2048 B") && strstr(o->text, "ACK"), "OPEN text: %s", o->text);
        /* the frame IN, the 8 reply bytes OUT */
        CHECK(o->nbytes == o->length + DBC_REPLY_LEN && o->nkept == o->nbytes,
              "OPEN bytes: %d, length %d, kept %d", o->nbytes, o->length, o->nkept);
        CHECK(o->data[0] == 0xC0 && o->data[1] == 0xFF && o->data[2] == DBC_SEGMENT_OPEN,
              "OPEN dump does not start with the frame");
        {
            int first_out = o->length;
            int ok = 1;
            for (int i = 0; i < o->nkept; i++)
                ok &= ((o->out_bits[i / 8] >> (i % 8)) & 1) == (i >= first_out);
            CHECK(ok, "OPEN: the frame is not IN and the reply OUT");
            CHECK(memcmp(o->data + first_out, DBC_ACK, DBC_REPLY_LEN) == 0, "OPEN: the reply bytes");
        }
        CHECK(wr->command == DBC_SEGMENT_WRITE && strstr(wr->text, "WRITE 3 blocks, 1536 B") &&
              strstr(wr->text, "ACK"), "folded WRITE text: %s", wr->text);
        CHECK(wr->nbytes == 3 * (520 + DBC_REPLY_LEN), "folded WRITE bytes %d", wr->nbytes);
        CHECK(nak->command == DBC_SEGMENT_WRITE && strstr(nak->text, "WRITE 512 B") &&
              strstr(nak->text, "NAK"), "NAKed WRITE text: %s", nak->text);
        CHECK(cl->command == DBC_SEGMENT_CLOSE && strstr(cl->text, "CLOSE, abort") &&
              strstr(cl->text, "ACK"), "CLOSE text: %s", cl->text);
    }
    {
        /* every byte on the port: the two TIMEs, and the six frames
         * (OPEN 15, four WRITEs of 520, CLOSE 9) with their 8-byte replies */
        const unsigned long long in = 12 + 15 + 4 * 520 + 9, out = 2 + 6 * DBC_REPLY_LEN;
        CHECK(dwtrace_bytes(t, 0) == in && dwtrace_bytes(t, 1) == out,
              "byte counts %llu in, %llu out; want %llu, %llu",
              (unsigned long long)dwtrace_bytes(t, 0), (unsigned long long)dwtrace_bytes(t, 1),
              in, out);
        /* both TIMEs (fixed length: done with their 6 bytes), six frames */
        CHECK(dwtrace_exchanges(t) == 2 + 6, "%llu exchanges, want 8",
              (unsigned long long)dwtrace_exchanges(t));
    }

    dwtrace_destroy(t);
    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    printf("dwtrace: ok\n");
    return 0;
}
