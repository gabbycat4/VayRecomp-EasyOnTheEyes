/* Vay save-state slots 1..9 (Step 3): files states/vay_state_N.bin in the folder
 * of the backup-RAM file (dev build: the runtime folder; AppImage: userdata/).
 * Save = capture at the safe point, then a worker thread writes a temporary
 * file and replaces the slot (segacd_atomic_file_store); "saved" is reported
 * only after the replace. Load = read, check header/version/CRC, restore at
 * the safe point; a foreign or damaged file changes nothing.
 * Main thread only; call save/load at the safe point (after finish_frame). */
#ifndef VAY_SLOTS_H
#define VAY_SLOTS_H
#include <stddef.h>
#include "machine.h"

enum { VAY_SLOTS = 9 };
typedef enum {
    VAY_SLOT_OK = 0,      /* loaded (load) */
    VAY_SLOT_SAVING,      /* captured; the write finishes later (vay_slots_poll) */
    VAY_SLOT_EMPTY,
    VAY_SLOT_FOREIGN,     /* made by another version */
    VAY_SLOT_DAMAGED,
    VAY_SLOT_BUSY,        /* not at a frame boundary */
    VAY_SLOT_FAILED       /* no memory, cannot create the folder, read/write error */
} VaySlotResult;

/* backup_path = the vay.brm path the game uses. Also starts the build
 * fingerprint in the background. Returns 0 if the path is unusable. */
int  vay_slots_init(const char *backup_path);
const char *vay_slots_dir(void);
int  vay_slots_exists(int slot);
VaySlotResult vay_slots_save(const SegaCDMachine *m, int slot);
VaySlotResult vay_slots_load(SegaCDMachine *m, int slot);
/* Short message for a result ("State 3 saved", "Slot 3 is empty", ...). */
void vay_slots_message(VaySlotResult r, int slot, int saving, char *out, size_t n);
/* Each frame (main thread): when a background write has finished, writes its
 * message to out and returns 1 (ok) or -1 (failed); 0 = nothing new. */
int  vay_slots_poll(char *out, size_t n);
/* Waits for a write in progress (call before exit). */
void vay_slots_shutdown(void);

/* Restart test (headless), two launches with the same scripted pads:
 *   VAY_STATE_RESTART_TEST=save:X:span:slot:recfile  save slot at frame X, record
 *       span frames into recfile, quit
 *   VAY_STATE_RESTART_TEST=load:slot:recfile  load the slot at the first frame,
 *       check that a capture right after the load equals the file, then replay
 *       and compare every frame with recfile.
 * init: 0 off, 1 on, -1 bad setting. frame: 0 keep running, 1 done/PASS, -1 FAIL. */
int  vay_slots_test_init(int headless);
int  vay_slots_test_frame(SegaCDMachine *m);
#endif
