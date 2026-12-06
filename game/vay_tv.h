/* Vay "Screen: TV 60 Hz" mode for plasma / CRT televisions (v0.3.0).
 * Ported from Warriors of the Eternal Sun v1.1.0 (segagenesisrecomp/runner/tv_mode.h,
 * branch wotes), see vay_tv.c for the why. Presentation only: the game runs exactly as on
 * a monitor. Main thread only. */
#ifndef VAY_TV_H
#define VAY_TV_H

#include <stdint.h>

/* Session choice: the F1 setting (0 Monitor, 1 TV 60 Hz, 2 TV 60 Hz fill) unless
 * VAY_SCREEN=monitor|tv|tvfill says otherwise. Prints the "[tv] Screen: ..." line. */
int  vay_tv_init(int setting);
int  vay_tv_type(void);                   /* 0 monitor, 1 TV, 2 TV fill */
const char *vay_tv_name(int type);
/* The display's refresh rate (call before every picture; prints when it changes). */
void vay_tv_display_rate(double hz);
/* Is the display the clock for this picture? (TV mode, lock allowed, ~60 Hz display) */
int  vay_tv_lock_active(void);
/* Before drawing a locked picture: the late hand-over wait (see vay_tv.c). */
void vay_tv_before_draw(int locked);
/* Right before / right after SDL_RenderPresent. layered = map picture from layers. */
uint64_t vay_tv_before_present(void);
void vay_tv_after_present(int locked, uint64_t before_present, int layered);
/* A picture not shown by the TV path (menu open, paused): forget the interval. */
void vay_tv_forget(void);
/* Host: how long the main thread waited for the game frame after the present (ms). */
void vay_tv_note_join(double ms);
void vay_tv_report(void);

#endif
