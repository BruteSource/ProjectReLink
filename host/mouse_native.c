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

   The camera's state at +0x204 is 3 while it follows Link by itself, and then it eases the pitch back toward its rest and,
   as Link walks, turns the yaw back behind him; the right stick makes it 4 (the player's), where the angles stay. The
   mouse does not move the stick, so the game's follow kept easing the view back toward Link's: after a while of playing,
   the camera drifted to where Link faced. So the angles the mouse chose are the host's own (target_yaw and target_pitch
   below), put back into the camera every frame: the camera's update still runs inside the frame -- its easing, its
   follow, its collision -- but what it does to the angles never adds up over the frames. The game's own right stick is
   let through: while the camera's keys or a pad turn it (nn_hid.c, hos_mouse_native_stick), its angles become the mouse's
   new start.

   The motion is added before the camera reads its input, so the game's own collision, lock-on and scripted cameras still
   follow. The camera is the mouse's only while the game gives it free control: the hook ran within the last 150 ms, the
   camera's state at +0x204 is 3 or 4, and the game holds none of the buttons that take the right stick for its own use
   (ZR, the bow's aim; L, the item wheel; R — nn_hid.c says which with hos_mouse_native_free). Otherwise (a menu, an item
   wheel, a lock-on, the bow's aim, the pause menu, cutscenes with another camera, a build the patch did not find its
   place in) the motion is the right stick as before, so the game's own menus, selections and aiming still take it.

   The sensitivity is the mouse's (the menu's Mouse sensitivity, - and =): 0.1 degrees a count at 1. HOS_MOUSE_INVERT_Y=1
   or the menu's Invert mouse vertical flips up and down; HOS_MOUSE_INVERT_X=1 or its Invert mouse horizontal flips left
   and right. The game's own camera inversion turns the right stick around, which the mouse is not here, and so do the
   menu's Invert camera X and Y (a pad's stick): these two rows are the mouse's. */
#include "hos.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#ifndef RELINK_ENV_H   /* (env_on: the switches' one rule) */
#include "../gpu/vk/compat/relink_env.h"
#endif
#include "input_movie.h"   /* (MovieCam: an input recording's camera lines, host/input_movie.c) */

int hos_mouse_take(int32_t *dx, int32_t *dy);                                   /* display.c */
int hos_script_mouse_take(int32_t *dx, int32_t *dy);                            /* nn_hid.c: the script's MX=, MY= */
int hos_input_movie_active(void);                                                /* input_movie.c */
int hos_input_movie_cam_begin(MovieCam *c, uint32_t *block, uint32_t *inputs);
void hos_input_movie_cam_end(const MovieCam *c);
void hos_mouse_give_back(int32_t dx, int32_t dy);                               /* display.c */
int rx_option(int id, int otherwise);
double hos_mouse_sensitivity(void);   /* (nn_hid.c: the menu's Mouse sensitivity) */

enum { LIMITS_AT = 0x178, PITCH_AT = 0x18c, YAW_AT = 0x1a4, STATE_AT = 0x204, PAGE = 4096 };
#define LIVE_NS 150000000LL   /* (the hook ran this recently: the camera takes the mouse) */
#define DEG_PER_COUNT 0.1
/* (the camera's state at +0x204: 3 while it follows Link by itself, where the right stick takes it over, 4 the player's) */
#define STATE_FOLLOWS 3
#define STATE_PLAYER 4

static volatile LONG64 last_hook_ns;   /* (native look: the camera ran in state 3 or 4 then; 0 once it left them) */
static volatile LONG64 last_camera;
static volatile LONG last_state = -1;   /* (the last camera's state at +0x204) */
static volatile LONG game_free = 1;     /* (nn_hid.c: the game leaves the camera to the player this frame) */
static volatile LONG stick_held;        /* (nn_hid.c: the camera's keys or a pad turn the camera this frame) */
static uint64_t own_camera;             /* (the camera target_yaw and target_pitch belong to) */
static float target_yaw, target_pitch;  /* (the mouse's angles: the game's own follow is undone every frame) */
static int target_ok;
static long long applied, cameras_seen;
/* the player camera the hook was last handed, whatever the mouse mode (the stick's pulse and the probe read it): its
   address, its state, when, and when it was last seen in the player's state (4) */
static volatile LONG64 seen_camera, seen_ns, manual_ns;
static volatile LONG seen_state;
static volatile LONG busy;   /* (the pulse's and the probe's state: one thread at a time) */

static float getf(uint64_t a) { float f; memcpy(&f, GP(a), 4); return f; }
static void putf(uint64_t a, float f) { memcpy(GP(a), &f, 4); }
static int32_t geti(uint64_t a) { int32_t v; memcpy(&v, GP(a), 4); return v; }

/* the menu's Mouse camera (option 6), or HOS_MOUSE_NATIVE */
static int native_on(void) {
    static const char *env;
    static int looked;
    if (!looked) looked = 1, env = getenv("HOS_MOUSE_NATIVE");
    return env ? !env_value_off(env) : rx_option(6, 0) == 1;   /* (2: Off) */
}

static int invert_y(void) {
    static int env = -1;
    if (env < 0) env = env_on("HOS_MOUSE_INVERT_Y");
    return env || rx_option(8, 0);   /* (the menu's Invert mouse vertical) */
}

static int invert_x(void) {
    static int env = -1;
    if (env < 0) env = env_on("HOS_MOUSE_INVERT_X");
    return env || rx_option(61, 0);   /* (the menu's Invert mouse horizontal, HOS_OPT_MOUSE_INVERT_X) */
}

/* a camera's angles as the game keeps them: limits in order within +-90, angles finite */
static int looks_like_camera(uint64_t cam) {
    const float lo = getf(cam + LIMITS_AT), hi = getf(cam + LIMITS_AT + 4), p = getf(cam + PITCH_AT), y = getf(cam + YAW_AT);
    return isfinite(lo) && isfinite(hi) && lo < hi && lo >= -90.0f && hi <= 90.0f && isfinite(p) && isfinite(y) &&
           fabsf(y) <= 360.0f;
}

/* Whether the game gives the camera to the player now: its update ran within the last 150 ms, its state is one the
   right stick turns (3 or 4), and none of the buttons the game takes the stick for is held. Otherwise the mouse is the
   right stick, as in As the stick: in a menu, an item wheel, a lock-on, a scripted camera or the bow's aim. */
static int free_look(void) {
    if (hos_now_ns() - InterlockedCompareExchange64(&last_hook_ns, 0, 0) >= LIVE_NS) return 0;
    const int state = last_state;
    return (state == STATE_FOLLOWS || state == STATE_PLAYER) && game_free != 0;
}

/* The Controls row "Disable camera centering" (option 45), independent of the mouse mode. The game's state-3 yaw-follow
   branch asks before it runs (nx2/oot_patches.py); 0 keeps the stock behavior, including without a renderer. (The lifted
   game calls it: the link fails without it) */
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
   Native look holds the angles itself (target_yaw, target_pitch): no pulse there. HOS_MOUSE_PULSE=0: no pulse. */
enum { PULSE_PCT = 42 };
static const int64_t PULSE_NS = 45000000, QUIET_NS = 90000000, PULSE_EVERY_NS = 500000000, PULSE_SLOW_NS = 2000000000,
                     REST_NS = 150000000;
/* the motion (a direction on each axis, -1 0 1) and the pulse; holding busy */
static int64_t moving_since, moved_last, pulse_last;
static volatile LONG64 pulse_until;
static volatile LONG pulse_x, pulse_y;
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


/* f_80644c80's first line (nx2/oot_patches.py): cam is the player camera, the game's thread */
/* nn_hid.c, with each read of the controller: 1 while the game leaves the camera to the player, 0 while it takes the
   right stick for its own use (ZR, the bow's aim; L, the item wheel; R) */
void hos_mouse_native_free(int free) { InterlockedExchange(&game_free, free ? 1 : 0); }

/* nn_hid.c, with each read of the controller: 1 while the player's own right stick (the camera's keys, a pad) turns the
   camera this frame. The game has then moved the angles itself, so they are the mouse's new start: the stick and the
   mouse both turn the camera instead of undoing each other. */
void hos_mouse_native_stick(int held) { InterlockedExchange(&stick_held, held ? 1 : 0); }

/* f_80644c80's first line (nx2/oot_patches.py): cam is the player camera, the game's thread.
   (relink, issue 1113) An input recording takes each update's decisions down (HOS_INPUT_RECORD: whether the mouse camera was
   on, whether the game left the camera free, whether a stick turned it, and the degrees the mouse turned it by), and a
   replay gives them back at the same update (HOS_INPUT_PLAY) in place of the mouse, the menu's row and the window's
   clock: the camera then turns as it did, whatever the mouse and the settings do now */
void hos_mouse_camera(uint64_t cam) {
    if (!cam) return;
    if (looks_like_camera(cam)) {   /* (relink, whatever the mouse mode: the stick's pulse and the probe go by it) */
        uint32_t seen;
        memcpy(&seen, GP(cam + STATE_AT), 4);
        const int64_t at = hos_now_ns();
        InterlockedExchange64(&seen_camera, (LONG64)cam);
        InterlockedExchange(&seen_state, (LONG)seen);
        InterlockedExchange64(&seen_ns, at);
        if (seen == 4) InterlockedExchange64(&manual_ns, at);
    }
    /* (no recording written or played: as before, the mouse camera's row first, and nothing of the guest's read while it is
       off. With one, every update goes through it, the native camera on or not) */
    const int recorded = hos_input_movie_active();
    int native = recorded ? -1 : native_on();
    if (!native || !looks_like_camera(cam)) return;
    MovieCam mc;
    int movie = -1;   /* (-1 none, 0 recording, 1 playing) */
    if (recorded) {
        /* (the state block as the update begins, +0x178 on (LIMITS_AT .. YAW_AT and past it): the camera's fingerprint, put
           back there by HOS_INPUT_SYNC; and the object the camera's update reads what it eases to from) */
        const uint64_t source = G64(MOVIE_VIEW_INPUTS);
        uint32_t *inputs = source >= 0x80000000ULL && source + MOVIE_VIEW_IN_AT + 4 * MOVIE_VIEW_IN_WORDS < HOS_GUEST_SPACE ?
                           (uint32_t *)GP(source + MOVIE_VIEW_IN_AT) : NULL;
        movie = hos_input_movie_cam_begin(&mc, (uint32_t *)GP(cam + MOVIE_VIEW_AT), inputs);
    }
    if (native < 0) native = movie == 1 ? mc.native : native_on();
    if (movie == 0) mc.native = (uint8_t)native;
    if (!native) {
        if (movie >= 0) hos_input_movie_cam_end(&mc);   /* (recorded: also a replay's, when it is recorded too) */
        return;
    }
    /* Only while it is the view: following Link (3) or turned by the player (4). Aiming the slingshot in first person
       leaves this camera updating with its state 0 while another one draws (traced at Hyrule Castle); shops are reported
       the same. In any other state the mouse is the right stick, which those views turn by (the hook counts as not
       run, so hos_mouse_native gives -1) */
    uint32_t state;
    memcpy(&state, GP(cam + STATE_AT), 4);
    if (state != 3 && state != 4) {
        /* (at once: the stick takes the next motion, not one burst once the 150 ms run out) */
        InterlockedExchange64(&last_hook_ns, 0);
        target_ok = 0;   /* the game's angles may change while another camera owns the view */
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
        if (movie >= 0) hos_input_movie_cam_end(&mc);
        return;
    }
    InterlockedExchange64(&last_hook_ns, hos_now_ns());
    InterlockedExchange(&last_state, geti(cam + STATE_AT));
    const int free = movie == 1 ? mc.free : free_look(), held = movie == 1 ? mc.held : stick_held != 0;
    if (movie == 0) mc.free = (uint8_t)free, mc.held = (uint8_t)held;
    if (!free) {   /* (a menu, an item wheel, a lock-on, the bow: the game's camera, and the motion is the right stick's, nn_hid.c) */
        target_ok = 0;
        if (movie >= 0) hos_input_movie_cam_end(&mc);
        return;
    }
    if (InterlockedExchange64(&last_camera, (LONG64)cam) != (LONG64)cam && cameras_seen++ < 8)
        hos_log("mouse native: the player camera at %#llx turns with the mouse", (unsigned long long)cam);
    /* (a new camera, or one the game's own stick turned: its angles now are where the mouse starts from) */
    if (!target_ok || own_camera != cam || held) {
        own_camera = cam;
        target_yaw = getf(cam + YAW_AT);
        target_pitch = getf(cam + PITCH_AT);
        target_ok = 1;
    }
    float dyaw = 0, dpitch = 0;
    int moved = 0;
    if (movie == 1) {
        moved = mc.moved, dyaw = mc.dyaw, dpitch = mc.dpitch;
    } else {
        int32_t dx, dy, sx, sy;
        int captured = hos_mouse_take(&dx, &dy);
        if (hos_script_mouse_take(&sx, &sy)) captured = 1, dx += sx, dy += sy;   /* (a test's motion: MX=, MY=) */
        if (captured && (dx || dy)) {
            const double k = DEG_PER_COUNT * hos_mouse_sensitivity();
            dyaw = (float)((invert_x() ? -dx : dx) * k);
            dpitch = (float)((invert_y() ? -dy : dy) * k);
            moved = 1;
        }
    }
    if (moved) {
        target_yaw -= dyaw;
        target_pitch += dpitch;
        const float lo = getf(cam + LIMITS_AT), hi = getf(cam + LIMITS_AT + 4);
        target_yaw = remainderf(target_yaw, 360.0f);   /* (-180 .. 180 in one step: 360s taken off one at a time made no progress on a huge angle) */
        if (target_pitch < lo) target_pitch = lo;
        if (target_pitch > hi) target_pitch = hi;
        if ((++applied & 4095) == 1)
            hos_log("mouse native: %lld moves applied; pitch %.2f yaw %.2f", applied, target_pitch, target_yaw);
    }
    if (movie == 0) mc.moved = (uint8_t)moved, mc.dyaw = dyaw, mc.dpitch = dpitch;
    if (movie >= 0) hos_input_movie_cam_end(&mc);
    /* (put back every frame: the camera eases and follows by itself inside one, but none of that adds up to a view that
       drifts back toward Link while the mouse is the camera. Never a NaN or an infinity: the angles start again from the
       game's at the next update) */
    if (!isfinite(target_yaw) || !isfinite(target_pitch)) {
        target_ok = 0;
        return;
    }
    putf(cam + YAW_AT, target_yaw), putf(cam + PITCH_AT, target_pitch);
}

/* With each read of the controller (nn_hid.c, the game's threads): 0 if the mouse is not captured, 1 if the camera takes
   its motion (hos_mouse_camera), -1 if the game does not give the camera free control now (a menu, an item wheel, a
   lock-on, the bow, the wheels, no player camera: the right stick takes it) */
int hos_mouse_native(void) {
    static int said;
    if (!said) said = 1, hos_log("mouse native: on (the menu's Mouse camera, or HOS_MOUSE_NATIVE)");
    hos_mouse_probe_tick();   /* (relink, HOS_MOUSE_PROBE) */
    if (!free_look()) return -1;
    int32_t dx, dy;
    const int captured = hos_mouse_take(&dx, &dy);   /* (only to know the capture: the motion is the camera's) */
    if (dx || dy) hos_mouse_give_back(dx, dy);
    return captured ? 1 : 0;
}
