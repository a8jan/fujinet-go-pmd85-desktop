/*
 * The MegaModule as this host uses it: GPMD85Emulator's RomMegaModule (kept
 * unmodified), plus a load that leaves no trace of the image before.
 *
 * RomMegaModule::LoadRom fills the pages a new image covers and leaves the
 * rest alone, so after a smaller image the pages past it would still hold
 * the previous, larger one, selectable through the page register. LoadImage
 * releases them instead: they read as FFh, as on a module just made.
 *
 * Copyright (C) 2026 Jan Krupa, FujiNet Go contributors
 * SPDX-License-Identifier: MIT
 */

#ifndef PMD85_MEGA_H
#define PMD85_MEGA_H

#include "RomMegaModule.h"

class PmdMegaModule : public RomMegaModule
{
public:
    bool LoadImage(unsigned int size, BYTE *src)
    {
        if (!LoadRom(size, src))
            return false;
        const unsigned used = (size + ROM_PACK_SIZE - 1) / ROM_PACK_SIZE;
        for (unsigned i = used; i < MEGA_MODULE_MAX_PAGES; i++) {
            delete[] RomPages[i];
            RomPages[i] = NULL;
        }
        RomPack = RomPages[page];   /* a page past the image now reads FFh */
        return true;
    }
};

#endif /* PMD85_MEGA_H */
