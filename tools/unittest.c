/* SPDX-License-Identifier: MPL-2.0
 * AHIUnitTest: the test tone written to an ahi.device unit, as the players and AHI's preferences do.
 */
#include <devices/ahi.h>
#include <dos/dos.h>
#include <dos/rdargs.h>
#include <exec/memory.h>
#include <proto/dos.h>
#include <proto/exec.h>
#include <stdio.h>
#include "../src/tone.h"

const char VersionTag[] = "$VER: AHIUnitTest 0.1 (24.12.2026)";

int main(void)
{
    LONG args[2] = {0, 0};
    struct RDArgs *rd = ReadArgs((CONST_STRPTR)"UNIT/N,PRI/K/N", args, NULL);
    struct MsgPort *port = CreateMsgPort();
    struct AHIRequest *request = port ? (struct AHIRequest *)CreateIORequest(port, sizeof *request) : NULL;
    ULONG unit = args[0] ? *(ULONG *)args[0] : 0;
    WORD *data = AllocVec(TONE_FRAMES * 4, MEMF_PUBLIC);
    int result = RETURN_FAIL, error;
    unsigned i;
    if (!rd || !request || !data) goto done;
    request->ahir_Version = 4;
    error = OpenDevice((CONST_STRPTR)AHINAME, unit, (struct IORequest *)request, 0);
    if (error) { printf("Unit %u does not open: error %d\n", unit, error); goto done; }
    for (i = 0; i < TONE_FRAMES; ++i) {
        data[i * 2] = tone_sample(i, 0) >> 8;
        data[i * 2 + 1] = tone_sample(i, 1) >> 8;
    }
    request->ahir_Std.io_Message.mn_Node.ln_Pri = args[1] ? *(LONG *)args[1] : 0;
    request->ahir_Std.io_Command = CMD_WRITE;
    request->ahir_Std.io_Data = data;
    request->ahir_Std.io_Length = TONE_FRAMES * 4;
    request->ahir_Std.io_Offset = 0;
    request->ahir_Frequency = 48000;
    request->ahir_Type = AHIST_S16S;
    request->ahir_Volume = 0x10000;
    request->ahir_Position = 0x8000;
    request->ahir_Link = NULL;
    error = DoIO((struct IORequest *)request);
    printf("Unit %u: error %d, %u of %u bytes\n", unit, error, request->ahir_Std.io_Actual, TONE_FRAMES * 4);
    CloseDevice((struct IORequest *)request);
    result = error ? RETURN_ERROR : RETURN_OK;
done:
    FreeVec(data);
    if (request) DeleteIORequest((struct IORequest *)request);
    if (port) DeleteMsgPort(port);
    if (rd) FreeArgs(rd);
    return result;
}
