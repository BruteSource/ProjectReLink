/* (relink) Native mouse look (the Insert menu's "Mouse camera", off by default):
   the captured mouse turns the player camera's own yaw and pitch, in degrees, with no dead zone, no response curve, no
   smoothing and no top speed, in place of the mouse as the right stick (nn_hid.c's mouse_stick).

   Where the angles are: the player camera's update, f_80644c80 (a virtual method, the camera in x0), calls the game side's
   mouse look first (the hook site camera.update, game/sites/sites.toml; game/crates/game-core's camera::mouse turns the angles),
   on the game's thread, once a frame while that camera runs. This file keeps what the host must own: the switches and
   the menu's rows, the mouse's motion, the handshake with the controller's reads (nn_hid.c) and the clock the camera
   last ran by (hos_mouse_cam_*, through host-sys's mouse). The camera holds its pitch limits at +0x178 ({-85, 89} in the field), its pitch at +0x18c and its yaw at +0x1a4.
   The game turns them by the right stick in f_80649c10 (yaw, wrapped at 180) and f_8064b770 (pitch, within the limits),
   which f_80644c80 calls only while the stick is out of its dead zone (found with hardware write watchpoints on the two
   angles in Kokiri Forest). Yaw falls as the view turns right and pitch rises as it tilts down.

   The camera's state at +0x204 is 3 while it follows Link by itself, and then it eases the pitch back toward its rest and,
   as Link walks, turns the yaw back behind him; the right stick makes it 4 (the player's), where the angles stay. The
   mouse does not move the stick, so the game's follow kept easing the view back toward Link's: after a while of playing,
   the camera drifted to where Link faced. So the angles the mouse chose are the mouse look's own (game_core::camera::mouse's target
   angles), put back into the camera every frame: the camera's update still runs inside the frame -- its easing, its
   follow, its collision -- but what it does to the angles never adds up over the frames. The game's own right stick is
   let through: while the camera's keys or a pad turn it (nn_hid.c, hos_mouse_native_stick), its angles become the mouse's
   new start.

   The motion is added before the camera reads its input, so the game's own collision, lock-on and scripted cameras still
   follow. The camera is the mouse's only while the game gives it free control: the hook ran within the last 150 ms, the
   camera's state at +0x204 is 3 or 4, and the game holds none of the buttons that take the right stick for its own use
   (L, the item wheel; R — nn_hid.c says which with hos_mouse_native_free). Otherwise (a menu, an item wheel, the pause
   menu, cutscenes with another camera, a build the hooks did not find their place in) the motion is the right stick as
   before, or the other nodes' above, so the game's own menus and selections still take it.

   Not only the camera that follows Link: the aim (the slingshot, the bow, the hookshot, first person), the aim while
   locked on, Z-targeting's manual mode, and riding and the tail, fixed and event/talk cameras the stick turns each take
   the mouse's motion the same way (game_core::camera::mouse's nodes, at their own sites). This file keeps their half too:
   whose the motion is at each read of the controller (hos_mouse_native: the aiming node's, another node's, the follow
   camera's or the stick's), ZR and the item wheel (hos_mouse_native_held), the menu's Mouse aim sensitivity and
   HOS_MOUSE_DEBUG. ZR is not among the buttons that take the stick here: the aiming node takes the motion itself, and
   after ZR goes down the motion waits up to 250 ms for its first update. While an input recording is written or played
   those nodes take the mouse as the right stick, as before (the recording holds that stick), and ZR leaves the follow
   camera to the game again.

   The sensitivity is the mouse's (the menu's Mouse sensitivity, - and =): 0.1 degrees a count at 1. The
   menu's Invert mouse vertical flips up and down, its Invert mouse horizontal left and right. The game's own camera inversion turns the right stick around, which the mouse is not here, and so do the
   menu's Invert camera X and Y (a pad's stick): these two rows are the mouse's. */
#include "hos.h"
#include <stdint.h>
#include <stdlib.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#ifndef RELINK_ENV_H   /* (env_on: the switches' one rule) */
#include "../gpu/vk/compat/relink_env.h"
#endif
#include "game_settings.h"   /* the game's settings snapshot */

int hos_mouse_take(int32_t *dx, int32_t *dy);                                   /* display.c */
int hos_script_mouse_take(int32_t *dx, int32_t *dy);                            /* nn_hid.c: the script's MX=, MY= */
void hos_mouse_give_back(int32_t dx, int32_t dy);                               /* display.c */
int hos_pointer_held(void);   /* (pad_mods.h: a mod's pointer capture has the mouse) */
int hos_input_movie_active(void);   /* (input_movie.c: an input recording is written or played) */

#define LIVE_NS 150000000LL   /* (the camera ran this recently: it takes the mouse) */
/* (the camera's state at +0x204: 3 while it follows Link by itself, where the right stick takes it over, 4 the player's) */
#define STATE_FOLLOWS 3
#define STATE_PLAYER 4

static volatile LONG64 last_hook_ns;
static volatile LONG last_state = -1;   /* (the last camera's state at +0x204) */
static volatile LONG camera_left_free = 1;     /* (nn_hid.c: the game leaves the camera to the player this frame) */
static volatile LONG stick_held;        /* (nn_hid.c: the camera's keys or a pad turn the camera this frame) */
/* (the other nodes: the aiming node's update, or a turn function, the locked-on aim or Z-targeting, took the mouse then
   (hos_mouse_cam_aim_ran, hos_mouse_cam_turn_ran); ZR, the aim, and L, the item wheel, as nn_hid.c reads them, and when
   ZR went down) */
static volatile LONG64 aim_hook_ns, turn_hook_ns, zr_down_ns;
static volatile LONG zr_held, wheel_held;
#define AIM_WAIT_NS 250000000LL   /* (after ZR goes down the motion waits this long for the aiming node's first update) */

/* the menu's Mouse camera */
static int native_on(void) { return HOS_SETTING(mouse_camera, 0) == 1; }   /* (2: Off) */

static int invert_y(void) { return HOS_SETTING(invert_mouse_vertical, 0); }   /* (Controls' Invert mouse vertical) */
static int invert_x(void) { return HOS_SETTING(invert_mouse_horizontal, 0); }   /* (Controls' Invert mouse horizontal) */

/* Whether the other nodes take the mouse natively: Mouse camera Native, and no input recording written or played (the
   recording holds their stick instead) */
static int natives_on(void) { return native_on() && !hos_input_movie_active(); }

/* HOS_MOUSE_DEBUG=1: the log says whose the mouse is at each change, the lock-on nodes and their modes, the aims'
   starts and the follow camera after each aim (game_core::camera::mouse). Off by default. */
static int debug_on(void) {
    static int env = -1;
    if (env < 0) env = env_on("HOS_MOUSE_DEBUG");
    return env;
}

static void debug_owner(const char *whose) {
    static const char *last;
    if (debug_on() && whose != last) last = whose, hos_log("mouse native: the mouse is %s", whose);
}

/* Whether the game gives the camera to the player now: its update ran within the last 150 ms, its state is one the
   right stick turns (3 or 4), and none of the buttons the game takes the stick for is held. Otherwise the mouse is the
   right stick, as in As the stick: in a menu, an item wheel, a lock-on or a scripted camera. While an input recording
   is written or played ZR, the aim, is one of those buttons too (see the top) */
static int free_look(void) {
    if (hos_now_ns() - InterlockedCompareExchange64(&last_hook_ns, 0, 0) >= LIVE_NS) return 0;
    const int state = last_state;
    return (state == STATE_FOLLOWS || state == STATE_PLAYER) && camera_left_free != 0 &&
           !(zr_held && hos_input_movie_active());
}

/* Whether the aiming node, or another node, takes the mouse now: it ran within the last 150 ms, and neither L, R nor
   the item wheel holds the stick */
static int nodes_free(void) { return camera_left_free && !wheel_held; }
static int aim_live(void) {
    return nodes_free() && hos_now_ns() - InterlockedCompareExchange64(&aim_hook_ns, 0, 0) < LIVE_NS;
}
static int turn_live(void) {
    return nodes_free() && hos_now_ns() - InterlockedCompareExchange64(&turn_hook_ns, 0, 0) < LIVE_NS;
}

/* nn_hid.c, with each read of the controller: 1 while the game leaves the camera to the player, 0 while it takes the
   right stick for its own use (L, the item wheel; R) */
void hos_mouse_native_free(int free) { InterlockedExchange(&camera_left_free, free ? 1 : 0); }

/* nn_hid.c, with each read of the controller: 1 while the player's own right stick (the camera's keys, a pad) turns the
   camera this frame. The game has then moved the angles itself, so they are the mouse's new start: the stick and the
   mouse both turn the camera instead of undoing each other. */
void hos_mouse_native_stick(int held) { InterlockedExchange(&stick_held, held ? 1 : 0); }

/* nn_hid.c, with each read of the controller: whether ZR (the aim) and L (the item wheel) are held */
void hos_mouse_native_held(int zr, int wheel) {
    if (zr && !InterlockedExchange(&zr_held, 1)) InterlockedExchange64(&zr_down_ns, hos_now_ns());
    if (!zr) InterlockedExchange(&zr_held, 0);
    InterlockedExchange(&wheel_held, wheel ? 1 : 0);
}

/* ---- the game side's mouse look (game/crates/game-core's camera::mouse, through host-sys's mouse), at each camera update ---- */

/* 1 while the native mouse camera is on (the menu's Mouse camera) */
int hos_mouse_cam_on(void) { return native_on(); }

/* the menu's Invert mouse horizontal (axis 0) or vertical (1), or their switches */
int hos_mouse_cam_invert(int axis) { return axis ? invert_y() : invert_x(); }

/* The camera is not the view now (a state other than 3 or 4): the stick takes the next motion at once, not one burst
   once the 150 ms run out */
void hos_mouse_cam_away(void) { InterlockedExchange64(&last_hook_ns, 0); }

/* The camera is the view and ran now, in its state: 1 when it had not for 150 ms (the mouse starts again from the camera's
   angles), else 0 */
int hos_mouse_cam_ran(int32_t state) {
    const int stale = hos_now_ns() - InterlockedCompareExchange64(&last_hook_ns, 0, 0) >= LIVE_NS;
    InterlockedExchange64(&last_hook_ns, hos_now_ns());
    InterlockedExchange(&last_state, state);
    return stale;
}

/* Whether the game gives the camera free control now (free_look), and whether the player's own stick turns it */
int hos_mouse_cam_free(void) { return free_look(); }
int hos_mouse_cam_held(void) { return stick_held != 0; }

/* The mouse's motion since the last take, with a test script's (MX=, MY=): 1 when the mouse is captured; 0 and nothing
   taken while a mod's pointer capture holds it (the motion is the mod's) */
int hos_mouse_cam_take(int32_t *dx, int32_t *dy) {
    *dx = *dy = 0;
    if (hos_pointer_held()) return 0;
    int32_t sx, sy;
    int captured = hos_mouse_take(dx, dy);
    if (hos_script_mouse_take(&sx, &sy)) captured = 1, *dx += sx, *dy += sy;   /* (a test's motion: MX=, MY=) */
    return captured;
}

/* ---- the other nodes (game_core::camera::mouse's nodes): the aim, the turned cameras, the locked-on aim, Z-targeting ---- */

/* 1 while the controller's read leaves them the mouse: neither L nor R held, the item wheel not open */
int hos_mouse_cam_nodes_free(void) { return nodes_free(); }

/* The aiming node took the mouse now; a turn function, the locked-on aim or Z-targeting did (hos_mouse_native keeps the
   motion for them) */
void hos_mouse_cam_aim_ran(void) { InterlockedExchange64(&aim_hook_ns, hos_now_ns()); }
void hos_mouse_cam_turn_ran(void) { InterlockedExchange64(&turn_hook_ns, hos_now_ns()); }

/* The aims' turn against the camera's: the menu's Mouse aim sensitivity, 25 to 400 percent of the Mouse sensitivity,
   read at each turn; 1 (the camera's own) outside its range */
double hos_mouse_cam_aim_scale(void) {
    const int percent = HOS_SETTING(mouse_aim_sensitivity, 100);
    return percent >= 25 && percent <= 400 ? percent / 100.0 : 1.0;
}

int hos_mouse_cam_debug(void) { return debug_on(); }

/* With each read of the controller (nn_hid.c, the game's threads): 0 if the mouse is not captured, 1 if a camera takes
   its motion (the follow camera, the aiming node while the game aims, or another node the stick turns), -1 if the game
   does not give the camera free control now (a menu, an item wheel, the wheels, no player camera: the right stick takes
   it) */
int hos_mouse_native(void) {
    static int said, waited;
    static int64_t live_ns;   /* (a camera took the mouse then) */
    if (!said) said = 1, hos_log("mouse native: on (the menu's Mouse camera)");
    const int64_t now = hos_now_ns();
    if (aim_live() || turn_live() || free_look()) {
        waited = 0, live_ns = now;
        debug_owner(aim_live() ? "the aiming camera's" : turn_live() ? "another camera's (riding, an event, a lock-on)"
                                                                       : "the camera's that follows Link");
    } else {
        /* ZR is held and a camera had the mouse a moment ago, or ZR just went down: the aiming node's first update is a
           few frames away, and the motion waits for it rather than push the stick meanwhile. When no aiming node comes
           (ZR with nothing to aim), what waited is dropped, so the stick does not get it as one push. Not while an input
           recording is written or played: the aim is the stick's then (natives_on) */
        const int64_t down_ns = InterlockedCompareExchange64(&zr_down_ns, 0, 0);
        if (zr_held && nodes_free() && natives_on() && now - (down_ns > live_ns ? down_ns : live_ns) < AIM_WAIT_NS) {
            waited = 1;
        } else {
            if (waited) {
                int32_t wx, wy;
                waited = 0;
                if (nodes_free()) hos_mouse_take(&wx, &wy);
            }
            debug_owner("the right stick's");
            return -1;
        }
    }
    int32_t dx, dy;
    const int captured = hos_mouse_take(&dx, &dy);   /* (only to know the capture: the motion is the camera's) */
    if (dx || dy) hos_mouse_give_back(dx, dy);
    return captured ? 1 : 0;
}

/* ---- (relink) the player camera as the game side last saw it, whatever the mouse mode ----
   game/crates/game-core's camera::mouse calls hos_mouse_cam_seen at each update of the player camera, before it asks
   whether the native mouse camera is on: the stick's pulse below goes by it */
static volatile LONG64 seen_camera, seen_ns, manual_ns;
static volatile LONG seen_state;
static volatile LONG busy;   /* (the pulse's state: one thread at a time) */
void hos_mouse_cam_seen(uint64_t cam, int32_t state) {
    const int64_t at = hos_now_ns();
    InterlockedExchange64(&seen_camera, (LONG64)cam);
    InterlockedExchange(&seen_state, (LONG)state);
    InterlockedExchange64(&seen_ns, at);
    if (state == STATE_PLAYER) InterlockedExchange64(&manual_ns, at);
}
/* the player camera's state as the game side last saw it: -1 if it never did (a build without the hook), -2 if the
   camera has not run for LIVE_NS (the pause menu, another camera) */
static int camera_state(int64_t now) {
    const int64_t at = InterlockedCompareExchange64(&seen_ns, 0, 0);
    if (!at) return -1;
    if (now - at >= LIVE_NS) return -2;
    return (int)InterlockedCompareExchange(&seen_state, 0, 0);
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
