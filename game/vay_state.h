/* Vay save states (same build only). Snapshot of the whole native machine at a
 * frame boundary: both 68000s, Z80, VDP, Genesis bus, Sega CD devices (PRG/Word
 * RAM, gate array, CDC/CDD/disc position, PCM, timers), Main work RAM, FM + PSG.
 * Not included: backup RAM (decision 1: a load never rolls back in-game saves),
 * the BIOS (constant; never stored in a state), host pointers and caches.
 * Also the CD audio pipeline (deferred chip writes, the held lookahead frame,
 * the CD mixer; engine patch patches/segacdrecomp-savestate.patch).
 * Call capture/restore only between frames (game worker joined, no CPU busy),
 * after segacd_native_audio_finish_frame for that frame. */
#ifndef VAY_STATE_H
#define VAY_STATE_H
#include <stddef.h>
#include <stdint.h>
#include "machine.h"
#include "audio_native.h"

typedef enum {
    VAY_STATE_OK = 0,
    VAY_STATE_BUSY,        /* not at a frame boundary */
    VAY_STATE_NO_MEMORY,
    VAY_STATE_FOREIGN,     /* made by another version (decision 3) */
    VAY_STATE_DAMAGED,     /* wrong size / checksum */
    VAY_STATE_ERROR        /* chip save/load or build fingerprint failed */
} VayStateResult;

/* The pipeline whose state goes with the machine (NULL = none). */
void vay_state_set_audio(SegaCDNativeAudio *audio);
/* *blob = malloc'd state (free() it), *bytes = its size. */
VayStateResult vay_state_capture(const SegaCDMachine *m, uint8_t **blob, size_t *bytes);
/* Checks header, fingerprint and CRC first: on any error nothing changes.
 * Keeps the live backup RAM. Tells vay_video about the cut. */
VayStateResult vay_state_restore(SegaCDMachine *m, const uint8_t *blob, size_t bytes);
/* Frame number stored in a state (0 if the header is unusable). */
uint64_t vay_state_frame(const uint8_t *blob, size_t bytes);
const char *vay_state_message(VayStateResult r);

/* Start the build fingerprint (SHA-256 of the executable, ~0.2 s) on a
 * background thread so the first save/load does not wait for it. */
void vay_state_prepare(void);

/* Test helpers (vay_slots.c restart test): per-frame section hashes, and the
 * audio output tap (hash of each frame's finished sound). */
enum { VAY_STATE_TEST_SECTIONS = 17 };
void vay_state_test_record(const SegaCDMachine *m, uint64_t h[VAY_STATE_TEST_SECTIONS]);
const char *vay_state_test_section(unsigned i);
void vay_state_test_tap_install(void);
void vay_state_test_tap_reset(void);

/* Self-test (headless): VAY_STATE_SELFTEST="X:span[,X2:span2...]".
 * At frame X: capture; record span frames; restore; replay the same scripted
 * pads; compare every frame section by section; print PASS or the differences.
 * init: 0 = off, 1 = on, -1 = bad setting (message printed).
 * frame: call after each completed frame at the safe point; returns 0 = keep
 * running, 1 = all points done and passed, -1 = done with a failure. */
int vay_state_selftest_init(int headless, uint64_t frame_limit);
int vay_state_selftest_frame(SegaCDMachine *m);
#endif
