/* SPDX-License-Identifier: MPL-2.0
 * IEC958 subframes as the MAI FIFO takes them: tag, 24-bit sample, V, U, C, parity.
 */
#ifndef IEC958_H
#define IEC958_H
#include <stdint.h>
#include "hdmi.h"

/* `frame` counts from 0 to 191 in a block, `channel` is 0 (left) or 1 (right), `sample` has 24 bits. */
static inline uint32_t iec958(int32_t sample, unsigned frame, unsigned channel)
{
    /* consumer, copying permitted, 48 kHz, 24 bits, original rate 48 kHz */
    static const uint8_t status[5] = {0x04, 0x00, 0x00, 0x02, 0xdb};
    uint32_t v = ((uint32_t)sample & 0xffffffu) << 4;
    if (frame < 40u && (status[frame / 8u] >> (frame % 8u) & 1u)) v |= 1ul << 30;
    if (__builtin_parity(v)) v |= 1ul << 31;
    return v | (channel ? IEC958_TAG_W : frame ? IEC958_TAG_M : IEC958_TAG_B);
}
#endif
