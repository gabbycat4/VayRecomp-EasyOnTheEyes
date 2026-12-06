/* vay_tv.c - "Screen: TV 60 Hz" for plasma / CRT televisions (Vay v0.3.0).
 *
 * Ported from Warriors of the Eternal Sun v1.1.0 (tv_mode.h), measured there on the
 * user's Samsung plasma (i5-4570, 1024x768, 60 Hz): 0 repeated pictures in 3.8 min.
 * A plasma or CRT flashes each picture briefly, so motion is already sharp, and its HDMI
 * input takes 60 pictures a second only. What matters is that EVERY refresh shows exactly
 * one NEW picture:
 *  a) VSync on, one picture per game frame: on map screens the GPU-layer picture at the
 *     game's own latest positions (phase 1.0), so fine-pattern smoothing, Soften busy floors
 *     and Gentle start stay on; elsewhere the game's own picture (softened like on a monitor).
 *  b) THE TV IS THE CLOCK ("VSync lock"): the present waits for the refresh, and nothing else
 *     waits for the game's own 59.92 Hz clock. Two clocks beat (a picture shown twice every
 *     few seconds). Never faster than 90% of a frame (a driver that ignores VSync). Guard: if
 *     pictures average > 105% of a frame over 2 s (a desktop compositor syncing a second time)
 *     the lock turns itself off for the session and says so. Only on a 58.5-61.5 Hz display.
 *     VAY_VSYNC_LOCK=0 disables it. The 0.13% between 59.92 and 60.00 is absorbed by the
 *     audio DRC servo (runner/audio.c, the same bridge the monitor mode uses).
 *  c) LATE HAND-OVER (WotES Step 43-44, the plasma stutter fix): drawing right after the
 *     refresh leaves the graphics card idle most of the frame; its power saving then lowers the
 *     clock and now and then misses a refresh (WotES: 38 held pictures in 2.3 min, 0 with the
 *     card forced to full speed, 0 with the late hand-over). So the picture is drawn at
 *     (refresh period - budget) after the previous refresh; budget = the slowest drawing of
 *     the last 2 s + a margin (3 ms, +2 ms after every held picture, slowly back down).
 *     Vay difference: the game frame runs on its own thread meanwhile, so only the drawing
 *     waits, the game never does. VAY_TV_LATE=0 = draw at once; VAY_TV_MARGIN_MS = margin.
 *  d) Whole-number scaling (TV) or the biggest picture (TV fill), nearest filter; all for the
 *     session only, nothing is saved. Mouse pointer hidden while the menu is closed.
 * Exit report "[tv] report: ..." (repeated pictures, intervals, drawing, late hand-over, audio
 * gaps); VAY_TV_LOG=file.csv = one row per picture.
 */
#include "vay_tv.h"
#include "audio.h"
#include "host_wait.h"

#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TV_LOG_CAP (60u * 60u * 90u)      /* 90 minutes of pictures */
#define TV_WORK_WIN 120                   /* 2 s of drawing times for the budget */
#define GUEST_PERIOD_S (896040.0 / 53693175.0)   /* 1 / 59.92 Hz */

typedef struct {
    uint32_t n, interval_us, draw_us, present_us, delay_us, join_us;
    uint8_t layered, locked;
} TvRow;

static struct {
    int type, lock_allowed, lock_reported, guard_fired;
    double display_hz;
    uint64_t freq, prev_end, draw_start;
    double guard_sum; int guard_n;
    uint64_t pictures, intervals, repeats, lock_pictures, layered_pictures;
    uint32_t hist[64];                     /* picture intervals, 0.5 ms bins */
    double draw_sum_ms, draw_max_ms, join_sum_ms, join_max_ms; uint64_t join_n, join_over;
    TvRow *log; uint32_t log_n; const char *log_path;
    int late; double margin_ms, margin_base_ms, period_est_ms;
    double work_win[TV_WORK_WIN]; unsigned work_i, work_n;
    double last_delay_ms, delay_sum_ms, last_join_ms; uint64_t delay_n, calm;
} s_tv;

const char *vay_tv_name(int type) { return type == 1 ? "TV 60 Hz" : type == 2 ? "TV 60 Hz, fill" : "Monitor"; }
int vay_tv_type(void) { return s_tv.type; }

int vay_tv_init(int setting)
{
    memset(&s_tv, 0, sizeof s_tv);
    int type = setting;
    const char *e = getenv("VAY_SCREEN");
    if (e && *e) {
        if (!strcmp(e, "tv")) type = 1;
        else if (!strcmp(e, "tvfill") || !strcmp(e, "tv-fill") || !strcmp(e, "fill")) type = 2;
        else if (!strcmp(e, "monitor") || !strcmp(e, "0")) type = 0;
        else fprintf(stderr, "[tv] VAY_SCREEN=%s not understood (monitor|tv|tvfill)\n", e);
    }
    if (type < 0 || type > 2) type = 0;
    s_tv.type = type;
    const char *lk = getenv("VAY_VSYNC_LOCK");
    s_tv.lock_allowed = !(lk && lk[0] == '0');
    s_tv.freq = SDL_GetPerformanceFrequency();
    const char *lt = getenv("VAY_TV_LATE");
    s_tv.late = !(lt && lt[0] == '0');
    const char *mg = getenv("VAY_TV_MARGIN_MS");
    s_tv.margin_base_ms = mg && *mg ? atof(mg) : 3.0;
    if (s_tv.margin_base_ms < 1.0) s_tv.margin_base_ms = 1.0;
    if (s_tv.margin_base_ms > 12.0) s_tv.margin_base_ms = 12.0;
    s_tv.margin_ms = s_tv.margin_base_ms;
    if (type) {
        const char *p = getenv("VAY_TV_LOG");
        if (p && *p) {
            s_tv.log = (TvRow *)calloc(TV_LOG_CAP, sizeof *s_tv.log);
            s_tv.log_path = s_tv.log ? p : NULL;
        }
        fprintf(stderr, "[tv] Screen: %s - ON (60 Hz, VSync on, the display is the clock, %s, sharp pixels)%s%s\n",
                vay_tv_name(type), type == 1 ? "whole-number scaling" : "fill (not whole-number)",
                s_tv.lock_allowed ? "" : " [VSync lock disabled by VAY_VSYNC_LOCK=0]",
                e && *e ? " [chosen by VAY_SCREEN, which wins over the menu]" : "");
        if (s_tv.lock_allowed)
            fprintf(stderr, "[tv] late hand-over %s (margin %.1f ms)\n",
                    s_tv.late ? "ON" : "OFF (VAY_TV_LATE=0)", s_tv.margin_base_ms);
    } else {
        fprintf(stderr, "[tv] Screen: Monitor (TV mode off)%s\n", e && *e ? " [VAY_SCREEN]" : "");
    }
    return type;
}

void vay_tv_display_rate(double hz)
{
    if (hz == s_tv.display_hz) return;
    if (s_tv.type) {
        if (hz > 58.5 && hz < 61.5) fprintf(stderr, "[tv] display reports %.0f Hz\n", hz);
        else fprintf(stderr, "[tv] display reports %.0f Hz (not ~60): one picture per frame, paced by the game "
                     "clock, no VSync lock. Set the PC output to 60 Hz for the TV.\n", hz);
    }
    s_tv.display_hz = hz;
}

int vay_tv_lock_active(void)
{
    return s_tv.type && s_tv.lock_allowed && s_tv.display_hz > 58.5 && s_tv.display_hz < 61.5;
}

void vay_tv_before_draw(int locked)
{
    uint64_t now = SDL_GetPerformanceCounter();
    const double f = (double)s_tv.freq;
    s_tv.last_delay_ms = 0.0;
    if (locked && s_tv.late && s_tv.prev_end && s_tv.work_n >= 30 && s_tv.period_est_ms > 0.0) {
        double wmax = 0.0;
        for (unsigned i = 0; i < s_tv.work_n; i++) if (s_tv.work_win[i] > wmax) wmax = s_tv.work_win[i];
        double target_ms = s_tv.period_est_ms - (wmax + s_tv.margin_ms);   /* after the last refresh */
        if (target_ms > s_tv.period_est_ms * 0.75) target_ms = s_tv.period_est_ms * 0.75;
        uint64_t at = s_tv.prev_end + (uint64_t)(target_ms * 0.001 * f);
        if (target_ms > 0.5 && at > now + (uint64_t)(0.0005 * f)) {
            s_tv.last_delay_ms = (double)(at - now) * 1000.0 / f;
            genesis_host_wait_until(at, s_tv.freq);
            now = SDL_GetPerformanceCounter();
            s_tv.delay_sum_ms += s_tv.last_delay_ms; s_tv.delay_n++;
        }
    }
    s_tv.draw_start = now;
}

uint64_t vay_tv_before_present(void) { return SDL_GetPerformanceCounter(); }

void vay_tv_note_join(double ms)
{
    s_tv.last_join_ms = ms;
    if (!s_tv.type || ms < 0.0 || ms > 1000.0) return;
    s_tv.join_sum_ms += ms; s_tv.join_n++;
    if (ms > s_tv.join_max_ms) s_tv.join_max_ms = ms;
    if (ms > 2.0) s_tv.join_over++;
}

void vay_tv_after_present(int locked, uint64_t before_present, int layered)
{
    if (!s_tv.type) return;
    uint64_t now = SDL_GetPerformanceCounter();
    const double f = (double)s_tv.freq, period_ms = GUEST_PERIOD_S * 1000.0;
    double interval_ms = s_tv.prev_end ? (double)(now - s_tv.prev_end) * 1000.0 / f : 0.0;
    double draw_ms = s_tv.draw_start && before_present > s_tv.draw_start
                     ? (double)(before_present - s_tv.draw_start) * 1000.0 / f : 0.0;
    double present_ms = (double)(now - before_present) * 1000.0 / f;
    if (locked && !s_tv.lock_reported) {
        fprintf(stderr, "[tv] VSync lock ON: frames follow the display (%.3f Hz)\n", s_tv.display_hz);
        s_tv.lock_reported = 1;
    }
    ++s_tv.pictures;
    if (layered) ++s_tv.layered_pictures;
    if (locked) ++s_tv.lock_pictures;
    if (interval_ms > 0.0 && interval_ms < 250.0) {
        ++s_tv.intervals;
        int bin = (int)(interval_ms * 2.0);
        if (bin > 63) bin = 63;
        ++s_tv.hist[bin];
        if (interval_ms > period_ms * 1.5) ++s_tv.repeats;
        s_tv.draw_sum_ms += draw_ms;
        if (draw_ms > s_tv.draw_max_ms) s_tv.draw_max_ms = draw_ms;
    }
    if (s_tv.log && s_tv.log_n < TV_LOG_CAP) {
        TvRow *r = &s_tv.log[s_tv.log_n++];
        r->n = s_tv.log_n; r->interval_us = (uint32_t)(interval_ms * 1000.0);
        r->draw_us = (uint32_t)(draw_ms * 1000.0); r->present_us = (uint32_t)(present_ms * 1000.0);
        r->delay_us = (uint32_t)(s_tv.last_delay_ms * 1000.0); r->join_us = (uint32_t)(s_tv.last_join_ms * 1000.0);
        r->layered = (uint8_t)(layered != 0); r->locked = (uint8_t)(locked != 0);
    }
    s_tv.last_join_ms = 0.0;
    if (!locked) { s_tv.guard_sum = 0.0; s_tv.guard_n = 0; s_tv.prev_end = now; return; }
    /* Guard: the lock must never slow the game down. */
    if (interval_ms > 0.0 && interval_ms < 1000.0) { s_tv.guard_sum += interval_ms; ++s_tv.guard_n; }
    if (s_tv.guard_n == 120) {
        if (s_tv.guard_sum > s_tv.guard_n * period_ms * 1.05) {
            fprintf(stderr, "[tv] VSync lock OFF for this session: the display took %.1f ms a picture "
                    "(%.1f expected) - a desktop compositor syncing too? (XFCE: Window Manager Tweaks -> "
                    "Compositor -> untick \"Enable display compositing\")\n",
                    s_tv.guard_sum / s_tv.guard_n, period_ms);
            s_tv.lock_allowed = 0; s_tv.guard_fired = 1;
        }
        s_tv.guard_sum = 0.0; s_tv.guard_n = 0;
    }
    /* Floor: never faster than 90% of a frame. */
    if (s_tv.prev_end) {
        uint64_t floor_at = s_tv.prev_end + (uint64_t)(GUEST_PERIOD_S * 0.9 * f);
        if (now < floor_at && floor_at - now < (uint64_t)(GUEST_PERIOD_S * f)) {
            genesis_host_wait_until(floor_at, s_tv.freq);
            now = SDL_GetPerformanceCounter();
        }
    }
    s_tv.prev_end = now;
    /* Late hand-over learning: the refresh period, held pictures (margin), drawing times. */
    if (interval_ms > period_ms * 0.9 && interval_ms < period_ms * 1.1)
        s_tv.period_est_ms = s_tv.period_est_ms > 0.0
            ? s_tv.period_est_ms + (interval_ms - s_tv.period_est_ms) * 0.02 : interval_ms;
    if (interval_ms > period_ms * 1.5) {
        s_tv.margin_ms += 2.0;
        if (s_tv.margin_ms > 10.0) s_tv.margin_ms = 10.0;
        s_tv.calm = 0;
    } else if (++s_tv.calm >= 600 && s_tv.margin_ms > s_tv.margin_base_ms) {
        s_tv.margin_ms -= 0.5;
        if (s_tv.margin_ms < s_tv.margin_base_ms) s_tv.margin_ms = s_tv.margin_base_ms;
        s_tv.calm = 0;
    }
    if (draw_ms > 0.0) {
        s_tv.work_win[s_tv.work_i] = draw_ms;
        s_tv.work_i = (s_tv.work_i + 1) % TV_WORK_WIN;
        if (s_tv.work_n < TV_WORK_WIN) s_tv.work_n++;
    }
}

void vay_tv_forget(void)
{
    s_tv.prev_end = 0; s_tv.draw_start = 0;
    s_tv.guard_sum = 0.0; s_tv.guard_n = 0;
}

static double hist_pct(double q)
{
    uint64_t want = (uint64_t)(q * (double)s_tv.intervals), acc = 0;
    for (int i = 0; i < 64; i++) { acc += s_tv.hist[i]; if (acc > want) return (i + 0.5) * 0.5; }
    return 32.0;
}

void vay_tv_report(void)
{
    static int done;
    if (!s_tv.type || done) return;
    done = 1;
    AudioStats as; memset(&as, 0, sizeof as); audio_get_stats(&as);
    AudioHostTiming at; memset(&at, 0, sizeof at); audio_get_host_timing(&at);
    fprintf(stderr, "[tv] report: screen=%s, pictures %llu (map layers %llu, VSync-locked %llu)%s\n",
            vay_tv_name(s_tv.type), (unsigned long long)s_tv.pictures,
            (unsigned long long)s_tv.layered_pictures, (unsigned long long)s_tv.lock_pictures,
            s_tv.guard_fired ? " - lock turned itself OFF (see above)" : "");
    if (s_tv.intervals) {
        fprintf(stderr, "[tv] report: picture intervals median %.2f ms, 1%% longest >= %.2f ms, "
                "repeated pictures (interval > 1.5 frames) %llu of %llu\n",
                hist_pct(0.5), hist_pct(0.99), (unsigned long long)s_tv.repeats, (unsigned long long)s_tv.intervals);
        fprintf(stderr, "[tv] report: drawing per picture avg %.2f ms, max %.2f ms\n",
                s_tv.draw_sum_ms / (double)s_tv.intervals, s_tv.draw_max_ms);
    }
    if (s_tv.join_n)
        fprintf(stderr, "[tv] report: waited for the game frame after the picture avg %.2f ms, max %.2f ms, "
                "> 2 ms %llu times (game thread too slow when this is high)\n",
                s_tv.join_sum_ms / (double)s_tv.join_n, s_tv.join_max_ms, (unsigned long long)s_tv.join_over);
    if (s_tv.late && s_tv.lock_pictures)
        fprintf(stderr, "[tv] report: late hand-over: drawing waited on average %.2f ms (%llu pictures), "
                "margin now %.1f ms, refresh period measured %.3f ms\n",
                s_tv.delay_n ? s_tv.delay_sum_ms / (double)s_tv.delay_n : 0.0,
                (unsigned long long)s_tv.delay_n, s_tv.margin_ms, s_tv.period_est_ms);
    fprintf(stderr, "[tv] report: audio gaps (underruns) %u, concealed audio events %llu\n",
            as.underrun_flushes, (unsigned long long)at.conceal_events);
    if (s_tv.log && s_tv.log_path) {
        FILE *f = fopen(s_tv.log_path, "w");
        if (f) {
            fputs("picture,interval_us,draw_us,present_us,delay_us,join_us,layered,locked\n", f);
            for (uint32_t i = 0; i < s_tv.log_n; i++) {
                const TvRow *r = &s_tv.log[i];
                fprintf(f, "%u,%u,%u,%u,%u,%u,%u,%u\n", r->n, r->interval_us, r->draw_us, r->present_us,
                        r->delay_us, r->join_us, r->layered, r->locked);
            }
            fclose(f);
            fprintf(stderr, "[tv] report: per-picture log written to %s (%u rows)\n", s_tv.log_path, s_tv.log_n);
        }
    }
    free(s_tv.log); s_tv.log = NULL;
}
