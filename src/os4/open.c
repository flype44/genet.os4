/* SPDX-License-Identifier: MPL-2.0 */
// Derived from virtionet.device, src/main.c (AmigaPorts, MPL-2.0).
#include "device.h"

#include <exec/errors.h>

static BOOL startUnit(struct GenetUnit* unit)
{
    struct ExecIFace* exec = unit->base->exec;
    const BYTE signal = exec->AllocSignal(-1);
    const struct TagItem tags[] = { { AT_Param1, (ULONG)unit }, { TAG_DONE, 0 } };

    if (signal < 0) {
        return FALSE;
    }

    unit->ready_signal = 1UL << signal;
    unit->caller = exec->FindTask(NULL);
    unit->ready = FALSE;
    unit->quit = FALSE;
    unit->configured = FALSE;
    unit->running = TRUE;
    exec->SetSignal(0, unit->ready_signal);

    if (exec->CreateTask(deviceName, 5, unitTask, 16384, tags)) {
        exec->Wait(unit->ready_signal);
    } else {
        unit->running = FALSE;
    }

    exec->FreeSignal(signal);
    unit->caller = NULL;
    return unit->ready;
}

static void stopUnit(struct GenetUnit* unit)
{
    struct ExecIFace* exec = unit->base->exec;

    if (!unit->running) {
        return;
    }

    // SIGF_SINGLE needs no allocation, so the last close cannot leave a unit running
    unit->caller = exec->FindTask(NULL);
    unit->ready_signal = SIGF_SINGLE;
    exec->SetSignal(0, SIGF_SINGLE);
    unit->quit = TRUE;
    exec->Signal(unit->worker, SIGBREAKF_CTRL_C);
    exec->Wait(SIGF_SINGLE);
    unit->caller = NULL;
}

static struct Opener* createOpener(struct GenetBase* base, const struct TagItem* tags, ULONG flags)
{
    struct ExecIFace* exec = base->exec;
    struct UtilityIFace* utility = base->utility;
    struct Opener* opener =
        exec->AllocVecTags(sizeof(*opener), AVT_Type, MEMF_SHARED, AVT_ClearWithValue, 0, TAG_DONE);

    if (!opener) {
        return NULL;
    }

    opener->receive = (APTR)utility->GetTagData(S2_CopyToBuff, 0, tags);
    opener->transmit = (APTR)utility->GetTagData(S2_CopyFromBuff, 0, tags);
    opener->filter = (struct Hook*)utility->GetTagData(S2_PacketFilter, 0, tags);
    opener->flags = flags;
    exec->NewList(&opener->types);
    exec->NewList(&opener->multicast);

    if (!opener->receive != !opener->transmit) {
        exec->FreeVec(opener);
        return NULL;
    }

    return opener;
}

LONG deviceOpen(struct IOSana2Req* request, ULONG number, ULONG flags, struct GenetBase* base)
{
    struct ExecIFace* exec = base->exec;
    struct GenetUnit* unit = &base->unit;
    const ULONG length = request->ios2_Req.io_Message.mn_Length;
    struct Opener* opener = NULL;
    BYTE error = IOERR_OPENFAIL;

    exec->ObtainSemaphore(&base->semaphore);
    if (number != 0 || length < sizeof(struct IOStdReq) || flags & ~(ULONG)(SANA2OPF_MINE | SANA2OPF_PROM) ||
        (flags & SANA2OPF_PROM && !(flags & SANA2OPF_MINE))) {
        goto done;
    }
    if (unit->unit.unit_OpenCnt && (unit->exclusive || flags & SANA2OPF_MINE)) {
        error = IOERR_UNITBUSY;
        goto done;
    }
    if (length >= sizeof(*request)) {
        opener = createOpener(base, request->ios2_BufferManagement, flags);
        if (!opener) {
            goto done;
        }
    }
    if (!unit->running && !startUnit(unit)) {
        goto done;
    }

    exec->ObtainSemaphore(&unit->semaphore);
    if (opener) {
        exec->AddTail(&unit->openers, &opener->node);
        request->ios2_BufferManagement = opener;
    }
    unit->exclusive = (flags & SANA2OPF_MINE) != 0;
    ++unit->unit.unit_OpenCnt;
    ++base->device.dd_Library.lib_OpenCnt;
    base->device.dd_Library.lib_Flags &= ~LIBF_DELEXP;
    request->ios2_Req.io_Unit = &unit->unit;
    error = 0;
    exec->ReleaseSemaphore(&unit->semaphore);

done:
    if (error) {
        if (opener) {
            exec->FreeVec(opener);
        }
        request->ios2_Req.io_Device = (struct Device*)-1;
        request->ios2_Req.io_Unit = (struct Unit*)-1;
    }

    request->ios2_Req.io_Error = error;
    exec->ReleaseSemaphore(&base->semaphore);
    return error;
}

BPTR deviceClose(struct IOSana2Req* request, struct GenetBase* base)
{
    struct ExecIFace* exec = base->exec;
    struct GenetUnit* unit = &base->unit;

    exec->ObtainSemaphore(&base->semaphore);
    exec->ObtainSemaphore(&unit->semaphore);
    if (request->ios2_Req.io_Message.mn_Length >= sizeof(*request)) {
        struct Opener* opener = request->ios2_BufferManagement;
        struct Node* node;

        flushRequests(unit, opener, FLUSH_ALL, IOERR_ABORTED, 0);
        exec->Remove(&opener->node);
        while ((node = exec->RemHead(&opener->types)) || (node = exec->RemHead(&opener->multicast))) {
            exec->FreeVec(node);
        }
        exec->FreeVec(opener);
        request->ios2_BufferManagement = NULL;
    }

    --unit->unit.unit_OpenCnt;
    --base->device.dd_Library.lib_OpenCnt;
    request->ios2_Req.io_Device = (struct Device*)-1;
    request->ios2_Req.io_Unit = (struct Unit*)-1;
    exec->ReleaseSemaphore(&unit->semaphore);

    if (!unit->unit.unit_OpenCnt) {
        unit->exclusive = FALSE;
        stopUnit(unit);
    }

    const BOOL expunge = base->device.dd_Library.lib_Flags & LIBF_DELEXP;

    exec->ReleaseSemaphore(&base->semaphore);
    return expunge ? deviceExpunge(base) : 0;
}

BPTR deviceExpunge(struct GenetBase* base)
{
    struct ExecIFace* exec = base->exec;
    const BPTR seglist = base->seglist;

    // Exec may call this under Forbid() from a low memory handler: never wait
    base->device.dd_Library.lib_Flags |= LIBF_DELEXP;
    if (base->device.dd_Library.lib_OpenCnt || !exec->AttemptSemaphore(&base->semaphore)) {
        return 0;
    }

    exec->RemResetCallback(&base->reset);
    exec->DropInterface((struct Interface*)base->utility);
    exec->CloseLibrary(base->utility_base);
    exec->Remove(&base->device.dd_Library.lib_Node);
    exec->ReleaseSemaphore(&base->semaphore);
    exec->DeleteLibrary(&base->device.dd_Library);
    return seglist;
}
