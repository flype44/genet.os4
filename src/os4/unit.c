/* SPDX-License-Identifier: MPL-2.0 */
// Derived from virtionet.device, src/unit.c and src/beginio.c (AmigaPorts, MPL-2.0).
#include "device.h"

#include <exec/errors.h>

// No interrupt of the Pi reaches OS4: the task looks at the rings by itself
enum { POLLS_PER_SECOND = 250 };

void replyRequest(struct GenetUnit* unit, struct IOSana2Req* request, BYTE error, ULONG wire)
{
    request->ios2_Req.io_Error = error;
    if (request->ios2_Req.io_Message.mn_Length >= sizeof(*request)) {
        request->ios2_WireError = wire;
    }

    unit->base->exec->ReplyMsg(&request->ios2_Req.io_Message);
}

void flushRequests(struct GenetUnit* unit, struct Opener* opener, ULONG which, BYTE error, ULONG wire)
{
    static const ULONG kinds[] = { FLUSH_DATA, FLUSH_DATA, FLUSH_DATA, FLUSH_EVENTS, FLUSH_QUEUED };
    struct List* lists[] = { &unit->reads, &unit->writes, &unit->orphans, &unit->events, &unit->queue->mp_MsgList };
    struct ExecIFace* exec = unit->base->exec;

    exec->Disable();
    for (unsigned i = 0; i < sizeof(lists) / sizeof(*lists); ++i) {
        struct Node* next;

        if (!(which & kinds[i])) {
            continue;
        }

        for (struct Node* node = lists[i]->lh_Head; (next = node->ln_Succ); node = next) {
            struct IOSana2Req* request = (struct IOSana2Req*)node;

            if (opener && (request->ios2_Req.io_Message.mn_Length < sizeof(*request) ||
                              request->ios2_BufferManagement != opener)) {
                continue;
            }

            exec->Remove(node);
            replyRequest(unit, request, error, wire);
        }
    }
    exec->Enable();
}

void beginIO(struct IOSana2Req* request, struct GenetBase* base)
{
    request->ios2_Req.io_Error = 0;
    request->ios2_Req.io_Flags &= ~IOF_QUICK;
    base->exec->PutMsg(base->unit.queue, &request->ios2_Req.io_Message);
}

LONG abortIO(struct IOSana2Req* request, struct GenetBase* base)
{
    struct ExecIFace* exec = base->exec;
    struct GenetUnit* unit = &base->unit;
    struct List* lists[] = { &unit->queue->mp_MsgList, &unit->reads, &unit->writes, &unit->events, &unit->orphans };
    LONG result = IOERR_NOCMD;

    exec->Disable();
    if (unit->active == request) {
        unit->aborted = TRUE;
        result = 0;
    }

    for (unsigned i = 0; i < sizeof(lists) / sizeof(*lists) && result; ++i) {
        for (struct Node* node = lists[i]->lh_Head; node->ln_Succ; node = node->ln_Succ) {
            if (node == &request->ios2_Req.io_Message.mn_Node) {
                exec->Remove(node);
                replyRequest(unit, request, IOERR_ABORTED, 0);
                result = 0;
                break;
            }
        }
    }
    exec->Enable();
    return result;
}

static void startTick(struct GenetUnit* unit)
{
    unit->timer->Request.io_Command = TR_ADDREQUEST;
    unit->timer->Time.Seconds = 0;
    unit->timer->Time.Microseconds = 1000000 / POLLS_PER_SECOND;
    unit->base->exec->SendIO(&unit->timer->Request);
}

static void serveRequests(struct GenetUnit* unit)
{
    struct ExecIFace* exec = unit->base->exec;

    for (;;) {
        exec->Disable();
        struct IOSana2Req* request = (struct IOSana2Req*)exec->GetMsg(unit->queue);

        unit->active = request;
        unit->aborted = FALSE;
        exec->Enable();
        if (!request) {
            return;
        }

        const BOOL complete = performIO(unit, request);

        exec->Disable();
        unit->active = NULL;
        if (unit->aborted) {
            if (!complete) {
                exec->Remove(&request->ios2_Req.io_Message.mn_Node);
            }
            replyRequest(unit, request, IOERR_ABORTED, 0);
        } else if (complete) {
            replyRequest(unit, request, request->ios2_Req.io_Error,
                request->ios2_Req.io_Message.mn_Length >= sizeof(*request) ? request->ios2_WireError : 0);
        }
        exec->Enable();
    }
}

static BOOL openTimer(struct GenetUnit* unit)
{
    struct ExecIFace* exec = unit->base->exec;

    unit->queue = exec->AllocSysObject(ASOT_PORT, NULL);
    unit->timer_port = exec->AllocSysObject(ASOT_PORT, NULL);
    if (!unit->queue || !unit->timer_port) {
        return FALSE;
    }

    unit->timer = exec->AllocSysObjectTags(ASOT_IOREQUEST, ASOIOR_Size, sizeof(*unit->timer), ASOIOR_ReplyPort,
        unit->timer_port, TAG_DONE);
    if (!unit->timer) {
        return FALSE;
    }
    if (exec->OpenDevice(TIMERNAME, UNIT_MICROHZ, &unit->timer->Request, 0)) {
        unit->timer->Request.io_Device = NULL;
        return FALSE;
    }

    unit->timer_iface =
        (struct TimerIFace*)exec->GetInterface((struct Library*)unit->timer->Request.io_Device, "main", 1, NULL);
    return unit->timer_iface != NULL;
}

static void closeTimer(struct GenetUnit* unit)
{
    struct ExecIFace* exec = unit->base->exec;

    if (unit->timer_iface) {
        exec->DropInterface((struct Interface*)unit->timer_iface);
    }
    if (unit->timer) {
        if (unit->timer->Request.io_Device) {
            exec->CloseDevice(&unit->timer->Request);
        }
        exec->FreeSysObject(ASOT_IOREQUEST, unit->timer);
    }
    if (unit->timer_port) {
        exec->FreeSysObject(ASOT_PORT, unit->timer_port);
    }
    if (unit->queue) {
        exec->FreeSysObject(ASOT_PORT, unit->queue);
    }

    unit->timer_iface = NULL;
    unit->timer = NULL;
    unit->timer_port = NULL;
    unit->queue = NULL;
}

static void serveUnit(struct GenetUnit* unit)
{
    struct ExecIFace* exec = unit->base->exec;
    const ULONG signals = 1UL << unit->queue->mp_SigBit | 1UL << unit->timer_port->mp_SigBit | SIGBREAKF_CTRL_C;
    unsigned polls = 0;

    startTick(unit);
    while (!unit->quit) {
        exec->Wait(signals);
        exec->ObtainSemaphore(&unit->semaphore);

        const BOOL tick = exec->CheckIO(&unit->timer->Request) != NULL;

        serveRequests(unit);
        if (unit->hardware.running) {
            if (tick && ++polls >= POLLS_PER_SECOND) {
                polls = 0;
                if (genetPollLink(&unit->hardware)) {
                    exec->DebugPrintF("[genet] link %ld Mbit/s\n", (LONG)unit->hardware.speed);
                    reportEvents(unit, unit->hardware.speed ? S2EVENT_CONNECT : S2EVENT_DISCONNECT);
                }
            }
            receivePackets(unit);
            transmitPackets(unit);
        }
        if (tick) {
            exec->WaitIO(&unit->timer->Request);
            startTick(unit);
        }
        exec->ReleaseSemaphore(&unit->semaphore);
    }

    exec->AbortIO(&unit->timer->Request);
    exec->WaitIO(&unit->timer->Request);
}

void unitTask(struct GenetUnit* unit)
{
    struct ExecIFace* exec = unit->base->exec;

    unit->worker = exec->FindTask(NULL);

    // A failure is not kept: the task ends and the next OpenDevice() tries again
    if (openTimer(unit) && openHardware(unit)) {
        unit->ready = TRUE;
        exec->Signal(unit->caller, unit->ready_signal);
        serveUnit(unit);
    }

    closeHardware(unit);
    closeTimer(unit);
    exec->Forbid();
    unit->running = FALSE;
    exec->Signal(unit->caller, unit->ready_signal);
    exec->RemTask(NULL);
}
