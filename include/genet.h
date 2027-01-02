// SPDX-License-Identifier: MPL-2.0
// The Ethernet controller of the Pi 4 and Pi 400, without anything of the operating system.
#ifndef GENET_H
#define GENET_H

#include <stdbool.h>
#include <stdint.h>

enum {
    GENET_RX_COUNT = 64,            // buffers of each direction, powers of two
    GENET_TX_COUNT = 32,
    GENET_BUFFER = 2048,
    GENET_MEMORY = (GENET_RX_COUNT + GENET_TX_COUNT) * GENET_BUFFER,
    GENET_HEADER = 14,
    GENET_MIN_FRAME = 60,           // the controller adds the check sequence
    GENET_MAX_FRAME = 1514
};

struct Genet {
    uintptr_t registers;
    uint8_t* memory;                // GENET_MEMORY bytes in one physical block, aligned to 64
    uint32_t physical;              // their address for the controller
    uint8_t mac[6];
    uint8_t phy;
    uint16_t speed;                 // 10, 100, 1000, or 0 without a link
    uint16_t received;              // frames taken from the ring and given to it, modulo 65536
    uint16_t sent;
    bool running;
    uint32_t errors;
};

bool genetProbe(struct Genet* genet);
bool genetStart(struct Genet* genet);
// Before any access to the registers of the MAC (UMAC_...)
void genetLeaveReset(const struct Genet* genet);
void genetStop(struct Genet* genet);

// Ask the PHY. Returns true if the link has changed
bool genetPollLink(struct Genet* genet);

// The buffer of the next frame to send, NULL if all are in use. genetSend() gives it to the controller
uint8_t* genetSendBuffer(struct Genet* genet);
void genetSend(struct Genet* genet, uint32_t length);

// The oldest received frame, NULL if there is none. Its buffer is valid until genetReceiveDone()
const uint8_t* genetReceive(struct Genet* genet, uint32_t* length);
void genetReceiveDone(struct Genet* genet);

// From the system, or from the test
uint32_t genetRead(const struct Genet* genet, uint32_t offset);
void genetWrite(const struct Genet* genet, uint32_t offset, uint32_t value);
void genetDelay(uint32_t microseconds);
void genetFlush(const void* address, uint32_t length);   // clean and invalidate

#endif
