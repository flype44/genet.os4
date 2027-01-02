// SPDX-License-Identifier: MPL-2.0
// Starts and stops the controller and moves frames. Polled: no interrupt is used.
// The order of the register accesses follows AmiNetXDuo, src/netdev/genet.c, which follows NetBSD,
// sys/dev/ic/bcmgenet.c.
#include "genet.h"
#include "genet_registers.h"

#include <stddef.h>

enum {
    RX_PADDING = 2,                 // the controller puts them in front: the IP header is then aligned
    MDIO_TRIES = 1000
};

static int readPhy(const struct Genet* genet, unsigned reg)
{
    genetWrite(genet, MDIO_CMD, MDIO_READ | MDIO_START_BUSY | MDIO_PHY(genet->phy) | MDIO_REGISTER(reg));

    for (int i = 0; i < MDIO_TRIES; ++i) {
        const uint32_t value = genetRead(genet, MDIO_CMD);

        if (!(value & MDIO_START_BUSY)) {
            return value & MDIO_READ_FAIL ? -1 : (int)(value & 0xffff);
        }
        genetDelay(10);
    }

    return -1;
}

static void writePhy(const struct Genet* genet, unsigned reg, unsigned value)
{
    genetWrite(genet, MDIO_CMD, value | MDIO_WRITE | MDIO_START_BUSY | MDIO_PHY(genet->phy) | MDIO_REGISTER(reg));

    for (int i = 0; i < MDIO_TRIES && genetRead(genet, MDIO_CMD) & MDIO_START_BUSY; ++i) {
        genetDelay(10);
    }
}

// "rgmii-rxid" in the device tree: the PHY delays the receive clock, the controller the transmit clock
static void setClockDelays(const struct Genet* genet)
{
    writePhy(genet, BRGPHY_AUXCTL, AUXCTL_MISC_READ);
    const int misc = readPhy(genet, BRGPHY_AUXCTL);

    if (misc >= 0) {
        writePhy(genet, BRGPHY_AUXCTL,
            AUXCTL_MISC_WRITE_EN | (misc & AUXCTL_MISC_DATA) | AUXCTL_MISC_RX_SKEW | AUXCTL_MISC);
    }

    writePhy(genet, BRGPHY_SHADOW, SHADOW_CLOCK_CTRL);
    const int clock = readPhy(genet, BRGPHY_SHADOW);

    if (clock >= 0) {
        writePhy(genet, BRGPHY_SHADOW,
            SHADOW_WRITE_EN | SHADOW_CLOCK_CTRL | (clock & SHADOW_DATA & ~SHADOW_CLOCK_GTXCLK_EN));
    }
}

static void setBits(const struct Genet* genet, uint32_t offset, uint32_t clear, uint32_t set)
{
    genetWrite(genet, offset, (genetRead(genet, offset) & ~clear) | set);
}

static void zeroPositions(const struct Genet* genet, uint32_t dma)
{
    // The controller keeps an index and a pointer for each side. Another driver may have left them out of step
    genetWrite(genet, RING(dma, RING_THEIR_POINTER), 0);
    genetWrite(genet, RING(dma, RING_THEIR_POINTER + 4), 0);
    genetWrite(genet, RING(dma, RING_OUR_POINTER), 0);
    genetWrite(genet, RING(dma, RING_OUR_POINTER + 4), 0);
    genetWrite(genet, RING(dma, RING_THEIR_INDEX), 0);
    genetWrite(genet, RING(dma, RING_OUR_INDEX), 0);
}

bool genetProbe(struct Genet* genet)
{
    const uint32_t major = genetRead(genet, SYS_REV_CTRL) >> 24 & 15;

    // The register says 6 or 7 for a GENET v5
    return major == 6 || major == 7;
}

void genetLeaveReset(const struct Genet* genet)
{
    // The firmware may leave the MAC in reset. Each access to its registers is then a bus error, which the processor
    // gets as a system error
    if (genetRead(genet, SYS_RBUF_FLUSH_CTRL) & SYS_RBUF_FLUSH_RESET) {
        genetWrite(genet, SYS_RBUF_FLUSH_CTRL, 0);
        genetDelay(10);
    }
}

void genetStop(struct Genet* genet)
{
    genetWrite(genet, INTRL2_0_SET_MASK, 0xffffffff);
    genetWrite(genet, INTRL2_1_SET_MASK, 0xffffffff);
    setBits(genet, UMAC_CMD, UMAC_CMD_RXEN, 0);
    genetWrite(genet, DMA_CTRL(RX_DMA), 0);
    genetWrite(genet, DMA_CTRL(TX_DMA), 0);

    // What is under way still reaches the memory
    genetDelay(10000);
    genetWrite(genet, UMAC_TX_FLUSH, 1);
    genetDelay(10);
    genetWrite(genet, UMAC_TX_FLUSH, 0);
    setBits(genet, UMAC_CMD, UMAC_CMD_TXEN, 0);
    zeroPositions(genet, RX_DMA);
    zeroPositions(genet, TX_DMA);
    genet->running = false;
    genet->speed = 0;
}

static void resetController(const struct Genet* genet)
{
    setBits(genet, SYS_RBUF_FLUSH_CTRL, 0, SYS_RBUF_FLUSH_RESET);
    genetDelay(10);
    genetWrite(genet, SYS_RBUF_FLUSH_CTRL, 0);
    genetDelay(10);

    genetWrite(genet, UMAC_CMD, 0);
    genetWrite(genet, UMAC_CMD, UMAC_CMD_LCL_LOOP_EN | UMAC_CMD_SW_RESET);
    genetDelay(10);
    genetWrite(genet, UMAC_CMD, 0);

    genetWrite(genet, UMAC_MIB_CTRL, UMAC_MIB_RESET);
    genetWrite(genet, UMAC_MIB_CTRL, 0);
    genetWrite(genet, UMAC_MAX_FRAME_LEN, 1536);

    // No reset touches these. A driver before us may have asked for 64 bytes of status in front of each frame
    setBits(genet, RBUF_CTRL, RBUF_64B_EN | RBUF_BAD_DIS, RBUF_ALIGN_2B);
    setBits(genet, RBUF_CHK_CTRL, RBUF_RXCHK_EN | RBUF_SKIP_FCS | RBUF_L3_PARSE_DIS, 0);
    setBits(genet, TBUF_CTRL, TBUF_64B_EN, 0);
    genetWrite(genet, RBUF_TBUF_SIZE_CTRL, 1);
}

static void startRing(const struct Genet* genet, uint32_t dma, uint32_t count, uint32_t buffers)
{
    genetWrite(genet, DMA_SCB_BURST_SIZE(dma), 8);
    zeroPositions(genet, dma);
    genetWrite(genet, RING(dma, RING_BUF_SIZE), count << 16 | GENET_BUFFER);
    genetWrite(genet, RING(dma, RING_START_ADDR), 0);
    genetWrite(genet, RING(dma, RING_START_ADDR + 4), 0);
    genetWrite(genet, RING(dma, RING_END_ADDR), count * DMA_DESCRIPTOR_SIZE / 4 - 1);
    genetWrite(genet, RING(dma, RING_END_ADDR + 4), 0);
    genetWrite(genet, RING(dma, RING_DONE_THRESHOLD), 1);

    for (uint32_t i = 0; i < count; ++i) {
        genetWrite(genet, DESC_ADDRESS_LO(dma, i), buffers + i * GENET_BUFFER);
        genetWrite(genet, DESC_ADDRESS_HI(dma, i), 0);
        genetWrite(genet, DESC_STATUS(dma, i), 0);
    }
}

bool genetStart(struct Genet* genet)
{
    const uint8_t* mac = genet->mac;

    genetLeaveReset(genet);

    // The engines first: a write to the index of a running engine has no effect
    genetStop(genet);
    resetController(genet);

    if (readPhy(genet, MII_PHYIDR1) <= 0 || readPhy(genet, MII_PHYIDR1) == 0xffff) {
        return false;
    }

    setClockDelays(genet);
    const int status = readPhy(genet, MII_BMSR);

    // A link that is there is kept: negotiating again takes some seconds
    if (status < 0 || (status & (BMSR_LINK | BMSR_COMPLETE)) != (BMSR_LINK | BMSR_COMPLETE)) {
        writePhy(genet, MII_BMCR, BMCR_AUTONEG | BMCR_RESTART);
    }

    genetWrite(genet, SYS_PORT_CTRL, SYS_PORT_EXT_GPHY);
    genetWrite(genet, UMAC_MAC0, (uint32_t)mac[0] << 24 | mac[1] << 16 | mac[2] << 8 | mac[3]);
    genetWrite(genet, UMAC_MAC1, (uint32_t)mac[4] << 8 | mac[5]);

    genet->received = 0;
    genet->sent = 0;
    genet->errors = 0;

    // No dirty line may be written over a received frame later
    genetFlush(genet->memory, GENET_MEMORY);
    startRing(genet, RX_DMA, GENET_RX_COUNT, genet->physical);
    genetWrite(genet, RING(RX_DMA, RING_XON_XOFF), 5 << 16 | GENET_RX_COUNT / 16);
    startRing(genet, TX_DMA, GENET_TX_COUNT, genet->physical + GENET_RX_COUNT * GENET_BUFFER);
    genetWrite(genet, RING(TX_DMA, RING_FLOW_PERIOD), 0);
    genetWrite(genet, DMA_RING_CFG(TX_DMA), BIT(DMA_QUEUE));
    genetWrite(genet, DMA_CTRL(TX_DMA), DMA_CTRL_EN | DMA_CTRL_RBUF_EN);
    genetWrite(genet, DMA_RING_CFG(RX_DMA), BIT(DMA_QUEUE));
    genetWrite(genet, DMA_CTRL(RX_DMA), DMA_CTRL_EN | DMA_CTRL_RBUF_EN);

    // Every frame is taken, the software picks: simple, and right for any multicast address
    genetWrite(genet, UMAC_MDF_CTRL, 0);
    setBits(genet, UMAC_CMD, 0, UMAC_CMD_PROMISC | UMAC_CMD_RXEN | UMAC_CMD_TXEN);
    genetWrite(genet, INTRL2_0_CLEAR, 0xffffffff);
    genetWrite(genet, INTRL2_1_CLEAR, 0xffffffff);
    genet->running = true;
    genetPollLink(genet);
    return true;
}

bool genetPollLink(struct Genet* genet)
{
    static const uint16_t SPEEDS[] = { 10, 10, 10, 100, 100, 100, 1000, 1000 };
    static const uint8_t CODES[] = { 0, 0, 0, 1, 1, 1, 2, 2 };
    int status = readPhy(genet, MII_BMSR);
    uint16_t speed = 0;

    // The bit keeps a loss of the link until it is read: the second read is the present state
    if (status >= 0 && !(status & BMSR_LINK)) {
        status = readPhy(genet, MII_BMSR);
    }

    if (status >= 0 && status & BMSR_LINK) {
        const int result = readPhy(genet, BRGPHY_AUXSTS);

        if (result < 0) {
            return false;
        }

        speed = SPEEDS[AUXSTS_RESULT(result)];

        if (speed != genet->speed) {
            setBits(genet, EXT_RGMII_OOB_CTRL, RGMII_OOB_DISABLE | RGMII_ID_MODE_DISABLE, RGMII_LINK | RGMII_MODE_EN);
            setBits(genet, UMAC_CMD, UMAC_CMD_SPEED(3), UMAC_CMD_SPEED(CODES[AUXSTS_RESULT(result)]));
        }
    }

    const bool changed = speed != genet->speed;
    genet->speed = speed;
    return changed;
}

static uint8_t* sendBuffer(const struct Genet* genet)
{
    return genet->memory + (GENET_RX_COUNT + genet->sent % GENET_TX_COUNT) * GENET_BUFFER;
}

uint8_t* genetSendBuffer(struct Genet* genet)
{
    if (!genet->running) {
        return NULL;
    }

    const uint16_t done = genetRead(genet, RING(TX_DMA, RING_THEIR_INDEX));

    return (uint16_t)(genet->sent - done) < GENET_TX_COUNT ? sendBuffer(genet) : NULL;
}

void genetSend(struct Genet* genet, uint32_t length)
{
    uint8_t* buffer = sendBuffer(genet);

    for (; length < GENET_MIN_FRAME; ++length) {
        buffer[length] = 0;
    }

    genetFlush(buffer, length);
    genetWrite(genet, DESC_STATUS(TX_DMA, genet->sent % GENET_TX_COUNT),
        DESC_LENGTH(length) | DESC_SOP | DESC_EOP | DESC_TX_QTAG | DESC_TX_CRC);
    ++genet->sent;
    genetWrite(genet, RING(TX_DMA, RING_OUR_INDEX), genet->sent);
}

const uint8_t* genetReceive(struct Genet* genet, uint32_t* length)
{
    while (genet->running) {
        const uint16_t filled = genetRead(genet, RING(RX_DMA, RING_THEIR_INDEX));

        if (filled == genet->received) {
            break;
        }

        const uint32_t slot = genet->received % GENET_RX_COUNT;
        const uint32_t status = genetRead(genet, DESC_STATUS(RX_DMA, slot));
        const uint32_t size = DESC_GET_LENGTH(status);
        const uint8_t* buffer = genet->memory + slot * GENET_BUFFER;

        if (!(status & DESC_RX_ERRORS) && (status & (DESC_SOP | DESC_EOP)) == (DESC_SOP | DESC_EOP) &&
            size >= RX_PADDING + GENET_HEADER && size <= GENET_BUFFER) {
            genetFlush(buffer, size);
            *length = size - RX_PADDING;
            return buffer + RX_PADDING;
        }

        ++genet->errors;
        genetReceiveDone(genet);
    }

    return NULL;
}

void genetReceiveDone(struct Genet* genet)
{
    ++genet->received;
    genetWrite(genet, RING(RX_DMA, RING_OUR_INDEX), genet->received);
}
