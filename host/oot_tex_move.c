/* (relink) A texture the texture heap's compaction moves is written back from the GPU first (issues 47 and 72): the lifted
   compaction steps call hos_tex_moving right before each copy (nx2/oot_tex_move.py has the places and why). A texture the
   GPU drew (the terrain's tiles) has its texels in the renderer's image only; copied as its memory was, the ground turned to
   stripes after some minutes of play. The renderer writes what the GPU drew in [from, from + size) back into that memory
   first, as it does before virtual pages are remapped (rx_nvn_vmap_changing).
   HOS_TEX_MOVE_FLUSH=0: copied as the memory is; 2: also logs the first 200 moves. */
#include "hos.h"
#include "../gpu/vk/compat/relink_env.h"   /* (env_int: the switches' one rule) */
#include <stdint.h>

void rx_nvn_vmap_changing(uint64_t gpu, uint64_t size);   /* (host/rx_backend.c; a pool's GPU address is its memory's) */

static int tm_mode = -1;
static unsigned long tm_moves;
static uint64_t tm_bytes;

void hos_tex_moving(uint64_t from, uint64_t size, uint64_t to) {
    if (tm_mode < 0) {
        tm_mode = env_int("HOS_TEX_MOVE_FLUSH", 1);
        hos_log("tex: textures the heap's compaction moves are %s",
                tm_mode ? "written back from the GPU's images first" : "copied as their memory is (HOS_TEX_MOVE_FLUSH=0)");
    }
    tm_moves++, tm_bytes += size;
    if (tm_mode == 2 && tm_moves <= 200)
        hos_log("tex: move %#llx -> %#llx, %llu KB", (unsigned long long)from, (unsigned long long)to,
                (unsigned long long)(size >> 10));
    if (tm_moves % 2000 == 0)
        hos_log("tex: the heap's compaction has moved %lu textures (%llu MB)", tm_moves, (unsigned long long)(tm_bytes >> 20));
    if (tm_mode && from && size && size < (1ull << 31)) rx_nvn_vmap_changing(from, size);
}
