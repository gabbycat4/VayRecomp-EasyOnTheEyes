/* Vay gameplay mods (Easy on the Eyes). Applied between frames, never inside one. */
#ifndef VAY_MODS_H
#define VAY_MODS_H
void vay_mods_init(void);     /* reads the switches (environment for now; Mods page later) */
void vay_mods_set_calm_dash(int on);   /* menu switch (main thread) */
void vay_mods_set_encounters(int level);   /* 0 Normal, 1 Half, 2 Quarter, 3 Eighth */
void vay_mods_frame(void);    /* call between frames, while no CPU runs */
void vay_mods_report(void);   /* one summary line at exit */
#endif
