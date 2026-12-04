/* (relink) Native mouse look (the Insert menu's "Mouse camera", off by default; HOS_MOUSE_NATIVE=1 or 0 overrides it):
   the captured mouse turns the player camera's own yaw and pitch, in degrees, with no dead zone, no response curve, no
   smoothing and no top speed, in place of the mouse as the right stick (nn_hid.c's mouse_stick).

   Where the angles are: the player camera's update, f_80644c80 (a virtual method, the camera in x0), calls
   hos_mouse_camera first (nx2/oot_patches.py, patch_mouse_camera), on the game's thread, once a frame while that camera
   runs. The camera holds its pitch limits at +0x178 ({-85, 89} in the field), its pitch at +0x18c and its yaw at +0x1a4.
   The game turns them by the right stick in f_80649c10 (yaw, wrapped at 180) and f_8064b770 (pitch, within the limits),
   which f_80644c80 calls only while the stick is out of its dead zone (found with hardware write watchpoints on the two
   angles in Kokiri Forest). Yaw falls as the view turns right and pitch rises as it tilts down. (An earlier way looked
   for the limits in the heap from a thread of its own, about a second after every scene change, and wrote the angles
   from the controller reads; the camera's own update replaces it, and with it the guesses at whether the game took them.)

   The camera's state at +0x204 is 3 while it follows Link by itself, and then it eases the pitch back to its rest over a
   couple of seconds; the right stick makes it 4 (the player's), where a pitch stays where it was put. Written there from
   here the game puts the state back the next frame, and the angles with it: the stick's own way starts the player's
   state (the pulse, below).

   The motion is added before the camera reads its input, so the game's own collision, lock-on and scripted cameras still
   follow. While the hook has run in the last 150 ms in state 3 or 4 the mouse's motion is the camera's (hos_mouse_native
   gives 1: the right stick is left alone but for the nudge below); otherwise (the pause menu, cutscenes with another
   camera, aiming in first person, a build the patch did not find its place in) it is the right stick as before.

   The sensitivity is the mouse's (the menu's Mouse sensitivity, - and =): 0.1 degrees a count at 1. HOS_MOUSE_INVERT_Y=1
   or the menu's Invert mouse vertical flips up and down. */
#include "hos.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

int hos_mouse_take(int32_t *dx, int32_t *dy);                                   /* display.c */
void hos_mouse_give_back(int32_t dx, int32_t dy);                               /* display.c */
int rx_option(int id, int otherwise);
extern double hos_mouse_sens;

enum { LIMITS_AT = 0x178, PITCH_AT = 0x18c, YAW_AT = 0x1a4, STATE_AT = 0x204, PAGE = 4096 };
#define LIVE_NS 150000000LL   /* (the hook ran this recently: the camera takes the mouse) */
#define DEG_PER_COUNT 0.1

static volatile LONG64 last_hook_ns;   /* (native look: the camera ran in state 3 or 4 then; 0 once it left them) */
static volatile LONG64 last_camera;
static long long applied, cameras_seen;
/* the player camera the hook was last handed, whatever the mouse mode (the stick's pulse and the probe read it): its
   address, its state, when, and when it was last seen in the player's state (4) */
static volatile LONG64 seen_camera, seen_ns, manual_ns;
static volatile LONG seen_state;
static volatile LONG busy;   /* (the pulse's and the probe's state: one thread at a time) */

static float getf(uint64_t a) { float f; memcpy(&f, GP(a), 4); return f; }
static void putf(uint64_t a, float f) { memcpy(GP(a), &f, 4); }

/* the menu's Mouse camera (option 6), or HOS_MOUSE_NATIVE */
static int native_on(void) {
    static const char *env;
    static int looked;
    if (!looked) looked = 1, env = getenv("HOS_MOUSE_NATIVE");
    return env ? atoi(env) != 0 : rx_option(6, 0);
}

static int invert_y(void) {
    static int env = -1;
    if (env < 0) env = getenv("HOS_MOUSE_INVERT_Y") != NULL;
    return env || rx_option(8, 0);   /* (the menu's Invert mouse vertical) */
}

/* a camera's angles as the game keeps them: limits in order within +-90, angles finite */
static int looks_like_camera(uint64_t cam) {
    const float lo = getf(cam + LIMITS_AT), hi = getf(cam + LIMITS_AT + 4), p = getf(cam + PITCH_AT), y = getf(cam + YAW_AT);
    return isfinite(lo) && isfinite(hi) && lo < hi && lo >= -90.0f && hi <= 90.0f && isfinite(p) && isfinite(y) &&
           fabsf(y) <= 360.0f;
}

/* The Controls row "Disable camera centering" (option 45), independent of the mouse mode. The game's state-3 yaw-follow
   branch asks before it runs (nx2/oot_patches.py); 0 keeps the stock behavior, including without a renderer. */
int hos_disable_camera_centering(void) { return rx_option(45, 0); }

/* the player camera's state as the hook last saw it: -1 if the hook never ran (a build without the patch), -2 if the
   camera has not run for LIVE_NS (the pause menu, another camera) */
static int camera_state(int64_t now) {
    const int64_t at = InterlockedCompareExchange64(&seen_ns, 0, 0);
    if (!at) return -1;
    if (now - at >= LIVE_NS) return -2;
    return (int)InterlockedCompareExchange(&seen_state, 0, 0);
}

/* (HOS_MOUSE_PROBE=1, a diagnostic: every half second, the player camera's state and angles and the words the game
   changed around them, as offsets from its limits with their value as a float) */
static int probe_on(void) {
    static int on = -1;
    if (on < 0) on = getenv("HOS_MOUSE_PROBE") != NULL;
    return on;
}
static void probe(int64_t now, uint64_t cam) {
    enum { WORDS = 0xC0, BEFORE = 0x100 };
    static int64_t next;
    static uint32_t snap[WORDS];
    static uint64_t snap_at;
    if (now < next) return;
    next = now + 500000000;
    const uint64_t base = cam + LIMITS_AT, page = base & ~(uint64_t)(PAGE - 1);
    uint32_t state;
    memcpy(&state, GP(cam + STATE_AT), 4);
    char line[1000];
    int len = snprintf(line, sizeof line, "mouse probe: camera %#llx state %u pitch %.2f yaw %.2f |", (unsigned long long)cam,
                       state, getf(cam + PITCH_AT), getf(cam + YAW_AT));
    const int same = snap_at == cam;
    for (int w = 0; w < WORDS; w++) {
        const uint64_t a = base - BEFORE + (uint64_t)w * 4;
        if (a < page || a + 4 > page + PAGE) continue;   /* (the camera's own page only: the next may not be there) */
        uint32_t v;
        memcpy(&v, GP(a), 4);
        if (same && v != snap[w] && len < (int)sizeof line - 48) {
            float f;
            memcpy(&f, &v, 4);
            len += snprintf(line + len, sizeof line - len, " %+d:%.3f", w * 4 - BEFORE, f);
        }
        snap[w] = v;
    }
    snap_at = cam;
    hos_log("%s", line);
}

/* (the probe with the mouse as the stick, and in the stick sweeps: nothing written. Whether the game itself moves the
   camera's angles when the stick turns it) */
void hos_mouse_probe_tick(void) {
    if (!probe_on() || InterlockedExchange(&busy, 1)) return;
    const int64_t now = hos_now_ns();
    const uint64_t cam = (uint64_t)InterlockedCompareExchange64(&seen_camera, 0, 0);
    if (cam && camera_state(now) >= 0 && looks_like_camera(cam)) probe(now, cam);
    busy = 0;
}

/* ---- the game's manual camera ----
   In its automatic state (3) the camera follows Link and takes nothing from the right stick until the stick is pushed
   well off its centre; from then on, the player's state (4), the stick turns it down to the smallest deflection. An
   arrival in a place, a door, a dialogue, mounting the horse put it back in the automatic state. Measured with the right
   stick held by a test (HOS_STICK_SWEEP, the camera's yaw read twice a second, Hyrule Field, the Market, Kakariko):
     - from the automatic state, 15 % held for 3 s: the yaw does not move; neither does it at 20 to 30 % (the mouse's own
       20 %); at 40 % it turns;
     - a pulse of 40 ms at 42 %, then 15 %: it turns (2.3 degrees a second), and goes on after 3 s at rest;
     - once manual, the speed is 110 degrees a second times the square of the deflection (6 %: 0.33; 20 %: 4.2; 40 %: 17.5;
       100 %: 110), with no dead zone.
   So the mouse as the stick did nothing where the camera was automatic whenever it moved gently, and "locked up" after
   each thing that made the camera automatic again, until a brisk movement; and with native look a pitch the mouse chose
   eased back. Now, while the mouse has moved for QUIET_NS with the camera in its automatic state, a pulse of PULSE_NS at
   PULSE_PCT in the motion's direction starts the player's state (about 0.9 degree of turn, once). The pulse is answered
   when the camera is seen in state 4 after it; a game that takes no input (a cutscene with this camera) answers none, and
   after three in a row the next ones are 2 s apart. In any other state (aiming in first person, a shop: another view)
   there is no pulse: it jerked the aim. With a build that never ran the hook, the pulse is given at the start of each
   movement after a rest instead.
   Native look also holds the stick just off its centre (NUDGE_PCT) while the mouse moves, as the stick's own way does.
   HOS_MOUSE_PULSE=0: no pulse; HOS_MOUSE_NATIVE_NUDGE=<percent, 8>: native look's small deflection (0: none). */
enum { PULSE_PCT = 42, NUDGE_PCT = 8 };
static const int64_t PULSE_NS = 45000000, QUIET_NS = 90000000, PULSE_EVERY_NS = 500000000, PULSE_SLOW_NS = 2000000000,
                     REST_NS = 150000000;
/* the motion (a direction on each axis, -1 0 1) and the pulse; holding busy */
static int64_t moving_since, moved_last, pulse_last;
static volatile LONG64 pulse_until;
static volatile LONG pulse_x, pulse_y, nudge_x, nudge_y;
static volatile LONG64 nudge_until;
static int pulse_unanswered;
static long long pulses;

static int env_percent(const char *name, int otherwise) {
    const char *e = getenv(name);
    const int v = e ? atoi(e) : otherwise;
    return v < 0 ? 0 : v > 100 ? 100 : v;
}

/* The motion goes in direction (sx, sy), or is at rest (0, 0); state: the camera's (camera_state). Whether a pulse starts
   now. Holding busy */
static int pulse_due(int64_t now, int sx, int sy, int state) {
    static int on = -1;
    if (on < 0) on = env_percent("HOS_MOUSE_PULSE", 1) != 0;
    int started = 0;
    if (sx || sy) {
        if (!moving_since || now - moved_last > REST_NS) moving_since = now, started = 1;
        moved_last = now;
    } else if (now - moved_last > REST_NS) moving_since = 0;
    if (!on || !(sx || sy) || now < pulse_until) return 0;
    const int known = state != -1;
    if (known && state != 3) return 0;   /* (the player's already, another view, or no camera running: nothing to start) */
    const int64_t every = pulse_unanswered >= 3 ? PULSE_SLOW_NS : PULSE_EVERY_NS;
    if (now - pulse_last < every) return 0;
    if (known ? now - moving_since < QUIET_NS : !started) return 0;
    /* (the pulse before this one: answered if the camera was in the player's state since. With no hook there is no telling) */
    pulse_unanswered = !known || !pulse_last || InterlockedCompareExchange64(&manual_ns, 0, 0) > pulse_last ? 0
                                                                                                             : pulse_unanswered + 1;
    pulse_last = now;
    InterlockedExchange(&pulse_x, sx);
    InterlockedExchange(&pulse_y, sy);
    InterlockedExchange64(&pulse_until, now + PULSE_NS);
    if (!(++pulses & (pulses - 1)))   /* (at each power of two) */
        hos_log("mouse: the camera took nothing from the stick: a pulse to start its manual turn (%lld so far%s)", pulses,
                known ? "" : "; the camera's update is not hooked in this build, given at each movement's start");
    return 1;
}

static int pulse_out(int64_t now, int32_t *rx, int32_t *ry) {
    if (now >= pulse_until) return 0;
    *rx = (int32_t)(pulse_x * 32767 * PULSE_PCT / 100);
    *ry = (int32_t)(pulse_y * 32767 * PULSE_PCT / 100);
    return 1;
}

/* (nn_hid.c, the mouse as the right stick, at each read while it is captured) rx, ry: the stick the mouse makes. 1 and the
   pulse's stick in (px, py) while a pulse is on, for the larger of the two to go to the game */
int hos_mouse_stick_pulse(int32_t rx, int32_t ry, int32_t *px, int32_t *py) {
    const int64_t now = hos_now_ns();
    const int sx = rx > 1000 ? 1 : rx < -1000 ? -1 : 0, sy = ry > 1000 ? 1 : ry < -1000 ? -1 : 0;   /* (3 % of the stick) */
    if (!InterlockedExchange(&busy, 1)) {
        pulse_due(now, sx, sy, camera_state(now));
        busy = 0;
    }
    return pulse_out(now, px, py);
}

/* (nn_hid.c, after hos_mouse_native answered 1) the right stick's part of native look: the pulse while one is on, else the
   small deflection while the mouse has moved in the last 40 ms; 0 with the mouse at rest */
int hos_mouse_native_nudge(int32_t *rx, int32_t *ry) {
    static int pct = -1;
    if (pct < 0) pct = env_percent("HOS_MOUSE_NATIVE_NUDGE", NUDGE_PCT);
    const int64_t now = hos_now_ns();
    if (pulse_out(now, rx, ry)) return 1;
    if (!pct || now > nudge_until) return 0;
    *rx = (int32_t)(nudge_x * 32767 * pct / 100);
    *ry = (int32_t)(nudge_y * 32767 * pct / 100);
    return 1;
}

/* f_80644c80's first line (nx2/oot_patches.py): cam is the player camera, the game's thread */
void hos_mouse_camera(uint64_t cam) {
    if (!cam || !looks_like_camera(cam)) return;
    uint32_t state;
    memcpy(&state, GP(cam + STATE_AT), 4);
    const int64_t now = hos_now_ns();
    /* (whatever the mouse mode: the stick's pulse and the probe go by it) */
    InterlockedExchange64(&seen_camera, (LONG64)cam);
    InterlockedExchange(&seen_state, (LONG)state);
    InterlockedExchange64(&seen_ns, now);
    if (state == 4) InterlockedExchange64(&manual_ns, now);
    if (!native_on()) return;
    /* Only while it is the view: following Link (3) or turned by the player (4). Aiming the slingshot in first person
       leaves this camera updating with its state 0 while another one draws (traced at Hyrule Castle); shops are reported
       the same. In any other state the mouse is the right stick, which those views turn by (the hook counts as not
       run, so hos_mouse_native gives -1) */
    if (state != 3 && state != 4) {
        /* (at once: the stick takes the next motion, not one burst once the 150 ms run out) */
        InterlockedExchange64(&last_hook_ns, 0);
        /* (each state seen leaving the mouse to the stick, once: what another view, Z-targeting, climbing or swimming,
           is, to add here if one of them should turn with the mouse) */
        static uint32_t said[8];
        static int nsaid;
        int seen = 0;
        for (int i = 0; i < nsaid; i++) seen |= said[i] == state;
        if (!seen && nsaid < 8) {
            said[nsaid++] = state;
            hos_log("mouse native: camera state %u: the mouse is the right stick", state);
        }
        return;
    }
    InterlockedExchange64(&last_hook_ns, now);
    if (InterlockedExchange64(&last_camera, (LONG64)cam) != (LONG64)cam && cameras_seen++ < 8)
        hos_log("mouse native: the player camera at %#llx turns with the mouse", (unsigned long long)cam);
    int32_t dx, dy;
    const int moved = hos_mouse_take(&dx, &dy) && (dx || dy);
    /* (the stick's direction for the motion: right is +x; up is +y, the mouse moving away from the player unless inverted.
       The last motion's while the small deflection is still held, so a frame with no new count is not a rest) */
    int sx = 0, sy = 0;
    if (moved) {
        const int invert = invert_y();
        const double k = DEG_PER_COUNT * hos_mouse_sens;
        float y = getf(cam + YAW_AT) - (float)(dx * k), p = getf(cam + PITCH_AT) + (float)((invert ? -dy : dy) * k);
        const float lo = getf(cam + LIMITS_AT), hi = getf(cam + LIMITS_AT + 4);
        while (y > 180.0f) y -= 360.0f;
        while (y < -180.0f) y += 360.0f;
        if (p < lo) p = lo;
        if (p > hi) p = hi;
        putf(cam + YAW_AT, y), putf(cam + PITCH_AT, p);
        if ((++applied & 4095) == 1)
            hos_log("mouse native: %lld moves applied; pitch %.2f yaw %.2f", applied, p, y);
        const int32_t my = invert ? dy : -dy;
        sx = dx > 0 ? 1 : dx < 0 ? -1 : 0, sy = my > 0 ? 1 : my < 0 ? -1 : 0;
        InterlockedExchange(&nudge_x, sx);
        InterlockedExchange(&nudge_y, sy);
        InterlockedExchange64(&nudge_until, now + 40000000);
    } else if (now <= nudge_until)
        sx = (int)nudge_x, sy = (int)nudge_y;
    if (!InterlockedExchange(&busy, 1)) {   /* (the automatic state: a pulse starts the player's, as for the stick) */
        pulse_due(now, sx, sy, (int)state);
        busy = 0;
    }
}

/* With each read of the controller (nn_hid.c, the game's threads): 0 if the mouse is not captured, 1 if the camera takes
   its motion (hos_mouse_camera), -1 if no player camera runs now (the right stick takes it) */
int hos_mouse_native(void) {
    static int said;
    if (!said) said = 1, hos_log("mouse native: on (the menu's Mouse camera, or HOS_MOUSE_NATIVE)");
    hos_mouse_probe_tick();
    if (hos_now_ns() - InterlockedCompareExchange64(&last_hook_ns, 0, 0) >= LIVE_NS) return -1;
    int32_t dx, dy;
    const int captured = hos_mouse_take(&dx, &dy);   /* (only to know the capture: the motion is the camera's) */
    if (dx || dy) hos_mouse_give_back(dx, dy);
    return captured ? 1 : 0;
}
