/* Vay presentation adapter (Phase 5, 240 Hz).
 * Reads each finished scanline through the engine's video observer (machine.h)
 * and the VDP state after the frame; never changes the machine. Field frames
 * (320 px map screens) become layers the presenter places at fractional
 * positions for the in-between pictures. */
#ifndef VAY_VIDEO_H
#define VAY_VIDEO_H
#include <stdint.h>
#include "machine.h"
/* layers: 1 = build field layers for high refresh. VAY_VIDEO_CHECK=file.csv
 * additionally turns the self-checks on (one CSV row per frame).
 * Returns 1 = ok (also when nothing is enabled). */
int  vay_video_install(SegaCDMachine *m, int layers);
void vay_video_frame(const SegaCDMachine *m);   /* call after each completed frame */
void vay_video_close(void);                     /* prints the check summary */
void vay_video_cut(void);                       /* after a save-state load: next frame is a cut */
/* v0.3.0: two banks. vay_video_frame() may run on the game's worker thread right after the
 * frame (it builds into the hidden bank); the main thread calls vay_video_publish() after
 * joining the worker (or after its own vay_video_frame), which makes that bank the shown one. */
void vay_video_publish(void);
/* Runtime switches (main thread, between frames): build layers, dither blending, sprite glide. */
void vay_video_set_options(int layers, int dither, int glide);
/* Soften busy floors: 0 off, 1 light, 2 strong (map layers only, high refresh). */
void vay_video_set_soften(int level);
/* v0.3.0 (from Lunar): Steady camera on/off and Gentle start on/off (main thread, between
 * frames; read by the builder next frame). Gentle start needs Steady camera. */
void vay_video_set_steady(int on);
void vay_video_set_gentle(int on);
/* The game's own picture of the latest frame with "Soften busy floors" applied to
 * its background (plane B) pixels, for pictures shown without layers: battles and
 * the effect frames around them. Sprites and plane A stay sharp. Stride
 * GVDP_MAX_WIDTH pixels. NULL = show the machine's picture unchanged. */
const uint32_t *vay_video_soft_picture(unsigned width, unsigned height);

/* One layer of a picture, back to front. Pixels are ARGB, alpha 0 =
 * transparent; they stay unchanged while (slot, version) is unchanged.
 * x/y = top-left in native screen pixels (fractional); clip_w <= 0 = none. */
#define VAY_LAYER_SLOTS 20                  /* map/panel 4 + sprite groups 8 x 2 */
typedef struct VayLayer {
    const uint32_t *pixels;
    int width, height, stride;          /* stride in pixels */
    unsigned slot;
    uint64_t version;
    float x, y;
    int clip_x, clip_y, clip_w, clip_h;
} VayLayer;
/* Layers of the latest frame for the picture at phase 0 (previous camera)
 * .. 1 (latest camera). Returns the count, or 0 = present the game's own
 * picture (not a field frame, a cut, a failed check, ...). */
int vay_video_layers(double phase, VayLayer *out, int max, int width, int height);
#endif
