/* Vay motion log (measurement only, Phase 4): one fixed-size record per emulated frame. */
#ifndef VAY_MOTION_H
#define VAY_MOTION_H
#include "machine.h"
int vay_motion_open(const char *path, int with_ram);   /* 1 = ok */
void vay_motion_frame(const SegaCDMachine *m);          /* call after each completed frame */
int vay_motion_close(void);
void vay_ramlog_frame(const SegaCDMachine *m);   /* VAY_RAMLOG=file (variables only) */
void vay_ramlog_close(void);                             /* 1 = ok */
#endif
