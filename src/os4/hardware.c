/* SPDX-License-Identifier: MPL-2.0 */
// What genet.c needs of the system, and the settings GenetConfig wrote under OS3.
#include "device.h"

#include <exec/memory.h>
#include <interfaces/dos.h>

static const char configName[] = "DEVS:Networks/genet.config";

enum {
    REGISTER_BYTES = 0x10000,
    PAGE_BYTES = 4096,
    CACHE_LINE = 32,                // dcbf steps. Emu68 cleans a whole line of 64 bytes each time
    UMAC_MAC0 = 0x80c,
    UMAC_MAC1 = 0x810
};

static struct TimerIFace* ITimerDelay;

// The controller is little-endian
uint32_t genetRead(const struct Genet* genet, uint32_t offset)
{
    uint32_t value;

    __asm__ volatile ("lwbrx %0,0,%1\n\teieio" : "=r"(value) : "r"(genet->registers + offset) : "memory");
    return value;
}

void genetWrite(const struct Genet* genet, uint32_t offset, uint32_t value)
{
    // What was written to memory must be there before the controller is told
    __asm__ volatile ("sync\n\tstwbrx %0,0,%1\n\teieio" : : "r"(value), "r"(genet->registers + offset) : "memory");
}

void genetDelay(uint32_t microseconds)
{
    ITimerDelay->MicroDelay(microseconds);
}

void genetFlush(const void* address, uint32_t length)
{
    const ULONG end = (ULONG)address + length;

    for (ULONG line = (ULONG)address & ~(ULONG)(CACHE_LINE - 1); line < end; line += CACHE_LINE) {
        __asm__ volatile ("dcbf 0,%0" : : "r"(line) : "memory");
    }

    __asm__ volatile ("sync" : : : "memory");
}

static BOOL readHex(const char** text, ULONG* value)
{
    const char* start = *text;

    for (*value = 0;; ++*text) {
        const char c = **text;

        if (c >= '0' && c <= '9') {
            *value = *value << 4 | (ULONG)(c - '0');
        } else if ((c | 32) >= 'a' && (c | 32) <= 'f') {
            *value = *value << 4 | (ULONG)((c | 32) - 'a' + 10);
        } else {
            return *text != start;
        }
    }
}

static BOOL startsWith(const char** text, const char* keyword)
{
    const char* at = *text;

    while (*keyword) {
        if (*at++ != *keyword++) {
            return FALSE;
        }
    }

    *text = at;
    return TRUE;
}

static void readLine(struct Genet* genet, const char* text)
{
    ULONG value;

    if (startsWith(&text, "BASE ")) {
        if (readHex(&text, &value)) {
            genet->registers = value;
        }
    } else if (startsWith(&text, "PHY ")) {
        if (readHex(&text, &value)) {       // two decimal digits at most
            genet->phy = (value >> 4) * 10 + (value & 15);
        }
    } else if (startsWith(&text, "MAC ")) {
        for (int i = 0; i < 6 && readHex(&text, &value); ++i) {
            genet->mac[i] = value;
            text += *text == ':';
        }
    }
}

BOOL readConfig(struct GenetBase* base)
{
    struct ExecIFace* exec = base->exec;
    struct Genet* genet = &base->unit.hardware;
    struct Library* library = exec->OpenLibrary("dos.library", 50);
    struct DOSIFace* dos = library ? (struct DOSIFace*)exec->GetInterface(library, "main", 1, NULL) : NULL;

    if (dos) {
        const BPTR file = dos->Open(configName, MODE_OLDFILE);

        if (file) {
            char line[128];

            while (dos->FGets(file, line, sizeof line)) {
                readLine(genet, line);
            }
            dos->Close(file);
        }

        exec->DropInterface((struct Interface*)dos);
    }
    if (library) {
        exec->CloseLibrary(library);
    }
    if (!genet->registers) {
        exec->DebugPrintF("[genet] no BASE in %s\n", configName);
    }

    return genet->registers != 0;
}

static BOOL validAddress(const UBYTE* mac)
{
    return !(mac[0] & 1) && (mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5]);
}

// The firmware or the driver before us may have left the address in the controller
static BOOL findAddress(struct Genet* genet)
{
    if (!validAddress(genet->mac)) {
        genetLeaveReset(genet);
        const ULONG high = genetRead(genet, UMAC_MAC0);
        const ULONG low = genetRead(genet, UMAC_MAC1);

        genet->mac[0] = high >> 24;
        genet->mac[1] = high >> 16;
        genet->mac[2] = high >> 8;
        genet->mac[3] = high;
        genet->mac[4] = low >> 8;
        genet->mac[5] = low;
    }

    return validAddress(genet->mac);
}

static BOOL allocateRings(struct ExecIFace* exec, struct Genet* genet)
{
    genet->memory = exec->AllocVecTags(GENET_MEMORY, AVT_Type, MEMF_SHARED, AVT_Contiguous, TRUE, AVT_Lock, TRUE,
        AVT_Alignment, PAGE_BYTES, AVT_PhysicalAlignment, PAGE_BYTES, AVT_ClearWithValue, 0, TAG_DONE);
    if (!genet->memory) {
        return FALSE;
    }

    struct DMAEntry* entry = NULL;
    const ULONG count = exec->StartDMA(genet->memory, GENET_MEMORY, 0);

    if (count == 1) {
        entry = exec->AllocSysObjectTags(ASOT_DMAENTRY, ASODMAE_NumEntries, 1, TAG_DONE);
    }
    if (entry) {
        exec->GetDMAList(genet->memory, GENET_MEMORY, 0, entry);
        genet->physical = (ULONG)entry->PhysicalAddress;
        exec->FreeSysObject(ASOT_DMAENTRY, entry);
    }
    if (count) {
        exec->EndDMA(genet->memory, GENET_MEMORY, DMAF_NoModify);
    }

    return entry != NULL;
}

BOOL openHardware(struct GenetUnit* unit)
{
    struct ExecIFace* exec = unit->base->exec;
    struct Genet* genet = &unit->hardware;
    const char* problem = NULL;

    ITimerDelay = unit->timer_iface;
    for (ULONG offset = 0; offset < REGISTER_BYTES; offset += PAGE_BYTES) {
        if (!mapRegisters(exec, (APTR)(genet->registers + offset))) {
            return FALSE;
        }
    }

    if (!genetProbe(genet)) {
        problem = "no GENET v5";
    } else if (!findAddress(genet)) {
        problem = "no Ethernet address";
    } else if (!allocateRings(exec, genet)) {
        problem = "no memory for the rings";
    }

    if (problem) {
        exec->DebugPrintF("[genet] %s at %08lx\n", problem, (ULONG)genet->registers);
        return FALSE;
    }

    for (int i = 0; i < 6; ++i) {
        unit->address[i] = genet->mac[i];
    }
    exec->DebugPrintF("[genet] registers %08lx, PHY %ld, %02lx:%02lx:%02lx:%02lx:%02lx:%02lx, rings at %08lx\n",
        (ULONG)genet->registers, (LONG)genet->phy, (ULONG)genet->mac[0], (ULONG)genet->mac[1], (ULONG)genet->mac[2],
        (ULONG)genet->mac[3], (ULONG)genet->mac[4], (ULONG)genet->mac[5], (ULONG)genet->physical);
    return TRUE;
}

void closeHardware(struct GenetUnit* unit)
{
    struct Genet* genet = &unit->hardware;

    if (genet->running) {
        genetStop(genet);
    }
    if (genet->memory) {
        unit->base->exec->FreeVec(genet->memory);
        genet->memory = NULL;
    }
}
