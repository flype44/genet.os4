/* SPDX-License-Identifier: MPL-2.0 */
// Derived from apic.intc, src/os4/apic_state.c (AmigaPorts, MPL-2.0).
#include "device.h"
#include "mmio.h"

#include <exec/execbase.h>
#include <exec/memory.h>

enum { PAGE_BYTES = 4096 };

// Registers stay at their physical address. An existing page is used as it is if it suits registers, never remapped.
BOOL mapRegisters(struct ExecIFace* exec, APTR address)
{
    struct Library* library = (struct Library*)exec->Data.LibBase;
    struct MMUIFace* mmu = (struct MMUIFace*)exec->GetInterface(library, "mmu", 1, NULL);
    if (!mmu) {
        return FALSE;
    }

    const ULONG required = MEMATTRF_READ_WRITE | MEMATTRF_CACHEINHIBIT | MEMATTRF_GUARDED;
    const ULONG mask = MEMATTRF_NOT_MAPPED | MEMATTRF_RW_MASK | MEMATTRF_CACHEINHIBIT | MEMATTRF_GUARDED;
    APTR page = (APTR)((ULONG)address & ~(ULONG)(PAGE_BYTES - 1));
    ULONG attributes = mmu->GetMemoryAttrs(page, 0);
    BOOL borrowed = attributes != MEMATTRF_NOT_MAPPED;
    BOOL mapped = TRUE;

    if (!borrowed) {
        mapped = mmu->MapMemory(page, page, PAGE_BYTES, required);
        attributes = mmu->GetMemoryAttrs(page, 0);
    }

    mapped = mapped && (attributes & mask) == required && identityIoPage(exec, mmu, page, borrowed);
    if (!mapped) {
        exec->DebugPrintF("[genet] no access to the registers at %08lx, attributes %08lx\n", (ULONG)page, attributes);
    }

    exec->DropInterface((struct Interface*)mmu);
    return mapped;
}
