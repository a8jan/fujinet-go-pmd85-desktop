/*
 * controls-dump: the Controllers window's display list as JSON, for
 * tools/controls/render.py (which paints it with cairo) -- a way to look at
 * the art, and at a state of it, without a window.
 *
 *   controls-dump keyboard|joysticks [--model N] [--held1 BITS] [--held2 BITS]
 *                 [--keys I,J,...] [--latched I] [--leds BITS] [--stopped]
 *                 [--map 0|1|2] [--target T] [--bindings] [--no-joy1]
 *                 [--no-interface] [--hover-stick P | --hover-fire P | --hover-key I]
 *
 * Copyright (C) 2026 FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pmd85controls.h"

static pmd85_art g_art[PMD85_ART_MAX];

static void json_str(const char *s)
{
    putchar('"');
    for (; *s; s++) {
        if (*s == '"' || *s == '\\') printf("\\%c", *s);
        else putchar(*s);
    }
    putchar('"');
}

int main(int argc, char **argv)
{
    pmd85_controls_state st;
    pmd85_controls_view v;
    int scene, n;
    float w, h;

    if (argc < 2) {
        fprintf(stderr, "usage: controls-dump keyboard|joysticks [options]\n");
        return 2;
    }
    scene = strcmp(argv[1], "keyboard") == 0 ? PMD85_SCENE_KEYBOARD : PMD85_SCENE_JOYSTICKS;
    memset(&st, 0, sizeof st);
    memset(&v, 0, sizeof v);
    st.model = 2;               /* the 2A */
    st.running = 1;
    st.joysticks = 3;
    st.joystick_interface = 1;
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i], *val = i + 1 < argc ? argv[i + 1] : "0";
        if (!strcmp(a, "--model")) { st.model = atoi(val); i++; }
        else if (!strcmp(a, "--held1")) { st.held[0] = (unsigned)strtoul(val, NULL, 0); i++; }
        else if (!strcmp(a, "--held2")) { st.held[1] = (unsigned)strtoul(val, NULL, 0); i++; }
        else if (!strcmp(a, "--keys")) {
            char buf[256], *tok;
            snprintf(buf, sizeof buf, "%s", val);
            for (tok = strtok(buf, ","); tok; tok = strtok(NULL, ","))
                if (atoi(tok) >= 0 && atoi(tok) < PMD85_KEYCAPS_MAX) st.keys[atoi(tok)] |= 1;
            i++;
        }
        else if (!strcmp(a, "--latched")) { st.keys[atoi(val) % PMD85_KEYCAPS_MAX] |= 2; i++; }
        else if (!strcmp(a, "--leds")) { st.leds = atoi(val); i++; }
        else if (!strcmp(a, "--stopped")) st.running = 0;
        else if (!strcmp(a, "--map")) { v.map = atoi(val); i++; }
        else if (!strcmp(a, "--target")) { v.map_target = atoi(val); i++; }
        else if (!strcmp(a, "--bindings")) v.show_bindings = 1;
        else if (!strcmp(a, "--no-joy1")) { st.joysticks &= ~1u; st.pmd32 = 1; }
        else if (!strcmp(a, "--no-interface")) { st.joysticks = 0; st.joystick_interface = 0; }
        else if (!strcmp(a, "--hover-stick")) { v.hover.kind = PMD85_HIT_STICK; v.hover.port = atoi(val); i++; }
        else if (!strcmp(a, "--hover-fire")) { v.hover.kind = PMD85_HIT_FIRE; v.hover.port = atoi(val); i++; }
        else if (!strcmp(a, "--hover-key")) { v.hover.kind = PMD85_HIT_KEY; v.hover.key = atoi(val); i++; }
        else { fprintf(stderr, "controls-dump: unknown option %s\n", a); return 2; }
    }
    snprintf(st.bind[PMD85_TARGET_JOY(0, PMD85_ACT_UP)], sizeof st.bind[0], "W");
    snprintf(st.bind[PMD85_TARGET_JOY(0, PMD85_ACT_FIRE)], sizeof st.bind[0], "Space \xc2\xb7 South");

    pmd85_controls_size(scene, st.model, &w, &h);
    n = pmd85_controls_art(scene, &st, &v, g_art, PMD85_ART_MAX);
    printf("{\"w\": %.3f, \"h\": %.3f, \"accent\": %u, \"art\": [\n", w, h, PMD85_ACCENT_RGB);
    for (int i = 0; i < n; i++) {
        const pmd85_art *a = &g_art[i];
        printf(" {\"op\": %d, \"x\": %.3f, \"y\": %.3f, \"w\": %.3f, \"h\": %.3f, \"r\": %.3f, "
               "\"fill\": %u, \"stroke\": %u, \"lw\": %.3f, \"align\": %d, \"bold\": %d, \"pts\": [",
               a->op, a->x, a->y, a->w, a->h, a->r, a->fill, a->stroke, a->lw, a->align, a->bold);
        for (int k = 0; k < 2 * a->npts; k++)
            printf("%s%.3f", k ? ", " : "", a->pts[k]);
        printf("], \"text\": ");
        json_str(a->text);
        printf("}%s\n", i + 1 < n ? "," : "");
    }
    printf("]}\n");
    return 0;
}
