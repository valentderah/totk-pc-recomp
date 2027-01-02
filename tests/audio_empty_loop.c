// Build from the repository root with SDL3 headers available:
// clang -std=gnu11 -Iruntime -ffunction-sections -fdata-sections tests/audio_empty_loop.c -Wl,--gc-sections -lm -o /tmp/empty-loop
// timeout 5 /tmp/empty-loop
#include <assert.h>
#include "audren.c"
#include "audio_mixer.c"

static int16_t pcm[] = {16384, 16384, 16384, 16384};
static float out[6][MAX_FRAME];

static void check(int leading, int kind) {
    ServerVoice v = {0};
    AudioRenderer r = {.voices = &v, .param = {.voice_count = 1, .sample_rate = 48000, .sample_count = 4}};
    v.in.in_use = 1;
    v.state = SV_STARTED;
    v.in.channel_count = 1;
    v.in.sample_format = FMT_PCM16;
    v.in.sample_rate = 48000;
    AudrenWaveBuffer sound = {.address = (uintptr_t)pcm, .size = sizeof pcm, .end = 4};
    if (leading) {
        v.buffers[0] = sound;
        v.buffers[0].end = 1;
        v.valid[0] = 1;
    }
    AudrenWaveBuffer *b = &v.buffers[leading];
    *b = sound;
    b->loop = 1;
    b->loop_count = -1;
    if (kind == 0) b->end = 0;
    if (kind == 1) b->address = 0;
    if (kind == 2) b->size = 0;
    if (kind == 3) b->start = 5;
    v.valid[leading] = 1;
    v.buffers[leading + 1] = sound;
    v.valid[leading + 1] = 1;
    voices_prepare(&r);
    voice_render(&r, &v, out, 4);
    advance_voice(&r, &v);
    for (int i = 0; i < 4; i++) assert(out[0][i] == (i < leading ? 0.5f : 0.0f));
    assert(v.valid[leading] && v.index == leading && v.consumed == leading && v.played == leading);
    v.flush = 1;
    v.flush_from = leading;
    voices_prepare(&r);
    voice_render(&r, &v, out, 4);
    advance_voice(&r, &v);
    assert(v.consumed == leading + 2 && r.flushed == 1 && out[0][0] == 0.5f);
}

static void check_other_loops(void) {
    ServerVoice v = {0};
    AudioRenderer r = {.voices = &v, .param = {.voice_count = 1, .sample_rate = 48000, .sample_count = 4}};
    v.in.in_use = 1;
    v.state = SV_STARTED;
    v.in.channel_count = 1;
    v.in.sample_format = FMT_PCM16;
    v.in.sample_rate = 48000;
    v.valid[0] = v.valid[1] = 1;
    v.buffers[0] = (AudrenWaveBuffer){.loop = 1, .loop_count = 2};
    v.buffers[1] = (AudrenWaveBuffer){.address = (uintptr_t)pcm, .size = sizeof pcm, .end = 2,
                                      .loop = 1, .loop_count = -1};
    voices_prepare(&r);
    voice_render(&r, &v, out, 4);
    advance_voice(&r, &v);
    assert(v.consumed == 1 && r.empty_played == 1 && v.index == 1 && v.loops_done == 2);
    for (int i = 0; i < 4; i++) assert(out[0][i] == 0.5f);
}

int main(void) {
    check_other_loops();
    for (int i = 0; i < 4; i++) {
        check(0, i);
        check(1, i);
    }
    return 0;
}
