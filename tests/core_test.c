/* SPDX-License-Identifier: MPL-2.0
 * Host tests of the pure headers, against values read on a CM5 and Raspberry Pi's device trees.
 */
#include <stdio.h>
#include <string.h>
#include "../src/dma40.h"
#include "../src/hdmi.h"
#include "../src/iec958.h"
#include "../src/tone.h"
#include "../src/window.h"
#include "../driver/pcm.h"
#include "../driver/ring.h"

static int failures;
#define CHECK(x) do { if (!(x)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

static void test_window(void)
{
    static const struct window w[] = {
        {0x1f, 0x00000000, 0xf3000000, 0x00400000},
        {0x10, 0x7c000000, 0xf4000000, 0x02000000},
        {0x10, 0x00000000, 0xf6000000, 0x02000000},
    };
    CHECK(window_map(w, 3, 0x10, 0x7c701400, 0x300) == 0xf4701400);
    CHECK(window_map(w, 3, 0x10, 0x00010600, 0x600) == 0xf6010600);
    CHECK(window_map(w, 3, 0x1f, 0x00094000, 4) == 0xf3094000);
    CHECK(window_map(w, 3, 0x10, 0x7dfffffc, 4) == 0xf5fffffc);
    CHECK(window_map(w, 3, 0x10, 0x7dfffffc, 8) == 0); /* crosses the end */
    CHECK(window_map(w, 3, 0x10, 0x7e000000, 4) == 0);
    CHECK(window_map(w, 3, 0x11, 0x7c701400, 4) == 0);
    CHECK(window_map(w, 0, 0x10, 0x7c701400, 4) == 0);
    { /* the 68k address that the SoC bus' ranges give since Emu68 26.0, and one that is the CPU's already */
        uint32_t hi = 0, lo = 0xf4720000;
        window_cpu(w, 3, &hi, &lo);
        CHECK(hi == 0x10 && lo == 0x7c720000);
        window_cpu(w, 3, &hi, &lo);
        CHECK(hi == 0x10 && lo == 0x7c720000);
        hi = 0; lo = 0x3d000000; /* in no window */
        window_cpu(w, 3, &hi, &lo);
        CHECK(hi == 0 && lo == 0x3d000000);
    }
}

static void test_ram(void)
{
    /* read on a CM5 with 2 GB */
    static const uint32_t reg[] = {0, 0x01000000, 0, 0x3be00000, 0, 0x42000000, 0, 0x37000000};
    static const uint32_t ranges[] = {0, 0, 0, 0, 0x10, 0, 0x10, 0, 0x10, 0, 1, 0};
    static const uint32_t moved[] = {0xc0, 0, 0, 0, 0x10, 0}, shorter[] = {0, 0, 0, 0, 0, 0x40000000};
    static const uint32_t high[] = {1, 0, 0, 0x1000, 0, 0xf0000000, 0, 0x20000000, 0, 0x1000, 0, 0};
    struct ram r[4];
    CHECK(ram_blocks(reg, 8, ranges, 12, r, 4) == 2);
    CHECK(r[0].first == 0x01000000 && r[0].first + r[0].bytes == 0x3ce00000);
    CHECK(r[1].first == 0x42000000 && r[1].first + r[1].bytes == 0x79000000);
    CHECK(ram_blocks(reg, 8, ranges, 12, r, 1) == 1);
    CHECK(ram_blocks(reg, 8, moved, 6, r, 4) == 0);
    CHECK(ram_blocks(reg, 8, shorter, 6, r, 4) == 1);
    CHECK(ram_blocks(reg, 8, ranges, 5, r, 4) == 0 && ram_blocks(reg, 3, ranges, 12, r, 4) == 0);
    CHECK(ram_blocks(high, 12, ranges, 12, r, 4) == 0); /* above 4 GB, across it, empty */
}

static void test_hdmi(void)
{
    CHECK(hdmi_dreq(HVS_C1, 0) == 10 && hdmi_dreq(HVS_C1, 1) == 17);
    CHECK(hdmi_dreq(HVS_D0, 0) == 12 && hdmi_dreq(HVS_D0, 1) == 13);
    CHECK(hdmi_dreq(0x40, 0) == 0 && hdmi_dreq(HVS_D0, 2) == 0);
    CHECK(hdmi_thresholds(HVS_C1) == 0x10101c1c);
    CHECK(hdmi_thresholds(HVS_D0) == 0x08080e1c);
    CHECK(hdmi_thresholds(0x40) == 0);
    CHECK(hdmi_tmds(0x98100000, 0x407) == 148500000); /* read on the CM5 at 1920x1080, 60 Hz */
    CHECK(hdmi_cts(148500000) == 148500);
    CHECK(hdmi_cts(25175000) == 25175);
    CHECK(hdmi_tmds(0x98100000, 0x400) == 0);
    CHECK(hdmi_tmds(0, 0x407) == 0);
    CHECK(hdmi_tmds(0xffffffff, 1) == 0);
    CHECK(MAI_SMP_48K >> 8 == 108000000 / AUDIO_RATE);
    CHECK(AUDIO_SLOT_OFFSET == 0x90 && MAI_BASE(1) == 0x30);
}

static void test_dma(void)
{
    uint32_t cb[24], keep[24], cs[6] = {8, 8, 8, 8, 8, 8}, addr[6] = {0};
    CHECK(dma40_choose(0xf80, cs, addr) == 10);
    addr[4] = 1;
    CHECK(dma40_choose(0xf80, cs, addr) == 9);
    cs[3] |= DMA40_CS_ACTIVE; cs[2] |= DMA40_CS_ERROR; cs[1] |= DMA40_CS_TRANSACTIONS;
    CHECK(dma40_choose(0xf80, cs, addr) == 11);
    CHECK(dma40_choose(0x780, cs, addr) == -1);
    CHECK(DMA40_CHANNEL(10) == 0x400);
    {
        uint32_t s[6] = {8, 8, 8, 8, 0x01fa000f, 8}, c[6] = {0, 0, 0, 0, 0xd0d0dead}; /* read on the CM5 */
        CHECK(dma40_left(0xf80, s, c) == 10);
        CHECK(dma40_left(0xb80, s, c) == -1); /* not for the 68k */
        s[2] = 0x01fa0001; c[2] = 1;
        CHECK(dma40_left(0xf80, s, c) == -1); /* which one? */
        s[4] = 0x01000001;
        CHECK(dma40_left(0xf80, s, c) == 8);
        c[2] = 0;
        CHECK(dma40_left(0xf80, s, c) == -1); /* other priorities; stopped */
    }

    memset(cb, 0xa5, sizeof cb);
    CHECK(dma40_ring(cb, 0x08000040, 0x08001000, 6144, 3, 0x10, 0x7c72001c, 12));
    CHECK(le32(cb[0]) == 0x9805);
    CHECK(le32(cb[1]) == 0x08001000 && le32(cb[9]) == 0x08002800 && le32(cb[17]) == 0x08004000);
    CHECK(le32(cb[2]) == 0x5000);
    CHECK(le32(cb[3]) == 0x7c72001c && le32(cb[4]) == 0x10);
    CHECK(le32(cb[5]) == 6144 && cb[7] == 0);
    CHECK(le32(cb[6]) == 0x08000060 >> 5 && le32(cb[14]) == 0x08000080 >> 5);
    CHECK(le32(cb[22]) == 0x08000040 >> 5); /* the last one goes back to the first */

    memcpy(keep, cb, sizeof cb);
    CHECK(!dma40_ring(cb, 0x08000010, 0x08001000, 6144, 3, 0x10, 0x7c72001c, 12));
    CHECK(!dma40_ring(cb, 0x08000040, 0x08001008, 6144, 3, 0x10, 0x7c72001c, 12));
    CHECK(!dma40_ring(cb, 0x08000040, 0x08001000, 6148, 3, 0x10, 0x7c72001c, 12));
    CHECK(!dma40_ring(cb, 0x08000040, 0x08001000, 6144, 3, 0x10, 0x7c72001c, 0));
    CHECK(!dma40_ring(cb, 0x08000040, 0x08001000, 6144, 3, 0x10, 0x7c72001c, 32));
    CHECK(!dma40_ring(cb, 0x08000040, 0xfffff000, 6144, 3, 0x10, 0x7c72001c, 12));
    CHECK(!memcmp(keep, cb, sizeof cb));
}

static void test_registers(void)
{
    /* the values Linux writes for stereo at 48 kHz */
    CHECK(MAI_CTL_RESET == 0x8207 && MAI_CTL_RUN == 0x3028);
    CHECK(MAI_FMT_PCM_48K == 0x20900 && MAI_CONFIG_STEREO == 0x0c000003);
    CHECK(AUDIO_PACKET_STEREO == 0x21002003 && CRP_48K == 0x01001800);
    CHECK(((0x84 + 0x01 + 0x0a + 0x70 + 0x01) & 0xff) == 0);
}

static void test_iec958(void)
{
    unsigned frame, channel, bit;
    static const int32_t samples[] = {0, 1, -1, 0x7fffff, -0x800000, 0x123456};
    uint8_t status[5] = {0};
    for (frame = 0; frame < IEC958_FRAMES; ++frame)
        for (channel = 0; channel < 2; ++channel) {
            int32_t sample = samples[frame % 6];
            uint32_t v = iec958(sample, frame, channel);
            CHECK((v & 15) == (channel ? 4u : frame ? 2u : 8u));
            CHECK(((v >> 4) & 0xffffff) == ((uint32_t)sample & 0xffffff));
            CHECK(!(__builtin_popcount(v & 0xfffffff0) & 1)); /* even parity over slots 4 to 31 */
            CHECK(!(v & (3u << 28)));                         /* valid, no user data */
            bit = (v >> 30) & 1;
            if (frame < 40 && !channel) status[frame / 8] |= bit << (frame % 8);
            if (frame >= 40) CHECK(!bit);
        }
    CHECK(status[0] == 4 && status[1] == 0 && status[2] == 0 && status[3] == 2 && status[4] == 0xdb);
}

static void test_tone(void)
{
    int32_t top = 0, last = 0, step = 0;
    unsigned i;
    CHECK(tone_sample(0, 0) == 0 && tone_sample(TONE_FRAMES - 1, 0) == 0);
    for (i = 0; i < TONE_FRAMES; ++i) {
        int32_t l = tone_sample(i, 0), r = tone_sample(i, 1), d = l - last;
        if (i < TONE_SECOND) CHECK(r == 0);
        else if (i < 2 * TONE_SECOND) CHECK(l == 0);
        else CHECK(l == r);
        if (l > top) top = l;
        if (d < 0) d = -d;
        if (d > step) step = d;
        last = l;
    }
    CHECK(top <= TONE_PEAK && top > TONE_PEAK * 99 / 100);
    CHECK(step < TONE_PEAK / 15); /* no click: 440 Hz moves by 2 pi 440 / 48000 = 1 / 17 at most */
}

struct feed { const int32_t *s32; const int16_t *s16; unsigned at, end, step; };

static int feed_next(void *context, struct pcm *c)
{
    struct feed *f = context;
    unsigned n = f->end - f->at < f->step ? f->end - f->at : f->step;
    c->samples = f->s32 ? (const void *)(f->s32 + f->at * 2) : (const void *)(f->s16 + f->at * 2);
    c->left = n;
    f->at += n;
    f->step = f->step * 7 % 501 + 1; /* blocks of any size */
    return n != 0;
}

#define PCM_TEST 5000u
static void test_pcm(void)
{
    static int32_t s32[PCM_TEST * 2];
    static int16_t s16[PCM_TEST * 2];
    static uint32_t out[PCM_TEST * 2];
    static int32_t sum[PCM_TEST * 2];
    uint32_t seed = 1;
    unsigned i, hifi, last = 0;
    for (i = 0; i < PCM_TEST * 2; ++i) {
        seed = seed * 1103515245u + 12345u;
        s32[i] = (int32_t)(seed ^ seed << 13);
        s16[i] = (int16_t)(seed >> 9);
    }
    s32[0] = INT32_MIN; s32[1] = INT32_MAX; s16[0] = INT16_MIN; s16[1] = INT16_MAX;
    for (hifi = 0; hifi < 2; ++hifi) {
        struct feed f = {hifi ? s32 : 0, hifi ? 0 : s16, 0, PCM_TEST, 100};
        struct pcm c = {.hifi = hifi, .volume = PCM_UNITY, .target = PCM_UNITY};
        /* two segments: what is left of a block goes on in the next one */
        memset(sum, 0, sizeof sum);
        CHECK(pcm_mix(&c, sum, 768, feed_next, &f));
        CHECK(pcm_mix(&c, sum + 768 * 2, PCM_TEST - 768, feed_next, &f));
        pcm_pack(sum, out, PCM_TEST);
        for (i = 0; i < PCM_TEST * 2; ++i) {
            int32_t v = hifi ? s32[i] >> 8 : s16[i] * 256;
            if (le32(out[i]) != iec958(v, i / 2 % 192, i & 1)) { CHECK(!"word"); break; }
        }
        CHECK(!pcm_mix(&c, sum, 1, feed_next, &f)); /* the source stopped */
    }
    /* four programs of both kinds: the sum, clipped; one at half volume; one that stops on the way */
    {
        struct feed f[4] = {{s32, 0, 0, PCM_TEST, 77}, {0, s16, 0, PCM_TEST, 300}, {s32, 0, 0, PCM_TEST, 5},
                            {0, s16, 0, 1000, 64}};
        struct pcm c[4] = {{.hifi = 1, .volume = PCM_UNITY, .target = PCM_UNITY},
                           {.volume = PCM_UNITY, .target = PCM_UNITY},
                           {.hifi = 1, .volume = PCM_UNITY / 2, .target = PCM_UNITY / 2},
                           {.volume = PCM_UNITY, .target = PCM_UNITY}};
        unsigned clipped = 0;
        memset(sum, 0, sizeof sum);
        for (i = 0; i < 4; ++i) CHECK(pcm_mix(&c[i], sum, PCM_TEST, feed_next, &f[i]) == (i < 3));
        pcm_pack(sum, out, PCM_TEST);
        for (i = 0; i < PCM_TEST * 2; ++i) {
            int64_t v = (int64_t)(s32[i] >> 8) + s16[i] * 256 + ((s32[i] >> 8) >> 1) + (i < 2000 ? s16[i] * 256 : 0);
            if (v > 0x7fffff) v = 0x7fffff, ++clipped;
            if (v < -0x800000) v = -0x800000, ++clipped;
            if (le32(out[i]) != iec958((int32_t)v, i / 2 % 192, i & 1)) { CHECK(!"mixed word"); break; }
        }
        CHECK(clipped > 100);
    }
    /* volume: moves by small steps, ends exactly on the target */
    {
        static int32_t full[4096 * 2];
        struct feed f = {full, 0, 0, 4096, 4096};
        struct pcm c = {.hifi = 1, .volume = 0, .target = PCM_UNITY};
        for (i = 0; i < 4096 * 2; ++i) full[i] = INT32_MAX;
        for (i = 0; i < 4096; ++i) {
            int32_t pair[2] = {0, 0};
            CHECK(pcm_mix(&c, pair, 1, feed_next, &f));
            CHECK(pair[0] >= (int32_t)last && pair[0] - last <= 0x7fffff / 1000);
            last = pair[0];
        }
        CHECK(last == 0x7fffff && c.volume == PCM_UNITY);
        CHECK(pcm_scale(-0x800000, 0x8000) == -0x400000 && pcm_scale(-0x800000, 0) == 0);
    }
    pcm_silence(out, 200);
    CHECK(le32(out[0]) == iec958(0, 0, 0) && le32(out[385]) == iec958(0, 0, 1));
}

/* A writer that sleeps for `nap` segments now and then must never write the segment being played, and must
 * come back however late it is. */
static void test_ring(void)
{
    unsigned segments, nap;
    for (segments = 2; segments <= 3; ++segments)
        for (nap = 0; nap < 9; ++nap) {
            uint32_t written = 0xfffffffeu + segments, sent = 0xfffffffeu, late = 0, round;
            for (round = 0; round < 50; ++round) {
                sent += 1 + (round % 5 == 4 ? nap : 0);
                while (ring_free(written, sent, segments)) {
                    if (ring_late(written, sent)) { ++late; written = ring_resume(sent); }
                    CHECK(written != sent && written - sent < segments);
                    ++written;
                }
                CHECK(written - sent == segments);
            }
            CHECK(!late == (nap + 1 < segments));
        }
}

/* Programs come and go: what is ahead follows, the segment being played is never written. */
static void test_ahead(void)
{
    static const struct { unsigned playing, low, rounds, want; } step[] = {
        {1, 0, 20, 12}, {2, 1, 20, 3}, {1, 0, 20, 12}, {0, 0, 20, 6}, {1, 1, 20, 3}, {0, 0, 20, 6}, {1, 0, 1, 12}};
    uint32_t sent = 0xfffffff0u, written = sent + 3;
    unsigned i, round;
    for (i = 0; i < sizeof step / sizeof *step; ++i) {
        unsigned fresh = step[i].playing > (i ? step[i - 1].playing : 0), first = fresh;
        for (round = 0; round < step[i].rounds; ++round) {
            while (ring_free(written, sent, ring_ahead(step[i].playing, fresh, step[i].low))) {
                CHECK(!ring_late(written, sent) && written - sent < RING_SEGMENTS);
                if (first && step[i].low && i > 1) CHECK(written - sent >= 6); /* time to translate the mixer */
                first = fresh = 0;
                ++written;
            }
            if (round + 1 < step[i].rounds) ++sent;
        }
        CHECK(written - sent == step[i].want);
    }
}

/* The interrupt server against a DMA that goes on alone. A late server, two ends for one interrupt, an end between the
 * clearing of INT and the reading of CB: the count is that of the DMA at the next interrupt at the latest. */
static void test_passed(void)
{
    const uint32_t blocks = 0x08000040, first = blocks >> 5;
    uint32_t segment = 0, count = 0, now = 0, missed = 0, last = 0, i, seed = 1;
    CHECK(dma40_passed(first + 1, blocks, 12, &segment, 0) == 1 && segment == 1);
    CHECK(dma40_passed(first + 1, blocks, 12, &segment, 1) == 0 && segment == 1); /* counted already */
    CHECK(dma40_passed(first + 1, blocks, 12, &segment, 0) == 1 && segment == 2); /* CB late */
    CHECK(dma40_passed(first + 5, blocks, 12, &segment, 0) == 3 && segment == 5);
    CHECK(dma40_passed(first + 2, blocks, 12, &segment, 0) == 9 && segment == 2); /* round the end */
    CHECK(dma40_passed(0, blocks, 12, &segment, 0) == 1 && segment == 3);         /* not in the ring */
    CHECK(dma40_passed(first + 12, blocks, 12, &segment, 0) == 1 && segment == 4);
    segment = 11;
    CHECK(dma40_passed(first, blocks, 12, &segment, 0) == 1 && segment == 0);

    segment = 0;
    for (i = 1; i < 20000; ++i) { /* times in us; segments of 16000 */
        uint32_t end = (now / 16000 + 1) * 16000, passed, true_count;
        seed = seed * 1103515245u + 12345u;
        now = end + (seed >> 16) % (i % 50 ? 300 : 60000); /* the server runs late, now and then very late */
        true_count = now / 16000;
        passed = dma40_passed(first + true_count % 12, blocks, 12, &segment, count && now - last < 8000);
        if (passed) last = now;
        count += passed;
        missed += passed ? passed - 1 : 0;
        CHECK(count == true_count && segment == count % 12);
    }
    CHECK(missed > 100);

    /* CB that always shows the segment before: no worse than counting the interrupts */
    for (segment = count = 0, i = 1; i < 100; ++i) {
        count += dma40_passed(first + (i - 1) % 12, blocks, 12, &segment, 0);
        CHECK(count == i);
    }
}

int main(void)
{
    test_passed();
    test_ahead();
    test_pcm();
    test_ring();
    test_registers();
    test_iec958();
    test_tone();
    test_window();
    test_ram();
    test_hdmi();
    test_dma();
    puts(failures ? "FAILED" : "core_test: all passed");
    return failures != 0;
}
