#ifndef AUDIOD_BEAM_H
#define AUDIOD_BEAM_H

#include <stdint.h>
#include <stddef.h>

/* Sample clock is shared by raw input, detections, diagnostics and output. */
enum {
    RATE = 16000, LANES = 9, STRIDE = LANES * 3, MICS = 7, HOP = 256,
    TRACKS = 3, SECTORS = 72, BANDS = 5, MAX_SECONDS = 30
};

typedef struct {
    int lane;
    float x, y;  /* millimetres, right and forward */
    float gain;
} Mic;

typedef struct {
    int frame;    /* end of wake in samples */
    int bearing;  /* -1: infer using the wake interval */
} Wake;

typedef struct {
    int bearing[TRACKS], id[TRACKS], target, wake;
    float strength[TRACKS], similarity[TRACKS];
    uint8_t votes[SECTORS];
    /* Modelled gain in half dB, offset by 64. */
    uint8_t gain[TRACKS][BANDS][SECTORS];
} Frame;

typedef struct {
    int16_t source[TRACKS][HOP], sum[HOP], focus[HOP], baseline[HOP], linear[HOP];
} Audio;

static inline int16_t decode(const uint8_t *p, int lane)
{
    return (int16_t)((unsigned)p[3*lane+1] | ((unsigned)p[3*lane+2] << 8));
}

typedef struct Beam Beam;
Beam *beam_init(const Mic *mics, int count);
int beam_geometry(const Beam *b, Mic *mics);
int beam_enroll(Beam *b, const int16_t *word, int n, float threshold);
void beam_process(Beam *b, const uint8_t *samples, int n, const Wake *wake,
                  Frame *frame, Audio *out);
#endif
