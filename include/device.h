/* SPDX-License-Identifier: MPL-2.0 */
// Derived from virtionet.device, include/private/device.h (AmigaPorts, MPL-2.0).
#ifndef DEVICE_H
#define DEVICE_H

#include "genet.h"

#include <devices/sana2.h>
#include <devices/timer.h>
#include <dos/dos.h>
#include <exec/devices.h>
#include <exec/exec.h>
#include <exec/interrupts.h>
#include <exec/semaphores.h>
#include <interfaces/exec.h>
#include <interfaces/timer.h>
#include <interfaces/utility.h>
#include <utility/hooks.h>

struct Opener {
    struct Node node;
    struct Hook* copy_hook;
    BOOL io_started;
    APTR receive;                   // copy functions of OpenDevice(), 68k code or ours
    APTR transmit;
    struct Hook* filter;
    ULONG flags;
    struct List types;
    struct List multicast;
};

struct TrackedType {
    struct Node node;
    ULONG type;
    struct Sana2PacketTypeStats stats;
};

struct MulticastRange {
    struct Node node;
    UBYTE first[6];
    UBYTE last[6];
    ULONG references;
};

struct GenetUnit {
    struct Unit unit;
    struct GenetBase* base;
    struct Genet hardware;
    struct Task* worker;
    struct SignalSemaphore semaphore;
    struct Task* caller;
    ULONG ready_signal;
    struct MsgPort* queue;
    struct MsgPort* timer_port;
    struct TimeRequest* timer;
    struct TimerIFace* timer_iface;
    BOOL ready;
    BOOL running;
    BOOL configured;
    BOOL exclusive;
    BOOL quit;
    UBYTE address[6];
    struct List openers;
    struct List reads;
    struct List writes;
    struct List events;
    struct List orphans;
    struct IOSana2Req* active;      // being copied: AbortIO() only sets "aborted"
    BOOL aborted;
    struct Sana2DeviceStats stats;
};

struct GenetBase {
    struct Device device;
    struct ExecIFace* exec;
    struct Library* utility_base;
    struct UtilityIFace* utility;
    struct Interrupt reset;
    BPTR seglist;
    struct SignalSemaphore semaphore;
    struct GenetUnit unit;
};

enum {
    FLUSH_DATA = 1,                 // pending reads, orphan reads and writes
    FLUSH_EVENTS = 2,               // pending S2_ONEVENT requests
    FLUSH_QUEUED = 4,               // requests not yet taken from the unit's message port
    FLUSH_ALL = FLUSH_DATA | FLUSH_EVENTS | FLUSH_QUEUED
};

extern const char deviceName[];

// open.c
LONG deviceOpen(struct IOSana2Req* request, ULONG number, ULONG flags, struct GenetBase* base);
BPTR deviceClose(struct IOSana2Req* request, struct GenetBase* base);
BPTR deviceExpunge(struct GenetBase* base);

// unit.c
void unitTask(struct GenetUnit* unit);
void beginIO(struct IOSana2Req* request, struct GenetBase* base);
LONG abortIO(struct IOSana2Req* request, struct GenetBase* base);
void flushRequests(struct GenetUnit* unit, struct Opener* opener, ULONG which, BYTE error, ULONG wire);
void replyRequest(struct GenetUnit* unit, struct IOSana2Req* request, BYTE error, ULONG wire);

// sana.c
BOOL performIO(struct GenetUnit* unit, struct IOSana2Req* request);
void receivePackets(struct GenetUnit* unit);
void transmitPackets(struct GenetUnit* unit);
void reportEvents(struct GenetUnit* unit, ULONG events);

// callbacks.c
BOOL installCopyHook(struct Opener* opener, struct IOSana2Req* request);
BOOL copyPacket(struct GenetUnit* unit, struct IOSana2Req* request, ULONG method, APTR to, APTR from);

// hardware.c
BOOL readConfig(struct GenetBase* base);
BOOL openHardware(struct GenetUnit* unit);
void closeHardware(struct GenetUnit* unit);

// registers.c
BOOL mapRegisters(struct ExecIFace* exec, APTR address);

#endif
