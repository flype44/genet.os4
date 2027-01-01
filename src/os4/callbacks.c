/* SPDX-License-Identifier: MPL-2.0 */
// Derived from virtionet.device, src/os4/callbacks.c (AmigaPorts, MPL-2.0).
#include "device.h"

#include <exec/emulation.h>
#include <exec/errors.h>

BOOL installCopyHook(struct Opener* opener, struct IOSana2Req* request)
{
    struct Sana2Hook* hook = request->ios2_Data;

    if (request->ios2_DataLength < sizeof(*hook)) {
        request->ios2_Req.io_Error = IOERR_BADLENGTH;
    } else if (opener->io_started || opener->copy_hook) {
        request->ios2_Req.io_Error = IOERR_UNITBUSY;
    } else {
        BOOL receive = FALSE;
        BOOL transmit = FALSE;

        if (hook && hook->s2h_Hook.h_Entry && hook->s2h_Methods) {
            for (const Tag* method = hook->s2h_Methods; *method != TAG_END; ++method) {
                receive |= *method == S2_CopyToBuff;
                transmit |= *method == S2_CopyFromBuff;
            }
        }

        if (receive && transmit) {
            opener->copy_hook = &hook->s2h_Hook;
        } else {
            request->ios2_Req.io_Error = S2ERR_BAD_ARGUMENT;
            request->ios2_WireError = S2WERR_FUNCTIONS_MISSING;
        }
    }

    return TRUE;
}

BOOL copyPacket(struct GenetUnit* unit, struct IOSana2Req* request, ULONG method, APTR to, APTR from)
{
    struct Opener* opener = request->ios2_BufferManagement;

    if (opener->copy_hook) {
        struct SANA2CopyHookMsg message = {method, sizeof(message), to, from, request->ios2_DataLength};

        return unit->base->utility->CallHookPkt(opener->copy_hook, request, &message);
    }

    // OpenDevice's original SANA-II callbacks use the Amiga register ABI.
    const struct TagItem tags[] = {{ET_RegisterA0, (ULONG)to}, {ET_RegisterA1, (ULONG)from},
        {ET_RegisterD0, request->ios2_DataLength}, {TAG_DONE, 0}};
    const APTR callback = method == S2_CopyToBuff ? opener->receive : opener->transmit;

    return unit->base->exec->Emulate(callback, tags);
}
