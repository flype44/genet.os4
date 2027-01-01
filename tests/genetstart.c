// SPDX-License-Identifier: MPL-2.0
// For QEMU only: puts the controller in the state a driver of OS3 leaves while the network runs (engines and MAC on, no
// buffer queued), to see "GenetConfig STOP" stop it.
#include <proto/dos.h>

#define BASE 0xfd580000
#define GENET(offset) (*(volatile ULONG*)(BASE + (offset)))

int main(void)
{
    GENET(0x3044) = __builtin_bswap32(1);
    GENET(0x5044) = __builtin_bswap32(1);
    GENET(0x0808) = __builtin_bswap32(3);
    Printf("before: RX DMA %08lx, TX DMA %08lx, UMAC %08lx\n", __builtin_bswap32(GENET(0x3044)),
        __builtin_bswap32(GENET(0x5044)), __builtin_bswap32(GENET(0x0808)));
    return 0;
}
