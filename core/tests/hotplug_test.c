/*
 * hotplug_test: the MIF 85, the Mouse 602, the PMD 32 and the joystick
 * interface plugged in and out of a running machine (pmd85host_set_
 * peripherals) -- the same machine goes on, memory kept, no reset, and each
 * device is there or gone as asked. Twice round, MIF 85 and the mouse
 * together too (both hang on the timer), and a reset at the end with MIF 85
 * plugged back (its SAA1099 is a global).
 *
 * Copyright (C) 2026 FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <string.h>

#include "pmd85debug.h"
#include "pmd85_host.h"
#include "pmd85_host_internal.h"
#include "roms_embedded.h"
#include "test_util.h"

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { fprintf(stderr, "FAIL: " __VA_ARGS__); fputc('\n', stderr); failures++; } } while (0)

static void frames(int n)
{
    while (n-- > 0)
        pmd85host_core_run_frame();
}

static int has_mouse(void)
{
    const char *name = pmd85host_port_name(0x8C);
    return name != NULL;
}

/* plug as asked, run a few frames, and check the machine and the devices */
static void plug(pmd85host_config *c, int mif85, int mouse, int pmd32, int joystick,
                 void *machine, const char *what)
{
    pmd85debug_io io;
    uint64_t t0 = 0, t1 = 0, f0 = 0, f1 = 0;
    int in;

    pmd85host_dbg_clock(&t0, &f0, &in);
    c->mif85 = mif85;
    c->mouse602 = mouse;
    c->pmd32 = pmd32;
    c->joystick_gpio0 = c->joystick_gpio1 = joystick;
    pmd85host_set_peripherals(c);
    frames(5);
    pmd85host_dbg_clock(&t1, &f1, &in);
    pmd85host_dbg_io(&io);
    CHECK(pmd85host_machine_ptr() == machine, "%s: the machine was rebuilt", what);
    CHECK(f1 == f0 + 5, "%s: frames %llu -> %llu", what, (unsigned long long)f0,
          (unsigned long long)f1);
    CHECK(pmd85host_dbg_peek(0x7000) == 0xA5, "%s: memory not kept (%02X)", what,
          pmd85host_dbg_peek(0x7000));
    CHECK(io.mif85 == mif85, "%s: MIF 85 %d", what, io.mif85);
    CHECK(io.pmd32 == pmd32, "%s: PMD 32 %d", what, io.pmd32);
    CHECK(has_mouse() == mouse, "%s: Mouse 602 %d", what, has_mouse());
}

int main(void)
{
    char dir[800], p[1300];
    pmd85host_config c;
    void *machine;

    if (test_mkdtemp(dir, sizeof dir, "pmd85-hotplug") != 0) return 77;
    for (int i = 0; i < pmd85_embedded_rom_count; i++) {
        snprintf(p, sizeof p, "%s/%s", dir, pmd85_embedded_roms[i].name);
        FILE *f = fopen(p, "wb");
        if (!f) return 77;
        fwrite(pmd85_embedded_roms[i].data, 1, pmd85_embedded_roms[i].size, f);
        fclose(f);
    }

    pmd85host_config_defaults(&c);
    c.model = PMD85_MODEL_2A;
    c.becker = 0;
    snprintf(c.monitor, sizeof c.monitor, "%s/monit2A.rom", dir);
    if (!pmd85host_core_start(&c)) {
        fprintf(stderr, "start failed: %s\n", pmd85host_last_error());
        return 77;
    }
    frames(50);
    machine = pmd85host_machine_ptr();
    CHECK(pmd85host_dbg_poke(0x7000, 0xA5), "poke");

    for (int round = 0; round < 2; round++) {
        plug(&c, 1, 0, 0, 0, machine, "MIF 85 in");
        plug(&c, 1, 1, 0, 0, machine, "and the mouse");
        plug(&c, 0, 1, 0, 0, machine, "MIF 85 out");
        plug(&c, 0, 0, 1, 1, machine, "the mouse out, the PMD 32 and the joystick in");
        plug(&c, 0, 0, 0, 1, machine, "the PMD 32 out");
        plug(&c, 1, 1, 1, 0, machine, "all but the joystick");
        plug(&c, 0, 0, 0, 0, machine, "nothing");
    }
    /* a reset after: MIF 85's SAA1099 is a global (Mif85::ResetDevice
     * clears it), and the GPIO's reset signals must not reach a PMD 32 that
     * was unplugged */
    plug(&c, 1, 0, 0, 0, machine, "MIF 85 for the reset");
    pmd85host_core_reset();
    frames(5);
    plug(&c, 0, 0, 1, 0, machine, "the PMD 32 for the reset");
    pmd85host_core_reset();
    frames(5);
    plug(&c, 0, 0, 0, 0, machine, "nothing for the reset");
    pmd85host_core_reset();
    frames(5);
    CHECK(pmd85host_machine_ptr() == machine, "a reset rebuilt the machine");

    /* MIF 85 plugged into a machine rebuilt without it, and out again */
    plug(&c, 0, 0, 0, 0, machine, "nothing for the rebuild");
    c.model = PMD85_MODEL_3;
    snprintf(c.monitor, sizeof c.monitor, "%s/monit3.rom", dir);
    pmd85host_core_reconfigure(&c);
    frames(5);
    CHECK(pmd85host_machine_ptr() != machine, "no rebuild");
    {
        pmd85debug_io io;
        pmd85host_dbg_io(&io);
        CHECK(!io.mif85, "MIF 85 on the rebuilt machine");
    }
    c.mif85 = 1;
    pmd85host_set_peripherals(&c);
    frames(5);
    {
        pmd85debug_io io;
        pmd85host_dbg_io(&io);
        CHECK(io.mif85, "MIF 85 not plugged into the rebuilt machine");
    }
    c.mif85 = 0;
    pmd85host_set_peripherals(&c);
    frames(2);

    pmd85host_core_stop();
    test_rmtree(dir);
    if (failures) return 1;
    printf("hotplug: ok\n");
    return 0;
}
