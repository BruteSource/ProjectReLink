/* (relink, T7) What the game module holds beside nx2's lifted C and its runtime (the generated a64_rt.c, nx2/rtgen.py) for the
   runtime's one table (builder/rt/a64_module.c, ls_game_module; host/game_module.c reads it): the GPU page bitmap the lifted
   stores read (host/mark_bitmap.c sets it, through the table) and the replace sites' callee. Compiled against the runtime's
   model (builder/rt/a64.h, without A64_RUNTIME: the module's side), as builder/rt/a64_rt.c defines the same; nx2's a64_rt.c
   has the rest (a64_lookup, a64_icall, a64_dirty), whose layout and names the runtime's model shares (nx2/rtgen.py
   CTX_LAYOUT). */
#include "a64.h"

uint8_t a64_gpu_pages[A64_DIRTY_PAGES / 8];   /* (a bit a page: A64_MARK_BITMAP) */

/* The replace sites' callee: the address a replaced function would have run, which a site's host function may call
   (hos_site_callee_get, through the table). One per thread, as the calls are */
_Thread_local uint64_t hos_site_callee;
uint64_t a64_site_callee_get(void) { return hos_site_callee; }
void a64_site_callee_set(uint64_t callee) { hos_site_callee = callee; }
