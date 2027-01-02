// SPDX-License-Identifier: MPL-2.0
// Runs the driver's hardware part on the PC against a small model of the controller.
#include "genet.h"
#include "genet_registers.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { PHYSICAL = 0x10000000 };

static uint32_t registers[0x10000 / 4];
static uint16_t phy[32];
static uint16_t phyMisc, phyClock;
static _Alignas(64) uint8_t memory[GENET_MEMORY];
static uint8_t wire[GENET_MAX_FRAME];
static uint32_t wireLength;
static bool transmitterStalled;

static uint32_t* reg(uint32_t offset)
{
    assert(offset % 4 == 0 && offset < sizeof registers);
    return &registers[offset / 4];
}

// The MAC's registers, MDIO included, answer with a bus error while it is in reset
static void checkReset(uint32_t offset)
{
    assert(offset < 0x800 || offset >= 0x1000 || !(*reg(SYS_RBUF_FLUSH_CTRL) & SYS_RBUF_FLUSH_RESET));
}

static void mdio(uint32_t value)
{
    const unsigned index = value >> 16 & 31;
    uint32_t result = value & 0xffff;

    if ((value >> 21 & 31) != 1) {
        result = MDIO_READ_FAIL;
    } else if (value & MDIO_READ) {
        result = index == BRGPHY_AUXCTL ? phyMisc : index == BRGPHY_SHADOW ? phyClock : phy[index];
    } else if (index == BRGPHY_AUXCTL) {
        if (value & AUXCTL_MISC_WRITE_EN) {
            phyMisc = value & 0x7fff;
        }
    } else if (index == BRGPHY_SHADOW) {
        if (value & SHADOW_WRITE_EN) {
            phyClock = value & SHADOW_DATA;
        }
    } else {
        phy[index] = value;
    }

    *reg(MDIO_CMD) = result;
}

static void transmit(void)
{
    uint32_t* done = reg(RING(TX_DMA, RING_THEIR_INDEX));

    while (!transmitterStalled && *done != *reg(RING(TX_DMA, RING_OUR_INDEX))) {
        const uint32_t slot = *done % GENET_TX_COUNT;
        const uint32_t status = *reg(DESC_STATUS(TX_DMA, slot));

        assert(*reg(DMA_CTRL(TX_DMA)) == (DMA_CTRL_EN | DMA_CTRL_RBUF_EN));
        assert((status & (DESC_SOP | DESC_EOP | DESC_TX_CRC)) == (DESC_SOP | DESC_EOP | DESC_TX_CRC));
        wireLength = DESC_GET_LENGTH(status);
        assert(wireLength >= GENET_MIN_FRAME && wireLength <= sizeof wire);
        memcpy(wire, memory + (*reg(DESC_ADDRESS_LO(TX_DMA, slot)) - PHYSICAL), wireLength);
        *done = (*done + 1) & 0xffff;
    }
}

static bool arrive(const void* frame, uint32_t length, uint32_t errors)
{
    uint32_t* filled = reg(RING(RX_DMA, RING_THEIR_INDEX));
    const uint32_t slot = *filled % GENET_RX_COUNT;

    if (((*filled - *reg(RING(RX_DMA, RING_OUR_INDEX))) & 0xffff) >= GENET_RX_COUNT) {
        return false;
    }

    assert(*reg(RBUF_CTRL) & RBUF_ALIGN_2B && !(*reg(RBUF_CTRL) & RBUF_64B_EN));
    memcpy(memory + (*reg(DESC_ADDRESS_LO(RX_DMA, slot)) - PHYSICAL) + 2, frame, length);
    *reg(DESC_STATUS(RX_DMA, slot)) = DESC_LENGTH(length + 2) | DESC_SOP | DESC_EOP | errors;
    *filled = (*filled + 1) & 0xffff;
    return true;
}

uint32_t genetRead(const struct Genet* genet, uint32_t offset)
{
    (void)genet;
    checkReset(offset);
    return *reg(offset);
}

void genetWrite(const struct Genet* genet, uint32_t offset, uint32_t value)
{
    (void)genet;
    checkReset(offset);

    // The indexes of a running engine cannot be set back
    if (offset == RING(TX_DMA, RING_THEIR_INDEX) || offset == RING(RX_DMA, RING_THEIR_INDEX)) {
        assert(*reg(DMA_CTRL(offset & 0xf000)) == 0);
    }

    *reg(offset) = value;

    if (offset == MDIO_CMD) {
        mdio(value);
    } else if (offset == RING(TX_DMA, RING_OUR_INDEX)) {
        transmit();
    }
}

void genetDelay(uint32_t microseconds) { (void)microseconds; }

void genetFlush(const void* address, uint32_t length)
{
    const uint8_t* start = address;

    assert(start >= memory && start + length <= memory + sizeof memory);
}

static void testStart(struct Genet* genet)
{
    *reg(SYS_REV_CTRL) = 0x05000000;
    assert(!genetProbe(genet));
    *reg(SYS_REV_CTRL) = 0x06000000;
    assert(genetProbe(genet));

    // No PHY
    phy[MII_PHYIDR1] = 0xffff;
    assert(!genetStart(genet));

    // As another driver may leave it
    *reg(RING(RX_DMA, RING_THEIR_INDEX)) = 77;
    *reg(DMA_CTRL(RX_DMA)) = DMA_CTRL_EN;
    *reg(RBUF_CTRL) = RBUF_64B_EN;
    *reg(TBUF_CTRL) = TBUF_64B_EN;
    phy[MII_PHYIDR1] = 0x600d;
    phyClock = SHADOW_CLOCK_GTXCLK_EN | 5;
    assert(genetStart(genet));
    assert(genet->running && genet->speed == 0);
    assert(phy[MII_BMCR] == (BMCR_AUTONEG | BMCR_RESTART));
    assert(phyMisc & AUXCTL_MISC_RX_SKEW && phyClock == 5);
    assert(*reg(TBUF_CTRL) == 0 && *reg(RING(RX_DMA, RING_THEIR_INDEX)) == 0);
    assert(*reg(UMAC_MAC0) == 0x02112233 && *reg(UMAC_MAC1) == 0x4455);
}

static void testLink(struct Genet* genet)
{
    phy[MII_BMSR] = BMSR_LINK | BMSR_COMPLETE;
    phy[BRGPHY_AUXSTS] = 0x0700;
    assert(genetPollLink(genet) && genet->speed == 1000);
    assert((*reg(UMAC_CMD) & UMAC_CMD_SPEED(3)) == UMAC_CMD_SPEED(2));
    assert(!genetPollLink(genet));
    phy[BRGPHY_AUXSTS] = 0x0500;
    assert(genetPollLink(genet) && genet->speed == 100);
    assert((*reg(UMAC_CMD) & UMAC_CMD_SPEED(3)) == UMAC_CMD_SPEED(1));
    phy[MII_BMSR] = 0;
    assert(genetPollLink(genet) && genet->speed == 0);
}

static void testSend(struct Genet* genet)
{
    // More than 65536 frames: the indexes wrap
    for (uint32_t i = 0; i < 66000; ++i) {
        uint8_t* buffer = genetSendBuffer(genet);

        assert(buffer);
        memset(buffer, 0xee, GENET_MIN_FRAME);
        memcpy(buffer, &i, sizeof i);
        genetSend(genet, 20);
        assert(wireLength == GENET_MIN_FRAME && memcmp(wire, &i, sizeof i) == 0 && wire[20] == 0);
    }

    transmitterStalled = true;

    for (int i = 0; i < GENET_TX_COUNT; ++i) {
        assert(genetSendBuffer(genet));
        genetSend(genet, 100);
    }

    assert(!genetSendBuffer(genet));
    transmitterStalled = false;
    transmit();
    assert(genetSendBuffer(genet));
}

static void testReceive(struct Genet* genet)
{
    uint8_t frame[GENET_MAX_FRAME] = { 0 };
    uint32_t length;

    assert(!genetReceive(genet, &length));

    for (uint32_t i = 0; i < 66000; ++i) {
        memcpy(frame, &i, sizeof i);
        assert(arrive(frame, sizeof frame, 0));
        const uint8_t* received = genetReceive(genet, &length);
        assert(received && length == sizeof frame && memcmp(received, &i, sizeof i) == 0);
        genetReceiveDone(genet);
    }

    // A bad frame is passed over
    assert(arrive(frame, 60, 2));
    frame[0] = 0x5a;
    assert(arrive(frame, 60, 0));
    const uint8_t* received = genetReceive(genet, &length);
    assert(received && received[0] == 0x5a && length == 60 && genet->errors == 1);
    genetReceiveDone(genet);

    for (int i = 0; i < GENET_RX_COUNT; ++i) {
        assert(arrive(frame, 60, 0));
    }

    assert(!arrive(frame, 60, 0));
}

static void testStop(struct Genet* genet)
{
    uint32_t length;

    genetStop(genet);
    assert(*reg(DMA_CTRL(RX_DMA)) == 0 && *reg(DMA_CTRL(TX_DMA)) == 0);
    assert(!(*reg(UMAC_CMD) & (UMAC_CMD_RXEN | UMAC_CMD_TXEN)));
    assert(!genetSendBuffer(genet) && !genetReceive(genet, &length));
}

int main(void)
{
    struct Genet genet = { .memory = memory, .physical = PHYSICAL, .phy = 1, .mac = { 2, 0x11, 0x22, 0x33, 0x44, 0x55 } };

    // As a board may leave it: see genetLeaveReset()
    *reg(SYS_RBUF_FLUSH_CTRL) = SYS_RBUF_FLUSH_RESET;
    testStart(&genet);
    testLink(&genet);
    testSend(&genet);
    testReceive(&genet);
    testStop(&genet);
    puts("genet: all tests passed");
    return 0;
}
