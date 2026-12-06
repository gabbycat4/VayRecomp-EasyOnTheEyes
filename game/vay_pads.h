/* Vay controllers (v0.3.0, ported from Warriors of the Eternal Sun's gamepad.c).
 * - Every controller is opened; the one that last pressed a button or pushed its
 *   left stick is the one that plays ("last pressed plays", e.g. PS3 + PS4 pads).
 * - Every joystick is logged at start / when connected ("[VAY-PAD] ...").
 * - A PlayStation 3 pad (official or clone) that SDL has no mapping for gets one
 *   built from its button layout. gamecontrollerdb.txt beside the game or in the
 *   settings folder (userdata/) is loaded. VAY_PS3_HIDAPI=1 = SDL's own PS3 driver.
 * Main thread only. */
#ifndef VAY_PADS_H
#define VAY_PADS_H

#include <SDL2/SDL.h>

void vay_pads_pre_init(void);                         /* before SDL_Init */
void vay_pads_init(const char *settings_path);        /* after SDL_Init (window mode) */
void vay_pads_handle_event(const SDL_Event *event);   /* every event */
SDL_GameController *vay_pads_active(void);            /* the pad that plays, or NULL */
void vay_pads_shutdown(void);

#endif
