/* A STAND-IN for the speech library, for tests only. Written by us from the published C interface of
 * mbelib-neo (include/mbelib-neo/mbelib.h, v2.6.15); it contains no codec, no table and no code of that
 * project or of ETSI. It is not shipped.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * What it "decodes" is deliberately readable, so that a test can prove what reached the library:
 *   good frame: sample i (0..136) is +1000 or -1000 for bit i; sample 137 is how many frames this
 *               decoder context has had since it was made or reset; the rest is a 500 Hz square wave.
 *   bad frame:  silence, except sample 137.
 * FOX_TV_STANDIN_MODE = fault (crashes in the decode call), error (returns -1), stall (never returns). */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#define API extern "C" __declspec(dllexport)

struct mbe_tetra_decoder {
    int frames;
};

static int mode() {
    char b[16] = {0};
    if (GetEnvironmentVariableA("FOX_TV_STANDIN_MODE", b, sizeof b) == 0) return 0;
    if (strcmp(b, "fault") == 0) return 1;
    if (strcmp(b, "error") == 0) return 2;
    if (strcmp(b, "stall") == 0) return 3;
    return 0;
}

API const char *mbe_versionString(void) { return "2.6.15-standin"; }
API mbe_tetra_decoder *mbe_tetraDecoderAlloc(void) { return static_cast<mbe_tetra_decoder *>(calloc(1, sizeof(mbe_tetra_decoder))); }
API void mbe_tetraDecoderReset(mbe_tetra_decoder *d) { if (d) d->frames = 0; }
API void mbe_tetraDecoderFree(mbe_tetra_decoder *d) { free(d); }

API int mbe_tetraDecodeFrame(mbe_tetra_decoder *dec, const uint8_t *bits, int bad_frame, int16_t *pcm) {
    if (dec == nullptr || pcm == nullptr || (bad_frame == 0 && bits == nullptr)) return -1;
    switch (mode()) {
        case 1: { volatile int *p = nullptr; *p = 1; break; }
        case 2: return -1;
        case 3: Sleep(INFINITE); break;
        default: break;
    }
    if (!bad_frame)
        for (int i = 0; i < 137; ++i)
            if (bits[i] > 1) return -2;
    ++dec->frames;
    memset(pcm, 0, 240 * sizeof(int16_t));
    if (!bad_frame) {
        for (int i = 0; i < 137; ++i) pcm[i] = bits[i] ? 1000 : -1000;
        for (int i = 138; i < 240; ++i) pcm[i] = ((i / 8) & 1) ? 6000 : -6000;
    }
    pcm[137] = static_cast<int16_t>(dec->frames);
    return 0;
}
