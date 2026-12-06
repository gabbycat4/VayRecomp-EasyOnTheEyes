/* Vay controllers: see vay_pads.h. Ported from WotES segagenesisrecomp/runner/gamepad.c
 * (branch wotes, Dec 5 2026), where the official PS3 pad worked out of the box over USB
 * and Bluetooth; the real problem there was a PS4 pad taking Player 1 -> last pressed plays. */
#include "vay_pads.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VAY_PADS_MAX 8
static SDL_GameController *s_pad[VAY_PADS_MAX];
static SDL_JoystickID s_jid[VAY_PADS_MAX] = {-1, -1, -1, -1, -1, -1, -1, -1};
static SDL_JoystickID s_active = -1;     /* instance id of the pad that plays */

static int name_has(const char *name, const char *needle)
{
    if (!name || !needle) return 0;
    size_t n = strlen(needle);
    for (const char *p = name; *p; p++) {
        size_t i = 0;
        while (i < n && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == n) return 1;
    }
    return 0;
}

static int looks_like_ps3(const char *name)
{
    if (!name || name_has(name, "motion sensors")) return 0;   /* hid-sony's accelerometer device */
    return name_has(name, "playstation(r)3") || name_has(name, "playstation 3") ||
           name_has(name, "ps3") || name_has(name, "sixaxis") || name_has(name, "dualshock 3") ||
           name_has(name, "dualshock3") || name_has(name, "shanwan") || name_has(name, "gasia");
}

static void describe_joystick(int index, const char *why)
{
    char guid[64];
    SDL_JoystickGetGUIDString(SDL_JoystickGetDeviceGUID(index), guid, (int)sizeof guid);
    const char *name = SDL_JoystickNameForIndex(index);
    int gc = SDL_IsGameController(index);
    fprintf(stderr, "[VAY-PAD] %s joystick %d: \"%s\" guid=%s %s\n", why, index,
            name ? name : "?", guid, gc ? "-> game controller" : "-> no controller mapping");
    if (gc) {
        char *m = SDL_GameControllerMappingForDeviceIndex(index);
        if (m) { fprintf(stderr, "[VAY-PAD]   mapping: %.240s\n", m); SDL_free(m); }
    }
}

/* A PS3 pad without an SDL mapping: build one from its layout. 1 = mapping added. */
static int ps3_fallback_mapping(int index)
{
    if (SDL_IsGameController(index)) return 0;
    const char *name = SDL_JoystickNameForIndex(index);
    if (!looks_like_ps3(name)) return 0;
    SDL_Joystick *j = SDL_JoystickOpen(index);
    if (!j) return 0;
    int nb = SDL_JoystickNumButtons(j), na = SDL_JoystickNumAxes(j), nh = SDL_JoystickNumHats(j);
    SDL_JoystickClose(j);
    char guid[64];
    SDL_JoystickGetGUIDString(SDL_JoystickGetDeviceGUID(index), guid, (int)sizeof guid);
    char map[640];
    const char *layout;
    if (nb >= 17 && nh == 0) {
        /* Linux hid-sony (kernel 4.x+, official pads and most clones): Cross, Circle,
         * Triangle, Square, L1, R1, L2, R2, Select, Start, PS, L3, R3, d-pad u/d/l/r. */
        layout = "kernel";
        snprintf(map, sizeof map,
                 "%s,PS3 Controller,a:b0,b:b1,y:b2,x:b3,leftshoulder:b4,rightshoulder:b5,%s,"
                 "back:b8,start:b9,guide:b10,leftstick:b11,rightstick:b12,"
                 "dpup:b13,dpdown:b14,dpleft:b15,dpright:b16,leftx:a0,lefty:a1,rightx:a3,righty:a4,",
                 guid, na >= 6 ? "lefttrigger:a2,righttrigger:a5" : "lefttrigger:b6,righttrigger:b7");
    } else if (nb == 19 && nh == 0) {
        /* Older kernels: Select, L3, R3, Start, d-pad (4), L2, R2, L1, R1,
         * Triangle, Circle, Cross, Square, PS. */
        layout = "old kernel";
        snprintf(map, sizeof map,
                 "%s,PS3 Controller,a:b14,b:b13,x:b15,y:b12,back:b0,start:b3,guide:b16,"
                 "leftstick:b1,rightstick:b2,dpup:b4,dpright:b5,dpdown:b6,dpleft:b7,"
                 "lefttrigger:b8,righttrigger:b9,leftshoulder:b10,rightshoulder:b11,"
                 "leftx:a0,lefty:a1,rightx:a2,righty:a3,", guid);
    } else if (nh >= 1 && nb >= 10) {
        /* PC-mode clones (hat d-pad): Triangle, Circle, Cross, Square, L1, R1,
         * L2, R2, Select, Start, L3, R3, PS. */
        layout = "PC-mode clone";
        snprintf(map, sizeof map,
                 "%s,PS3 Controller,a:b2,b:b1,x:b3,y:b0,leftshoulder:b4,rightshoulder:b5,"
                 "lefttrigger:b6,righttrigger:b7,back:b8,start:b9,%s%s"
                 "dpup:h0.1,dpright:h0.2,dpdown:h0.4,dpleft:h0.8,leftx:a0,lefty:a1,%s",
                 guid, nb >= 12 ? "leftstick:b10,rightstick:b11," : "", nb >= 13 ? "guide:b12," : "",
                 na >= 4 ? "rightx:a2,righty:a3," : "");
    } else {
        fprintf(stderr, "[VAY-PAD] \"%s\" looks like a PS3 pad but has an unknown layout "
                "(%d buttons, %d axes, %d hats); add a line to gamecontrollerdb.txt in userdata/\n",
                name, nb, na, nh);
        return 0;
    }
    if (SDL_GameControllerAddMapping(map) < 0) {
        fprintf(stderr, "[VAY-PAD] PS3 mapping refused: %s\n", SDL_GetError());
        return 0;
    }
    fprintf(stderr, "[VAY-PAD] \"%s\": PS3 layout (%s; %d buttons, %d axes, %d hats) mapped\n",
            name, layout, nb, na, nh);
    return SDL_IsGameController(index);
}

static int load_mappings(const char *dir)
{
    if (!dir || !*dir) return 0;
    char path[4096];
    size_t n = strlen(dir);
    snprintf(path, sizeof path, "%s%sgamecontrollerdb.txt", dir, n && dir[n - 1] == '/' ? "" : "/");
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fclose(f);
    int k = SDL_GameControllerAddMappingsFromFile(path);
    if (k < 0) fprintf(stderr, "[VAY-PAD] %s: %s\n", path, SDL_GetError());
    else fprintf(stderr, "[VAY-PAD] %d controller mapping(s) from %s\n", k, path);
    return k;
}

static const char *pad_name(SDL_JoystickID jid)
{
    for (int i = 0; i < VAY_PADS_MAX; i++)
        if (s_pad[i] && s_jid[i] == jid) { const char *n = SDL_GameControllerName(s_pad[i]); return n ? n : "?"; }
    return "?";
}

static void set_active(SDL_JoystickID jid, const char *why)
{
    if (jid == s_active) return;
    int open = 0;
    for (int i = 0; i < VAY_PADS_MAX; i++) open |= s_pad[i] && s_jid[i] == jid;
    if (!open) return;
    s_active = jid;
    fprintf(stderr, "[VAY-PAD] playing: %s (%s)\n", pad_name(jid), why);
}

static void open_index(int index)
{
    if (!SDL_IsGameController(index)) return;
    SDL_JoystickID jid = SDL_JoystickGetDeviceInstanceID(index);
    for (int i = 0; i < VAY_PADS_MAX; i++) if (s_pad[i] && s_jid[i] == jid) return;   /* already open */
    int slot = -1;
    for (int i = 0; i < VAY_PADS_MAX; i++) if (!s_pad[i]) { slot = i; break; }
    if (slot < 0) return;
    SDL_GameController *c = SDL_GameControllerOpen(index);
    if (!c) { fprintf(stderr, "[VAY-PAD] cannot open %d: %s\n", index, SDL_GetError()); return; }
    jid = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(c));
    for (int i = 0; i < VAY_PADS_MAX; i++) if (s_pad[i] && s_jid[i] == jid) { SDL_GameControllerClose(c); return; }
    s_pad[slot] = c; s_jid[slot] = jid;
    fprintf(stderr, "[VAY-PAD] opened: %s\n", SDL_GameControllerName(c) ? SDL_GameControllerName(c) : "?");
    if (s_active < 0) set_active(jid, "first controller");
}

static void close_jid(SDL_JoystickID jid)
{
    for (int i = 0; i < VAY_PADS_MAX; i++) {
        if (!s_pad[i] || s_jid[i] != jid) continue;
        fprintf(stderr, "[VAY-PAD] removed: %s\n", pad_name(jid));
        SDL_GameControllerClose(s_pad[i]);
        s_pad[i] = NULL; s_jid[i] = -1;
    }
    if (s_active == jid) {                  /* hand over to any pad still connected */
        s_active = -1;
        for (int i = 0; i < VAY_PADS_MAX; i++) if (s_pad[i]) { set_active(s_jid[i], "the other one was removed"); break; }
    }
}

void vay_pads_pre_init(void)
{
    const char *e = getenv("VAY_PS3_HIDAPI");
    if (e && *e == '1') {
        SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS3, "1");
        fprintf(stderr, "[VAY-PAD] VAY_PS3_HIDAPI=1: SDL drives PS3 pads directly (hidraw)\n");
    }
}

void vay_pads_init(const char *settings_path)
{
    char *base = SDL_GetBasePath();
    if (base) { load_mappings(base); SDL_free(base); }
    if (settings_path && *settings_path) {          /* userdata/ (writable, beside the AppImage) */
        char dir[4096];
        snprintf(dir, sizeof dir, "%s", settings_path);
        char *slash = strrchr(dir, '/');
        if (slash) { slash[1] = 0; load_mappings(dir); }
    }
    int n = SDL_NumJoysticks();
    fprintf(stderr, "[VAY-PAD] %d joystick(s) at start%s\n", n < 0 ? 0 : n,
            n > 0 ? "" : " (PS3: plug in the USB cable, or pair it over Bluetooth first)");
    for (int i = 0; i < n; i++) {
        describe_joystick(i, "found");
        (void)ps3_fallback_mapping(i);
        open_index(i);
    }
}

void vay_pads_handle_event(const SDL_Event *ev)
{
    if (!ev) return;
    switch (ev->type) {
    case SDL_JOYDEVICEADDED:          /* device index; a known controller also gets CONTROLLERDEVICEADDED */
        describe_joystick(ev->jdevice.which, "connected");
        if (ps3_fallback_mapping(ev->jdevice.which)) open_index(ev->jdevice.which);
        break;
    case SDL_CONTROLLERDEVICEADDED:   /* device index */
        open_index(ev->cdevice.which);
        break;
    case SDL_CONTROLLERDEVICEREMOVED: /* instance id */
        close_jid((SDL_JoystickID)ev->cdevice.which);
        break;
    case SDL_CONTROLLERBUTTONDOWN:
        set_active((SDL_JoystickID)ev->cbutton.which, "pressed a button");
        break;
    case SDL_CONTROLLERAXISMOTION:
        if ((ev->caxis.axis == SDL_CONTROLLER_AXIS_LEFTX || ev->caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) &&
            (ev->caxis.value > 20000 || ev->caxis.value < -20000))
            set_active((SDL_JoystickID)ev->caxis.which, "moved the stick");
        break;
    default:
        break;
    }
}

SDL_GameController *vay_pads_active(void)
{
    for (int i = 0; i < VAY_PADS_MAX; i++) if (s_pad[i] && s_jid[i] == s_active) return s_pad[i];
    return NULL;
}

void vay_pads_shutdown(void)
{
    for (int i = 0; i < VAY_PADS_MAX; i++) {
        if (s_pad[i]) SDL_GameControllerClose(s_pad[i]);
        s_pad[i] = NULL; s_jid[i] = -1;
    }
    s_active = -1;
}
