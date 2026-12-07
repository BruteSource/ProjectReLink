/* Horizon OS layer, native host: process start and boot.

   What rtld and nn::init::Start do on hardware (see ports/zelda-totk/PORT.md, "How the game starts"), done here:
   map the guest window, load the relocated image (nx_image.py already linked it), make this host thread the
   guest main thread, run every module's DT_INIT in rtld's order (the SDK crt's _init: TLS registration with musl,
   then the module's constructors), then nninitStartup and nnMain.

   Usage: <game>.exe [image.bin] [--romfs <dir>] [--user <dir>] [--trace] [--prepare-shaders] [--compile-shaders all|most]
   Environment: HOS_TRACE=1 (log HLE calls), HOS_MEMORY_MB (memory the game is told it has),
                HOS_NVN_CONTINUE=1 (go on past nvnBootstrapLoader). */
#include "hos.h"
#include "romfs.h"
#include "romfs_index.h"
#ifdef TRACY_ENABLE
#include "hos_tracy.h"
#endif
#ifdef TRACY_ENABLE
/* (RELINK_TRACY: the profiler's client, started by the game's main: host/hos_tracy.h) */
int hos_tracy_started;
void hos_tracy_start(void) {
    ___tracy_startup_profiler();
    hos_tracy_started = 1;
}
#endif
#ifndef RELINK_ENV_H   /* (env_on: the switches' one rule) */
#include "../gpu/vk/compat/relink_env.h"
#endif
#include "hos_paths.h"
#include "../game/game.h"   /* (the game's hooks: its start, its folder's layout, the mods, the widescreen picture) */
#include "sandbox.h"        /* (the process sandbox: hos_sandbox_start in main, hos_sandbox_log in game_main) */
#include "options_path.h"
#include "save_dir.h"       /* (the profile's saves/: the run's save folder, refused at the start when unusable) */
#include "start_timeline.h"   /* (the start-up timeline's marks) */
#include "builder_channel.h"   /* (the builder's channel: the game runs only with one) */
#include "prepare_args.h"   /* (the supervised --prepare-shaders run's arguments) */
#include "hos_wide_size.h"   /* (the widescreen picture's size, shared with the Insert menu) */
#include "game_settings.h"   /* (the Aspect ratio as the run started: HOS_SETTING_START) */
#include "ws_floor.h"        /* (the game's memory kept in RAM: HOS_WS_FLOOR_MB) */
#include "../gpu/vk/vk_api.h"
#include "relink_profile.h"
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
const char *hos_version(void);   /* (host/version.c: the one file builder/crates/build-compile gives the version to) */
#ifndef RELINK_VERSION   /* (a test that cuts a piece of this file out may give its own) */
#define RELINK_VERSION hos_version()
#endif
#ifndef RELINK_VERSION
#define RELINK_VERSION RELINK_VERSION
#endif

#if defined(_WIN32) || defined(__EMSCRIPTEN__)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#else
#include <windows.h>   /* (linux: host/posix's) */
#include <sys/mman.h>
#ifdef __linux__
#include <dirent.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/sendfile.h>
#include <sys/sysinfo.h>
#endif
#include <fcntl.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <sys/stat.h>
#endif
#include "steam_shader_env.h"
#include "hos_atomic_file.h"   /* (the files the saves' move copies, saves-moved.txt and the stand-ins' clean-up: whole or not at all) */
/* (linux) the separator of the paths the executable's folder is joined with */
#ifdef _WIN32
#define SEP 92
#define SEP_S "\\"
#else
#define SEP '/'
#define SEP_S "/"
#endif


#ifdef A64_MEM_ZERO
/* web: guest address = wasm address; the guest window is wasm memory below the host's data (-sGLOBAL_BASE) */
extern char __global_base;
uint64_t hos_space_end;
#define GUEST_SPACE (hos_space_end)
#else
#define GUEST_SPACE HOS_GUEST_SPACE
#endif
#define IMAGE_BASE hos_image_base   /* (the lift's: Eden's layout) */

#ifdef _WIN32
static void no_power_throttling(void) {
    if (env_on("HOS_POWER_THROTTLING")) return;
    typedef BOOL(WINAPI * SetInfo)(HANDLE, int, LPVOID, DWORD);
    SetInfo set = (SetInfo)(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "SetProcessInformation");
    if (!set) return;
    struct { ULONG version, control, state; } s = {1, 0x1 | 0x4, 0};
    if (!set(GetCurrentProcess(), 4, &s, sizeof s)) {
        s.control = 0x1;
        set(GetCurrentProcess(), 4, &s, sizeof s);
    }
}
#endif

/* (relink) HOS_PROCESS_PRIORITY=0 normal, 1 above normal (default), 2 high: the process's own priority class while it runs (Windows puts
   it back when it exits). The game's threads run at the normal level, as the foreground window's threads do, and Windows raises
   those for a while on their window's events: on the terrace the 40-90 ms stalls came with another app's interface busy
   (its renderer 53 % of a core in the seconds with a stall against 6 % otherwise, hs205), the game's threads waiting, its
   render thread pinned to one core */
#ifdef _WIN32
static void process_priority(void) {
    const int level = env_int("HOS_PROCESS_PRIORITY", 1);   /* (above normal by default since hs206-hs209, the same route alternated: frames >= 40 ms
                                             6 and 7 against 17 and 10, gaps >= 28 ms 23 and 21 against 34 and 27, the terrace's
                                             repeats 0.51 and 0.36 a second against 0.65 and 0.55) */
    const DWORD cls = level >= 2 ? HIGH_PRIORITY_CLASS : level == 1 ? ABOVE_NORMAL_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS;
    if (level > 0 && SetPriorityClass(GetCurrentProcess(), cls)) hos_log("process priority class: %s", level >= 2 ? "high" : "above normal");
    /* (relink, HOS_GPU_PRIORITY=<n>, experiment; unset or 0: left alone) the process's class in the GPU's own scheduler, which
       is apart from the CPU's: 1 above normal, 2 high (never realtime: it needs a privilege and can starve the desktop). The
       game's GPU work then goes before the desktop's and other windows' when both wait for the card */
    const int glevel = env_int("HOS_GPU_PRIORITY", 0);
    if (glevel > 0) {
        HMODULE gdi = LoadLibraryA("gdi32.dll");
        typedef LONG (WINAPI *SetClass)(HANDLE, int);
        SetClass set = gdi ? (SetClass)(void *)GetProcAddress(gdi, "D3DKMTSetProcessSchedulingPriorityClass") : NULL;
        const LONG st = set ? set(GetCurrentProcess(), glevel >= 2 ? 4 : 3) : -1;   /* (the classes: 2 normal, 3 above, 4 high) */
        hos_log("GPU scheduling class: %s (%s)", glevel >= 2 ? "high" : "above normal", st == 0 ? "set" : "refused");
    }
}

/* (relink) A floor under the game's working set. On a 16 GB PC the game alone pages (available RAM ~0.9 GB, up to 14 000 page
   reads a second, bench 20/11); with another program holding 3 GB (touching it every 2 s), Windows trimmed the game's working
   set to 0.8-1 GB in Hyrule Field: 49, 53 and 12 frames shown late in 65 s against 2, 3 and 3 with a soft minimum of 6 GB
   (alternated runs); the Market 41, 48, 31 against 34, 36, 21. (The longest frames, 250-580 ms against ~30, came with a burst
   of ~700 texture uploads ~34 s into the Field that some runs had and others not: not claimed for the minimum.) A soft minimum (QUOTA_LIMITS_HARDWS_MIN_DISABLE) is a target the memory manager trims the game down to
   only when memory is short, not a lock: other programs are trimmed first.
   OFF BY DEFAULT: where the memory is really short it LOSES THE GPU. Bench, RAM taken away by a program that locks it (never
   paged, as memory nothing can give back): 8 GB locked, a 3 GB minimum: 2 runs of 2 lost the GPU ("submit failed (-4)") or
   stopped; 5 GB locked, a 6 GB minimum (what the default was on 16 GB): 2 of 2 lost the GPU; without the minimum 0 of 6, as
   badly as they stuttered. HOS_WS_MIN_MB=<n>: that many MB, for a PC known to have room (0 or unset: none) */
static void working_set_floor(void) {
    MEMORYSTATUSEX ms = {sizeof ms};
    const uint64_t ram_mb = GlobalMemoryStatusEx(&ms) ? ms.ullTotalPhys >> 20 : 0;
    const char *e = getenv("HOS_WS_MIN_MB");
    const uint64_t mb = e ? (uint64_t)atoll(e) : 0;
    if (!mb || mb >= ram_mb) return;
    HANDLE tok;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) {   /* (raising the minimum needs it) */
        TOKEN_PRIVILEGES tp = {1};
        if (LookupPrivilegeValueA(NULL, "SeIncreaseWorkingSetPrivilege", &tp.Privileges[0].Luid)) {
            tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
            AdjustTokenPrivileges(tok, FALSE, &tp, 0, NULL, NULL);
        }
        CloseHandle(tok);
    }
    const SIZE_T lo = (SIZE_T)(mb << 20), hi = (SIZE_T)((mb + 4096) << 20);
    const BOOL ok = SetProcessWorkingSetSizeEx(GetCurrentProcess(), lo, hi, QUOTA_LIMITS_HARDWS_MIN_DISABLE | QUOTA_LIMITS_HARDWS_MAX_DISABLE);
    hos_log("working set: a soft minimum of %llu MB (of %llu MB of RAM; HOS_WS_MIN_MB=0: none): %s", (unsigned long long)mb,
            (unsigned long long)ram_mb, ok ? "set" : "refused");
}
#endif

#ifdef _WIN32
/* (relink) The game's memory kept in RAM under memory pressure: a soft working-set minimum (host/ws_floor.h, HOS_WS_FLOOR_MB) */
static void ws_floor(void) {
    uint64_t mb, ram_mb;
    unsigned long err;
    /* (system/memory-settings:ws_floor_mb, HOS_WS_FLOOR_MB's: 0 Auto, n + 1 n MB, as the switch's text ws_floor_mb reads) */
    const int set = HOS_SETTING_START(ws_floor_mb, 0);
    char asked[16];
    if (set > 0) snprintf(asked, sizeof asked, "%d", set - 1);
    const int r = ws_floor_apply(set > 0 ? asked : NULL, &mb, &ram_mb, &err);
    if (r > 0)
        hos_log("mem: the working set's minimum is %llu MB of the PC's %llu MB: Windows keeps that much of the game in RAM before "
                "it trims below it (HOS_WS_FLOOR_MB=0: Windows' own)", (unsigned long long)mb, (unsigned long long)ram_mb);
    else if (!r)
        hos_log("mem: the working set's minimum is Windows' own (HOS_WS_FLOOR_MB=0)");
    else
        hos_log("mem: a working set minimum of %llu MB was refused (error %lu): Windows' own stays", (unsigned long long)mb, err);
}
#endif

int hos_game_is_mkw(void) { return !strcmp(hos_main_build_id, "d00e4f399e411d0613aa8d26b1c02fef"); }

/* nn_fs.c */
extern const char *hos_romfs_dir, *hos_user_dir;

/* HOS_LARGE_PAGES=1 (experiment): the guest window in 2 MB pages, for fewer TLB misses (the game touches hundreds of MB
   of scattered heap; 4 KB pages cover only ~12 MB of it in the CPU's TLB). The whole window is then physical memory at
   once (4 GB, locked), and Windows needs the account to hold "Lock pages in memory" (SeLockMemoryPrivilege, Local
   Security Policy > User Rights Assignment; log off and on after): without it this logs why and uses normal pages. */
int hos_large_pages;   /* (hos_mem.c: freed pages are not discarded then) */
#if defined(_WIN32) && !defined(A64_MEM_ZERO)
#pragma comment(lib, "advapi32.lib")   /* (the token privilege calls) */
static void *reserve_large(SIZE_T size) {
    HANDLE token;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) return NULL;
    TOKEN_PRIVILEGES tp = {0};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    const BOOL looked = LookupPrivilegeValueA(NULL, "SeLockMemoryPrivilege", &tp.Privileges[0].Luid);
    const BOOL adjusted = looked && AdjustTokenPrivileges(token, FALSE, &tp, 0, NULL, NULL);
    const DWORD err = GetLastError();
    CloseHandle(token);
    if (!adjusted || err == ERROR_NOT_ALL_ASSIGNED) {
        hos_log("mem: HOS_LARGE_PAGES: this account does not hold SeLockMemoryPrivilege (\"Lock pages in memory\"): "
                "normal pages");
        return NULL;
    }
    const SIZE_T large = GetLargePageMinimum();
    if (!large || size % large) return NULL;
    void *p = VirtualAlloc((void *)A64_HOST_BASE, size, MEM_RESERVE | MEM_COMMIT | MEM_LARGE_PAGES, PAGE_READWRITE);
    if (!p) hos_log("mem: HOS_LARGE_PAGES: %llu MB of large pages not available (error %lu): normal pages",
                    (unsigned long long)(size >> 20), GetLastError());
    return p;
}
#endif

#if !defined(_WIN32) && !defined(A64_MEM_ZERO)
extern int hos_guest_memfd;   /* (below) */
#endif
/* The guest window lives at the constant A64_HOST_BASE (rt/a64.h), so lifted code never loads its base. */
static int reserve_guest(void) {
#if defined(A64_MEM_ZERO)
    hos_space_end = (uint64_t)(uintptr_t)&__global_base & ~0xFFFFULL;
    return hos_space_end >= (1ULL << 30);
#elif defined(_WIN32)
    /* Committed but untouched pages cost no physical memory. Not write-watched: lifted stores and host writes mark
       their pages themselves (the soft write watch, rt/a64.h A64_MARK), and the renderer reads those marks. */
    if (env_on("HOS_LARGE_PAGES") && reserve_large(GUEST_SPACE) == (void *)A64_HOST_BASE) {
        hos_large_pages = 1;
        hos_log("mem: the guest window is in large pages (%llu MB)", (unsigned long long)(GUEST_SPACE >> 20));
        return 1;
    }
    /* mkw-recomp: 512 GB reserved, committed as the runtime hands memory out (hos_commit) or on first touch */
    void hos_commit_init(void);
    hos_commit_init();
    return VirtualAlloc((void *)A64_HOST_BASE, GUEST_SPACE, MEM_RESERVE, PAGE_NOACCESS) == (void *)A64_HOST_BASE;
#else
    /* (linux) the whole window readable and writable at once, its pages made as they are first touched (no commit
       step: MAP_NORESERVE). Decommitting is madvise (host/posix/win32_posix.c VirtualFree): the pages read as zero. */
    void hos_commit_init(void);
    hos_commit_init();   /* (the crash report) */
    /* The window is a memfd's, shared, so the Vulkan back end can hand the GPU the game's own pages as a dma-buf
       (udmabuf, gpu/vk/vk_memory.cpp import_dma_buf) instead of a host pointer: amdgpu checks every page of a host-pointer
       import again at each command submission, 15-45 ms a submission in Kokiri Forest. Pages of a shared mapping are freed
       with MADV_REMOVE, not MADV_DONTNEED (hos_posix_guest_discard). HOS_GUEST_MEMFD=0: anonymous memory, as before */
    {
        /* (only where /dev/udmabuf can be opened: a shared mapping's pages cannot be host-pointer imports (RADV:
           VK_ERROR_INVALID_EXTERNAL_HANDLE), so a pool udmabuf refused would be no import at all. A pool larger than udmabuf's
           size_limit_mb (64 MB unless raised) is imported as several dma-bufs bound into one sparse buffer, so no setting is
           needed. system/memory-settings:guest_memfd On (HOS_GUEST_MEMFD=1): the memfd all the same; Off (=0): anonymous) */
        const int asked = HOS_SETTING_START(guest_memfd, 0);   /* (0 Auto, 1 Off, 2 On) */
        int usable = 0;
        {
            const int u = open("/dev/udmabuf", O_RDWR | O_CLOEXEC);
            if (u < 0 && (errno == EACCES || errno == EPERM)) {
                const int err = errno;
                static int warned;
                if (!warned) {
                    warned = 1;
                    const char *warning = "WARNING: /dev/udmabuf permission denied; GPU imports may be slower, especially on AMD/RADV. "
                        "Ask your administrator for access via its device group or a device-specific udev rule "
                        "(see https://github.com/pixl27/ProjectReLink, udmabuf). Do not run the game as root.";
                    hos_log("%s (%s)", warning, strerror(err));
                }
            }
            if (u >= 0) {
                close(u);
                /* usable whatever size_limit_mb says: the renderer reads the limit itself and takes udmabuf's
                   default, 64 MB, when it can't (gpu/vk/vk_memory.cpp import_dma_buf), and a limit too small only makes more
                   dma-bufs. A Flatpak's or Steam's container shows /dev/udmabuf but not /sys/module */
                FILE *f = fopen("/sys/module/udmabuf/parameters/size_limit_mb", "r");
                if (f)
                    fclose(f);
                else
                    hos_log("mem: udmabuf's size_limit_mb cannot be read (in a container?): its default, 64 MB, assumed");
                usable = 1;
            }
            if (!usable && !asked)
                hos_log("mem: guest memory stays host-pointer imports for the GPU (slow submissions on AMD): "
                        "/dev/udmabuf cannot be opened");
        }
        if (asked ? asked == 2 : usable) {
            const int fd = (int)syscall(SYS_memfd_create, "relink-guest", 1u /* MFD_CLOEXEC */ | 2u /* MFD_ALLOW_SEALING */);
            if (fd >= 0 && ftruncate(fd, (off_t)GUEST_SPACE) == 0) {
                fcntl(fd, 1033 /* F_ADD_SEALS */, 0x0002 /* F_SEAL_SHRINK */ | 0x0004 /* F_SEAL_GROW */);
                void *p = mmap((void *)A64_HOST_BASE, GUEST_SPACE, PROT_READ | PROT_WRITE,
                               MAP_SHARED | MAP_FIXED_NOREPLACE | MAP_NORESERVE, fd, 0);
                if (p == (void *)A64_HOST_BASE) {
                    hos_guest_memfd = fd;
                    hos_log("mem: the guest window is a memfd's (%d), shared with the GPU as dma-bufs", fd);
                    return 1;
                }
                if (p != MAP_FAILED) munmap(p, GUEST_SPACE);
            }
            if (fd >= 0) close(fd);
            hos_log("mem: no memfd for the guest window (errno %d): anonymous memory", errno);
        }
    }
    if (mmap((void *)A64_HOST_BASE, GUEST_SPACE, PROT_READ | PROT_WRITE,
             MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE | MAP_NORESERVE, -1, 0) != (void *)A64_HOST_BASE)
        return 0;
    /* no transparent huge pages in the guest window: the renderer imports its pools as userptr memory, and every
       collapse khugepaged makes in them changes their mappings, which the kernel answers by pinning the pages again at the
       next submission: ~250 ms a submit on RADV while the GPU sits idle. HOS_THP=1: allowed */
    if (!env_on("HOS_THP")) madvise((void *)A64_HOST_BASE, GUEST_SPACE, MADV_NOHUGEPAGE);
#ifdef __linux__
    /* (HOS_NO_THP=1, experiment: none outside the window either. With THP "always" 400-450 MB of the host heap's and the binary's bss are huge
       pages, each resident whole when any of its 2 MB is touched) */
    if (env_on("HOS_NO_THP")) prctl(PR_SET_THP_DISABLE, 1, 0, 0, 0);
#endif
    return 1;
#endif
}

#if !defined(_WIN32) && !defined(A64_MEM_ZERO)
/* the guest window's memfd for the Vulkan back end (-1: anonymous memory), and freeing guest pages so that
   they read as zero again on either kind of mapping */
int hos_guest_memfd = -1;
int hos_posix_guest_memfd(void) { return hos_guest_memfd; }
int hos_posix_guest_discard(void *p, size_t n) {
    return madvise(p, n, hos_guest_memfd >= 0 ? MADV_REMOVE : MADV_DONTNEED);
}
/* (relink) [p, p + n) of the window zeroed where the memfd holds pages only: a hole already reads as zero, and a memset across
   it made the kernel give it a page, zeroed, just as the guest frees it (the pages under an import, kept and zeroed:
   hos_guest_zero). 0 when done; -1 when the window is no memfd, the range is not in it or the first seek failed: the caller
   zeroes it whole. A seek failing further on zeroes the rest whole. The caller marks the range (HOS_WRITTEN).
   tests/test_guest_zero_pages.py */
int hos_posix_guest_zero_pages(void *p, size_t n) {
    if (hos_guest_memfd < 0 || (uint8_t *)p < (uint8_t *)A64_MEM) return -1;
    const uint64_t lo = (uint64_t)((uint8_t *)p - (uint8_t *)A64_MEM);
    if (lo > GUEST_SPACE || (uint64_t)n > GUEST_SPACE - lo) return -1;
    const uint64_t hi = lo + (uint64_t)n;
    for (uint64_t at = lo; at < hi;) {
        const off_t d = lseek(hos_guest_memfd, (off_t)at, SEEK_DATA);
        if (d < 0) {
            if (errno == ENXIO) break;   /* (no data at or after it: holes to the end) */
            if (at == lo) return -1;
            memset((uint8_t *)A64_MEM + at, 0, (size_t)(hi - at));
            break;
        }
        if ((uint64_t)d >= hi) break;
        const off_t h = lseek(hos_guest_memfd, d, SEEK_HOLE);   /* (the file's end counts as a hole) */
        const uint64_t end = h > d && (uint64_t)h < hi ? (uint64_t)h : hi;
        memset((uint8_t *)A64_MEM + (uint64_t)d, 0, (size_t)(end - (uint64_t)d));
        at = end;
    }
    return 0;
}
#endif

/* The guest window, for the renderer (MkwVkHost.guest_base and guest_size, host/rx_backend.c). */
uint8_t *hos_guest_base(void) { return A64_MEM; }
uint64_t hos_guest_size(void) { return GUEST_SPACE; }

/* Call guest code at `addr` as a fresh call from the top of the main thread's stack, with whatever arguments the
   caller put in x0-x7 (call_guest clears x0 and x1 first; call_guest_args keeps them). */
static void call_guest_args(Ctx *c, uint64_t addr, uint64_t sp, const char *what) {
    A64Fn f = hos_game_lookup(addr);
    if (!addr || !f) hos_fatal(c, "%s: no function at %#llx", what, (unsigned long long)addr);
    hos_log("boot: %s (%#llx)", what, (unsigned long long)addr);
    c->x[30] = 0;
    c->x[31] = sp;
    void hos_mem_checkpoint(const char *what);
    hos_mem_checkpoint(what);
    f(c);
}
static void call_guest(Ctx *c, uint64_t addr, uint64_t sp, const char *what) {
    c->x[0] = c->x[1] = 0;
    call_guest_args(c, addr, sp, what);
}

/* relink_env.txt beside the game: NAME=VALUE lines set as environment variables before anything reads them, for the
   switches players are asked to test (RX_VK_NOOPT and the rest). Lines starting with # are notes. On Linux this runs
   before the window, so HOS_HEADLESS and HOS_WINDOW_SIZE are already set when the window is made.
   HOS_ENV_FILE=<path> reads that file instead: a scripted or A/B test run brings its own switches and leaves the
   player's relink_env.txt as it is.
   (relink) relink_env.txt is a file players pass around, so it sets only the game's own switches (RX_, HOS_,
   RELINK_, EDEN_, NVN_ and SDL_ names), never HOS_ENV_FILE, HOS_CONTROL_PEER_SID or SDL's library override, and no
   value that is a path but RX_VK_DLSS_DIR's: the system's variables (the Vulkan loader's layers, PATH and the like) can
   load code, and the dump switches write files where they name. The file HOS_ENV_FILE names sets anything. */
static int env_line_allowed(const char *name, const char *value) {
    static const char *const prefixes[] = {"RX_", "HOS_", "RELINK_", "EDEN_", "NVN_", "SDL_"};
    int ok = 0;
    for (size_t i = 0; i < sizeof prefixes / sizeof *prefixes; i++) ok |= !strncmp(name, prefixes[i], strlen(prefixes[i]));
    if (!ok || !strcmp(name, "HOS_ENV_FILE") || !strcmp(name, "SDL_DYNAMIC_API")) return 0;
    /* (relink) nor HOS_CONTROL_PEER_SID: it lets one more account into the control bridge's pipe (host/control.c), so a
       shared file would let another user of this PC steer the game and read its memory. The environment still sets it */
    if (!strcmp(name, "HOS_CONTROL_PEER_SID")) return 0;
    /* (relink) nor the libraries SDL loads by name (SDL_VULKAN_LIBRARY, SDL_OPENGL_LIBRARY, SDL_VIDEO_GL_DRIVER,
       SDL_VIDEO_EGL_DRIVER...): a bare file name is looked for beside the game and in the current folder on Windows */
    if (!strncmp(name, "SDL_", 4) && (strstr(name, "_LIB") || strstr(name, "GL_DRIVER"))) return 0;
    for (const char *p = name; *p; p++)
        if (!((*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_')) return 0;
    /* (relink) the switches that name a file to write or a folder take no value here, not even a bare name: one
       resolves in the game's folder (HOS_SAMPLE_FILE=relink_vk.dll emptied the renderer) */
    const size_t nl = strlen(name);
    int names_file = (nl > 5 && (!strcmp(name + nl - 5, "_FILE") || !strcmp(name + nl - 4, "_DIR"))) ||
                     !strcmp(name, "RX_VK_FRAME_LOG") || !strcmp(name, "HOS_PRESENT_TRACE");
    /* (relink) and the test switches whose value is a file or folder under another name (HOS_AUDIO_DUMP=image.bin
       overwrote the game's image), or that press buttons and menu keys on a timer (a shared file erased a save from
       the file select) */
    static const char *const by_name[] = {
        "HOS_AUDIO_DUMP", "HOS_AUDIO_WB_DUMP", "HOS_SHADER_DUMP", "HOS_FS_OVERLAY", "HOS_INPUT_LIVE",
        "HOS_INPUT_SCRIPT", "HOS_SAMPLE_ALL", "HOS_SLOW_FRAMES", "HOS_CHAIN", "HOS_WATCH", "HOS_CRASH_TEST", "RELINK_BUILDER_HOME", "RX_VK_SHOTS", "RX_VK_SHOT_GO",
        "RX_VK_FRAMELOG", "RX_VK_HANG_DUMP", "RX_VK_DUMP", "RX_VK_DUMP_SPV", "RX_VK_DUMP_MESH_SPV", "RX_VK_DUMP_STAGES",
        "RX_VK_DUMP_FAILED", "RX_VK_IR", "RX_VK_MENU_SCRIPT"};
    for (size_t i = 0; i < sizeof by_name / sizeof *by_name; i++) names_file |= !strcmp(name, by_name[i]);
    /* RX_VK_DLSS_DIR: a folder on this PC, not a share (\\server\x or //server/x) or a device path */
    if (!strcmp(name, "RX_VK_DLSS_DIR"))
        return !((value[0] == '\\' || value[0] == '/') && (value[1] == '\\' || value[1] == '/'));
    if (names_file) return 0;
    const int drive = ((value[0] | 0x20) >= 'a' && (value[0] | 0x20) <= 'z' && value[1] == ':');
    return !strpbrk(value, "/\\") && !drive && value[0] != '~' && strcmp(value, ".") && strcmp(value, "..");
}
/* (relink, issue 7) what the file gave, for the log's second line: a player could not tell whether the file was read
   ("idk if it's doing something or not"). Kept here: the log is opened after the file is read */
static char relink_env_note[1024];
static void load_relink_env(void) {
    char path[MAX_PATH + 32];
    const char *other = getenv("HOS_ENV_FILE");
    FILE *f = NULL;
    if (other && *other) {
        snprintf(path, sizeof path, "%s", other);
        f = fopen(path, "r");
    } else {
        DWORD n = hos_game_path_a(path, MAX_PATH);
        while (n && path[n - 1] != 92 && path[n - 1] != 47) n--;
        memcpy(path + n, "relink_env.txt", sizeof "relink_env.txt");
        f = fopen(path, "r");
        /* (Notepad with the extensions hidden saves "relink_env.txt" as relink_env.txt.txt: taken too) */
        if (!f) memcpy(path + n, "relink_env.txt.txt", sizeof "relink_env.txt.txt"), f = fopen(path, "r");
    }
    if (!f) {
        snprintf(relink_env_note, sizeof relink_env_note, "env: no relink_env.txt beside the game (none read)");
        return;
    }
    const char *base = path + strlen(path);
    while (base > path && base[-1] != 92 && base[-1] != 47) base--;
    int used = snprintf(relink_env_note, sizeof relink_env_note, "env: %s read:", base), count = 0;
    /* The environment the game was started with wins over the file: a switch set for one launch (HOS_FULLSCREEN=0 in a
       shell, a script's RX_VK_PACE=1) beats the same name saved in the file. The file's own later lines still replace its
       earlier ones: the names it set are kept here (for the whole run: a second read sets them again), so they are not taken
       for the environment's */
    static char from_file[256][128];   /* (names of up to 127 characters; a file with more names than this has its later
                                          lines for the names past it taken as the environment's, logged as left out) */
    static int from_file_n;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char *s = line;
        if ((unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF) s += 3;   /* (Notepad's BOM) */
        while (*s == ' ' || *s == 9) s++;
        size_t len = strlen(s);
        while (len && (s[len - 1] == 10 || s[len - 1] == 13 || s[len - 1] == ' ' || s[len - 1] == 9)) s[--len] = 0;
        if (!len || *s == '#' || !strchr(s, '=')) continue;
        char *eq = strchr(s, '=');
        *eq = 0;
        /* a note after the value ("HOS_AUDIO=0  # mute"): cut at a '#' that follows a space or a tab, and the spaces
           before it, so the note is not read as part of the value (where 0 once read as off, "0  # mute" would read
           as on) */
        for (char *v = eq + 1; *v; v++)
            if (*v == '#' && v > eq + 1 && (v[-1] == ' ' || v[-1] == 9)) {
                *v = 0;
                while (v > eq + 1 && (v[-1] == ' ' || v[-1] == 9)) *--v = 0;
                break;
            }
        if (!(other && *other) && !env_line_allowed(s, eq + 1)) {
            fprintf(stderr, "env: relink_env.txt: %s left out (only the game's switches, and no paths, are taken from it)\n", s);
            if (used > 0 && used < (int)sizeof relink_env_note - 1)   /* (relink: in the log's note too) */
                used += snprintf(relink_env_note + used, sizeof relink_env_note - (size_t)used,
                                 " (%s left out: only the game's switches, and no paths)", s);
            continue;
        }
        if (used > 0 && used < (int)sizeof relink_env_note - 1)
            used += snprintf(relink_env_note + used, sizeof relink_env_note - (size_t)used, " %s=%s", s, eq + 1);
        count++;
        int ours = 0;
        for (int i = 0; i < from_file_n && !ours; i++) ours = !strcmp(from_file[i], s);
        if (!ours && getenv(s)) {
            fprintf(stderr, "env: %s: %s left out (set in the environment, which goes first)\n",
                    other && *other ? "HOS_ENV_FILE" : "relink_env.txt", s);
            continue;
        }
        if (!ours && from_file_n < (int)(sizeof from_file / sizeof *from_file) && strlen(s) < sizeof from_file[0])
            strcpy(from_file[from_file_n++], s);
#ifdef _WIN32
        *eq = '=';
        _putenv(s);
#else
        setenv(s, eq + 1, 1);
#endif
    }
    fclose(f);
    if (!count && used > 0 && used < (int)sizeof relink_env_note - 1)
        snprintf(relink_env_note + used, sizeof relink_env_note - (size_t)used, " no NAME=VALUE line");
}

/* (relink) Started without a builder: ReLink's launcher, RecompLauncher, a shortcut, the tools. The game decides what the
   builder's hello would have said (game_builder_said answers -1 for every key then):
   - the user folder: --user <folder> (the launcher's, made whole against the game folder), else the game folder's user\;
     the saves stay where they always were (user\save\, hos_save_dir_choose's none: the user folder's), never moved;
   - the settings file: HOS_OPTIONS_FILE, else settings.toml in the --user folder, else in the game folder. A
     relink_options.ini beside it is read once into it and left as it is (the game's settings_file OLD_FILES);
   - the process sandbox off unless HOS_SANDBOX says otherwise: the AppContainer is the builder's to make, and the game
     never starts unconfined under its own sandbox's rule (host/sandbox_windows.c). A player's script mods then run with
     the player's rights;
   - relink_env.txt read by the game (load_relink_env), and the log its own file (standalone_log) */
static int standalone;
static char standalone_user[HOS_PATH_CAP], standalone_options[HOS_PATH_CAP];
static int path_absolute(const char *p) {
#ifdef _WIN32
    return p[0] == '\\' || p[0] == '/' || (p[0] && p[1] == ':');
#else
    return p[0] == '/';
#endif
}
static void standalone_start(int argc, char **argv) {
    const char *user = NULL;
    for (int i = 1; i + 1 < argc; i++)
        if (!strcmp(argv[i], "--user")) user = argv[i + 1];
    char dir[HOS_PATH_CAP];
    const DWORD len = hos_game_path_a(dir, HOS_PATH_CAP);
    char *slash = len && len < HOS_PATH_CAP ? strrchr(dir, SEP) : NULL;
    if (slash) slash[1] = 0;
    else dir[0] = 0;
    if (user && *user) snprintf(standalone_user, sizeof standalone_user, "%s%s", path_absolute(user) ? "" : dir, user);
    else snprintf(standalone_user, sizeof standalone_user, "%suser", dir);
    hos_user_dir = standalone_user;
    const char *own = getenv("HOS_OPTIONS_FILE");
    if (own && *own) snprintf(standalone_options, sizeof standalone_options, "%s", own);
    else if (user && *user) snprintf(standalone_options, sizeof standalone_options, "%s" SEP_S "settings.toml", standalone_user);
    else snprintf(standalone_options, sizeof standalone_options, "%ssettings.toml", dir);
    hos_options_standalone(standalone_options);
    const char *sandbox = getenv("HOS_SANDBOX");
    if (!sandbox || !*sandbox) {
#ifdef _WIN32
        _putenv("HOS_SANDBOX=0");
#else
        setenv("HOS_SANDBOX", "0", 1);
#endif
    }
}

/* (relink) The user folder: the builder's choice, said in its hello (build_core::user_folder, every start, confined or
   not: --user, else the working folder's user/ for a game started with an image named, else $XDG_DATA_HOME/relink or
   %APPDATA%\ReLink, an older build's user/ beside the program moved in by the builder first, its journaled move and
   its cut states settled there). The game never moves its saves: a confined game could not, and one place decides.
   Taken before the sandbox (host/sandbox_linux.c, host/sandbox_windows.c): game_main keeps it. Its log lines go to the
   stderr the game was started with: the log is not open yet */
static void user_dir_early(void) {
    static char said[HOS_PATH_CAP];
    if (game_builder_said("user", said, sizeof said) > 0) hos_user_dir = said;
}

/* (relink) What a write of a setting that a kill cut left (host/hos_atomic_file.h), at the start, before the game reads any
   setting: a "<name>.hosnew" beside the setting. language.txt is the game folder's (a game from before wrote it); mouse_sens.txt is the user folder's; the
   settings file is where the builder chose it (host/options_path.c: the profile's, else the game folder's). */
static void recover_writes(void) {
    char path[HOS_PATH_CAP];
    const DWORD len = hos_game_path_a(path, HOS_PATH_CAP);
    char *slash = len ? strrchr(path, SEP) : NULL;
    if (slash) {
        snprintf(slash + 1, (size_t)(path + HOS_PATH_CAP - slash - 1), "%s", hos_organized_build() ? "config/language.txt" : "language.txt");
        hos_atomic_remove_stale(path);
    }
    if (hos_options_file()[0]) hos_atomic_remove_stale(hos_options_file());
    snprintf(path, sizeof path, "%s" SEP_S "mouse_sens.txt", hos_user_dir);
    hos_atomic_remove_stale(path);
}


float hos_aspect_ratio = 0;   /* (the window's default shape: host/display.c) */
float hos_screen_ratio = 0;   /* (the main screen's shape, width over height, set before the game's settings are read: 0 none) */
/* (the widescreen system mod, game/mods/widescreen) read by the widescreen hook sites in the game's code; 0: the game's own 16:9 */
volatile uint64_t hos_wide_out, hos_wide_scene;
volatile float hos_wide_ratio, hos_wide_squeeze, hos_wide_margin;
int hos_camera_trace_enabled(void) {
    FILE *marker = fopen("camera-clearance.trace", "rb");
    if (!marker) return 0;
    fclose(marker);
    return 1;
}
/* Swap can keep a small Linux PC from running out of backing storage without keeping it responsive.
   Warn below the existing 10 GiB floor in physical RAM there too; this is not a promise that 10 GiB is enough.
   The game starts anyway, and headless runs only log the warning. Windows keeps its commit-limit check. */
#define HOS_MEMORY_NEEDED_MB 10240ull
/* unified GPU memory: begin */
#if defined(__linux__) && !defined(_WIN32)
/* An AMD APU (a BC-250, a handheld) shares its RAM with the GPU: the BIOS keeps a part of it for the GPU (its "UMA frame
   buffer"), and Linux reports only the rest as RAM. That part is memory the board has, so it counts toward the floor; a
   discrete card's own memory is not system memory and never counts. The kernel says which card is an APU through the
   amdgpu render node's device-info query (Mesa's `is_apu`), and how much it keeps through sysfs. Anything that can't be
   read counts for nothing: the warning stays. The query is written out here (checked against libdrm's header in
   tests/test_low_memory_notice.py) so the build needs no libdrm. */
#ifndef HOS_DRM_SYSFS
#define HOS_DRM_SYSFS "/sys/class/drm"
#define HOS_DRM_DEV "/dev/dri"
#define HOS_DRM_IOCTL ioctl
#endif
struct hos_amdgpu_info { uint64_t return_pointer; uint32_t return_size, query; uint32_t unused[4]; };   /* (drm_amdgpu_info) */
#define HOS_AMDGPU_INFO_REQUEST _IOW('d', 0x40 + 0x05, struct hos_amdgpu_info)   /* (DRM_IOCTL_AMDGPU_INFO) */
#define HOS_AMDGPU_DEV_INFO_QUERY 0x16   /* (AMDGPU_INFO_DEV_INFO) */
#define HOS_AMDGPU_FLAGS_AT 136          /* (where drm_amdgpu_info_device's ids_flags is) */
#define HOS_AMDGPU_FUSION 1ull           /* (AMDGPU_IDS_FLAGS_FUSION: an APU) */
static int amd_apu_node(const char *node) {
    char path[320];
    snprintf(path, sizeof path, HOS_DRM_DEV "/%s", node);
    const int fd = open(path, O_RDWR | O_CLOEXEC);
    if (fd < 0) return 0;
    unsigned char info[HOS_AMDGPU_FLAGS_AT + 8] = {0};   /* (the kernel copies what fits) */
    struct hos_amdgpu_info request = {.return_pointer = (uintptr_t)info, .return_size = sizeof info, .query = HOS_AMDGPU_DEV_INFO_QUERY};
    const int ok = HOS_DRM_IOCTL(fd, HOS_AMDGPU_INFO_REQUEST, &request) == 0;
    close(fd);
    uint64_t flags;
    memcpy(&flags, info + HOS_AMDGPU_FLAGS_AT, sizeof flags);
    return ok && (flags & HOS_AMDGPU_FUSION);
}
static unsigned long long drm_file_number(const char *node, const char *file, int base) {
    char path[400], text[64] = "";
    snprintf(path, sizeof path, HOS_DRM_SYSFS "/%s/device/%s", node, file);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    if (!fgets(text, sizeof text, f)) text[0] = 0;
    fclose(f);
    return strtoull(text, NULL, base);
}
/* (MB: the largest the APUs keep, 0 when there is none) */
static unsigned long long shared_gpu_mb(void) {
    DIR *dir = opendir(HOS_DRM_SYSFS);
    if (!dir) return 0;
    unsigned long long best = 0;
    for (const struct dirent *e; (e = readdir(dir));) {
        if (strncmp(e->d_name, "renderD", 7) || drm_file_number(e->d_name, "vendor", 16) != 0x1002) continue;
        const unsigned long long mb = drm_file_number(e->d_name, "mem_info_vram_total", 10) >> 20;
        if (mb > best && amd_apu_node(e->d_name)) best = mb;
    }
    closedir(dir);
    return best;
}
#endif
/* unified GPU memory: end */
static int memory_notice_text(unsigned long long ram_mb, unsigned long long swap_mb, char *out, size_t cap) {
#if defined(__linux__) && !defined(_WIN32)
    if (ram_mb < HOS_MEMORY_NEEDED_MB) {
        snprintf(out, cap,
                 "This PC has %.1f GiB of RAM and %.1f GiB of swap. ReLink recommends 16 GB of RAM or more; "
                 "the game alone can use more than 13 GiB.\n\n"
                 "Swap can prevent an out-of-memory exit, but heavy swapping can make the game and desktop unresponsive. "
                 "Close other programs before playing. More swap is not a replacement for RAM. The game starts anyway.",
                 ram_mb / 1024.0, swap_mb / 1024.0);
        return 1;
    }
#endif
    if (ram_mb + swap_mb >= HOS_MEMORY_NEEDED_MB) return 0;
    snprintf(out, cap,
             "This PC has %.1f GB of memory and %.1f GB of swap (the page file on Windows). The game needs about %llu GB of the "
             "two together; with less it can close by itself while it loads.\n\nClose other programs, or add swap (on Windows: "
             "let it manage the page file's size), then start the game again. It starts now anyway.",
             ram_mb / 1024.0, swap_mb / 1024.0, HOS_MEMORY_NEEDED_MB / 1024);
    return 1;
}
#ifndef A64_MEM_ZERO
static void memory_notice(void) {
    unsigned long long ram = 0, swap = 0, gpu = 0;   /* (MB; gpu: what an APU keeps for itself, counted with the RAM) */
#ifdef _WIN32
    MEMORYSTATUSEX m = {.dwLength = sizeof m};
    if (!GlobalMemoryStatusEx(&m)) return;
    ram = m.ullTotalPhys >> 20;
    swap = m.ullTotalPageFile > m.ullTotalPhys ? (m.ullTotalPageFile - m.ullTotalPhys) >> 20 : 0;   /* (the commit limit: RAM and page file) */
#elif defined(__linux__)
    struct sysinfo si;
    if (sysinfo(&si)) return;
    ram = ((unsigned long long)si.totalram * si.mem_unit) >> 20, swap = ((unsigned long long)si.totalswap * si.mem_unit) >> 20;
    gpu = shared_gpu_mb();
#else
    return;
#endif
    char text[768], counted[96] = "";
    if (gpu) snprintf(counted, sizeof counted, ", %llu MB the GPU keeps for itself (counted)", gpu);
    if (!memory_notice_text(ram + gpu, swap, text, sizeof text)) {
        hos_log("boot: %llu MB of memory, %llu MB of swap%s", ram, swap, counted);
        return;
    }
#if defined(__linux__) && !defined(_WIN32)
    if (gpu) {
        const size_t used = strlen(text);
        snprintf(text + used, sizeof text - used, "\n\nThat counts the %.1f GiB the integrated GPU keeps for itself (the BIOS's video "
                 "memory setting) with the %.1f GiB of RAM Linux reports.", gpu / 1024.0, ram / 1024.0);
    }
    hos_log("boot: LOW MEMORY: %llu MB of memory, %llu MB of swap%s; below %llu MB of physical RAM: heavy swapping can make "
            "the game and desktop unresponsive (16 GB RAM or more recommended)", ram, swap, counted, HOS_MEMORY_NEEDED_MB);
#else
    hos_log("boot: LOW MEMORY: %llu MB of memory, %llu MB of swap, below the ~%llu MB the game needs", ram, swap, HOS_MEMORY_NEEDED_MB);
#endif
    if (env_on("HOS_HEADLESS")) return;
#ifndef _WIN32
    int hos_sdl_load(void);
    hos_sdl_load();   /* (host/posix MessageBoxA shows it through the SDL already loaded) */
#endif
    MessageBoxA(NULL, text, "ReLink", MB_OK | MB_ICONWARNING);
}
#endif
/* (relink, linux) What driver_env_choose did with the driver's environment, said again in the game's own log once it is open
   (it runs before, when stderr is still the launcher's) */
static char driver_env_said[1024];
static void driver_env_log(void) {
    if (driver_env_said[0]) hos_log("%s", driver_env_said);
}
#ifdef _WIN32
/* (relink) On laptops with two GPUs, the drivers run a program on the dedicated one when it exports these (NVIDIA Optimus, AMD
   PowerXpress): without them a laptop could put the game on its integrated GPU, 5 fps */
__declspec(dllexport) unsigned long NvOptimusEnablement = 1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;

/* (relink) The game's paths are UTF-8 char strings through Windows' A functions and fopen: its manifest (builder/crates/build-compile/src/generated/res.rs)
   makes the process's code page UTF-8, from Windows 10 1903 on. Before that, or with the manifest missing, those take the system's
   ANSI code page, and a folder name it cannot spell (Japanese on a Western Windows, an emoji) comes back as "?": nothing opens and
   the game closed with no window and no log. The exe's own path through GetModuleFileNameA must name the exe (a name past HOS_PATH_CAP
   bytes fails the same way); when it does not, a message says why (none for the builder's --prepare-shaders run: its log has it). */
static int narrow_paths_ok(int argc, char **argv) {
    char a[HOS_PATH_CAP];
    const DWORD n = GetModuleFileNameA(NULL, a, HOS_PATH_CAP);
    wchar_t w[HOS_PATH_CAP] = L"";
    GetModuleFileNameW(NULL, w, HOS_PATH_CAP);
    /* (the code page not UTF-8 (the manifest's activeCodePage not applied: before Windows 10 1903, 1809 LTSC): the A
       functions take the ANSI code page's bytes, which the game's UTF-8 paths (hos_game_path_a) are only for plain ASCII.
       A path the ANSI code page spells (Zélda on a Western Windows) opened here but named nothing once made UTF-8) */
    int plain = 1;
    for (const wchar_t *c = w; *c; c++) plain &= *c < 0x80;
    if (n && n < HOS_PATH_CAP && GetFileAttributesA(a) != INVALID_FILE_ATTRIBUTES && (plain || GetACP() == CP_UTF8)) return 1;
    fprintf(stderr, "relink: this folder's path cannot be opened (code page %u, %s): move the game to a folder with a plain name\n",
            GetACP(), n >= HOS_PATH_CAP ? "too long" : "has characters the code page lacks");
    int quiet = env_on("HOS_HEADLESS");
    quiet |= argc > 1 && !strcmp(argv[1], "--prepare-shaders");
    if (!quiet) {
        wchar_t text[HOS_PATH_CAP + 640];
        _snwprintf(text, sizeof text / sizeof text[0],
                   L"ReLink can't open its files in this folder:\n\n%ls\n\n"
                   L"%ls\n\nMove the game folder somewhere with a shorter name of plain letters and digits (for example C:\\Games\\ReLink), "
                   L"or update Windows.",
                   w, GetACP() == CP_UTF8 ? L"The path is too long."
                                          : L"Its name has characters this Windows can only give the game from Windows 10 version 1903 on.");
        text[sizeof text / sizeof text[0] - 1] = 0;
        MessageBoxW(NULL, text, L"ReLink", MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    }
    return 0;
}

#endif

/* (relink) The game process runs only as the builder's child: the builder (ReLink.exe, ReLink) is the game,
   and gives the process it starts its channel (host/builder_channel.h). Started any other way (a player opening the game
   folder's relink-game, a script), it says so and ends with 1, before it starts anything: a message box on
   Windows, SDL's on Linux (none headless), and stderr. With the channel its hello is said at once, and a builder that
   refuses it or says no start (what it decided: the settings file, the sandbox's word; an older builder) ends the start
   too: the game never works those out itself (game/game.h game_builder_started). There is no other start, in an
   AppContainer or not. docs/dev/reference/build.md, "Only the builder starts the game" */
static int started_by_builder(void) {
    if (bc_claim() == 0) {   /* (relink: no channel named: the game starts by itself, standalone_start) */
        standalone = 1;
        return 1;
    }
    if (bc_claim() == 1) {
        if (game_builder_started()) return 1;
        fprintf(stderr, "relink: the builder's channel could not be used (the line above says why): the game does not start\n");
        return 0;
    }
#ifdef _WIN32
    MessageBoxW(NULL,
                L"This is a part of ReLink that can't be started by itself.\n\n"
                L"Start ReLink with ReLink.exe, or from the ReLink Launcher.",
                L"ReLink", MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
#else
    {   /* (host/posix's MessageBoxA: stderr, and SDL's box when not headless) */
        const char *headless = getenv("HOS_HEADLESS");
        const char *text = "This is a part of ReLink that can't be started by itself.\n\n"
                           "Start ReLink with the ReLink program in its folder, or from the ReLink Launcher.";
        if (headless && headless[0] && strcmp(headless, "0")) fprintf(stderr, "ReLink: %s\n", text);
        else MessageBoxA(NULL, text, "ReLink", MB_OK);
    }
#endif
    return 0;
}

/* (relink) `relink-builder game --wait-for-debugger`: RELINK_WAIT_FOR_DEBUGGER=1 and the game waits here, its first
   step after the builder's check, until a debugger is attached (the builder said its process id). Taken out of the
   environment, so what it starts again does not wait */
static void wait_for_debugger(void) {
    const char *v = getenv("RELINK_WAIT_FOR_DEBUGGER");
    if (!v || strcmp(v, "1")) return;
#ifdef _WIN32
    _putenv_s("RELINK_WAIT_FOR_DEBUGGER", "");
    while (!IsDebuggerPresent()) Sleep(50);
#else
    unsetenv("RELINK_WAIT_FOR_DEBUGGER");
    for (;;) {
        char buf[4096];
        const int fd = open("/proc/self/status", O_RDONLY | O_CLOEXEC);
        const ssize_t n = fd >= 0 ? read(fd, buf, sizeof buf - 1) : -1;
        if (fd >= 0) close(fd);
        if (n <= 0) return;
        buf[n] = 0;
        const char *t = strstr(buf, "TracerPid:");
        if (!t) return;
        t += 10;
        while (*t == ' ' || *t == '\t') t++;
        if (*t != '0') return;
        usleep(50000);
    }
#endif
}

/* The game module's table, before anything reads the image's constants or calls the game (host/game_module.c); a
   module that is missing or does not fit ends the start with its sentence. The builder's --prepare-shaders run needs
   none: it returns before the image (a runtime on its own prepares the shaders too) */
static int game_module_first(int argc, char **argv) {
    char why[1024];
    if (hos_game_module_load(why, sizeof why)) return 1;
    for (int i = 1; i < argc; i++)
        if (i == 1 && !strcmp(argv[i], "--prepare-shaders")) return 1;
    fprintf(stderr, "relink: %s\n", why);
    return 0;
}

static int startup_stderr = -1;   /* (relink: startup warnings kept visible once stderr is relink_log.txt) */
/* (relink) The game's own log when no builder keeps it: started from its icon the game has nowhere to log to, so
   relink_log.txt in the game folder's logs/ (the game's layout made it), for players to send in */
int hos_log_redact_file(const char *path, const char *run_id);   /* (host/log_redact.h) */
static void standalone_log(int argc, char **argv) {   // (started from its icon the game has nowhere to log to: relink_log.txt in the game folder's logs/ (host/game_layout.c), for players to send in)
#ifdef _WIN32
        {   /* (started again by the Insert menu's Restart now (host/hos_relaunch.c): the run before still has its log open until
               it exits, so wait for it (up to 10 s) before the log moves to .1, or the move fails and its log is overwritten) */
            const char *of = getenv("HOS_RESTART_OF");
            if (of && *of) {
                HANDLE before = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)strtoul(of, NULL, 10));
                if (before) WaitForSingleObject(before, 10000), CloseHandle(before);
                SetEnvironmentVariableA("HOS_RESTART_OF", NULL);   /* (not passed on: a later restart sets its own) */
                _putenv("HOS_RESTART_OF=");
            }
        }
#endif
        HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
        const DWORD err_kind = (!err || err == INVALID_HANDLE_VALUE) ? FILE_TYPE_UNKNOWN : GetFileType(err);
        /* Steam markers say the process came from Steam, not that its stderr is Steam's log pipe: the launcher's build
           steps (nx2/make_game.py's run: stdout=PIPE, stderr merged into it, its lines read for @@progress and its
           silence accounted) keep Steam's markers through game_env's filter, and their stderr is a pipe the builder
           reads. A --prepare-shaders run is that builder subprocess, never a played game: its pipe stays the
           builder's, the log gate does not fire for it. (An icon start under UNKNOWN still writes its log as always;
           only the new PIPE arm steps aside for the build step.) */
        int prepare_only = 0;
        for (int i = 1; i < argc; i++)
            if (!strcmp(argv[i], "--prepare-shaders")) prepare_only = 1;
        /* (Steam's Gaming mode hands the game its own log pipe on stderr — measured on Deck hardware 2026-11-17: fd/2 is an
           anonymous FIFO shared with Steam, drained into Steam's console-linux.txt. The player cannot see that sink, and a
           Gaming-mode crash report came with no game log: the game saw "external stderr" and wrote no file, while
           the report collector read the game folder's logs/ and found nothing. Steam's own pipe counts as
           nowhere-to-log-to like /dev/null does: the game writes its own log, and the crash report's readlink of fd/2
           then finds a regular file, exactly as in Desktop mode. Two things say this pipe is STEAM's rather than a
           pipe the player chose or a developer's live stream: Steam's marker variables (SteamGameId/SteamAppId, set in
           everything Steam starts, non-Steam games and the launcher's routed Play included), and stdin — Steam gives
           the programs it starts /dev/null there (measured), while a developer's own terminal session has a tty and
           keeps its live stream even with Steam's markers in the environment. A player's `game | tee` carries neither
           marker; a terminal stderr streams; a redirect to a real file (DISK) is honored as it was) */
        if (err_kind == FILE_TYPE_UNKNOWN
#ifndef _WIN32
            || (!prepare_only && err_kind == FILE_TYPE_PIPE &&
                (getenv("SteamGameId") || getenv("SteamAppId")) && !isatty(STDIN_FILENO))
#endif
            ) {
            char path[MAX_PATH + 32];
            DWORD n = hos_game_path_a(path, MAX_PATH);
            while (n && path[n - 1] != 92 && path[n - 1] != 47) n--;
            if (n && n + 5 < MAX_PATH) {   /* (its logs/, which hos_game_layout made; else beside the game, as before) */
                memcpy(path + n, "logs", 5);
                if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) path[n + 4] = path[n - 1], n += 5;
            }
            memcpy(path + n, "relink_log.txt", sizeof "relink_log.txt");
            /* (the four runs before stay as relink_log.1.txt (the last) to .4.txt: a player who started the game again after a
               crash sent in the new run's log, and the crash was gone) */
            char from[MAX_PATH + 32], to[MAX_PATH + 32];
            for (int k = 4; k >= 1; k--) {
                if (k == 1) memcpy(from + n, "relink_log.txt", sizeof "relink_log.txt"), memcpy(from, path, n);
                else memcpy(from, path, n), snprintf(from + n, 32, "relink_log.%d.txt", k - 1);
                memcpy(to, path, n), snprintf(to + n, 32, "relink_log.%d.txt", k);
                MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING);
            }
            /* (relink) the run before's log without the player's user name: its own lines were written so, and what wrote to
               stderr itself (the Vulkan loader, SDL) is redacted here when its crash watch did not (host/log_redact.h) */
            hos_log_redact_file(to, NULL);
#if !defined(_WIN32) && !defined(A64_MEM_ZERO)
            startup_stderr = fcntl(STDERR_FILENO, F_DUPFD_CLOEXEC, 0);
#endif
            /* (opened first: freopen closes stderr when it cannot open the file, and the next file opened would take its
               descriptor. A log that cannot be written leaves the stderr the game was started with) */
            FILE *log = fopen(path, "w");
            if (log) {
                fclose(log);
                if (freopen(path, "w", stderr)) setvbuf(stderr, NULL, _IONBF, 0);
            }
        }
}

#ifdef _WIN32
static void win_unset_env(const char *name) {
    SetEnvironmentVariableA(name, NULL);
    char buf[128];
    if (snprintf(buf, sizeof buf, "%s=", name) < (int)sizeof buf) _putenv(buf);
}
/* Disable Fossilize before Vulkan loads. Prefer the prepared cache over an empty Steam
   cache, but keep a populated Steam cache when it may be the only warm copy. */
static void win_steam_driver_env_choose(void) {
    const SteamShaderEnvPlan plan = steam_shader_env_classify(
        getenv("SteamAppId"),
        getenv("SteamGameId"),
        getenv("ENABLE_VK_LAYER_VALVE_steam_fossilize_1"),
        getenv("__GL_SHADER_DISK_CACHE_PATH"),
        getenv("__GL_SHADER_DISK_CACHE_APP_NAME"),
        getenv("__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME"),
        getenv("__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME_2"));
    const int keep_nv = steam_shader_env_has_nv_drops(&plan) && steam_shader_env_keep_nv(&plan);
    const int dropped_nv = steam_shader_env_has_nv_drops(&plan) && !keep_nv;
    if (!plan.drop_fossilize && !dropped_nv && !keep_nv) return;
    if (plan.drop_fossilize) {
        SetEnvironmentVariableA("DISABLE_VK_LAYER_VALVE_steam_fossilize_1", "1");
        _putenv("DISABLE_VK_LAYER_VALVE_steam_fossilize_1=1");
        win_unset_env("ENABLE_VK_LAYER_VALVE_steam_fossilize_1");
    }
    if (dropped_nv && plan.drop_nv_path) win_unset_env("__GL_SHADER_DISK_CACHE_PATH");
    if (dropped_nv && plan.drop_nv_app_name) win_unset_env("__GL_SHADER_DISK_CACHE_APP_NAME");
    if (dropped_nv && plan.drop_nv_ro_app_name) win_unset_env("__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME");
    if (dropped_nv && plan.drop_nv_ro_app_name_2) win_unset_env("__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME_2");
    if (plan.drop_fossilize && dropped_nv) {
        snprintf(driver_env_said, sizeof driver_env_said,
                 "vk: Steam Fossilize layer disabled and Steam NVIDIA shader cache overrides dropped so NVIDIA reuses the prepared GLCache");
    } else if (plan.drop_fossilize && keep_nv) {
        snprintf(driver_env_said, sizeof driver_env_said,
                 "vk: Steam Fossilize layer disabled; NVIDIA cache overrides kept to preserve the Steam cache");
    } else if (plan.drop_fossilize) {
        snprintf(driver_env_said, sizeof driver_env_said,
                 "vk: Steam Fossilize layer disabled (DISABLE_VK_LAYER_VALVE_steam_fossilize_1=1)");
    } else if (dropped_nv) {
        snprintf(driver_env_said, sizeof driver_env_said,
                 "vk: Steam NVIDIA shader cache overrides dropped so NVIDIA reuses the prepared GLCache");
    } else {
        snprintf(driver_env_said, sizeof driver_env_said,
                 "vk: Steam NVIDIA cache overrides kept to preserve the Steam cache");
    }
    fprintf(stderr, "%s\n", driver_env_said);
}
#endif

#ifdef _WIN32
int main(int argc, char **argv) {
#else
static int game_main(int argc, char **argv) {
#endif
#ifdef _WIN32   /* (the Windows start; Linux's main below does its own) */
    hos_start_mark("main");   /* (the executable and its libraries loaded: host/start_timeline.h) */
    {   /* (relink) --version, --help and `relink mod` (which points at the builder's mod tools): game/game.h
           game_mod_tool, in Rust: first, so it starts nothing of the game. -1: not the tools' command line, the game starts */
        const int tool = game_mod_tool(argc, argv);
        if (tool >= 0) return tool;
    }
    if (!game_module_first(argc, argv)) return 1;
#ifdef TRACY_ENABLE
    hos_tracy_start();   /* (RELINK_TRACY: the profiler's client, in the game alone: host/hos_tracy.h) */
#endif
    if (!narrow_paths_ok(argc, argv)) return 1;
    if (!started_by_builder()) return 1;   /* (and the builder's channel ends kept from what the game starts) */
    if (standalone) standalone_start(argc, argv);   /* (relink: the user folder, the settings file, the sandbox) */
    wait_for_debugger();
    hos_start_mark("channel");
    hos_game_layout();   /* (the game folder's cache/ and logs/, before anything writes there: relink-game's layout.rs) */
    if (standalone) {   /* (relink: what the builder did for its game: its env file into the environment) */
        void hos_relaunch_keep_env(void);   /* (host/hos_relaunch.c: the environment before the file's lines, for a restart) */
        hos_relaunch_keep_env();
        load_relink_env();
    }
    hos_profiling_env();   /* (HOS_PROFILE=1, host/profiling.c: the environment the builder gave, its file's lines in it) */
    win_steam_driver_env_choose();
    /* (relink) the game's test mode's switches (--mod-tests <folder>, or HOS_MOD_TESTS) and --mod-dev, before the
       options file, the sandbox and the mods are looked at (game/game.h game_start_args): -1 goes on, else the run did not
       start and this is its exit code. Inside the sandbox's container it runs after hos_sandbox_start below: the test mode
       reads the folder it is given (its mod.toml, or the mods in it), which the container reaches only through the
       builder's file layer, and a start before it set RELINK_DEV_MODS empty */
    if (!hos_sandbox_in_container()) {
        const int code = game_start_args(argc, argv);
        if (code >= 0) return code;
    }
#endif
    /* (the settings file the builder chose, from its hello: taken before the renderer reads it; Linux's main took it
       already: host/options_path.c) */
    hos_options_choose();
#ifdef _WIN32
    // doc: docs/dev/reference/sandbox.md#windows
    /* (relink) the process sandbox (host/sandbox_windows.c): before the log is moved, anything starts a thread or SDL,
       Vulkan or the image are loaded, and after the settings file is chosen. Inside the container it connects to the
       builder's pipes (0); outside one, a game the builder did not confine ends the start here (-1). Not for the
       builder's preparation, which runs no game; HOS_SANDBOX=0 turns it off (the builder works the plan out itself:
       build_core::sandbox_windows::plan) */
    {
        user_dir_early();              /* (the user folder: the builder's choice, its hello's) */
        (void)hos_save_dir_choose();   /* (the save folder: the builder's, its hello's; game_main refuses a refused one) */
        const int sandbox = hos_sandbox_start(argc, argv);
        if (sandbox < 0) return 1;
        if (hos_sandbox_in_container()) {   /* (the test mode's start, its folder reached through the file layer now) */
            const int code = game_start_args(argc, argv);
            if (code >= 0) return code;
        }
    }
    {   // (the whole process, not only the window's thread: the renderer asks the window's size from its own, and on a 4K screen at 150%
        // Windows answered such a thread 2560 x 1440: the picture was that size, in the corner of the window.)
        typedef BOOL(WINAPI * SetAware)(void *);
        SetAware set = (SetAware)(void *)GetProcAddress(GetModuleHandleA("user32.dll"), "SetProcessDpiAwarenessContext");
        if (set && !env_on("HOS_DPI_UNAWARE")) set((void *)(intptr_t)-4);
    }
#endif
    /* (the game's log is the builder's: it turned the runs before over, made relink_log.txt and copies everything this
       process writes to its stderr into it, redacted, and to the stderr the builder was given (build_core::game_log), so
       the game opens, moves and names no file of its logs folder. Its crash record is the builder's too: the block it
       handed the game, host/hos_crash_record.h; none in a --prepare-shaders run) */
    void hos_crash_record_start(const char *version);
    if (standalone) standalone_log(argc, argv);   /* (relink: no builder copies stderr into a log) */
    else hos_crash_record_start(RELINK_VERSION);
    hos_log("Project ReLink %s", RELINK_VERSION);   /* (the log's first line: which build a report comes from) */
    if (relink_env_note[0]) hos_log("%s", relink_env_note);   /* (relink, issue 7: what relink_env.txt gave) */
    const char *hos_report_run_id(void);
    hos_log("run_id: %s", hos_report_run_id());
    hos_log_flush();   /* (the run's own boundary, on disk before anything written straight to stderr: on Windows
                          hos_log batches up to 250 ms, and a fast start that fails right after (no image, a guest
                          window that can't be reserved, an image that can't be opened) writes its line direct —
                          physically before the queued banner, so the crash dialog's reader gated at the run's
                          run_id would never see the failure it is there to explain. The flush costs one write at
                          start, and the report keeps both the version and the startup-failure line) */
    hos_game_layout_log();
    driver_env_log();
#ifndef __EMSCRIPTEN__
    {   /* (relink) what the process sandbox did before the log was open (host/sandbox_linux.c, host/sandbox_windows.c), and
           the game side told whether this run is confined: a player's script mod starts only when files and the network both
           are, and on Linux the local services too (Landlock ABI 9, or below it the private folders: host/sandbox.h
           hos_sandbox_lets_scripts, hos_sandbox_held_why for why not; game/game.h game_set_confined; HOS_SANDBOX=0, the
           player's own choice, lets them start unconfined) */
        hos_sandbox_log();
        game_set_confined(hos_sandbox_lets_scripts());
        game_set_held_why(hos_sandbox_held_why());
        game_set_sandbox_note(hos_sandbox_note());
    }
#endif
    void hos_control_start(const char *version);
    hos_control_start(RELINK_VERSION);   /* (HOS_CONTROL=<socket>: the control bridge, host/control.c) */
    const char *image = NULL;
    /* (relink) --compile-shaders all or most: what a preparation of this run builds (gpu/vk/vk_draw.cpp compile_all), over
       compile_shaders= in relink_options.ini; as RX_VK_COMPILE_SHADERS, set before --prepare-shaders runs, wherever it stands */
    for (int i = 1; i + 1 < argc; i++)
        if (!strcmp(argv[i], "--compile-shaders")) {
#ifdef _WIN32
            char set[64];
            snprintf(set, sizeof set, "RX_VK_COMPILE_SHADERS=%s", argv[i + 1]);
            _putenv(set);
#else
            setenv("RX_VK_COMPILE_SHADERS", argv[i + 1], 1);
#endif
        }
    hos_prepare_args_env(argc, argv);   /* (relink) a supervised preparation's journal, skips and limit: prepare_args.h */
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--romfs") && i + 1 < argc) hos_romfs_dir = argv[++i];
        else if (!strcmp(argv[i], "--compile-shaders") && i + 1 < argc) i++;   /* (taken above) */
        else if (hos_prepare_arg_switch(argv[i]) && i + 1 < argc) i++;         /* (taken above) */
        else if (!strcmp(argv[i], "--user") && i + 1 < argc) i++;   /* (the builder's choice: user_dir_early) */
        else if (!strcmp(argv[i], "--trace")) hos_trace = 1;
        /* (relink) a build's last step: no game. Only as the first argument, as the builder starts it
           (build_core::sandbox_linux prepare_run): anywhere else it starts no unconfined run */
        else if (i == 1 && !strcmp(argv[i], "--prepare-shaders")) {
#ifdef _WIN32
            _putenv("RELINK_PREPARE_ONLY=1");
#else
            setenv("RELINK_PREPARE_ONLY", "1", 1);
#endif
            int rx_prepare_shaders(void);
            if (rx_prepare_shaders()) {
                printf("@@done shaders\n");
                return 0;
            }
            printf("@@error no usable Vulkan here: the game prepares its shaders at its first start\n");
            return 3;
        }
        else if (hos_settings_arg(argv[i]) == 2 && i + 1 < argc) i++;   /* (the game's settings for the run: modtool.rs) */
        else if (hos_settings_arg(argv[i])) {}
        else if (hos_mod_arg(argv[i]) == 2 && i + 1 < argc) i++;   /* (taken by game_start_args) */
        else if (hos_mod_arg(argv[i])) {}
        else if (!image) image = argv[i];
    }
    static char beside_image[HOS_PATH_CAP], beside_romfs[HOS_PATH_CAP];
    if (!image) {   /* (relink) started with nothing, as a game is: everything beside the executable (the builder's folder) */
        char dir[HOS_PATH_CAP];
        const DWORD len = hos_game_path_a(dir, HOS_PATH_CAP);
        char *slash = len ? strrchr(dir, SEP) : NULL;
        if (slash) {
            *slash = 0;
            SetCurrentDirectoryA(dir);
            snprintf(beside_image, HOS_PATH_CAP, "%s" SEP_S "%s", dir, hos_organized_build() ? "data/image.bin" : "image.bin");
            snprintf(beside_romfs, HOS_PATH_CAP, "%s" SEP_S "romfs", dir);
            if (GetFileAttributesA(beside_image) != INVALID_FILE_ATTRIBUTES) {
                void hos_update_check(void);
                hos_update_check();   /* (relink: a game folder from the builder: is a newer release out? host/hos_update.c) */
                image = beside_image;
                if (!hos_romfs_dir) hos_romfs_dir = beside_romfs;
            }
        }
    }
    if (!image) {
        fprintf(stderr, "usage: %s [image.bin] [--romfs <dir>] [--user <dir>] [--trace] [--prepare-shaders] [--compile-shaders all|most]\n",
                argv[0]);
        return 2;
    }
    {   /* (relink) The RomFS read in place from the player's .nup (romfs_index.h): the game folder has the index the
           builder wrote beside image.bin, and no romfs folder. A .nup moved or replaced is said here, before the game starts */
        static char index_path[2048], romfs_beside[2048];
        if (!hos_romfs_index_beside(image, index_path, sizeof index_path))
            hos_fatal(NULL, "romfs_index_bad: the game folder's path is too long (%s)", image);
        /* (started as `game image.bin` with no --romfs: the romfs folder beside the image, as a start with nothing has it
           beside the executable, so the index beside the image is opened when that folder is not there) */
        if (!hos_romfs_dir && hos_romfs_dir_beside(image, romfs_beside, sizeof romfs_beside)) hos_romfs_dir = romfs_beside;
        if (hos_romfs_dir && GetFileAttributesA(hos_romfs_dir) == INVALID_FILE_ATTRIBUTES &&
            GetFileAttributesA(index_path) != INVALID_FILE_ATTRIBUTES) {
            extern HosRomfsIndex *hos_romfs_index;   /* nn_fs.c */
            char why[1536];
            hos_romfs_index = hos_romfs_index_open(index_path, why, sizeof why);
            if (!hos_romfs_index) hos_fatal(NULL, "%s", why);
            hos_log("romfs: %u files read in place from %s", hos_romfs_index_count(hos_romfs_index), hos_romfs_index_nup(hos_romfs_index));
        }
    }
    if (env_on("HOS_TRACE")) hos_trace = 1;
    if (env_on("HOS_HLE_STATS")) {
        void hos_hle_stats_start(void);
        hos_hle_stats_start();
    }
    if (!hos_user_dir) hos_user_dir = "user";   /* (no folder said: a start that keeps no saves) */
    /* (relink) The run's save folder: the builder's choice, said in its hello (the profile's saves/, made and tried:
       build_core::user_folder saves_of). One it refused is a plain fatal error, never a fall back to the user folder's
       saves, which may be another profile's */
    if (!hos_save_dir_choose()) {
        hos_log("fatal: the save folder can't be used: %s", hos_save_dir_refused());
        fprintf(stderr, "relink: the save folder can't be used: %s\n", hos_save_dir_refused());
        hos_log_flush();
        return 1;
    }
    if (hos_save_dir_chosen()) hos_log("fs: the saves are kept in %s (%s)", hos_save_dir_chosen(), hos_save_dir_source());
    recover_writes();   /* (what a write of a setting that a kill cut left: before anything reads the settings) */
    CreateDirectoryA(hos_user_dir, NULL);
    hos_options_log();   /* (the settings file the builder chose: host/options_path.c) */
    hos_start_mark("settings");
    if (!reserve_guest()) {
        fprintf(stderr, "cannot reserve the guest window\n");
        return 1;
    }
    hos_start_mark("reserve");
    void hos_crash_test_arm(void);
    hos_crash_test_arm();   /* (HOS_CRASH_TEST: a crash on purpose, once the crash handlers are set up: host/hos_crash_test.c) */
#ifdef A64_MEM_ZERO
    web_fs_init(NULL, hos_romfs_dir);
    /* (the whole file, no range: the server sends it brotli-compressed, 85 -> 26 MB) */
    const int got = web_fetch_all(image, A64_MEM + IMAGE_BASE, GUEST_SPACE - IMAGE_BASE);
    if (got < 0) {
        fprintf(stderr, "cannot fetch %s\n", image);
        return 1;
    }
    size_t n = (size_t)got;
#else
    FILE *f = fopen(image, "rb");
    if (!f) {
        fprintf(stderr, "cannot open %s\n", image);
        return 1;
    }
    /* exactly the file's size: a read into "the rest of the guest window" (~4 GB) made Windows commit physical memory
       for ~2 GB of it before the game ran (the whole heap was resident from the start, ~1.3 GB of it never used) */
    fseek(f, 0, SEEK_END);
    const long long file_size = _ftelli64(f);
    fseek(f, 0, SEEK_SET);
    if (file_size > 0) hos_commit(IMAGE_BASE, (uint64_t)file_size);
    size_t n = 0;
#ifdef __linux__
    /* (linux, the window a memfd's) the kernel copies the image straight into the window's own pages (sendfile into
       the memfd at the image's offset), not a read through the mapping: no page fault for each of its pages, no copy
       through this process. It is not mapped from the file instead: the renderer hands the GPU the memfd's pages as
       dma-bufs, so the image must be in them. A copy cut short is read again as below */
    if (hos_guest_memfd >= 0 && file_size > 0 && (uint64_t)file_size <= GUEST_SPACE - IMAGE_BASE &&
        lseek(hos_guest_memfd, (off_t)IMAGE_BASE, SEEK_SET) == (off_t)IMAGE_BASE) {
        off_t in = 0;
        while (n < (size_t)file_size) {
            const ssize_t k = sendfile(hos_guest_memfd, fileno(f), &in, (size_t)file_size - n);
            if (k <= 0) break;
            n += (size_t)k;
        }
        if (n != (size_t)file_size) n = 0;
    }
#endif
    if (!n)
        n = file_size > 0 && (uint64_t)file_size <= GUEST_SPACE - IMAGE_BASE
                ? fread(A64_MEM + IMAGE_BASE, 1, (size_t)file_size, f) : 0;
    fclose(f);
#endif
    if (IMAGE_BASE + n != hos_image_end) {
        fprintf(stderr, "%s: %zu bytes, the lifted code expects %#llx: lift and image do not match\n", image, n,
                (unsigned long long)(hos_image_end - IMAGE_BASE));
        return 1;
    }
    hos_start_mark("image");
    hos_mem_init(hos_image_end);
    {   /* (relink) Widescreen and ultrawide (the widescreen system mod): HOS_ASPECT=<ratio> (2.3889 for 3440x1440), else the Insert menu's
           Aspect ratio (on unless it says 0) takes the main monitor's shape. The game's picture takes that shape at its own height (the
           world wider at the sides on an ultrawide screen, narrower on a 16:10 or 4:3 one), its 16:9 cameras the picture's ratio.
           An output that is not 16:9 takes precedence over both HOS_ASPECT and the Aspect ratio, matching the menu's picture. Wider
           than 16:9 the HUD, menus and movies keep the middle 16:9; narrower they fill the picture's width. Until now the one 16:9
           constant in the game's data was changed and the 16:9 picture stretched to the window. */
        const char *e = getenv("HOS_ASPECT");
        float want = e ? (float)atof(e) : 0.0f;
        if (!e) {
            void hos_monitor_prepare(void);
            int hos_monitor_screen_size(int *,int *);
            int hos_monitor_main_size(int *,int *);
            hos_monitor_prepare();   /* (the monitors, without the settings) */
            int sw=0,sh=0;
            /* (the screen's shape before the game's settings are read: an older file's 16:9 on a screen narrower than 16:9
               moves to the monitor's shape there, relink-game options_store.rs migrate's version 6. The current or main
               monitor's, since the saved fullscreen monitor is itself a setting) */
            if (!hos_monitor_main_size(&sw,&sh)) {
                sw=GetSystemMetrics(SM_CXSCREEN); sh=GetSystemMetrics(SM_CYSCREEN);
            }
            if (hos_screen_ratio <= 0.0f) hos_screen_ratio = sh > 0 ? (float)sw / (float)sh : 0.0f;   /* (Linux: set by the SDL init) */
            /* (then the settings: the saved fullscreen monitor's size, when it is the one the run starts on) */
            if (!hos_monitor_screen_size(&sw,&sh)) {
                sw=GetSystemMetrics(SM_CXSCREEN); sh=GetSystemMetrics(SM_CYSCREEN);
            }
            /* (the Aspect ratio as the run started with it: the monitor's shape unless it says the game's 16:9) */
            const int on = HOS_SETTING_START(ultrawide, 1) != 0;
            if (on && sh > 0) want = (float)sw / (float)sh;
        }
        extern volatile uint64_t hos_wide_out, hos_wide_scene;
        extern volatile float hos_wide_ratio, hos_wide_squeeze, hos_wide_margin;
        uint32_t hos_output_size(int height);
        /* The picture for that shape (game/game.h game_wide_picture, the widescreen system mod's: an output of a shape of its
           own, the Insert menu's Aspect ratio of 21:9, 16:10, 4:3 or a 32:9 surround, asks for that shape over HOS_ASPECT and
           Ultrawide; a screen narrower than 16:9 keeps the game's height and is narrower; at most HOS_WIDE_MAX_PX pixels, as
           host/hos_wide_size.h's, which the Insert menu's Output and Render resolution rows share). The host keeps its words
           for the swapchain's size and the renderer (nn_applet.c, rx_backend.c); the game side logs it */
        GameWidePicture picture;
        if (game_wide_picture(want, hos_output_size(0), hos_output_size(1), &picture)) {
            hos_wide_out = (uint64_t)picture.out_h << 32 | picture.out_w;
            hos_wide_scene = (uint64_t)picture.scene_h << 32 | picture.scene_w;
            hos_wide_ratio = picture.ratio;
            hos_wide_squeeze = picture.squeeze;
            hos_wide_margin = picture.margin;
            hos_aspect_ratio = hos_wide_ratio;
        }
    }
    hos_log("boot: image %zu MB at %#llx, %llu MB of memory for the game", n >> 20, IMAGE_BASE,
            (unsigned long long)(hos_total_memory >> 20));
    if (hos_game_module_path()) hos_log("boot: the game module %s", hos_game_module_path());
#ifndef A64_MEM_ZERO
    memory_notice();
#endif
    /* (relink) the game side (game/game.h, librelink_rs.a): the core's engine sites installed, the mods found (the
       profile's mods and profile.json, the system mods: the loader's scan) and their RomFS files published, and the mod runtime's
       step added to the acquire phase (it starts the mods at its first run). After the RomFS index, before the guest's
       first instruction */
    hos_start_mark("host");
    game_init();
    hos_start_mark("game_init");

    const A64Image *im = hos_game_image();   /* (the image's boot constants: gen/image.c, through the module's table) */
    Ctx *c = hos_boot_main_thread(im->main_stack_size);
    uint64_t sp = c->x[31];
    void hos_prof_start(void);
    hos_prof_start();   /* HOS_PROFILE_EVERY=<seconds>, the samplers, HOS_PROFILE=1 */
    void hos_code_warm_start(void);
    hos_code_warm_start();   /* (relink) the game's code kept in memory under pressure, HOS_CODE_WARM (host/code_warm.c) */
    void hos_chain_start(void);
    hos_chain_start();  /* HOS_CHAIN=<path> */
    hos_ab_start();     /* (relink) HOS_AB=<switch>=<value>: an A/B within the run (host/hos_ab.c), before the game's threads */
#ifdef _WIN32
    timeBeginPeriod(1);   /* 1 ms timer resolution: the 60 Hz vsync and the game's frame pacing sleep in short steps */
    no_power_throttling();
    process_priority();    /* (relink: above normal by default, HOS_PROCESS_PRIORITY) */
    working_set_floor();   /* (relink: HOS_WS_MIN_MB, off by default) */
    ws_floor();   /* (the game's memory kept in RAM under memory pressure: host/ws_floor.h) */
#endif
    void hos_display_start(void);
    hos_display_start();  /* the game's window; HOS_HEADLESS=1 for none */
    hos_start_mark("display");
    /* nn::init::Start's order (sdk+0xfa060), with rtld's three callbacks done here: f1 only marks rtld initialized,
       f2 is every module's DT_INIT, f3 the DT_FINIs (not needed: we never return from nnMain to unload). */
    call_guest(c, im->entry_init_libc0, sp, "_init_libc0");
    hos_start_mark("libc0");
    c->x[0] = hos_thread_handle(hos_self());   /* the main thread's handle */
    c->x[1] = 0;                               /* program arguments: none (an unmapped address) */
    call_guest_args(c, im->entry_nnosInitialize, sp, "nnosInitialize");
    hos_start_mark("nnos");
    void hos_thread_adopt_guest(HosThread *t);
    hos_thread_adopt_guest(hos_self());
    call_guest(c, im->entry_init_libc1, sp, "_init_libc1");
    hos_start_mark("libc1");
    /* nninitInitializeSdkModule (sdk+0xfa000) only opens the SDK's service clients (sm:, diag, oe, aoc, err, fs,
       pctl) over IPC; the HLE stands in for every one of them, so it is not run. */
    call_guest(c, im->entry_nninitStartup, sp, "nninitStartup");
    hos_start_mark("nninit");
    call_guest(c, im->entry_init_libc2, sp, "_init_libc2");
    hos_start_mark("libc2");
    for (int i = 0; i < im->module_count; i++) {
        char what[64];
        snprintf(what, sizeof what, "%s DT_INIT", im->module_name[i]);
        call_guest(c, im->module_init[i], sp, what);
    }
    hos_start_mark("module_init");   /* (nnMain entered next) */
    call_guest(c, im->entry_nnMain, sp, "nnMain");
    /* (relink) the game is over: RenHDrum's backends stop and let go of the pads (host/rumble_renhdrum.c) */
    void hos_sdl_vibration_shutdown(void);
    hos_sdl_vibration_shutdown();
    hos_log("nnMain returned");
    void hos_pad_speaker_shutdown(void);   /* (relink) host/pad_speaker.c */
    hos_pad_speaker_shutdown();
    void hos_crash_clean_end(void);
    hos_crash_clean_end();
    return 0;
}

#ifndef _WIN32
/* (linux) The window belongs on the process's main thread (SDL), so the game runs on a thread of its own, with the
   stack the guest main thread's lifted code needs (the main thread has the system's 8 MB): host/posix/display_sdl.c */
static int game_argc;
static char **game_argv;
static DWORD WINAPI game_thread(void *p) {
    (void)p;
    const UINT result = (UINT)game_main(game_argc, game_argv);
    void hos_crash_clean_end(void);
    hos_crash_clean_end();
    ExitProcess(result);
}
/* (relink, linux) Room in the drivers' own shader caches for what the preparation builds. The pipelines the notes predict (~43,000
   in the game, vk_draw.cpp predict_run) are built into the driver's disk cache alone, not into relink_vk_pipelines.bin, which is read in whole
   at every start. NVIDIA's cache holds 1 GiB by default and cleans itself down to that as it is written: a full preparation filled
   it to the limit (1026 MB) and the pipelines it dropped were compiled again in play. Mesa's (RADV, ANV) has the same 1 GiB default.
   Raised for this process only, before anything loads Vulkan; a value the player set (in the environment, or relink_env.txt through the builder) is kept. Windows: the
   NVIDIA driver takes its size from the control panel's Shader Cache Size alone (no environment variable), for every program;
   the launcher raises it through NVIDIA's driver settings (ReLinkLauncher's DriverSettings.RaiseShaderCache), and the game
   reads it for the log and the pipeline cache file's rule (gpu/vk/nvidia_cache_limit.h) */
static void driver_cache_room(void) {
    setenv("__GL_SHADER_DISK_CACHE_SIZE", "10737418240", 0);   /* (10 GiB, bytes) */
    setenv("MESA_SHADER_CACHE_MAX_SIZE", "10G", 0);
}
#include <errno.h>
#include <sys/stat.h>
/* (relink, linux) NVIDIA's driver keeps no shader cache at all when __GL_SHADER_DISK_CACHE_PATH names a folder that does not exist:
   it neither creates it nor falls back to ~/.cache/nvidia, and every start compiles every pipeline again (a test of 300 pipelines:
   7.9 ms each at the first start and at the second, against 0.06 ms from the cache; driver 620.70). The folder a player or a
   launcher named is made here, before anything loads Vulkan. Mesa makes its own (MESA_SHADER_CACHE_DIR, parents too). Not needed:
   NVIDIA files the cache by the program's file name alone (bin/relink), not its folder, bytes or date, nor VkApplicationInfo, so
   an update in place, a folder moved or copied and every ReLink folder on the PC share one cache (a cache of another driver or
   GPU is the driver's to drop) */
static void driver_cache_folder(void) {
    const char *dir = getenv("__GL_SHADER_DISK_CACHE_PATH");
    if (!dir || !*dir || strlen(dir) >= 4096) return;
    char path[4096];
    strcpy(path, dir);
    for (char *p = path + 1;; p++) {   /* (each parent, then the folder itself: mkdir -p) */
        const char c = *p;
        if (c != '/' && c) continue;
        *p = 0;
        if (mkdir(path, 0700) != 0 && errno != EEXIST) {
            fprintf(stderr, "vk: __GL_SHADER_DISK_CACHE_PATH %s: cannot make %s (%s): NVIDIA's driver keeps no shader cache\n", dir,
                    path, strerror(errno));
            return;
        }
        if (!c) {   /* (a file already at that name counts as made for mkdir, but the driver can't use it) */
            struct stat st;
            if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode))
                fprintf(stderr, "vk: __GL_SHADER_DISK_CACHE_PATH %s: cannot make it, a file has that name: NVIDIA's driver keeps no shader cache\n", dir);
            return;
        }
        *p = '/';
    }
}
/* (relink, linux) RADV_FORCE_VRS_CONFIG_FILE dropped before anything loads Vulkan. The Steam Deck's Game Mode sets it for
   Steam and everything it starts, naming a file it writes the Half Rate Shading rate to (/tmp/radv_vrs.<random>, "1x1" when
   off). When that file exists, RADV forces VRS for the device and puts that into every graphics pipeline's key, so nothing
   built without it is found, in the driver's cache or in ours: measured on a Steam Deck OLED (RADV, Mesa 26.2.0-devel), the
   same install compiled its 32,438 noted pipelines at about 20 a second (25-30 minutes) with the variable naming a file, empty
   or "1x1", and loaded them in 22 s without it or with it naming no file. The preparation (the Builder, a first start from the
   desktop) runs without it, so every start from Game Mode compiled again what it built. Dropped only when it names a file that
   exists, which is when RADV reads it; no other driver reads it. RX_VK_HALF_RATE_SHADING=1 keeps it: Steam's Half Rate Shading
   works for ReLink then (little: RADV leaves a fragment program that reads its position at full rate, and nearly all of
   ours do), and the starts in Game Mode compile their own pipelines. RADV_FORCE_VRS, a rate someone set by hand, is kept.
   The variable is named in RELINK_DRIVER_ENV_SET for the renderer's driver cache line. A restart is a new start by the
   builder, from its environment: dropped again */
static void driver_env_choose(void) {
    const char *file = getenv("RADV_FORCE_VRS_CONFIG_FILE");
    struct stat st;
    if (!file || !*file || stat(file, &st) != 0) return;
    const char *keep = getenv("RX_VK_HALF_RATE_SHADING");
    if (keep && !strcmp(keep, "1")) {
        snprintf(driver_env_said, sizeof driver_env_said,
                 "vk: RADV_FORCE_VRS_CONFIG_FILE kept (RX_VK_HALF_RATE_SHADING=1): Steam's Half Rate Shading reaches the game, "
                 "and RADV gives every graphics pipeline another key than the preparation's, so they are compiled again");
    } else {
        snprintf(driver_env_said, sizeof driver_env_said,
                 "vk: RADV_FORCE_VRS_CONFIG_FILE=%.300s dropped: with it RADV gives every graphics pipeline another key than the "
                 "preparation's and compiles them all again; Steam's Half Rate Shading has no effect on ReLink "
                 "(RX_VK_HALF_RATE_SHADING=1 keeps it)", file);
        unsetenv("RADV_FORCE_VRS_CONFIG_FILE");
        setenv("RELINK_DRIVER_ENV_SET", "RADV_FORCE_VRS_CONFIG_FILE", 1);
    }
    fprintf(stderr, "%s\n", driver_env_said);
}
int main(int argc, char **argv) {
    hos_start_mark("main");   /* (the executable and its libraries loaded: host/start_timeline.h) */
#ifndef __EMSCRIPTEN__
#endif
    {   /* (relink) --version, --help and `relink mod` (which points at the builder's mod tools): game/game.h
           game_mod_tool, in Rust: first, so it starts nothing of the game. -1: not the tools' command line, the game starts */
        const int tool = game_mod_tool(argc, argv);
        if (tool >= 0) return tool;
    }
    if (!game_module_first(argc, argv)) return 1;
    if (!started_by_builder()) return 1;   /* (and the builder's channel ends kept from what the game starts) */
    if (standalone) standalone_start(argc, argv);   /* (relink: the user folder, the settings file, the sandbox) */
    wait_for_debugger();
    hos_start_mark("channel");
#ifdef TRACY_ENABLE
    hos_tracy_start();   /* (RELINK_TRACY: the profiler's client, in the game alone: host/hos_tracy.h) */
#endif
    int hos_display_init(void);
    void hos_display_loop(void);
    hos_game_layout();   /* (the game folder's cache/ and logs/, before anything writes there, --prepare-shaders too: relink-game's layout.rs) */
    if (standalone) {   /* (relink: what the builder did for its game: its env file into the environment) */
        void hos_relaunch_keep_env(void);   /* (host/hos_relaunch.c: the environment before the file's lines, for a restart) */
        hos_relaunch_keep_env();
        load_relink_env();
    }
    hos_profiling_env();   /* (HOS_PROFILE=1, host/profiling.c: the environment the builder gave, its file's lines in it) */
    {   /* (relink) the game's test mode's switches (--mod-tests <folder>, or HOS_MOD_TESTS) and --mod-dev, before the
           options file, the sandbox and the mods are looked at (game/game.h game_start_args): -1 goes on, else the run
           did not start and this is its exit code */
        const int code = game_start_args(argc, argv);
        if (code >= 0) return code;
    }
    hos_options_choose();   /* (host/options_path.c) */
    driver_cache_room();
    driver_cache_folder();
    driver_env_choose();
    game_argc = argc, game_argv = argv;
    int prepare_shaders = 0;
    for (int i = 1; i < argc; i++) {
        if (i == 1 && !strcmp(argv[i], "--prepare-shaders")) prepare_shaders = 1;
        else if (!strcmp(argv[i], "--romfs") || !strcmp(argv[i], "--user") || !strcmp(argv[i], "--compile-shaders") ||
                 hos_settings_arg(argv[i]) == 2) i++;
    }
#ifndef __EMSCRIPTEN__
    // doc: docs/dev/reference/sandbox.md
    /* (relink) the game's part of the sandbox (host/sandbox_linux.c), every run: the user and save folders taken (the
       builder's choice, its hello's), then the builder's word checked with the kernel, mods' network routed to the
       builder and the seccomp filter added, before SDL, the sound or Vulkan start a thread. The builder confined the
       files before the exec. Not for the builder's preparation, which runs no game. HOS_SANDBOX=strict that cannot
       confine ends the start here */
    if (!prepare_shaders) {
        user_dir_early();
        (void)hos_save_dir_choose();   /* (the save folder: the builder's, its hello's; game_main refuses a refused one) */
        if (hos_sandbox_start(argc, argv) < 0) return 1;
    }
#endif
    /* The builder's preparation worker needs Vulkan, but no SDL display. */
    const int window = prepare_shaders ? 0 : hos_display_init();
    if (window < 0) {
        hos_log_flush();
        return 1;
    }
    HANDLE t = CreateThread(NULL, 64u << 20, game_thread, NULL, 0, NULL);
    if (!t) {
        fprintf(stderr, "cannot start the game's thread\n");
        return 1;
    }
    SetThreadDescription(t, L"Game");
    if (window) hos_display_loop();   /* (does not return: the window's events until the process ends) */
    void hos_display_wait_windowless(HANDLE game);
    hos_display_wait_windowless(t);   /* (no window: the menu's Restart now and Quit, until the game's thread ends) */
    return 0;
}
#endif
