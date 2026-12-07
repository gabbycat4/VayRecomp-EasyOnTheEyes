/* vay_video.c: Vay presentation adapter (Phase 5, 240 Hz).
 *
 * Step 5.1 (this version): capture + self-check, measurement only.
 * The 240 Hz plan (WotES method) rebuilds each real frame as layers from a COPY
 * of the VDP state the frame was drawn from. That only works if the picture can
 * be re-rendered exactly from the state at the last active line, i.e. the game
 * does not change scroll, palette or registers part-way down the screen
 * (raster effects). This step measures that, per frame:
 *   - per line: hashes of the VDP registers (minus DMA/auto-increment/H-int
 *     counter), VSRAM, CRAM and the line's h-scroll entry, compared with the
 *     final state -> which parts changed mid-frame, and from which line;
 *   - the real picture vs. a re-render of the final-state copy with the
 *     engine's own renderer (gvdp_render_scanline) -> differing rows/pixels.
 * VAY_VIDEO_CHECK=file.csv turns it on. Never mutates the machine: the
 * observer only copies, and the re-render runs on a private copy between frames.
 *
 * Step 5.2: layers, built once per field frame (320 px, full-screen scroll,
 * no shadow/highlight, no mid-frame change). Vay's field: plane B = the map,
 * scrolled by the camera; plane A scroll stays 0 and the window (reg 17 $8E)
 * is the side panel at x 224-319; the party is 3 sprites at the screen centre.
 * Back to front, the VDP's own priority order:
 *   B0  backdrop + plane B (every opaque B pixel)  moves with the camera, margin VM px
 *   A0  plane A/window low                        still
 *   S0  sprites low                               still (5.3: NPCs move)
 *   B2  plane B high                              moves with the camera
 *   A2  plane A/window high                       still
 *   S2  sprites high                              still
 * Margins (what a moving camera reveals) come from one extra capture with the
 * scroll set back to the previous frame's camera (WotES method).
 * Checks per frame: (a) the layers composed at offset 0 == the real picture;
 * (b) "previous" check: plane B shifted back to the previous camera == the
 * previous real picture wherever that showed plane B/backdrop. (b) is what an
 * in-between picture's map will look like at phase 0.
 */
#include "vay_video.h"
#include "video/genesis_dac.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <limits.h>

#define VV_W 320
#define VV_H 240

typedef struct {
    GVDP     vdp;                         /* state at the last active line */
    uint32_t real[VV_H][VV_W];            /* the real picture, row by row */
    uint64_t h_reg[VV_H], h_vsram[VV_H], h_cram[VV_H], h_hs[VV_H];
    int      width, height, rows, bad;    /* bad: width changed / too wide */
    int      complete;
} VVFrame;

static FILE    *s_csv;
static VVFrame *s_f;
static GVDP     s_work;
static unsigned long long s_frames, s_exact, s_changed[16], s_raster_frames;
static unsigned long long s_w320, s_w320_exact, s_w320_raster, s_w256, s_w256_exact, s_skipped;

/* ------------------------------------------------------------ layers (5.2) */
#define VM 24                                 /* margin: dash 4 px a frame + gentle-start/steady lag up to 20 px (v0.3.0) */
#define VCUT 8                                /* a camera jump larger than this is a cut (as before v0.3.0) */
#define LW (VV_W + 2 * VM)
#define LH (VV_H + 2 * VM)
typedef struct {
    uint8_t  a[VV_H][VV_W], b[VV_H][VV_W], s[VV_H][VV_W], so[VV_H][VV_W], sh[VV_H][VV_W];
    uint8_t  bd[VV_H];
    uint8_t  src[VV_H][VV_W];                 /* 0 = backdrop/plane B shown, 1 = plane A, 2 = sprite */
} VVRows;
static VVRows   s_rows, s_prow;               /* latest frame's rows; previous-camera capture */
static uint8_t  s_psrc[VV_H][VV_W];           /* previous frame: what each pixel showed */
static uint8_t  s_pb[VV_H][VV_W];             /* previous frame: plane B bytes */
static uint32_t s_preal[VV_H][VV_W];          /* previous frame's real picture */
static int      s_prev_ok, s_prev_H, s_prev_V, s_prev_w, s_prev_h;
#define VG 8                                   /* sprite groups */
#define VSPR 80
typedef struct { uint32_t px[VV_H * VV_W]; int x0, y0, x1, y1; } VVSLayer;
/* TWO BANKS (v0.3.0, Lunar Dec 5 method; Lunar's missed refreshes 1,414 -> 0): everything the
 * presenter reads. At high refresh the game's worker thread builds frame N's layers into the
 * build bank right after the game frame (vay_video_frame) while the main thread shows frame N-1
 * from the other bank; vay_video_publish() swaps them after the worker is joined. (Vay at 240 Hz,
 * Dec 7: building on the main thread made 1765 of 73118 pictures > 1 ms late, 99 dropped.)
 * Builder code below uses s_X = the build bank; the presenter API at the end of the file
 * redefines BO to the shown bank. */
typedef struct {
    uint32_t B0[LH * LW], B2[LH * LW];
    uint32_t A0[VV_H * VV_W], A2[VV_H * VV_W], S0[VV_H * VV_W], S2[VV_H * VV_W];
    VVSLayer sg[VG][2];
    int      gn, gdx[VG], gdy[VG], grank[VG], gorder[VG], ganch[VG], glide_ok;
    int      lay_ok, lay_D, lay_Dy, lay_w, lay_h, clip[4], nonempty[VAY_LAYER_SLOTS];
    uint64_t serial;                           /* version of these layers */
    double   g[4];                             /* gentle start / steady camera shift */
    uint32_t soft[GVDP_MAX_HEIGHT][GVDP_MAX_WIDTH];
    unsigned soft_w, soft_h; int soft_ok;
} VVOut;
static VVOut s_out[2];
static int   s_bi;                             /* build bank index; shown = s_bi ^ 1 */
static int   s_built;                          /* vay_video_frame ran since the last publish */
#define BO (&s_out[s_bi])
#define s_B0 (BO->B0)
#define s_B2 (BO->B2)
#define s_A0 (BO->A0)
#define s_A2 (BO->A2)
#define s_S0 (BO->S0)
#define s_S2 (BO->S2)
#define s_sg (BO->sg)
#define s_gn (BO->gn)
#define s_gdx (BO->gdx)
#define s_gdy (BO->gdy)
#define s_grank (BO->grank)
#define s_gorder (BO->gorder)
#define s_ganch (BO->ganch)
#define s_glide_ok (BO->glide_ok)
#define s_lay_ok (BO->lay_ok)
#define s_lay_D (BO->lay_D)
#define s_lay_Dy (BO->lay_Dy)
#define s_lay_w (BO->lay_w)
#define s_lay_h (BO->lay_h)
#define s_clip (BO->clip)
#define s_nonempty (BO->nonempty)
#define s_g (BO->g)
#define s_soft (BO->soft)
#define s_soft_w (BO->soft_w)
#define s_soft_h (BO->soft_h)
#define s_soft_ok (BO->soft_ok)
static int      s_layers_on;                  /* build layers (high refresh) */
static int      s_layers_want = 1;            /* menu switch: high refresh on */
static uint64_t s_lay_serial;                 /* global counter: versions never repeat across banks */
static GVDPRasterRow s_row;
static unsigned long long s_l_frames, s_l_ok, s_l_check_fail, s_l_cuts, s_l_moving, s_l_prev_exact,
                          s_l_prev_px, s_l_prev_bad, s_l_edge_missing, s_l_from_prev;
static double s_l_ms_sum, s_l_ms_max;

static double now_ms(void)
{
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1000.0 + (double)t.tv_nsec / 1e6;
}
static int wrap10(int d) { d &= 0x3FF; return d >= 0x200 ? d - 0x400 : d; }
static uint16_t rd16(const GVDP *v, uint32_t a) { a &= 0xFFFE; return (uint16_t)(v->vram[a] << 8 | v->vram[a + 1]); }
static void wr16(GVDP *v, uint32_t a, uint16_t d) { a &= 0xFFFE; v->vram[a] = (uint8_t)(d >> 8); v->vram[a + 1] = (uint8_t)d; }
static uint32_t hs_base(const GVDP *v) { return ((uint32_t)v->reg[13] & 0x3Fu) << 10; }
static int cam_H(const GVDP *v) { return rd16(v, hs_base(v) + 2) & 0x3FF; }   /* plane B h-scroll */
static int cam_V(const GVDP *v) { return v->vsram[1] & 0x3FF; }               /* plane B v-scroll */

/* Field picture this method supports (full-screen scroll, no shadow/hilite, no interlace). */
static int field_eligible(const GVDP *v, int w, int h)
{
    return w == 320 && h == 224 && (v->reg[11] & 7u) == 0 && !(v->reg[12] & 8u) && !(v->reg[12] & 6u);
}

/* Capture every row of a VDP copy (planes, sprites, backdrop) into r. */
static int capture_rows(const GVDP *v, int W, int H, VVRows *r)
{
    s_work = *v;
    for (int y = 0; y < H; ++y) {
        if (!gvdp_capture_scanline(&s_work, y, &s_row)) return 0;
        if ((int)s_row.width != W || s_row.start || (int)s_row.count != W || !s_row.display ||
            s_row.private_planes || s_row.diagnostic || s_row.shadow_mode) return 0;
        memcpy(r->a[y], s_row.plane_a, (size_t)W);
        memcpy(r->b[y], s_row.plane_b, (size_t)W);
        memcpy(r->s[y], s_row.sprite, (size_t)W);
        memcpy(r->so[y], s_row.opaque, (size_t)W);
        memcpy(r->sh[y], s_row.high, (size_t)W);
        r->bd[y] = s_row.backdrop;
        for (int x = 0; x < W; ++x) {   /* same decision as gvdp_compose_span (no shadow mode) */
            unsigned a = r->a[y][x], b = r->b[y][x], so = r->so[y][x], hi = so && r->sh[y][x];
            unsigned ah = (a & 0xC0u) == 0xC0u, bh = (b & 0xC0u) == 0xC0u;
            r->src[y][x] = hi ? 2 : ah ? 1 : bh ? 0 : so ? 2 : (a & 64u) ? 1 : 0;
        }
    }
    return 1;
}

static uint32_t argb(const uint32_t *pal, unsigned i) { return pal[i & 63u] | 0xFF000000u; }

/* PLANE-B HISTORY (v0.3.0, from Lunar's steady camera v2): with Gentle start / Steady camera
 * the shown camera trails the real one by up to 20 px, so pictures show map beyond what the
 * game shows this frame (into the border, under the side panel, past the screen edge) on the
 * side the party came from. Those pixels were SHOWN a few frames ago: the last VHIST frames'
 * plane-B bytes and "what each pixel showed" are kept with the plane position (P = sum of D;
 * a world point at screen x now was at x + (P_now - P_k) in frame k), and a margin pixel takes
 * the newest frame that showed plane B there. Replaces the one-frame "previous" lookup (that is
 * entry 0). Cleared on every cut. Vay's walk is 1 px a frame (lag ~5-9 px): 16 frames. */
#define VHIST 16
typedef struct { int valid, px, py; uint8_t b[VV_H][VV_W], src[VV_H][VV_W]; } VVHist;
static VVHist s_hist[VHIST];
static int s_hist_new = -1;                   /* index of the newest entry */
static int s_px, s_py;                        /* plane-B position of the frame being built */
static void hist_clear(void) { for (int k = 0; k < VHIST; ++k) s_hist[k].valid = 0; s_hist_new = -1; s_px = s_py = 0; }
static void hist_push(int W, int H)
{
    s_hist_new = (s_hist_new + 1) % VHIST;
    VVHist *h = &s_hist[s_hist_new];
    h->valid = 1; h->px = s_px; h->py = s_py;
    for (int y = 0; y < H; ++y) { memcpy(h->b[y], s_rows.b[y], (size_t)W); memcpy(h->src[y], s_rows.src[y], (size_t)W); }
}
/* Plane-B byte at screen (x, y) of the frame being built, from the newest earlier frame that
 * SHOWED plane B there; 1 = found. *age = 0 for the previous frame. */
static int hist_get(int x, int y, int W, int H, unsigned *out, int *age)
{
    for (int i = 0; i < VHIST && s_hist_new >= 0; ++i) {
        const VVHist *h = &s_hist[(s_hist_new - i + VHIST) % VHIST];
        if (!h->valid) return 0;
        int xs = x + s_px - h->px, ys = y + s_py - h->py;
        if (xs >= 0 && xs < W && ys >= 0 && ys < H && h->src[ys][xs] == 0) { *out = h->b[ys][xs]; *age = i; return 1; }
    }
    return 0;
}

/* Build the six layers from the latest frame f (rows already in s_rows). */
static void build_layers(const VVFrame *f, const uint32_t *pal, int have_prev_capture, int use_prev, int D, int Dy)
{
    (void)use_prev;                                      /* v0.3.0: the history covers it (empty after a cut) */
    int W = f->width, H = f->height;
    /* Only pixels that can reach the map view (last frame's clip, +- VM) ever show: look up
     * the history just for those (the side panel area would search all VHIST frames). */
    int hx0 = -VM, hy0 = -VM, hx1 = W + VM, hy1 = H + VM;
    if (s_clip[2] > 0 && s_clip[3] > 0) {
        hx0 = s_clip[0] - VM; hy0 = s_clip[1] - VM;
        hx1 = s_clip[0] + s_clip[2] + VM; hy1 = s_clip[1] + s_clip[3] + VM;
    }
    for (int ly = 0; ly < LH; ++ly) {
        int y = ly - VM, yc = y < 0 ? 0 : y >= H ? H - 1 : y;
        for (int lx = 0; lx < LW; ++lx) {
            int x = lx - VM;
            uint32_t c0, c2 = 0;
            unsigned b; int have = 0, bdrow = yc, age = 0;
            int xs = x + D, ys = y + Dy;                     /* same world point at the previous camera */
            int in = x >= 0 && x < W && y >= 0 && y < H, pin = xs >= 0 && xs < W && ys >= 0 && ys < H;
            if (in && s_rows.src[y][x] == 0) { b = s_rows.b[y][x]; have = 1; }      /* shown now: exact */
            else if (x >= hx0 && x < hx1 && y >= hy0 && y < hy1 && hist_get(x, y, W, H, &b, &age)) {
                /* Not shown now (border, side panel, sprite, off screen) but shown in a recent
                 * frame: the game reloads hidden plane strips with new map, so take what was
                 * really shown (v0.3.0: up to VHIST frames back, for the trailing camera). */
                have = 1; if (pin) bdrow = ys; ++s_l_from_prev;
            }
            else if (in) { b = s_rows.b[y][x]; have = 1; }
            else {
                if (have_prev_capture && xs >= 0 && xs < W && ys >= 0 && ys < H) { b = s_prow.b[ys][xs]; have = 1; bdrow = ys; }
                else b = 0;
            }
            if (have && (b & 64u)) { c0 = argb(pal, b); if (b & 128u) c2 = c0; }
            else c0 = argb(pal, s_rows.bd[bdrow]);
            if (!have && x + D >= 0 && x + D < W && y + Dy >= 0 && y + Dy < H) ++s_l_edge_missing;   /* would be shown */
            s_B0[ly * LW + lx] = c0; s_B2[ly * LW + lx] = c2;
        }
    }
    for (int y = 0; y < VV_H; ++y) for (int x = 0; x < VV_W; ++x) {
        int i = y * VV_W + x;
        s_A0[i] = s_A2[i] = s_S0[i] = s_S2[i] = 0;
        if (y >= H || x >= W) continue;
        unsigned a = s_rows.a[y][x];
        if ((a & 0xC0u) == 0x40u) s_A0[i] = argb(pal, a);
        if ((a & 0xC0u) == 0xC0u) s_A2[i] = argb(pal, a);
        if (s_rows.so[y][x]) { if (s_rows.sh[y][x]) s_S2[i] = argb(pal, s_rows.s[y][x]); else s_S0[i] = argb(pal, s_rows.s[y][x]); }
    }
    /* Map view = bounding box of the pixels that show plane B/backdrop (Vay: x 16-223, y 8-215). */
    int x0 = W, y0 = H, x1 = -1, y1 = -1;
    s_nonempty[0] = s_nonempty[3] = 1;
    s_nonempty[1] = s_nonempty[2] = s_nonempty[4] = s_nonempty[5] = 0;
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
        int i = y * VV_W + x;
        if (s_rows.src[y][x] == 0) { if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; }
        s_nonempty[1] |= s_A0[i] != 0; s_nonempty[2] |= s_S0[i] != 0;
        s_nonempty[4] |= s_A2[i] != 0; s_nonempty[5] |= s_S2[i] != 0;
    }
    if (x1 >= x0) { s_clip[0] = x0; s_clip[1] = y0; s_clip[2] = x1 + 1 - x0; s_clip[3] = y1 + 1 - y0; }
    else s_clip[0] = s_clip[1] = s_clip[2] = s_clip[3] = 0;
}

/* (a) layers at offset 0 vs the real picture: differing pixels. */
static unsigned long long check_zero(const VVFrame *f)
{
    unsigned long long d = 0;
    for (int y = 0; y < f->height; ++y) for (int x = 0; x < f->width; ++x) {
        int i = y * VV_W + x, l = (y + VM) * LW + x + VM;
        uint32_t c = s_B0[l];
        if (s_A0[i]) c = s_A0[i];
        if (s_S0[i]) c = s_S0[i];
        if (s_B2[l]) c = s_B2[l];
        if (s_A2[i]) c = s_A2[i];
        if (s_S2[i]) c = s_S2[i];
        d += ((c ^ f->real[y][x]) & 0xFFFFFFu) != 0;
    }
    return d;
}

/* (b) plane B shifted to the previous camera vs the previous picture, where it showed plane B. */
static int s_bb[4];                          /* bounding box of the last check's bad pixels */
static unsigned s_dumps;
static uint32_t s_dump_ours[VV_H][VV_W];
static void write_ppm(const char *path, uint32_t (*img)[VV_W], int w, int h)
{
    FILE *fp = fopen(path, "wb");
    if (!fp) return;
    fprintf(fp, "P6\n%d %d\n255\n", w, h);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        uint8_t rgb[3] = {(uint8_t)(img[y][x] >> 16), (uint8_t)(img[y][x] >> 8), (uint8_t)img[y][x]};
        fwrite(rgb, 1, 3, fp);
    }
    fclose(fp);
}
static void check_prev(const VVFrame *f, unsigned long long *cmp, unsigned long long *bad, unsigned long long frame)
{
    *cmp = *bad = 0;
    s_bb[0] = s_bb[1] = 9999; s_bb[2] = s_bb[3] = -1;
    for (int y = 0; y < f->height; ++y) for (int x = 0; x < f->width; ++x) {
        s_dump_ours[y][x] = 0xFF404040u;
        if (s_psrc[y][x] != 0) continue;
        int lx = x - s_lay_D + VM, ly = y - s_lay_Dy + VM;
        if (lx < 0 || lx >= LW || ly < 0 || ly >= LH) continue;
        uint32_t c = s_B2[ly * LW + lx] ? s_B2[ly * LW + lx] : s_B0[ly * LW + lx];
        s_dump_ours[y][x] = c;
        ++*cmp;
        if ((c ^ s_preal[y][x]) & 0xFFFFFFu) {
            ++*bad;
            if (x < s_bb[0]) s_bb[0] = x;
            if (y < s_bb[1]) s_bb[1] = y;
            if (x > s_bb[2]) s_bb[2] = x;
            if (y > s_bb[3]) s_bb[3] = y;
        }
    }
    const char *dir = getenv("VAY_VIDEO_DUMP");          /* pictures of the first failing frames */
    if (*bad && (s_lay_D || s_lay_Dy) && dir && *dir && s_dumps < 8) {   /* moving camera only */
        static uint32_t diff[VV_H][VV_W];
        char path[1200];
        for (int y = 0; y < f->height; ++y) for (int x = 0; x < f->width; ++x)
            diff[y][x] = ((s_dump_ours[y][x] ^ s_preal[y][x]) & 0xFFFFFFu) && s_psrc[y][x] == 0
                ? 0xFFFF00FFu : 0xFF000000u | ((s_preal[y][x] >> 2) & 0x3F3F3Fu);
        snprintf(path, sizeof path, "%s/prev-%llu-a-previous-real.ppm", dir, frame); write_ppm(path, s_preal, f->width, f->height);
        snprintf(path, sizeof path, "%s/prev-%llu-b-ours.ppm", dir, frame);          write_ppm(path, s_dump_ours, f->width, f->height);
        snprintf(path, sizeof path, "%s/prev-%llu-c-diff.ppm", dir, frame);          write_ppm(path, diff, f->width, f->height);
        snprintf(path, sizeof path, "%s/prev-%llu-d-latest-real.ppm", dir, frame);   write_ppm(path, (uint32_t (*)[VV_W])f->real, f->width, f->height);
        ++s_dumps;
    }
}



/* ------------------------------------------------- sprite glide (5.4)
 * Each sprite of the latest frame is matched with the same sprite one frame
 * ago (SAT entry + size first, else same tiles/palette nearest to where the
 * map would have carried it). Its picture offset is (old screen position -
 * new) * (1 - p): the party (screen-fixed) stays, standing NPCs glide with the
 * map, walking NPCs glide by their own step too. Sprites with the same offset
 * share a layer; layers go back to front by their frontmost SAT entry, and a
 * front sprite's pixel is removed from every sprite layer drawn above its own
 * (WotES rule: exact at offset 0, no holes when sprites separate). Only pixels
 * the real frame shows as sprite are drawn. If the composed layers don't equal
 * the real picture, the frame uses the still S0/S2 layers. VAY_SPRITE_GLIDE=0 = off. */
typedef struct { int x, y, w, h, entry, order; uint16_t attr; int anch; } VVSpr;   /* anch: screen-anchored (party) */
static VVSpr    s_pspr[VSPR]; static int s_pspr_n, s_pspr_ok;
static int      s_glide = -1;
static unsigned long long s_g_frames, s_g_fail, s_g_moving_spr, s_g_unmatched;

static int sat_list(const GVDP *v, VVSpr *out)
{
    int h40 = (v->reg[12] & 0x81) != 0;
    uint32_t base = ((uint32_t)v->reg[5] & (h40 ? 0x7Eu : 0x7Fu)) << 9;
    int n = 0, link = 0, lim = h40 ? 80 : 64;
    for (int k = 0; k < lim; ++k) {
        uint32_t e = base + (uint32_t)link * 8u;
        uint16_t w0 = rd16(v, e), w1 = rd16(v, e + 2), w2 = rd16(v, e + 4), w3 = rd16(v, e + 6);
        VVSpr *sp = &out[n++]; sp->anch = 0;
        sp->y = (int)(w0 & 0x1FF) - 128; sp->x = (int)(w3 & 0x1FF) - 128;
        sp->w = (((w1 >> 10) & 3) + 1) * 8; sp->h = (((w1 >> 8) & 3) + 1) * 8;
        sp->attr = w2; sp->entry = link; sp->order = k;
        link = w1 & 0x7F;
        if (!link || link >= lim) break;
    }
    return n;
}

/* Offset (old - new screen position) of sprite c; *matched = 0 when not found. */
static void sprite_delta(const VVSpr *c, int D, int Dy, int *dx, int *dy, int *matched, int *pidx)
{
    *dx = D; *dy = Dy; *matched = 0; *pidx = -1;
    if (!s_pspr_ok) return;
    for (int i = 0; i < s_pspr_n; ++i) {                 /* same SAT entry, same size */
        const VVSpr *p = &s_pspr[i];
        if (p->entry != c->entry || p->w != c->w || p->h != c->h || p->x == -128) continue;
        int ex = p->x - c->x, ey = p->y - c->y;
        if (abs(ex - D) <= 8 && abs(ey - Dy) <= 8) { *dx = ex; *dy = ey; *matched = 1; *pidx = i; return; }
    }
    int best = 1 << 30;                                  /* same tiles + palette, nearest */
    for (int i = 0; i < s_pspr_n; ++i) {
        const VVSpr *p = &s_pspr[i];
        if (p->w != c->w || p->h != c->h || (p->attr & 0x67FF) != (c->attr & 0x67FF) || p->x == -128) continue;
        int ex = p->x - c->x, ey = p->y - c->y, d = abs(ex - D) + abs(ey - Dy);
        if (abs(ex - D) <= 8 && abs(ey - Dy) <= 8 && d < best) { best = d; *dx = ex; *dy = ey; *matched = 1; *pidx = i; }
    }
}

static void build_sprite_groups(const VVFrame *f, const uint32_t *pal, int D, int Dy)
{
    const GVDP *v = &f->vdp;
    int W = f->width, H = f->height;
    for (int g = 0; g < VG; ++g) for (int k = 0; k < 2; ++k) {
        VVSLayer *L = &s_sg[g][k];
        for (int y = L->y0; y < L->y1; ++y) memset(&L->px[y * VV_W + L->x0], 0, (size_t)(L->x1 - L->x0) * 4u);
        L->x0 = VV_W; L->y0 = VV_H; L->x1 = L->y1 = 0;
    }
    VVSpr spr[VSPR];
    int n = sat_list(v, spr), sg[VSPR];
    s_gn = 0;
    for (int i = 0; i < n; ++i) {
        int dx = 0, dy = 0, m = 0, pi = -1;
        if (spr[i].x != -128) sprite_delta(&spr[i], D, Dy, &dx, &dy, &m, &pi);
        /* SCREEN-ANCHORED (v0.3.0, Lunar Dec 6 "party stutters only while scrolling"): a sprite
         * that stays put on screen while the camera moves is the party (Vay: 3 sprites at the
         * screen centre). It gets no gentle-start/steady shift, otherwise the slowly changing
         * shift moves it 1 screen px at irregular moments. While the camera is still, the flag
         * is carried over from the matched sprite of the previous frame. */
        spr[i].anch = (D || Dy) ? (m && dx == 0 && dy == 0) : (m && pi >= 0 ? s_pspr[pi].anch : 0);
        int an = spr[i].anch;
        if (spr[i].x != -128 && !m) ++s_g_unmatched;
        if (dx != D || dy != Dy) ++s_g_moving_spr;
        int g = 0;
        for (; g < s_gn; ++g) if (s_gdx[g] == dx && s_gdy[g] == dy && s_ganch[g] == an) break;
        if (g == s_gn) {
            if (s_gn < VG) { s_gdx[g] = dx; s_gdy[g] = dy; s_ganch[g] = an; s_grank[g] = INT_MAX; ++s_gn; }
            else {                                           /* too many: closest group */
                int bd = 1 << 30; g = 0;
                for (int k = 0; k < s_gn; ++k) { int d = abs(s_gdx[k] - dx) + abs(s_gdy[k] - dy); if (d < bd) { bd = d; g = k; } }
            }
        }
        sg[i] = g;
        if (spr[i].order < s_grank[g]) s_grank[g] = spr[i].order;
    }
    for (int g = 0; g < s_gn; ++g) s_gorder[g] = g;          /* back to front: highest rank first */
    for (int a = 1; a < s_gn; ++a)
        for (int b = a; b > 0 && s_grank[s_gorder[b - 1]] < s_grank[s_gorder[b]]; --b) {
            int t = s_gorder[b]; s_gorder[b] = s_gorder[b - 1]; s_gorder[b - 1] = t;
        }
    int lpos[VG][2];
    for (int k = 0; k < s_gn; ++k) { lpos[s_gorder[k]][0] = k; lpos[s_gorder[k]][1] = VG + k; }
    for (int i = n - 1; i >= 0; --i) {                        /* back sprites first */
        const VVSpr *sp = &spr[i];
        if (sp->x == -128) continue;
        int g = sg[i], hp = (sp->attr >> 15) & 1, pb16 = ((sp->attr >> 13) & 3) * 16, ch = sp->h / 8;
        VVSLayer *L = &s_sg[g][hp];
        int mypos = lpos[g][hp];
        for (int py = 0; py < sp->h; ++py) {
            int y = sp->y + py;
            if (y < 0 || y >= H) continue;
            int ty = (sp->attr & 0x1000) ? sp->h - 1 - py : py;
            for (int px = 0; px < sp->w; ++px) {
                int x = sp->x + px;
                if (x < 0 || x >= W || !s_rows.so[y][x]) continue;     /* not shown in the real frame */
                int tx = (sp->attr & 0x800) ? sp->w - 1 - px : px;
                uint32_t tile = ((uint32_t)(sp->attr & 0x7FF) + (uint32_t)((tx >> 3) * ch + (ty >> 3))) & 0x7FFu;
                uint8_t byte = v->vram[(tile * 32u + (uint32_t)(ty & 7) * 4u + (uint32_t)((tx & 7) >> 1)) & 0xFFFFu];
                int c = (tx & 1) ? byte & 15 : byte >> 4;
                if (!c) continue;
                int at = y * VV_W + x;
                L->px[at] = argb(pal, (unsigned)(pb16 + c));
                for (int g2 = 0; g2 < s_gn; ++g2) for (int h2 = 0; h2 < 2; ++h2)
                    if (lpos[g2][h2] > mypos) s_sg[g2][h2].px[at] = 0;     /* front sprite wins */
                if (x < L->x0) L->x0 = x;
                if (x + 1 > L->x1) L->x1 = x + 1;
                if (y < L->y0) L->y0 = y;
                if (y + 1 > L->y1) L->y1 = y + 1;
            }
        }
    }
    /* remember this frame's sprites for the next one */
    memcpy(s_pspr, spr, sizeof(VVSpr) * (size_t)n); s_pspr_n = n; s_pspr_ok = 1;
}

/* Layers with sprite groups at offset 0 vs the real picture: differing pixels. */
static unsigned long long check_groups(const VVFrame *f)
{
    unsigned long long d = 0;
    for (int y = 0; y < f->height; ++y) for (int x = 0; x < f->width; ++x) {
        int i = y * VV_W + x, l = (y + VM) * LW + x + VM;
        uint32_t c = s_B0[l];
        if (s_A0[i]) c = s_A0[i];
        for (int k = 0; k < s_gn; ++k) { uint32_t p = s_sg[s_gorder[k]][0].px[i]; if (p) c = p; }
        if (s_B2[l]) c = s_B2[l];
        if (s_A2[i]) c = s_A2[i];
        for (int k = 0; k < s_gn; ++k) { uint32_t p = s_sg[s_gorder[k]][1].px[i]; if (p) c = p; }
        d += ((c ^ f->real[y][x]) & 0xFFFFFFu) != 0;
    }
    return d;
}

/* ------------------------------------------------ dither blending (5.3c)
 * Fine 1-px checker / stripe patterns (town fences, shading) flip every pixel
 * between light and dark when they move, which reads as flashing (user, Nov 30:
 * "like the fence in Ninja Gaiden 1-1"). As in WotES, each ABAB colour run that
 * continues on a neighbouring row is shown as the A/B average, the way a TV's
 * blur showed it; still and moving pictures get the same flat shade. Applied to
 * the moving layers (map, sprites) after the exactness check. VAY_DITHER_BLEND=0 = off. */
static int s_dither = -1;
static unsigned long long s_dither_px, s_dither_frames;
static uint8_t s_dm[LH][LW];

static void alt_runs(const uint32_t *r, int W, uint8_t *m, int skip_clear)
{
    memset(m, 0, (size_t)W);
    for (int x = 0; x + 3 < W;) {
        if (r[x] != r[x + 1] && r[x] == r[x + 2] && r[x + 1] == r[x + 3] && (!skip_clear || (r[x] && r[x + 1]))) {
            int e = x + 3;
            while (e + 1 < W && r[e + 1] == r[e - 1]) e++;
            memset(m + x, 1, (size_t)(e - x + 1));
            x = e + 1;
        } else x++;
    }
}
static void blend_layer(uint32_t *px, int W, int H, int stride, int skip_clear)
{
    for (int y = 0; y < H; ++y) alt_runs(px + (size_t)y * stride, W, s_dm[y], skip_clear);
    for (int y = 0; y < H; ++y) {
        uint32_t *r = px + (size_t)y * stride;
        for (int x = 0; x + 3 < W;) {
            int m0 = s_dm[y][x] && ((y > 0 && s_dm[y - 1][x]) || (y + 1 < H && s_dm[y + 1][x]));
            if (m0 && r[x] != r[x + 1] && r[x] == r[x + 2] && r[x + 1] == r[x + 3]) {
                int e = x + 3;
                while (e + 1 < W && r[e + 1] == r[e - 1]) e++;
                uint32_t A = r[x], B = r[x + 1];
                uint32_t avg = (((A & 0xFEFEFEFEu) >> 1) + ((B & 0xFEFEFEFEu) >> 1) + (A & B & 0x01010101u)) | 0xFF000000u;
                for (int i = x; i <= e; ++i)
                    if (s_dm[y][i] && ((y > 0 && s_dm[y - 1][i]) || (y + 1 < H && s_dm[y + 1][i]))) { r[i] = avg; ++s_dither_px; }
                x = e + 1;
            } else ++x;
        }
    }
}
static void blend_layers(int W, int H)
{
    if (s_dither < 0) {
        const char *e = getenv("VAY_DITHER_BLEND");
        s_dither = !(e && *e == '0');
        fprintf(stderr, "[VAY-VIDEO] dither blending %s\n", s_dither ? "on" : "off (VAY_DITHER_BLEND=0)");
    }
    if (!s_dither) return;
    blend_layer(s_B0, W + 2 * VM, H + 2 * VM, LW, 0);
    blend_layer(s_B2, W + 2 * VM, H + 2 * VM, LW, 1);
    blend_layer(s_S0, W, H, VV_W, 1);
    blend_layer(s_S2, W, H, VV_W, 1);
    if (s_glide_ok)
        for (int g = 0; g < s_gn; ++g) for (int k = 0; k < 2; ++k) {
            VVSLayer *L = &s_sg[g][k];
            if (L->x1 > L->x0) blend_layer(&L->px[L->y0 * VV_W + L->x0], L->x1 - L->x0, L->y1 - L->y0, VV_W, 1);
        }
    ++s_dither_frames;
}

/* SOFTEN BUSY FLOORS (Dec 1, measured on the Magmal cave floor: 58% black with
 * single brown/olive dots). Moving 1-px high-contrast detail twinkles (eye not yet
 * following at the start of a walk) and crawls at non-whole scales. Each map pixel
 * is pulled toward the mean of its 4 neighbours: light 35%, strong 60% (simulated
 * shimmer 63% / 39% of the original). Always applied, also while standing, so
 * nothing switches when a walk starts. Plane B layers only: sprites, the side
 * panel (plane A/window) and battles/menus are untouched. VAY_SOFTEN=0/1/2. */
static int s_soften = -1;
static uint32_t s_soft_src[LH * LW];
static void soften_layer(uint32_t *px, int W, int H, int stride, int alpha_layer, unsigned a)
{
    for (int y = 0; y < H; ++y) memcpy(&s_soft_src[(size_t)y * LW], px + (size_t)y * stride, (size_t)W * sizeof *px);
    for (int y = 0; y < H; ++y) {
        const uint32_t *r = &s_soft_src[(size_t)y * LW];
        uint32_t *o = px + (size_t)y * stride;
        for (int x = 0; x < W; ++x) {
            uint32_t c = r[x];
            if (alpha_layer && !c) continue;            /* transparent stays transparent */
            uint32_t n4[4] = { x > 0 ? r[x - 1] : c, x + 1 < W ? r[x + 1] : c,
                               y > 0 ? r[x - LW] : c, y + 1 < H ? r[x + LW] : c };
            unsigned sr = 0, sg = 0, sb = 0;
            for (int k = 0; k < 4; ++k) {
                uint32_t n = (alpha_layer && !n4[k]) ? c : n4[k];   /* no bleed from empty pixels */
                sr += (n >> 16) & 255u; sg += (n >> 8) & 255u; sb += n & 255u;
            }
            unsigned cr = (c >> 16) & 255u, cg = (c >> 8) & 255u, cb = c & 255u;
            cr = (cr * (256u - a) + (sr / 4u) * a + 128u) >> 8;
            cg = (cg * (256u - a) + (sg / 4u) * a + 128u) >> 8;
            cb = (cb * (256u - a) + (sb / 4u) * a + 128u) >> 8;
            o[x] = 0xFF000000u | cr << 16 | cg << 8 | cb;
        }
    }
}
static void soften_layers(int W, int H)
{
    if (s_soften < 0) {
        const char *e = getenv("VAY_SOFTEN");
        s_soften = e && *e ? (*e - '0' < 0 ? 0 : *e - '0' > 2 ? 2 : *e - '0') : 1;
    }
    if (!s_soften) return;
    unsigned a = s_soften >= 2 ? 154u : 90u;            /* 0.60 / 0.35 of 256 */
    soften_layer(s_B0, W + 2 * VM, H + 2 * VM, LW, 0, a);
    soften_layer(s_B2, W + 2 * VM, H + 2 * VM, LW, 1, a);
}
void vay_video_set_soften(int level) { s_soften = level < 0 ? 0 : level > 2 ? 2 : level; }

/* Same softening for pictures shown WITHOUT layers (Dec 1: user saw soft -> sharp ->
 * soft at battle start/end: those effect frames and battles used the raw picture).
 * Background pixels only, judged from the final VDP state's composition; a
 * neighbour that is not background counts as the pixel itself (no bleeding of
 * sprites or text into the background). Field frames (320 px) and battles
 * (256 px + cell h-scroll); movies, title and menus stay as they are. */
static VVRows s_srows;
static void soft_picture(const VVFrame *f)
{
    s_soft_ok = 0;
    if (s_soften < 0) { const char *e = getenv("VAY_SOFTEN"); s_soften = e && *e ? (*e == '0' ? 0 : *e == '2' ? 2 : 1) : 1; }
    if (!s_soften || f->bad || f->height > VV_H || f->height > GVDP_MAX_HEIGHT || f->width > VV_W) return;
    const GVDP *v = &f->vdp;
    int W = f->width, H = f->height;
    if (!(W == 320 || (W == 256 && (v->reg[11] & 3u) == 2u))) return;
    if (!capture_rows(v, W, H, &s_srows)) return;
    unsigned a = s_soften >= 2 ? 154u : 90u;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            uint32_t c = f->real[y][x];
            if (s_srows.src[y][x] != 0) { s_soft[y][x] = c; continue; }
            int nx[4] = {x - 1, x + 1, x, x}, ny[4] = {y, y, y - 1, y + 1};
            unsigned sr = 0, sg = 0, sb = 0;
            for (int k = 0; k < 4; ++k) {
                uint32_t n = c;
                if (nx[k] >= 0 && nx[k] < W && ny[k] >= 0 && ny[k] < H && s_srows.src[ny[k]][nx[k]] == 0)
                    n = f->real[ny[k]][nx[k]];
                sr += (n >> 16) & 255u; sg += (n >> 8) & 255u; sb += n & 255u;
            }
            unsigned cr = (c >> 16) & 255u, cg = (c >> 8) & 255u, cb = c & 255u;
            cr = (cr * (256u - a) + (sr / 4u) * a + 128u) >> 8;
            cg = (cg * (256u - a) + (sg / 4u) * a + 128u) >> 8;
            cb = (cb * (256u - a) + (sb / 4u) * a + 128u) >> 8;
            s_soft[y][x] = 0xFF000000u | cr << 16 | cg << 8 | cb;
        }
    s_soft_ok = 1; s_soft_w = (unsigned)W; s_soft_h = (unsigned)H;
}
const uint32_t *vay_video_soft_picture(unsigned width, unsigned height)
{
    const VVOut *F = &s_out[s_bi ^ 1];                 /* the shown bank (after vay_video_publish) */
    return F->soft_ok && width == F->soft_w && height == F->soft_h ? &F->soft[0][0] : NULL;
}

/* GENTLE START + STEADY CAMERA (v0.3.0, ported from Lunar: Eternal Blue, Dec 5-6 2026;
 * the user tested it there on the 240 Hz monitor: "felt great", "almost resolves the flash").
 *
 * GENTLE START: the start-of-walk flash on busy floors (Magmal cave, the reason "Soften busy
 * floors" exists) comes from the eye needing ~0.1-0.2 s to start following; until then the
 * floor slides across the retina at full speed. When a walk starts from standing (camera still
 * >= 8 frames) the SHOWN camera speeds up evenly over GS_RAMP frames (0.11 .. 1.0 px at Vay's
 * 1 px walk) so the eye locks on while the floor is still slow. Everything in the world (map +
 * NPCs) moves together; the party (screen-anchored sprites) stays exactly where the game put it.
 *
 * STEADY CAMERA (Lunar v3 rules, unchanged): the shown camera V follows the real one at the
 * walk's own speed s (TRIANGLE-weighted mean of the last 32 frames of this walk, pauses
 * included) and keeps a buffer of L = 5 frames of s: v = s + 0.05*(lag - s - L). Never ahead of
 * the real camera, never backwards; a walk ends after 8 still frames; from the 2nd still frame
 * v <= half the remaining lag (eases out at a stop); lag clamp VLAG. Lunar's game pauses its
 * camera 1 frame every 8-50 (loading map rows) - the steady camera glides through that. VAY
 * MEASURED (worldmap/dash video CSVs, Dec 6): the camera moves EVERY frame of a walk (1 px, dash
 * 4 or calm 2), no pauses at all, so here the steady camera only provides the buffer gentle start
 * ramps into (no speed overshoot after the ramp, a soft stop). Gentle start needs it.
 *
 * Per axis, once per game frame (d = this frame's camera move in screen px): every picture
 * draws the map at the usual D*(1-p) offset PLUS g(p) = ge0 + gslope*p. A cut, a frame without
 * layers or a save-state load resets it (counts as "not standing": no gentle start mid-walk).
 * F1 > Easy on the Eyes: "Gentle start", "Steady camera"; VAY_GENTLE_START / VAY_STEADY_CAMERA. */
typedef struct { double lag; int hist[32], nh, zeros, still, ramp; double ge0, gslope; } VVSteady;
static VVSteady s_st[2];
static int s_steady = 1, s_gentle = 1;
#define GS_RAMP 9
/* Lag clamp: Lunar 12 px (2 px walks, buffer 10). Vay (simulated Dec 6, ~/scratch/steady_sim.py):
 * walk 1 px -> buffer 5 px; calm dash 2 px -> up to 14 px when a walk turns into a dash; dash
 * 4 px from standing -> 16 px from the ramp alone. With 12 the clamp cut into the ramp (1.8 ->
 * 3.6 px jump); 20 keeps the ramp even (0.44 .. 4.0). VM = 4 + 20. */
#define VLAG 20.0
void vay_video_set_steady(int on) { s_steady = on != 0; }
void vay_video_set_gentle(int on) { s_gentle = on != 0; }
static void steady_reset(void) { memset(s_st, 0, sizeof s_st); memset(BO->g, 0, sizeof BO->g); }
static int sgn_i(int x) { return (x > 0) - (x < 0); }
static void steady_axis(VVSteady *a, int d)
{
    double e_prev = a->lag, e = e_prev + d;               /* real - shown, after this frame's move */
    int any = 0;
    for (int i = 0; i < a->nh; ++i) any |= a->hist[i] != 0;
    int starting = d && !any && a->still >= 8 && s_gentle;  /* a walk from standing */
    a->still = d ? 0 : a->still + 1;
    a->zeros = d ? 0 : a->zeros + 1;
    if (d) for (int i = 0; i < a->nh; ++i) if (a->hist[i] && sgn_i(a->hist[i]) != sgn_i(d)) { a->nh = 0; break; }   /* turned round */
    if (a->zeros >= 8) { a->nh = 0; a->ramp = 0; }                                 /* the walk ended */
    if (d || a->nh) {
        if (a->nh == 32) { memmove(a->hist, a->hist + 1, 31 * sizeof(int)); a->nh = 31; }
        a->hist[a->nh++] = d;
    }
    if (starting) a->ramp = 1;
    any = 0;
    for (int i = 0; i < a->nh; ++i) any |= a->hist[i] != 0;
    double v;
    if (any) {
        double sw = 0.0, sum = 0.0;
        for (int i = 0; i < a->nh; ++i) { int w = i + 1 < a->nh - i ? i + 1 : a->nh - i; sw += w; sum += (double)w * a->hist[i]; }
        double sp = sum / sw, sg = sp > 0 ? 1.0 : -1.0, L = 5.0 * sp;   /* L has the walk's sign */
        v = sp + 0.05 * (e - sp - L);
        if (a->ramp) {                                     /* gentle start: speed cap ramps up */
            double cap = sp * a->ramp / GS_RAMP;
            if (sg * v > sg * cap) v = cap;
            a->ramp = a->ramp < GS_RAMP ? a->ramp + 1 : 0;
        }
        double sv = sg * v, hi = sg * e;
        if (sv > hi) sv = hi;
        if (sv < 0.0) sv = 0.0;
        v = sg * sv;
        if (a->zeros >= 2 && (v > 0 ? v : -v) > (e > 0 ? e : -e) * 0.5) v = e * 0.5;   /* ease out */
    } else v = (e < 0.6 && e > -0.6) ? e : e * 0.5;        /* standing: ease in */
    double lag = e - v;
    if (lag > VLAG) { v += lag - VLAG; lag = VLAG; }
    if (lag < -VLAG) { v += lag + VLAG; lag = -VLAG; }
    a->lag = lag;
    a->ge0 = e_prev; a->gslope = (double)d - v;            /* extra shift at phase p: ge0 + gslope*p */
}

/* Per frame: returns the extra CSV columns. */
static void layers_frame(const VVFrame *f, unsigned mask, char *cols, size_t n, unsigned long long frame)
{
    const GVDP *v = &f->vdp;
    int W = f->width, H = f->height, ok = 0, D = 0, Dy = 0, cut = 0;
    unsigned long long d0 = 0, cmp = 0, bad = 0;
    double t0 = now_ms(), ms = 0;
    s_lay_ok = 0;
    if (field_eligible(v, W, H) && !mask) {
        int Hn = cam_H(v), Vn = cam_V(v);
        if (s_prev_ok && s_prev_w == W && s_prev_h == H) {
            D = -wrap10(Hn - s_prev_H); Dy = wrap10(Vn - s_prev_V);   /* world moved by (D,Dy) screen px */
            if (D > VCUT || D < -VCUT || Dy > VCUT || Dy < -VCUT) { cut = 1; D = Dy = 0; }
        } else cut = 1;
        if (cut) hist_clear();
        else { s_px += D; s_py += Dy; }
        if (capture_rows(v, W, H, &s_rows)) {
            int have_prev = 0;
            if (D || Dy) {                                  /* scroll back to the previous camera */
                static GVDP p;
                p = *v;
                uint32_t a = hs_base(&p) + 2;
                wr16(&p, a, (uint16_t)((rd16(&p, a) & 0xFC00) | (s_prev_H & 0x3FF)));
                p.vsram[1] = (uint16_t)((p.vsram[1] & 0xFC00) | (s_prev_V & 0x3FF));
                have_prev = capture_rows(&p, W, H, &s_prow);
            }
            uint32_t pal[GVDP_OUTPUT_PALETTE_SIZE];
            for (unsigned i = 0; i < GVDP_OUTPUT_PALETTE_SIZE; ++i)
                pal[i] = i < 192 ? genesis_dac_cram_to_argb(v->cram[i % 64], (int)(i / 64)) : 0xff000000u;
            build_layers(f, pal, have_prev, !cut && s_prev_ok && (D || Dy), D, Dy);
            s_lay_D = D; s_lay_Dy = Dy;
            if (cut || !s_steady) steady_reset();
            else {
                steady_axis(&s_st[0], D); steady_axis(&s_st[1], Dy);
                s_g[0] = s_st[0].ge0; s_g[1] = s_st[0].gslope; s_g[2] = s_st[1].ge0; s_g[3] = s_st[1].gslope;
            }
            ms = now_ms() - t0;
            d0 = check_zero(f);
            ok = d0 == 0;
            s_lay_ok = ok; ++s_lay_serial; BO->serial = s_lay_serial; s_lay_w = W; s_lay_h = H;
            s_bb[0] = s_bb[1] = s_bb[2] = s_bb[3] = -1;
            if (ok && !cut && s_prev_ok && s_csv) check_prev(f, &cmp, &bad, frame);   /* check mode only */
            s_glide_ok = 0;
            if (s_glide < 0) {
                const char *e = getenv("VAY_SPRITE_GLIDE");
                s_glide = !(e && *e == '0');
                fprintf(stderr, "[VAY-VIDEO] sprite glide %s\n", s_glide ? "on" : "off (VAY_SPRITE_GLIDE=0)");
            }
            if (ok && s_glide) {
                if (cut) s_pspr_ok = 0;                     /* no motion across a cut */
                build_sprite_groups(f, pal, D, Dy);
                unsigned long long dg = check_groups(f);
                s_glide_ok = dg == 0;
                ++s_g_frames; s_g_fail += dg != 0;
            } else s_pspr_ok = 0;
            if (ok) hist_push(W, H); else hist_clear();
            if (ok) blend_layers(W, H);                     /* after the checks: exact layers first */
            if (ok) soften_layers(W, H);                    /* after the fine-pattern blending */
        }
        if (!ok) steady_reset();
        ++s_l_frames; s_l_ok += ok; s_l_check_fail += !ok; s_l_cuts += cut;
        if (ok && !cut && (D || Dy)) { ++s_l_moving; s_l_prev_px += cmp; s_l_prev_bad += bad; s_l_prev_exact += bad == 0; }
        s_l_ms_sum += ms; if (ms > s_l_ms_max) s_l_ms_max = ms;
        /* remember this frame for the next one's previous check */
        s_prev_ok = ok; s_prev_H = Hn; s_prev_V = Vn; s_prev_w = W; s_prev_h = H;
        if (ok) { memcpy(s_psrc, s_rows.src, sizeof s_psrc); memcpy(s_pb, s_rows.b, sizeof s_pb); memcpy(s_preal, f->real, sizeof s_preal); }
        snprintf(cols, n, ",1,%d,%d,%d,%d,%llu,%llu,%llu,%.3f,%d,%d,%d,%d,%.3f,%.3f,%.3f,%.3f", ok, cut, D, Dy, d0, cmp, bad, ms,
                 bad ? s_bb[0] : -1, bad ? s_bb[1] : -1, bad ? s_bb[2] : -1, bad ? s_bb[3] : -1,
                 D - s_g[1], Dy - s_g[3], s_st[0].lag, s_st[1].lag);
        return;
    }
    s_prev_ok = 0; s_pspr_ok = 0; s_glide_ok = 0; steady_reset(); hist_clear();
    snprintf(cols, n, ",0,0,0,0,0,0,0,0,0,-1,-1,-1,-1,0,0,0,0");
}

static uint64_t fnv(const void *data, size_t n, uint64_t h)
{
    const uint8_t *p = data;
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}
static uint64_t reg_hash(const GVDP *v)
{
    uint8_t r[GVDP_NUM_REGISTERS];
    memcpy(r, v->reg, sizeof r);
    /* Picture-neutral: 10 H-int counter, 15 auto-increment, 19-23 DMA. */
    if (GVDP_NUM_REGISTERS > 10) r[10] = 0;
    if (GVDP_NUM_REGISTERS > 15) r[15] = 0;
    for (int i = 19; i <= 23 && i < GVDP_NUM_REGISTERS; ++i) r[i] = 0;
    return fnv(r, sizeof r, 14695981039346656037ull);
}
static uint64_t hs_hash(const GVDP *v, int line)
{
    unsigned base = ((unsigned)v->reg[13] & 0x3Fu) << 10, idx;
    switch (v->reg[11] & 3u) {
    case 0: idx = 0; break;
    case 1: idx = (unsigned)line & 7u; break;
    case 2: idx = (unsigned)line & ~7u; break;
    default: idx = (unsigned)line; break;
    }
    uint8_t e[4];
    for (unsigned i = 0; i < 4; ++i) e[i] = v->vram[(base + idx * 4u + i) & 0xFFFFu];
    return fnv(e, 4, 14695981039346656037ull);
}

static void observer(void *user, const SegaCDMachine *m, unsigned line)
{
    (void)user;
    VVFrame *f = s_f;
    if (!f || line >= VV_H) return;
    const GVDP *v = &m->vdp;
    if (line == 0) { f->complete = 0; f->rows = 0; f->bad = 0; f->width = (int)m->width; }
    if ((int)m->width != f->width || f->width > VV_W || f->width <= 0) f->bad = 1;
    if (!f->bad) memcpy(f->real[line], m->pixels[line], (size_t)f->width * sizeof(uint32_t));
    f->h_reg[line]   = reg_hash(v);
    f->h_vsram[line] = fnv(v->vsram, sizeof v->vsram, 14695981039346656037ull);
    f->h_cram[line]  = fnv(v->cram, sizeof v->cram, 14695981039346656037ull);
    f->h_hs[line]    = hs_hash(v, (int)line);
    f->rows = (int)line + 1;
    int h = gvdp_screen_height(v);
    if ((int)line == h - 1) { f->vdp = *v; f->height = h; f->complete = 1; }
}

int vay_video_install(SegaCDMachine *m, int layers)
{
    const char *path = getenv("VAY_VIDEO_CHECK");
    int check = path && *path;
    s_layers_on = layers || check;
    if (!s_layers_on) return 1;
    s_f = (VVFrame *)calloc(1, sizeof *s_f);
    if (!s_f) return 0;
    if (!check) {
        fprintf(stderr, "[VAY-VIDEO] high refresh: field layers on\n");
        return segacd_machine_video_observer(m, observer, NULL);
    }
    s_csv = fopen(path, "w");
    if (!s_csv) return 0;
    fprintf(s_csv, "frame,width,height,hmode,changed_mask,first_changed_line,diff_rows,diff_px,"
                   "field,layers_ok,cut,cam_dx,cam_dy,zero_diff_px,prev_cmp_px,prev_bad_px,build_ms,bad_x0,bad_y0,bad_x1,bad_y1,"
                   "shown_dx,shown_dy,lag_x,lag_y\n");
    fprintf(stderr, "[VAY-VIDEO] self-check on -> %s (mask: 1 regs, 2 vsram, 4 cram, 8 hscroll)\n", path);
    return segacd_machine_video_observer(m, observer, NULL);
}

void vay_video_frame(const SegaCDMachine *m)
{
    VVFrame *f = s_f;
    if (!f) return;
    s_built = 1;
    if (!f->complete || f->bad || f->rows != f->height || f->height > VV_H) { ++s_skipped; f->complete = 0; s_lay_ok = 0; s_prev_ok = 0; s_pspr_ok = 0; s_glide_ok = 0; s_soft_ok = 0; return; }
    f->complete = 0;
    const GVDP *v = &f->vdp;
    /* 1. which parts of the state changed mid-frame (vs. the final state) */
    uint64_t fr = reg_hash(v), fv = fnv(v->vsram, sizeof v->vsram, 14695981039346656037ull),
             fc = fnv(v->cram, sizeof v->cram, 14695981039346656037ull);
    unsigned mask = 0; int first = -1;
    for (int y = 0; y < f->height; ++y) {
        unsigned b = (f->h_reg[y] != fr ? 1u : 0u) | (f->h_vsram[y] != fv ? 2u : 0u) |
                     (f->h_cram[y] != fc ? 4u : 0u) | (f->h_hs[y] != hs_hash(v, y) ? 8u : 0u);
        if (b && first < 0) first = y;
        mask |= b;
    }
    if (!s_csv && !s_layers_want) {                 /* high refresh switched off in the menu */
        s_lay_ok = 0; s_prev_ok = 0; s_pspr_ok = 0; s_glide_ok = 0; s_soft_ok = 0;
        steady_reset(); hist_clear();
        return;
    }
    if (!s_csv) {                                   /* production: layers only */
        char cols[256];
        layers_frame(f, mask, cols, sizeof cols, (unsigned long long)m->frames);
        soft_picture(f);                            /* for pictures shown without layers */
        return;
    }
    /* 2. re-render the final-state copy and compare with the real picture */
    uint32_t pal[GVDP_OUTPUT_PALETTE_SIZE];
    for (unsigned i = 0; i < GVDP_OUTPUT_PALETTE_SIZE; ++i)
        pal[i] = i < 192 ? genesis_dac_cram_to_argb(v->cram[i % 64], (int)(i / 64)) : 0xff000000u;
    s_work = *v;
    uint8_t idx[GVDP_MAX_WIDTH];
    unsigned diff_rows = 0; unsigned long long diff_px = 0;
    for (int y = 0; y < f->height; ++y) {
        int n = gvdp_render_scanline(&s_work, y, idx);
        unsigned d = 0;
        if (n != f->width) d = (unsigned)f->width;
        else for (int x = 0; x < n; ++x) d += pal[idx[x]] != f->real[y][x];
        diff_px += d; diff_rows += d != 0;
    }
    char cols[256];
    layers_frame(f, mask, cols, sizeof cols, (unsigned long long)m->frames);
    soft_picture(f);
    fprintf(s_csv, "%llu,%d,%d,%u,%u,%d,%u,%llu%s\n", (unsigned long long)m->frames, f->width, f->height,
            (unsigned)(v->reg[11] & 3u), mask, first, diff_rows, diff_px, cols);
    ++s_frames; s_exact += diff_px == 0; ++s_changed[mask & 15u]; s_raster_frames += mask != 0;
    if (f->width == 320) { ++s_w320; s_w320_exact += diff_px == 0; s_w320_raster += mask != 0; }
    else if (f->width == 256) { ++s_w256; s_w256_exact += diff_px == 0; }
}

void vay_video_close(void)
{
    if (!s_csv) {
        if (s_dither_frames)
            fprintf(stderr, "[VAY-VIDEO] dither blending: %llu px per layered frame (avg over %llu frames)\n",
                    s_dither_px / s_dither_frames, s_dither_frames);
        if (s_g_frames)
            fprintf(stderr, "[VAY-VIDEO] sprite glide: %llu frames, %llu fell back to still sprites, "
                    "%llu sprites moved on their own, %llu unmatched\n", s_g_frames, s_g_fail, s_g_moving_spr, s_g_unmatched);
        free(s_f); s_f = NULL; return;
    }
    fclose(s_csv); s_csv = NULL;
    fprintf(stderr, "[VAY-VIDEO] frames checked=%llu exact=%llu skipped=%llu mid-frame-change frames=%llu\n",
            s_frames, s_exact, s_skipped, s_raster_frames);
    fprintf(stderr, "[VAY-VIDEO] 320 px: %llu frames, %llu exact, %llu with mid-frame changes; 256 px: %llu frames, %llu exact\n",
            s_w320, s_w320_exact, s_w320_raster, s_w256, s_w256_exact);
    for (unsigned k = 1; k < 16; ++k)
        if (s_changed[k]) fprintf(stderr, "[VAY-VIDEO]   change mask %2u: %llu frames\n", k, s_changed[k]);
    fprintf(stderr, "[VAY-VIDEO] layers: field frames %llu, built+exact %llu, check failed %llu, cuts %llu, "
            "build avg %.2f ms max %.2f ms\n", s_l_frames, s_l_ok, s_l_check_fail, s_l_cuts,
            s_l_frames ? s_l_ms_sum / (double)s_l_frames : 0.0, s_l_ms_max);
    fprintf(stderr, "[VAY-VIDEO] camera-moving frames %llu: previous-camera check exact in %llu, "
            "%llu of %llu compared px differ; edge px without a source %llu, hidden px from the previous frame %llu\n",
            s_l_moving, s_l_prev_exact, s_l_prev_bad, s_l_prev_px, s_l_edge_missing, s_l_from_prev);
    free(s_f); s_f = NULL;
}


/* Main thread, after the worker is joined (or right after a main-thread build): the bank just
 * built becomes the shown one. */
void vay_video_publish(void)
{
    if (!s_built) { s_out[s_bi].lay_ok = 0; s_out[s_bi].soft_ok = 0; s_out[s_bi].glide_ok = 0; }   /* nothing new */
    s_bi ^= 1; s_built = 0;
}
#undef BO
#define BO (&s_out[s_bi ^ 1])                         /* from here on: the SHOWN bank */

/* ---------------------------------------------------- presenter API (5.3) */
static void put_layer(VayLayer *L, unsigned slot, const uint32_t *px, int w, int h, int stride,
                      double x, double y, int clip)
{
    L->pixels = px; L->width = w; L->height = h; L->stride = stride;
    L->slot = slot; L->version = BO->serial * 32u + slot;
    L->x = (float)x; L->y = (float)y;
    if (clip) { L->clip_x = s_clip[0]; L->clip_y = s_clip[1]; L->clip_w = s_clip[2]; L->clip_h = s_clip[3]; }
    else L->clip_x = L->clip_y = L->clip_w = L->clip_h = 0;
}

/* gx, gy = gentle-start / steady-camera shift of this picture (0 when off). Non-anchored sprites
 * move with the map (and, while shifted, are clipped to the map view like the map, so an NPC never
 * slides over the side panel); the party (anchored) gets no shift. */
static int put_sprites(VayLayer *out, int k, int pass, double q, double gx, double gy)
{
    int shifted = gx > 0.001 || gx < -0.001 || gy > 0.001 || gy < -0.001;
    if (!s_glide_ok) {                                   /* still layers */
        if (s_nonempty[pass ? 5 : 2])
            put_layer(&out[k++], 4u + (unsigned)pass, pass ? s_S2 : s_S0, s_lay_w, s_lay_h, VV_W, gx, gy, 0);
        return k;
    }
    for (int i = 0; i < s_gn; ++i) {
        int g = s_gorder[i];
        const VVSLayer *L = &s_sg[g][pass];
        if (L->x1 <= L->x0) continue;
        double ox = s_ganch[g] ? 0.0 : gx, oy = s_ganch[g] ? 0.0 : gy;
        put_layer(&out[k++], 4u + 2u * (unsigned)g + (unsigned)pass, &L->px[L->y0 * VV_W + L->x0],
                  L->x1 - L->x0, L->y1 - L->y0, VV_W, L->x0 + s_gdx[g] * q + ox, L->y0 + s_gdy[g] * q + oy,
                  shifted && !s_ganch[g]);
    }
    return k;
}

int vay_video_layers(double phase, VayLayer *out, int max, int width, int height)
{
    if (!s_layers_on || !s_lay_ok || max < VAY_LAYER_SLOTS || width != s_lay_w || height != s_lay_h) return 0;
    if (phase < 0.0) phase = 0.0;
    if (phase > 1.0) phase = 1.0;
    double q = 1.0 - phase;
    /* Map: frame N's map drawn D*(1-p) px off = the camera gliding from N-1 (p=0) to N (p=1). */
    /* v0.3.0: plus the gentle-start / steady-camera shift g(p) (map + NPCs; the side panel and
     * the party stay where the game put them). */
    double gx = s_g[0] + s_g[1] * phase, gy = s_g[2] + s_g[3] * phase;
    double mx = -VM + s_lay_D * q + gx, my = -VM + s_lay_Dy * q + gy;
    int W = s_lay_w + 2 * VM, H = s_lay_h + 2 * VM, k = 0;
    put_layer(&out[k++], 0, s_B0, W, H, LW, mx, my, 1);
    if (s_nonempty[1]) put_layer(&out[k++], 1, s_A0, s_lay_w, s_lay_h, VV_W, 0, 0, 0);
    k = put_sprites(out, k, 0, q, gx, gy);
    put_layer(&out[k++], 2, s_B2, W, H, LW, mx, my, 1);
    if (s_nonempty[4]) put_layer(&out[k++], 3, s_A2, s_lay_w, s_lay_h, VV_W, 0, 0, 0);
    k = put_sprites(out, k, 1, q, gx, gy);
    return k;
}

void vay_video_set_options(int layers, int dither, int glide)
{
    s_layers_want = layers != 0;
    s_dither = dither != 0;
    s_glide = glide != 0;
}

/* A save-state load (vay_state.c): no in-betweens, glide or previous-frame memory across it. */
void vay_video_cut(void)
{
    s_prev_ok = 0; s_pspr_ok = 0; memset(s_st, 0, sizeof s_st); hist_clear();
    for (int b = 0; b < 2; ++b) { s_out[b].lay_ok = 0; s_out[b].glide_ok = 0; s_out[b].soft_ok = 0; memset(s_out[b].g, 0, sizeof s_out[b].g); }
    if (s_f) { s_f->complete = 0; s_f->rows = 0; }
}
