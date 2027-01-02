// SPDX-License-Identifier: MPL-2.0
// GenetConfig: writes what the OS4 driver must know of the Ethernet of the Pi 4, read in the device tree of Emu68.
// Runs under AmigaOS 3, just before OS4 is loaded: OS4 has no devicetree.resource, and Emu68 chooses the address of
// the registers at each start.
// STOP: also stops the controller. Else it goes on writing received frames into memory that OS4 uses for something else,
// before the OS4 driver is even loaded. First NetShutdown, so that the driver of OS3 lets go of it.
#include <dos/dos.h>
#include <exec/types.h>

#include <proto/devicetree.h>
#include <proto/dos.h>
#include <proto/exec.h>

#define TEMPLATE "TO/A,STOP/S"
#define MAC_LENGTH 6

enum { ARG_TO, ARG_STOP, ARG_COUNT };

// Registers of the GENET v5, all little-endian
#define SYS_REV_CTRL 0x0000
#define SYS_RBUF_FLUSH_CTRL 0x0008
#define SYS_RBUF_FLUSH_RESET 2
#define INTRL2_0_MASK_SET 0x0210
#define INTRL2_1_MASK_SET 0x0250
#define UMAC_CMD 0x0808
#define UMAC_CMD_TX_ENABLE 1
#define UMAC_CMD_RX_ENABLE 2
#define UMAC_TX_FLUSH 0x0b34
#define RX_DMA_CONTROL 0x3044
#define TX_DMA_CONTROL 0x5044

const char VersionTag[] = "$VER: GenetConfig 0.1 (1.1.2027)";

APTR DeviceTreeBase;

static ULONG swap(ULONG value)
{
    return __builtin_bswap32(value);
}

static ULONG readRegister(ULONG base, ULONG offset)
{
    return swap(*(volatile ULONG*)(base + offset));
}

static void writeRegister(ULONG base, ULONG offset, ULONG value)
{
    *(volatile ULONG*)(base + offset) = swap(value);
}

// Receiver first, then both DMA engines. A frame under way gets 20 ms or more to reach the memory
static LONG stopController(ULONG base)
{
    const ULONG running = (readRegister(base, RX_DMA_CONTROL) | readRegister(base, TX_DMA_CONTROL)) & 1;

    // Each access to a register of the MAC (UMAC_...) is a bus error while it is in reset
    if (readRegister(base, SYS_RBUF_FLUSH_CTRL) & SYS_RBUF_FLUSH_RESET) {
        writeRegister(base, SYS_RBUF_FLUSH_CTRL, 0);
        Delay(1);
    }

    writeRegister(base, INTRL2_0_MASK_SET, 0xffffffff);
    writeRegister(base, INTRL2_1_MASK_SET, 0xffffffff);
    writeRegister(base, UMAC_CMD, readRegister(base, UMAC_CMD) & ~UMAC_CMD_RX_ENABLE);
    writeRegister(base, RX_DMA_CONTROL, 0);
    writeRegister(base, TX_DMA_CONTROL, 0);
    Delay(2);
    writeRegister(base, UMAC_TX_FLUSH, 1);
    Delay(1);
    writeRegister(base, UMAC_TX_FLUSH, 0);
    writeRegister(base, UMAC_CMD, readRegister(base, UMAC_CMD) & ~UMAC_CMD_TX_ENABLE);

    if ((readRegister(base, RX_DMA_CONTROL) | readRegister(base, TX_DMA_CONTROL)) & 1) {
        PutStr("GenetConfig: the DMA does not stop, do not start OS4\n");
        return RETURN_FAIL;
    }

    PutStr(running ? "GenetConfig: the network was still running, stopped\n" : "GenetConfig: controller at rest\n");
    return RETURN_OK;
}

// The cells of a node for the addresses or sizes of its children
static ULONG cellCount(APTR key, CONST_STRPTR name, ULONG missing)
{
    APTR property = DT_FindProperty(key, name);

    return property && DT_GetPropLen(property) >= 4 ? *(const ULONG*)DT_GetPropValue(property) : missing;
}

// Translate an address of a bus into one of its parent. Numbers above 32 bits are out of the reach of the 68k
static BOOL toParent(APTR bus, APTR parent, ULONG* address)
{
    APTR property = DT_FindProperty(bus, "ranges");

    if (!property) {
        return FALSE;
    }

    const ULONG* cells = DT_GetPropValue(property);
    const ULONG childCells = cellCount(bus, "#address-cells", 2);
    const ULONG parentCells = cellCount(parent, "#address-cells", 2);
    const ULONG sizeCells = cellCount(bus, "#size-cells", 1);
    const ULONG recordCells = childCells + parentCells + sizeCells;
    ULONG records = DT_GetPropLen(property) / (recordCells * sizeof(ULONG));

    // Empty: the addresses of both are the same
    if (!DT_GetPropLen(property)) {
        return TRUE;
    }

    if (childCells < 1 || childCells > 2 || parentCells < 1 || parentCells > 2 || sizeCells < 1 || sizeCells > 2) {
        return FALSE;
    }

    for (; records; --records, cells += recordCells) {
        const ULONG childHigh = childCells == 2 ? cells[0] : 0;
        const ULONG child = cells[childCells - 1];
        const ULONG parentHigh = parentCells == 2 ? cells[childCells] : 0;
        const ULONG base = cells[childCells + parentCells - 1];
        const ULONG sizeHigh = sizeCells == 2 ? cells[childCells + parentCells] : 0;
        const ULONG size = cells[recordCells - 1];

        if (!childHigh && !parentHigh && *address >= child && (sizeHigh || *address - child < size)) {
            *address = base + (*address - child);
            return TRUE;
        }
    }

    return FALSE;
}

static BOOL registerBase(APTR node, ULONG* address)
{
    APTR property = DT_FindProperty(node, "reg");
    APTR bus = DT_GetParent(node);

    if (!property || !bus) {
        return FALSE;
    }

    const ULONG cells = cellCount(bus, "#address-cells", 2);

    if (cells < 1 || cells > 2 || DT_GetPropLen(property) < cells * sizeof(ULONG)) {
        return FALSE;
    }

    *address = ((const ULONG*)DT_GetPropValue(property))[cells - 1];

    for (APTR parent = DT_GetParent(bus); parent; bus = parent, parent = DT_GetParent(bus)) {
        if (!toParent(bus, parent, address)) {
            return FALSE;
        }
    }

    return TRUE;
}

// The address of the PHY: the "reg" of the node below the MDIO bus, which is the only child with children
static ULONG phyAddress(APTR node)
{
    for (APTR bus = DT_GetChild(node, NULL); bus; bus = DT_GetChild(node, bus)) {
        APTR phy = DT_GetChild(bus, NULL);

        if (phy) {
            return cellCount(phy, "reg", 1);
        }
    }

    return 1;
}

static LONG writeConfig(BPTR file, BOOL stop)
{
    APTR aliases = DT_OpenKey("/aliases");
    APTR alias = aliases ? DT_FindProperty(aliases, "ethernet0") : NULL;
    APTR node = alias ? DT_OpenKey(DT_GetPropValue(alias)) : NULL;
    APTR property = node ? DT_FindProperty(node, "local-mac-address") : NULL;
    ULONG address;

    if (!node || !registerBase(node, &address)) {
        PutStr("GenetConfig: no Ethernet controller in the device tree\n");
        return RETURN_ERROR;
    }

    // Versions 6 and 7 of the register are the GENET v5
    const ULONG version = readRegister(address, SYS_REV_CTRL) >> 24 & 15;

    if (version != 6 && version != 7) {
        Printf("GenetConfig: no GENET v5 at %08lx, version %ld\n", address, version);
        return RETURN_ERROR;
    }

    FPrintf(file, "; Written by GenetConfig at each start of OS4\n");
    FPrintf(file, "BASE %08lx\n", address);
    FPrintf(file, "PHY %ld\n", phyAddress(node));

    // The firmware of the Pi adds it, QEMU does not: the driver then takes the one of the registers
    if (property && DT_GetPropLen(property) >= MAC_LENGTH) {
        const UBYTE* mac = DT_GetPropValue(property);

        FPrintf(file, "MAC %02lx:%02lx:%02lx:%02lx:%02lx:%02lx\n", (ULONG)mac[0], (ULONG)mac[1], (ULONG)mac[2],
            (ULONG)mac[3], (ULONG)mac[4], (ULONG)mac[5]);
    }

    return stop ? stopController(address) : RETURN_OK;
}

int main(void)
{
    LONG args[ARG_COUNT] = {0};
    LONG result = RETURN_FAIL;
    struct RDArgs* read = ReadArgs(TEMPLATE, args, NULL);

    if (!read) {
        PrintFault(IoErr(), "GenetConfig");
        return RETURN_FAIL;
    }

    DeviceTreeBase = OpenResource("devicetree.resource");

    if (!DeviceTreeBase) {
        PutStr("GenetConfig: no devicetree.resource, this is not Emu68\n");
    } else {
        BPTR file = Open((STRPTR)args[ARG_TO], MODE_NEWFILE);

        if (file) {
            result = writeConfig(file, args[ARG_STOP] != 0);
            Close(file);
        } else {
            PrintFault(IoErr(), "GenetConfig");
        }
    }

    FreeArgs(read);
    return result;
}
