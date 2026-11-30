/* vay_mods.c: Vay gameplay mods, applied between frames (Easy on the Eyes).
 *
 * CALMER DASH (VAY_CALM_DASH=0 = the original dash). Measured Nov 30 (notes.txt
 * "CALMER DASH"): every map step is 16 px. MAINPRG's step start ($FF37C2.. per
 * direction) tests the dash flag $EE7A and jumps to $FF391A for a dash:
 *     move.w #4,$EA12.w ; move.l #$4000,$F306.w ; move.l #$40000,$F30A.w ; rts
 * = 4 frames x 4 px. The mod writes 8 frames x 2 px into those immediates in RAM
 * (the program is resident at $FF0200), so the game itself starts an even 2 px
 * dash step and stays on the 16 px grid; encounters, animation and collision
 * are the game's own. The engine checks the current code bytes of RAM code, and
 * tools/vay_generate.py adds the native code for the patched instructions
 * (image vay_mainprg_calmdash). The bytes are only written when the routine
 * holds exactly the original (or patched) bytes; Normal restores the original.
 * Main RAM is not part of any save, so saves are untouched.
 *
 * RANDOM ENCOUNTERS (Normal / Half / Quarter / Eighth). Measured Nov 30 (notes.txt
 * "RANDOM ENCOUNTERS"): $FF93F8 counts the steps to the next battle (subq.w #1 per
 * step at $FF93F4; battle at 0). After a battle MAINPRG refills it at $FF931A..:
 * tst.w $FF93F8; bne; move.w d0,d1; add.w d0,d0; bsr random; add.w d1,d0;
 * $FF932C move.w d0,$00FF93F8 (33C0 00FF 93F8). As in the published "Vay: Battle
 * rate reduction" hack (insane, 2022), the mod writes lsl.w #n,d0 + move.w d0,$93F8.w
 * (E?48 31C0, same 6 bytes) -> the refill is x2/x4/x8. When the setting changes, the
 * running countdown is scaled by the same ratio so it applies from the next step.
 * Native code for the patched instructions: tools/vay_generate.py encounter_images(). */
#include "vay_mods.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern uint8_t g_ram[0x10000];            /* Main 68000 work RAM $FF0000-$FFFFFF */

#define CALM_DASH_AT 0x391Au              /* $FF391A */
static const uint8_t dash_orig[24] = {0x31,0xFC,0x00,0x04,0xEA,0x12, 0x21,0xFC,0x00,0x00,0x40,0x00,0xF3,0x06,
                                      0x21,0xFC,0x00,0x04,0x00,0x00,0xF3,0x0A, 0x4E,0x75};
static const uint8_t dash_calm[24] = {0x31,0xFC,0x00,0x08,0xEA,0x12, 0x21,0xFC,0x00,0x00,0x20,0x00,0xF3,0x06,
                                      0x21,0xFC,0x00,0x02,0x00,0x00,0xF3,0x0A, 0x4E,0x75};
static int calm_dash = 1;
#define ENC_AT 0x932Cu                    /* $FF932C */
#define ENC_COUNTER 0x93F8u               /* $FF93F8 */
static int encounters = 0, enc_applied = -1;   /* 0 Normal, 1 Half, 2 Quarter, 3 Eighth */
static unsigned long long enc_writes;
static unsigned long long dash_writes, dash_restores;

void vay_mods_init(void)
{
    const char *e = getenv("VAY_CALM_DASH");      /* environment wins (tests); else the menu setting */
    if (e && *e) calm_dash = *e != '0';
    fprintf(stderr, "[VAY-MODS] calmer dash %s\n", calm_dash ? "on (2 px per frame, 8 frames per step)" : "off (original 4 px)");
    const char *n = getenv("VAY_ENCOUNTERS");      /* 0 Normal, 1 Half, 2 Quarter, 3 Eighth */
    if (n && *n) vay_mods_set_encounters(atoi(n));
    static const char *const names[4] = {"Normal", "Half", "Quarter", "Eighth"};
    fprintf(stderr, "[VAY-MODS] random encounters: %s\n", names[encounters]);
}

void vay_mods_set_calm_dash(int on) { calm_dash = on != 0; }
void vay_mods_set_encounters(int level) { encounters = level < 0 ? 0 : level > 3 ? 3 : level; }

/* Which variant the refill code holds now: 0..3, or -1 = not MAINPRG's refill (not loaded yet). */
static int enc_current(const uint8_t *at)
{
    static const uint8_t orig[6] = {0x33, 0xC0, 0x00, 0xFF, 0x93, 0xF8};
    if (!memcmp(at, orig, 6)) return 0;
    if (at[1] == 0x48 && at[2] == 0x31 && at[3] == 0xC0 && at[4] == 0x93 && at[5] == 0xF8)
        for (int k = 1; k <= 3; ++k) if (at[0] == (uint8_t)(0xE1 | (k << 1))) return k;
    return -1;
}

static void enc_frame(void)
{
    uint8_t *at = &g_ram[ENC_AT];
    int cur = enc_current(at);
    if (cur < 0 || cur == encounters) return;
    if (encounters == 0) { static const uint8_t orig[4] = {0x33, 0xC0, 0x00, 0xFF}; memcpy(at, orig, 4); }
    else { at[0] = (uint8_t)(0xE1 | (encounters << 1)); at[1] = 0x48; at[2] = 0x31; at[3] = 0xC0; }
    /* running countdown: same ratio, so the change applies from the next step */
    unsigned c = (unsigned)g_ram[ENC_COUNTER] << 8 | g_ram[ENC_COUNTER + 1];
    c = encounters > cur ? c << (encounters - cur) : c >> (cur - encounters);
    if (c > 0x7FFF) c = 0x7FFF;
    if (c == 0 && (g_ram[ENC_COUNTER] | g_ram[ENC_COUNTER + 1])) c = 1;
    g_ram[ENC_COUNTER] = (uint8_t)(c >> 8); g_ram[ENC_COUNTER + 1] = (uint8_t)c;
    ++enc_writes; enc_applied = encounters;
}

void vay_mods_frame(void)
{
    enc_frame();
    uint8_t *at = &g_ram[CALM_DASH_AT];
    if (calm_dash) {
        if (!memcmp(at, dash_orig, sizeof dash_orig)) { memcpy(at, dash_calm, sizeof dash_calm); ++dash_writes; }
    } else if (!memcmp(at, dash_calm, sizeof dash_calm)) { memcpy(at, dash_orig, sizeof dash_orig); ++dash_restores; }
}

void vay_mods_report(void)
{
    fprintf(stderr, "[VAY-MODS] random encounters setting %d: refill code switched %llu times (last %d)\n",
            encounters, enc_writes, enc_applied);
    fprintf(stderr, "[VAY-MODS] calmer dash %s: routine written %llu times, restored %llu times\n",
            calm_dash ? "on" : "off", dash_writes, dash_restores);
}
