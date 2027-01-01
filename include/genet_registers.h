// SPDX-License-Identifier: BSD-2-Clause
// Registers of the Broadcom GENET v5. From NetBSD, sys/dev/ic/bcmgenetreg.h, through AmiNetXDuo, src/netdev/genetreg.h:
//
// Copyright (c) 2020 Jared McNeill <jmcneill@invisible.ca>
//
// Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
// following conditions are met:
// 1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following
//    disclaimer.
// 2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the following
//    disclaimer in the documentation and/or other materials provided with the distribution.
//
// THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO,
// THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE
// AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
// LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
// HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR
// OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
#ifndef GENET_REGISTERS_H
#define GENET_REGISTERS_H

#define BIT(n) (1UL << (n))

#define SYS_REV_CTRL 0x000
#define SYS_PORT_CTRL 0x004
#define SYS_PORT_EXT_GPHY 3
#define SYS_RBUF_FLUSH_CTRL 0x008
#define SYS_RBUF_FLUSH_RESET BIT(1)
#define EXT_RGMII_OOB_CTRL 0x08c
#define RGMII_ID_MODE_DISABLE BIT(16)
#define RGMII_MODE_EN BIT(6)
#define RGMII_OOB_DISABLE BIT(5)
#define RGMII_LINK BIT(4)
#define INTRL2_0_CLEAR 0x208
#define INTRL2_0_SET_MASK 0x210
#define INTRL2_1_CLEAR 0x248
#define INTRL2_1_SET_MASK 0x250
#define RBUF_CTRL 0x300
#define RBUF_BAD_DIS BIT(2)
#define RBUF_ALIGN_2B BIT(1)
#define RBUF_64B_EN BIT(0)
#define RBUF_CHK_CTRL 0x314
#define RBUF_RXCHK_EN BIT(0)
#define RBUF_SKIP_FCS BIT(4)
#define RBUF_L3_PARSE_DIS BIT(5)
#define RBUF_TBUF_SIZE_CTRL 0x3b4
#define TBUF_CTRL 0x600
#define TBUF_64B_EN BIT(0)
#define UMAC_CMD 0x808
#define UMAC_CMD_LCL_LOOP_EN BIT(15)
#define UMAC_CMD_SW_RESET BIT(13)
#define UMAC_CMD_PROMISC BIT(4)
#define UMAC_CMD_SPEED(n) ((uint32_t)(n) << 2)
#define UMAC_CMD_RXEN BIT(1)
#define UMAC_CMD_TXEN BIT(0)
#define UMAC_MAC0 0x80c
#define UMAC_MAC1 0x810
#define UMAC_MAX_FRAME_LEN 0x814
#define UMAC_TX_FLUSH 0xb34
#define UMAC_MIB_CTRL 0xd80
#define UMAC_MIB_RESET 7
#define MDIO_CMD 0xe14
#define MDIO_START_BUSY BIT(29)
#define MDIO_READ_FAIL BIT(28)
#define MDIO_READ BIT(27)
#define MDIO_WRITE BIT(26)
#define MDIO_PHY(n) ((uint32_t)(n) << 21)
#define MDIO_REGISTER(n) ((uint32_t)(n) << 16)
#define UMAC_MDF_CTRL 0xe50

#define DMA_DESCRIPTOR_SIZE 12
#define DMA_QUEUE 16

// Both directions have the same layout. Only the names of the two index registers and of the pointers are crossed:
// +0x00 and +0x08 belong to the side which the controller advances, +0x0c and +0x2c to ours
#define RX_DMA 0x2000
#define TX_DMA 0x4000
#define DESC_STATUS(dma, i) ((dma) + DMA_DESCRIPTOR_SIZE * (i))
#define DESC_ADDRESS_LO(dma, i) ((dma) + DMA_DESCRIPTOR_SIZE * (i) + 4)
#define DESC_ADDRESS_HI(dma, i) ((dma) + DMA_DESCRIPTOR_SIZE * (i) + 8)
#define RING(dma, offset) ((dma) + 0xc00 + 0x40 * DMA_QUEUE + (offset))
#define RING_THEIR_POINTER 0x00
#define RING_THEIR_INDEX 0x08
#define RING_OUR_INDEX 0x0c
#define RING_BUF_SIZE 0x10
#define RING_START_ADDR 0x14
#define RING_END_ADDR 0x1c
#define RING_DONE_THRESHOLD 0x24
#define RING_XON_XOFF 0x28          // receiver
#define RING_FLOW_PERIOD 0x28       // transmitter
#define RING_OUR_POINTER 0x2c
#define DMA_RING_CFG(dma) ((dma) + 0x1040)
#define DMA_CTRL(dma) ((dma) + 0x1044)
#define DMA_CTRL_EN BIT(0)
#define DMA_CTRL_RBUF_EN BIT(DMA_QUEUE + 1)
#define DMA_SCB_BURST_SIZE(dma) ((dma) + 0x104c)

#define DESC_LENGTH(n) ((uint32_t)(n) << 16)
#define DESC_GET_LENGTH(status) ((status) >> 16 & 0xfff)
#define DESC_EOP BIT(14)
#define DESC_SOP BIT(13)
#define DESC_RX_ERRORS 0x1f
#define DESC_TX_QTAG (0x3fUL << 7)
#define DESC_TX_CRC BIT(6)

// PHY: IEEE 802.3 clause 22, and the registers of the Broadcom BCM54213PE
#define MII_BMCR 0x00
#define BMCR_AUTONEG 0x1000
#define BMCR_RESTART 0x0200
#define MII_BMSR 0x01
#define BMSR_LINK 0x0004
#define BMSR_COMPLETE 0x0020
#define MII_PHYIDR1 0x02
#define BRGPHY_AUXCTL 0x18
#define AUXCTL_MISC 0x0007
#define AUXCTL_MISC_READ 0x7007
#define AUXCTL_MISC_WRITE_EN 0x8000
#define AUXCTL_MISC_DATA 0x7ff8
#define AUXCTL_MISC_RX_SKEW 0x0100  // as emu68-genet-driver, which runs on a Pi 400. AmiNetXDuo has 0x0200
#define BRGPHY_AUXSTS 0x19
#define AUXSTS_RESULT(n) ((n) >> 8 & 7)
#define BRGPHY_SHADOW 0x1c
#define SHADOW_CLOCK_CTRL (0x03 << 10)
#define SHADOW_WRITE_EN 0x8000
#define SHADOW_DATA 0x03ff
#define SHADOW_CLOCK_GTXCLK_EN 0x0200

#endif
