/*
 * pmd_chars: the PMD key and Shift that type a character, per model, for the
 * Natural key mode and paste (session_internal.h's pmd_char_key).
 *
 * The table is pmd_chars_table.h, generated from GPMD85Emulator's virtual
 * keyboard legends (tools/gpmd85/make-key-chars.py); the models share the
 * layouts as that keyboard dialog does.
 *
 * Copyright (C) 2026 FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stddef.h>
#include <stdint.h>

#include "session_internal.h"
#include "pmd_chars_table.h"

static const pmd_char_entry *table_for(int model)
{
    switch (model) {
    case PMD85SESSION_MODEL_1:     return k_chars_pmd85_1;
    case PMD85SESSION_MODEL_2:
    case PMD85SESSION_MODEL_2A:    return k_chars_pmd85_2;
    case PMD85SESSION_MODEL_3:     return k_chars_pmd85_3;
    case PMD85SESSION_MODEL_MATO:  return k_chars_mato;
    case PMD85SESSION_MODEL_ALFA:  return k_chars_alfa;
    case PMD85SESSION_MODEL_ALFA2: return k_chars_alfa2;
    case PMD85SESSION_MODEL_C2717: return k_chars_c2717;
    default:                       return NULL;
    }
}

static const pmd_char_entry *find(const pmd_char_entry *t, uint32_t ch)
{
    for (; t && t->ch; t++)
        if ((uint32_t)(unsigned char)t->ch == ch) return t;
    return NULL;
}

int pmd_char_key(int model, uint32_t ch, unsigned *usage, int *shift)
{
    const pmd_char_entry *t = table_for(model);
    const pmd_char_entry *k;

    if (ch < 0x20 || ch > 0x7E) return 0;
    k = find(t, ch);
    /* a model without lower case (the 85-1, the Alfa) types its capitals */
    if (!k && ch >= 'a' && ch <= 'z') k = find(t, ch - 32);
    if (!k && ch >= 'A' && ch <= 'Z') k = find(t, ch + 32);
    if (!k) return 0;
    if (usage) *usage = k->usage;
    if (shift) *shift = k->shift;
    return 1;
}
