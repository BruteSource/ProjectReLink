/* (relink) The texture data heap's compaction asked for once in a while: the lifted f_80797240 calls
   hos_oot_tex_compact_due where the game asks for a round (nx2/oot_patches.py patch_tex_compact); host/oot_tex_compact.h
   has why and the rule.
   HOS_TEX_COMPACT_MS=<ms>: at least that long between two rounds (1000 with no switch); 0: at every frame, as the game has
   it; off: never. */
#include "hos.h"
#include "oot_tex_compact.h"
#include "input_movie.h"   /* (HosMovieTime: the game clock's time while an input recording is recorded or played) */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>

/* (the gap with no switch. Standing in Castle Town's market, 9950X3D and RTX 4070 SUPER, two runs a setting: frames of 16.7 ms
   or more 11.0 and 9.8 % at every frame, 1.4 and 1.4 % at 1000, 1.7 and 1.3 % at 3000, 3.0 and 1.2 % never. 1000 keeps the
   heap compacted, 50 to 88 rounds in those runs, for the same frames as never) */
#define OOT_TEX_COMPACT_DEFAULT_MS 1000

static OotTexCompact compact = OOT_TEX_COMPACT_INIT;
static SRWLOCK compact_lock = SRWLOCK_INIT;   /* (the manager's step runs under its own lock; this does not rely on it) */
static int64_t compact_gap = INT64_MIN;       /* (read once, under compact_lock) */
static long long compact_calls, compact_yes;  /* (under compact_lock: the log's counts) */

/* (the gap's clock: the wall's, or the game clock's while an input recording is recorded or played, so a compaction falls on
   the same frame of a replay as of its recording: host/input_movie.c; under compact_lock) */
int64_t hos_input_movie_time(HosMovieTime *t, int64_t wall_ns);
static HosMovieTime compact_time;

int hos_oot_tex_compact_due(void) {
    const int64_t wall = hos_now_ns();
    AcquireSRWLockExclusive(&compact_lock);
    const int64_t now = hos_input_movie_time(&compact_time, wall);
    if (compact_gap == INT64_MIN) {
        compact_gap = oot_tex_compact_gap_ns(getenv("HOS_TEX_COMPACT_MS"), OOT_TEX_COMPACT_DEFAULT_MS);
        if (compact_gap < 0)
            hos_log("tex: the game's texture heap is never compacted (HOS_TEX_COMPACT_MS=off; 0: at every frame, the game's own)");
        else if (compact_gap > 0)
            hos_log("tex: the game's texture heap is compacted at most every %lld ms (HOS_TEX_COMPACT_MS; 0: at every frame, "
                    "the game's own; off: never)", (long long)(compact_gap / 1000000));
    }
    const int due = oot_tex_compact_due(&compact, compact_gap, now);
    compact_calls++, compact_yes += due;
    /* (with a gap, every 3,600 asks: how many rounds the manager was let ask for) */
    if (compact_gap != 0 && compact_calls % 3600 == 0)
        hos_log("tex: the game's texture heap: %lld compaction rounds asked for in %lld frames without one running",
                compact_yes, compact_calls);
    ReleaseSRWLockExclusive(&compact_lock);
    return due;
}

/* (relink, issues 47 and 72: the striped ground) nx2/oot_tex_move.py calls this right before each copy of the compaction: the
   texture stored at [from, from + size) is about to be copied to `to` with the CPU and made again there. What the GPU drew
   into textures of that range is only in the renderer's images: it is written back into their memory first (the back end's
   answer to a remapping of virtual pages, which is the same need), so the copy carries the texels. A range with no such
   texture costs one list lookup. HOS_TEX_MOVE_FLUSH=0: not told (the stripes come back), 2: the first 200 moves are logged. */
void rx_nvn_vmap_changing(uint64_t gpu, uint64_t size);   /* (host/rx_backend.c; a pool's GPU address is its memory's) */

static int tm_mode = -1;
static unsigned long tm_moves;
static uint64_t tm_bytes;

void hos_tex_moving(uint64_t from, uint64_t size, uint64_t to) {
    if (tm_mode < 0) {
        const char *e = getenv("HOS_TEX_MOVE_FLUSH");
        tm_mode = e && *e ? atoi(e) : 1;
        hos_log("tex: textures the heap's compaction moves are %s", tm_mode ? "written back from the GPU's images first" : "copied as their memory is (HOS_TEX_MOVE_FLUSH=0)");
    }
    tm_moves++, tm_bytes += size;
    if (tm_mode == 2 && tm_moves <= 200)
        hos_log("tex: move %#llx -> %#llx, %llu KB", (unsigned long long)from, (unsigned long long)to, (unsigned long long)(size >> 10));
    if (tm_moves % 2000 == 0)
        hos_log("tex: the heap's compaction has moved %lu textures (%llu MB)", tm_moves, (unsigned long long)(tm_bytes >> 20));
    if (tm_mode && from && size && size < (1ull << 31)) rx_nvn_vmap_changing(from, size);
}
