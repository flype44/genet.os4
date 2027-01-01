/* SPDX-License-Identifier: MPL-2.0 */
// Derived from virtionet.device, src/os4/resident.c and callbacks.c (AmigaPorts, MPL-2.0).
#include "device.h"

#include <stddef.h>
#include <exec/exec.h>
#include <interfaces/exec.h>

const char deviceName[] = LIBRARY_NAME;
static const char id[] = VERSION_STRING;

// The file is not a program
LONG __attribute__((used, section(".text.entry"))) doNotExecute(void)
{
    return -1;
}

static ULONG obtain(struct DeviceManagerInterface* self)
{
    return __atomic_fetch_add(&self->Data.RefCount, 1, __ATOMIC_RELAXED);
}

static ULONG release(struct DeviceManagerInterface* self)
{
    return __atomic_fetch_sub(&self->Data.RefCount, 1, __ATOMIC_RELAXED);
}

static void openUnit(struct DeviceManagerInterface* self, struct IORequest* io, ULONG number, ULONG flags)
{
    deviceOpen((struct IOSana2Req*)io, number, flags, (struct GenetBase*)self->Data.LibBase);
}

static APTR closeUnit(struct DeviceManagerInterface* self, struct IORequest* io)
{
    return (APTR)deviceClose((struct IOSana2Req*)io, (struct GenetBase*)self->Data.LibBase);
}

static APTR expunge(struct DeviceManagerInterface* self)
{
    return (APTR)deviceExpunge((struct GenetBase*)self->Data.LibBase);
}

static void beginRequest(struct DeviceManagerInterface* self, struct IORequest* io)
{
    beginIO((struct IOSana2Req*)io, (struct GenetBase*)self->Data.LibBase);
}

static void abortRequest(struct DeviceManagerInterface* self, struct IORequest* io)
{
    abortIO((struct IOSana2Req*)io, (struct GenetBase*)self->Data.LibBase);
}

static const APTR methods[] = {
    obtain, release, NULL, NULL, openUnit, closeUnit, expunge, NULL, beginRequest, abortRequest, (APTR)-1};

_Static_assert(sizeof(methods) - sizeof(APTR) ==
        sizeof(struct DeviceManagerInterface) - offsetof(struct DeviceManagerInterface, Obtain),
    "Device manager size");

static const struct TagItem manager[] = {
    {MIT_Name, (ULONG) "__device"}, {MIT_VectorTable, (ULONG)methods}, {MIT_Version, 1}, {TAG_DONE, 0}};

static const struct TagItem* const interfaces[] = {manager, NULL};

// A reset of the machine stops the PowerPC only: the controller would go on writing to memory
static ULONG haltController(struct ExceptionContext* context, struct ExecBase* sys, APTR data)
{
    (void)context;
    (void)sys;
    struct GenetBase* base = data;

    if (base->unit.hardware.running) {
        genetStop(&base->unit.hardware);
    }

    return 0;
}

static void initUnit(struct GenetBase* base)
{
    struct ExecIFace* exec = base->exec;
    struct GenetUnit* unit = &base->unit;

    unit->base = base;
    exec->InitSemaphore(&unit->semaphore);
    exec->NewList(&unit->openers);
    exec->NewList(&unit->reads);
    exec->NewList(&unit->writes);
    exec->NewList(&unit->events);
    exec->NewList(&unit->orphans);
}

static struct GenetBase* init(struct GenetBase* base, BPTR seglist, struct ExecIFace* exec)
{
    struct Library* library = &base->device.dd_Library;
    library->lib_Node.ln_Type = NT_DEVICE;
    library->lib_Node.ln_Name = (STRPTR)deviceName;
    library->lib_IdString = (STRPTR)id;
    library->lib_Version = LIBRARY_VERSION;
    library->lib_Revision = LIBRARY_REVISION;
    base->exec = exec;
    base->seglist = seglist;
    exec->InitSemaphore(&base->semaphore);
    initUnit(base);

    base->utility_base = exec->OpenLibrary("utility.library", 50);
    if (base->utility_base) {
        base->utility = (struct UtilityIFace*)exec->GetInterface(base->utility_base, "main", 1, NULL);
    }

    base->reset.is_Node.ln_Type = NT_INTERRUPT;
    base->reset.is_Node.ln_Name = (STRPTR)deviceName;
    base->reset.is_Data = base;
    base->reset.is_Code = (APTR)haltController;

    if (base->utility && readConfig(base) && exec->AddResetCallback(&base->reset)) {
        return base;
    }
    if (base->utility) {
        exec->DropInterface((struct Interface*)base->utility);
    }
    if (base->utility_base) {
        exec->CloseLibrary(base->utility_base);
    }

    exec->DeleteLibrary(library);
    return NULL;
}

static const struct TagItem deviceTags[] = {{CLT_DataSize, sizeof(struct GenetBase)}, {CLT_InitFunc, (ULONG)init},
    {CLT_Interfaces, (ULONG)interfaces}, {CLT_NoLegacyIFace, TRUE}, {TAG_DONE, 0}};

const struct Resident genetResident
    __attribute__((used)) = {RTC_MATCHWORD, (struct Resident*)&genetResident, (APTR)(&genetResident + 1),
        RTF_NATIVE | RTF_AUTOINIT, LIBRARY_VERSION, NT_DEVICE, 0, (STRPTR)deviceName, (STRPTR)id, (APTR)deviceTags};
