/* (relink, issues 34, 63, 68, 20) Button prompts for the controller in use: Xbox, PlayStation, Steam Deck or the Switch's,
   following the controls.

   The game draws almost every button prompt with one font, External (Font2/Scalable/External.Nin_Ounce_NVN2.bfotf.zs),
   opened once during the start. Each build can leave two sets of files in <game folder>/prompts for it, and the host
   serves the game from one of them:

   - Faces (nx2/prompt_assets.py): prompts/<face>/External.bfotf for each controller face (switch, xbox, ps4, ps5,
     steamdeck), the game's icon font redrawn with one icon per pad input at U+F700 + HOS_PAD_*, and each Switch button's
     code point in a format 4 segment of its own: pointing a button at the icon of the pad input bound to it is that
     segment's idDelta. With it the game's Common textures and layouts (prompts/Common.bntx and Common.blarc, with
     prompts/<face>/textures.bin, ring.bin and <face>/hint.bin: the HUD cross, the ocarina's notes, the Talk ring's A B X Y
     where their pad inputs are, the ocarina hint moved apart for wide icons) and the game's resource size table with room
     for the larger font (prompts/rsizetable.zs). The files are served through mods.c's lookup (hos_prompts_romfs), so a
     mod's own file wins. The font as built: an OpenType font behind an 8-byte header, XORed per little-endian word with
     the key the header's magic (0x18029a7f) gives.
   - Labels (nx2/button_glyphs.py): prompts/xbox.otf and playstation.otf, the game's own font with ReLink's labels added,
     and prompts.txt, which says where the glyph id of each Switch button's code point is in those files and which glyph is
     each family's label for each pad position. The host writes each Switch button's slot with the label of the pad
     position that button is bound to, fixes the cmap's and the file's checksums, wraps the font as the game's file is
     wrapped, writes that to prompts/cache/External.<family>.bfotf.zs and the game reads it instead (nn_fs.c OpenFile:
     hos_prompts_redirect). The HUD cross's letters and the ocarina's notes follow it in the renderer (gpu/vk/prompt_tex.h,
     ocarina_tex.h: the host announces the family and the bindings it gave the font).

   The faces' files win when the build made the chosen face's; else the labels serve an Xbox or PlayStation face (Steam
   Deck as Xbox, PS4 and PS5 as PlayStation). A Switch button bound to an input without an icon or a label (unbound) keeps
   the game's own.

   The face: relink_options.ini's button_prompts (the Insert menu's Button prompts row): 0 Auto, from the first
   controller's name (SDL), else 1 Switch, 2 Xbox, 3 PlayStation 4, 4 PlayStation 5, 5 Steam Deck;
   HOS_BUTTON_PROMPTS=auto|switch|xbox|ps4|ps5|playstation|steamdeck (or the ini's number) wins over it. The game reads the
   font once, at its start: a new face or new controls show at the next start. The result goes out as a zstd frame of raw
   blocks (the file name says .zs; the game's decoder takes a frame made without its dictionary).

   A missing or inconsistent file leaves the game's own, with one log line that says why.

   The labels' font-building core (prompts_make and what it calls) takes its paths and bindings as arguments and uses
   nothing else of the host: built with -DPROMPTS_CORE_ONLY it is that core alone, for a test program. */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../gpu/vk/vk_api.h"   /* (the controls' names: HOS_SW_*, HOS_PAD_*) */
#include "prompts.h"

/* ---- the core ------------------------------------------------------------------------------------------------- */

#define PR_MAX_FONT (4u << 20)          /* (the game's font is 14,560 bytes: anything this big is not the font) */
#define PR_MAX_SIDECAR (64u << 10)
#define PR_MAX_AFTER 4096u
#define PR_BUTTONS 12
#define PR_POSITIONS 12

/* The Switch buttons whose glyphs follow the bindings (nx2/button_glyphs.py SWITCH): the HOS_SW_* button, its code point
   in the font, its name in the log */
static const struct { int sw; unsigned cp; const char *name; } buttons[PR_BUTTONS] = {
    {HOS_SW_A, 0xE040, "A"},     {HOS_SW_B, 0xE041, "B"},       {HOS_SW_X, 0xE042, "X"},  {HOS_SW_Y, 0xE043, "Y"},
    {HOS_SW_L, 0xE044, "L"},     {HOS_SW_R, 0xE045, "R"},       {HOS_SW_ZL, 0xE046, "ZL"}, {HOS_SW_ZR, 0xE047, "ZR"},
    {HOS_SW_PLUS, 0xE04B, "+"},  {HOS_SW_MINUS, 0xE04C, "-"},   {HOS_SW_LS, 0xE056, "LS"}, {HOS_SW_RS, 0xE057, "RS"}};
/* The pad positions a label is drawn for, as prompts.txt names them, the HOS_PAD_* input at each, and each family's
   name for that label in the log */
static const struct { const char *name; int pad; const char *xbox, *playstation; } positions[PR_POSITIONS] = {
    {"south", HOS_PAD_SOUTH, "A", "Cross"},           {"east", HOS_PAD_EAST, "B", "Circle"},
    {"west", HOS_PAD_WEST, "X", "Square"},            {"north", HOS_PAD_NORTH, "Y", "Triangle"},
    {"l1", HOS_PAD_LSHOULDER, "LB", "L1"},            {"r1", HOS_PAD_RSHOULDER, "RB", "R1"},
    {"l2", HOS_PAD_LTRIGGER, "LT", "L2"},             {"r2", HOS_PAD_RTRIGGER, "RT", "R2"},
    {"start", HOS_PAD_START, "Menu", "Options"},      {"back", HOS_PAD_BACK, "View", "Create"},
    {"l3", HOS_PAD_LSTICK, "LS", "L3"},               {"r3", HOS_PAD_RSTICK, "RS", "R3"}};

int prompts_position_of_pad(int pad) {
    for (int i = 0; i < PR_POSITIONS; i++)
        if (positions[i].pad == pad) return i;
    return -1;
}

/* Why the game's own font stays, into note: returns 0 */
static int why(char *note, size_t cap, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    if (note && cap) vsnprintf(note, cap, fmt, ap);
    va_end(ap);
    return 0;
}

/* A whole file into memory (at most max bytes): its length, or -1 when it cannot be read or is longer */
static long read_all(const char *path, unsigned char **out, size_t max) {
    *out = NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    long n = -1;
    if (!fseek(f, 0, SEEK_END)) n = ftell(f);
    if (n < 0 || (size_t)n > max || fseek(f, 0, SEEK_SET)) {
        fclose(f);
        return n < 0 ? -1 : -2;
    }
    unsigned char *b = (unsigned char *)malloc((size_t)n + 1);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) free(b), b = NULL;
    fclose(f);
    if (!b) return -1;
    b[n] = 0;
    *out = b;
    return n;
}

/* A number of the sidecar: decimal, or hexadecimal when hex; the whole word, at most max */
static int number(const char *w, int hex, unsigned long max, unsigned long *v) {
    if (!w || !*w) return 0;
    char *end;
    *v = strtoul(w, &end, hex ? 16 : 10);
    return *end == 0 && *w != '-' && *w != '+' && *v <= max;
}
/* An even number of hex digits into bytes: how many, or -1 */
static long hex_bytes(const char *w, unsigned char *out, size_t cap) {
    const size_t n = strlen(w);
    if (n % 2 || n / 2 > cap) return -1;
    for (size_t i = 0; i < n / 2; i++) {
        unsigned v = 0;
        for (int k = 0; k < 2; k++) {
            const char c = w[2 * i + k];
            const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0) return -1;
            v = v * 16 + (unsigned)d;
        }
        out[i] = (unsigned char)v;
    }
    return (long)(n / 2);
}

typedef struct {
    unsigned long size;
    unsigned long slot[PR_BUTTONS];          /* (the file offset of each button's glyph id; ULONG_MAX: not given) */
    unsigned long label[PR_POSITIONS];       /* (the chosen family's) */
    unsigned long own[PR_BUTTONS];           /* (the game's own glyph of each button: the switch records) */
    unsigned long cmap_off, cmap_len, cmap_sum, head;
    int have_size, have_cmap, have_head, have_wrapper, have_hash;
    uint64_t hash;                           /* (the chosen family's file as written: FNV-1a, 64 bits) */
    unsigned char magic[4], key[4];
    unsigned long wrapped_len;
    unsigned char after[PR_MAX_AFTER];
    long after_len;
} Sidecar;

/* prompts.txt (nx2/button_glyphs.py write_sidecar): 1, or 0 with why in note */
static int read_sidecar(const char *path, const char *family, Sidecar *s, char *note, size_t cap) {
    unsigned char *text;
    const long n = read_all(path, &text, PR_MAX_SIDECAR);
    if (n < 0) return why(note, cap, n == -1 ? "%s cannot be read" : "%s is too long to be the prompts' table", path);
    memset(s, 0, sizeof *s);
    for (int i = 0; i < PR_BUTTONS; i++) s->slot[i] = s->own[i] = (unsigned long)-1;
    for (int i = 0; i < PR_POSITIONS; i++) s->label[i] = (unsigned long)-1;
    int ok = 1;
    long line_no = 0;
    char *p = (char *)text;
    while (ok && *p) {
        char *line = p, *nl = strchr(p, '\n');
        p = nl ? nl + 1 : p + strlen(p);
        if (nl) *nl = 0;
        line_no++;
        char *hash = strchr(line, '#');
        if (hash) *hash = 0;
        char *w[8];
        int nw = 0;
        for (char *t = line; *t && nw < 8;) {
            while (*t == ' ' || *t == '\t' || *t == '\r') *t++ = 0;
            if (!*t) break;
            w[nw++] = t;
            while (*t && *t != ' ' && *t != '\t' && *t != '\r') t++;
        }
        if (!nw) continue;
        unsigned long a = 0, b = 0, c = 0;
        if (!strcmp(w[0], "size")) {
            ok = nw == 2 && number(w[1], 0, PR_MAX_FONT, &s->size) && s->size >= 64;
            s->have_size = 1;
        } else if (!strcmp(w[0], "slot") || !strcmp(w[0], "switch")) {
            const int is_slot = !strcmp(w[0], "slot");
            ok = nw == 3 && number(w[1], 1, 0xFFFF, &a) && number(w[2], 0, PR_MAX_FONT, &b);
            int i = 0;
            while (ok && i < PR_BUTTONS && buttons[i].cp != a) i++;
            if (ok && i < PR_BUTTONS && is_slot) s->slot[i] = b;
            if (ok && i < PR_BUTTONS && !is_slot) s->own[i] = b;
        } else if (!strcmp(w[0], "label")) {
            ok = nw == 4 && number(w[3], 0, 0xFFFF, &a) && a > 0;
            int i = 0;
            while (ok && i < PR_POSITIONS && strcmp(positions[i].name, w[2])) i++;
            if (ok && i < PR_POSITIONS && !strcmp(w[1], family)) s->label[i] = a;
        } else if (!strcmp(w[0], "cmap")) {
            ok = nw == 4 && number(w[1], 0, PR_MAX_FONT, &a) && number(w[2], 0, PR_MAX_FONT, &b) &&
                 number(w[3], 0, PR_MAX_FONT, &c);
            s->cmap_off = a, s->cmap_len = b, s->cmap_sum = c, s->have_cmap = 1;
        } else if (!strcmp(w[0], "head")) {
            ok = nw == 2 && number(w[1], 0, PR_MAX_FONT, &s->head);
            s->have_head = 1;
        } else if (!strcmp(w[0], "wrapper")) {
            ok = nw == 5 && hex_bytes(w[1], s->magic, 4) == 4 && hex_bytes(w[2], s->key, 4) == 4 &&
                 number(w[3], 0, PR_MAX_FONT + 8 + PR_MAX_AFTER, &s->wrapped_len);
            if (ok) s->after_len = strcmp(w[4], "-") ? hex_bytes(w[4], s->after, PR_MAX_AFTER) : 0;
            ok = ok && s->after_len >= 0;
            s->have_wrapper = 1;
        } else if (!strcmp(w[0], "font")) {
            unsigned char h[8];
            ok = nw == 3 && hex_bytes(w[2], h, 8) == 8;
            if (ok && !strcmp(w[1], family)) {
                s->hash = 0;
                for (int k = 0; k < 8; k++) s->hash = s->hash << 8 | h[k];
                s->have_hash = 1;
            }
        }   /* (other records: original_sha256, and any a later script adds) */
    }
    free(text);
    if (!ok) return why(note, cap, "line %ld of %s is not understood", line_no, path);
    if (!s->have_size || !s->have_cmap || !s->have_head || !s->have_wrapper || !s->have_hash)
        return why(note, cap, "%s has no %s record (made by an older build?)", path,
                   !s->have_size ? "size" : !s->have_cmap ? "cmap" : !s->have_head ? "head" : !s->have_wrapper ? "wrapper"
                   : "font");
    for (int i = 0; i < PR_BUTTONS; i++) {
        if (s->slot[i] == (unsigned long)-1 || s->own[i] == (unsigned long)-1 || s->own[i] == 0 || s->own[i] > 0xFFFF)
            return why(note, cap, "%s has no slot or switch record for Switch %s", path, buttons[i].name);
        if (s->slot[i] + 2 > s->size) return why(note, cap, "%s's slot for Switch %s is past the font's end", path, buttons[i].name);
    }
    for (int i = 0; i < PR_POSITIONS; i++)
        if (s->label[i] == (unsigned long)-1) return why(note, cap, "%s has no %s %s label", path, family, positions[i].name);
    if (s->cmap_off + s->cmap_len > s->size || s->cmap_sum + 4 > s->size || s->head + 4 > s->size || !s->cmap_len)
        return why(note, cap, "%s's cmap or head record is past the font's end", path);
    if (s->wrapped_len != 8 + s->size + (unsigned long)s->after_len)
        return why(note, cap, "%s's wrapper length is not 8 bytes, the font and the bytes after it", path);
    return 1;
}

static uint32_t be32(const unsigned char *b) { return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3]; }
static void put_be32(unsigned char *b, uint32_t v) { b[0] = (unsigned char)(v >> 24), b[1] = (unsigned char)(v >> 16), b[2] = (unsigned char)(v >> 8), b[3] = (unsigned char)v; }
/* The OpenType checksum of n bytes: their sum as big-endian 32-bit words, the last one padded with zeros */
static uint32_t ot_sum(const unsigned char *b, unsigned long n) {
    uint32_t s = 0;
    unsigned long i = 0;
    for (; i + 4 <= n; i += 4) s += be32(b + i);
    if (i < n) {
        unsigned char last[4] = {0, 0, 0, 0};
        memcpy(last, b + i, n - i);
        s += be32(last);
    }
    return s;
}

static uint64_t fnv1a64(const unsigned char *b, unsigned long n) {
    uint64_t h = 0xCBF29CE484222325ull;
    for (unsigned long i = 0; i < n; i++) h = (h ^ b[i]) * 0x100000001B3ull;
    return h;
}

int prompts_make(const char *dir, const char *family, const int binding[HOS_SW_N], const char *out_path, char *note,
                 size_t cap) {
    if (strcmp(family, "xbox") && strcmp(family, "playstation"))
        return why(note, cap, "no button font for the family %s", family);
    char path[1024];
    Sidecar *s = (Sidecar *)malloc(sizeof *s);
    if (!s) return why(note, cap, "out of memory");
    snprintf(path, sizeof path, "%s/prompts.txt", dir);
    if (!read_sidecar(path, family, s, note, cap)) return free(s), 0;

    snprintf(path, sizeof path, "%s/%s.otf", dir, family);
    unsigned char *font;
    const long n = read_all(path, &font, PR_MAX_FONT);
    if (n < 0) return free(s), why(note, cap, n == -1 ? "%s cannot be read" : "%s is too long to be the font", path);
    int ok = 0;
    if ((unsigned long)n != s->size) why(note, cap, "%s is %ld bytes, not prompts.txt's size (%lu)", path, n, s->size);
    else if (memcmp(font, "OTTO", 4)) why(note, cap, "%s is not an OpenType (CFF) font", path);
    else if (fnv1a64(font, s->size) != s->hash) why(note, cap, "%s is not the font prompts.txt was made with (its hash)", path);
    else if (ot_sum(font, s->size) != 0xB1B0AFBAu || ot_sum(font + s->cmap_off, s->cmap_len) != be32(font + s->cmap_sum))
        why(note, cap, "%s's checksums do not hold: not the font prompts.txt was made with", path);
    else ok = 1;
    for (int i = 0; ok && i < PR_BUTTONS; i++) {   /* (as made, each slot holds one of the family's labels) */
        const unsigned v = (unsigned)font[s->slot[i]] << 8 | font[s->slot[i] + 1];
        int k = 0;
        while (k < PR_POSITIONS && s->label[k] != v) k++;
        if (k == PR_POSITIONS) ok = why(note, cap, "%s's slot for Switch %s holds none of prompts.txt's labels", path, buttons[i].name);
    }
    if (!ok) return free(font), free(s), 0;

    /* each Switch button's slot: the label of the pad position it is bound to, or the game's own glyph */
    char shows[512];
    size_t at = 0;
    shows[0] = 0;
    for (int i = 0; i < PR_BUTTONS; i++) {
        const int pos = prompts_position_of_pad(binding[buttons[i].sw]);
        const unsigned long g = pos >= 0 ? s->label[pos] : s->own[i];
        font[s->slot[i]] = (unsigned char)(g >> 8), font[s->slot[i] + 1] = (unsigned char)g;
        const char *label = pos < 0 ? NULL : family[0] == 'x' ? positions[pos].xbox : positions[pos].playstation;
        if (at < sizeof shows)
            at += (size_t)snprintf(shows + at, sizeof shows - at, "%s%s %s%s", i ? ", " : "", buttons[i].name,
                                   label ? "shows " : "keeps the Switch's", label ? label : "");
    }
    put_be32(font + s->cmap_sum, ot_sum(font + s->cmap_off, s->cmap_len));
    put_be32(font + s->head, 0);
    put_be32(font + s->head, 0xB1B0AFBAu - ot_sum(font, s->size));

    /* the game's wrapping: magic, the length XOR the key, the font XOR the key, the bytes after it */
    const unsigned long len = s->wrapped_len;
    unsigned char *w = (unsigned char *)malloc(len);
    if (!w) return free(font), free(s), why(note, cap, "out of memory");
    memcpy(w, s->magic, 4);
    put_be32(w + 4, (uint32_t)s->size);
    for (int k = 0; k < 4; k++) w[4 + k] ^= s->key[k];
    for (unsigned long i = 0; i < s->size; i++) w[8 + i] = font[i] ^ s->key[i & 3];
    memcpy(w + 8 + s->size, s->after, (size_t)s->after_len);
    free(font);
    free(s);

    /* a zstd frame (RFC 8878) of raw blocks: magic; a single-segment descriptor with the content size (1, 2 or 4 bytes;
       the 2-byte form stores it minus 256), no checksum, no dictionary; then blocks of at most 128 KB, each a 3-byte
       little-endian header (size << 3 | raw type 0 | the last one's bit 0) and the bytes as they are */
    unsigned char head[9] = {0x28, 0xB5, 0x2F, 0xFD};
    size_t hn = 5;
    if (len < 256) head[4] = 0x20, head[hn++] = (unsigned char)len;
    else if (len < 65536 + 256) head[4] = 0x60, head[hn++] = (unsigned char)(len - 256), head[hn++] = (unsigned char)((len - 256) >> 8);
    else {
        head[4] = 0xA0;
        for (int k = 0; k < 4; k++) head[hn++] = (unsigned char)(len >> (8 * k));
    }
    FILE *f = fopen(out_path, "wb");
    if (!f) return free(w), why(note, cap, "%s cannot be written", out_path);
    ok = fwrite(head, 1, hn, f) == hn;
    unsigned long done = 0;
    do {
        const unsigned long part = len - done > (128u << 10) ? (128u << 10) : len - done;
        const uint32_t bh = (uint32_t)part << 3 | (done + part == len ? 1u : 0u);
        const unsigned char b3[3] = {(unsigned char)bh, (unsigned char)(bh >> 8), (unsigned char)(bh >> 16)};
        ok = ok && fwrite(b3, 1, 3, f) == 3 && fwrite(w + done, 1, part, f) == part;
        done += part;
    } while (done < len);
    ok = !fclose(f) && ok;
    free(w);
    if (!ok) {
        remove(out_path);
        return why(note, cap, "%s could not be written whole", out_path);
    }
    if (note && cap) snprintf(note, cap, "%s", shows);
    return 1;
}

/* ---- the host's side: the face, the bindings, the paths, the open -------------------------------------------------- */
#ifndef PROMPTS_CORE_ONLY
#include "hos.h"
#include "hos_paths.h"
#include "../gpu/vk/prompt_tex.h"   /* (HOS_PROMPTS_TEX_ID: the HUD cross's letters, which the renderer replaces) */
#include <ctype.h>
#include <windows.h>

int hos_binding(int set, int button, int slot);              /* nn_hid.c */
int hos_sdl_pads(uint64_t *buttons, int32_t stick[4]);       /* pad_sdl.c */
void hos_sdl_pad_first_name(char *out, size_t cap);
int hos_mods_romfs(const char *rel, char *out, size_t cap);   /* mods.c */
int hos_mods_has(const char *prefix, const char *suffix);
void rx_option_set(int id, int value);                       /* rx_backend.c */

#define FONT_PATH "Font2/Scalable/External.Nin_Ounce_NVN2.bfotf.zs"   /* (as the game names it) */
#define FONT_KEY "font2/scalable/external.nin_ounce_nvn2.bfotf.zs"    /* (as hos_mods_romfs's keys: lower case) */
#define TEXTURES_PATH "ui/layout2archive/common.product.100.nin_ounce_nvn2.bntx.zs"
#define LAYOUTS_PATH "ui/layout2archive/common.product.100.nin_ounce_nvn2.blarc.zs"
#define SIZES_PATH "system/resource/resourcesizetable."   /* (then the version, ".rsizetable.zs") */
#define MAGIC 0x18029a7fu
#define PAD_BASE 0xF700
static const char *const faces[HOS_PROMPT_N] = {"switch", "xbox", "ps4", "ps5", "steamdeck"};
/* the labels' family of each face (family_names[]: 0 the game's own, 1 Xbox, 2 PlayStation) */
static const int face_family[HOS_PROMPT_N] = {0, 1, 2, 2, 1};
static const char *const family_names[3] = {"nintendo", "xbox", "playstation"};
/* the Switch buttons' code points in the font, in HOS_SW_* order (nx2/prompt_assets.py SWITCH) */
static const uint16_t switch_code[HOS_SW_N] = {0xE040, 0xE041, 0xE042, 0xE043, 0xE056, 0xE057, 0xE044, 0xE045,
                                               0xE046, 0xE047, 0xE04B, 0xE04C, 0xE062, 0xE060, 0xE063, 0xE061};

static int game_dir(char *out, size_t cap) {   /* the game folder, with its separator */
    char path[MAX_PATH];
    const DWORD len = hos_game_path_a(path, MAX_PATH);
    char *slash = len ? (strrchr(path, 92) ? strrchr(path, 92) : strrchr(path, 47)) : NULL;   /* (linux: '/') */
    if (!slash) return 0;
    slash[1] = 0;
    snprintf(out, cap, "%s", path);
    return 1;
}

static int contains(const char *text, const char *word) {   /* (any case) */
    for (; *text; text++) {
        size_t i = 0;
        while (word[i] && tolower((unsigned char)text[i]) == word[i]) i++;
        if (!word[i]) return 1;
    }
    return 0;
}

/* A choice by name or by the ini's number: 0 Auto, 1 + HOS_PROMPT_*; -1 neither */
static int choice_of(const char *e) {
    static const char *const names[][2] = {{"auto", "0"}, {"switch", "1"}, {"xbox", "2"}, {"ps4", "3"}, {"ps5", "4"},
                                           {"steamdeck", "5"}, {"nintendo", "1"}, {"playstation", "4"}, {"ps", "4"},
                                           {"steam deck", "5"}};
    for (size_t i = 0; i < sizeof names / sizeof *names; i++)
        if (!_stricmp(e, names[i][0]) || !strcmp(e, names[i][1])) return atoi(names[i][1]);
    return -1;
}

/* HOS_PROMPT_* (faces[]): HOS_BUTTON_PROMPTS, else button_prompts= in relink_options.ini beside the game, else Auto. *from
   says which */
static int choose_face(const char *dir, const char **from) {
    char path[MAX_PATH], line[80];
    int choice = -1;
    const char *e = getenv("HOS_BUTTON_PROMPTS");
    if (e && *e) {
        *from = "HOS_BUTTON_PROMPTS";
        choice = choice_of(e);
        if (choice < 0) hos_log("prompts: HOS_BUTTON_PROMPTS=%s is not auto, switch, xbox, ps4, ps5 or steamdeck: the ini's choice", e);
    }
    if (choice < 0) {
        *from = "button_prompts in relink_options.ini";
        choice = 0;
        snprintf(path, sizeof path, "%srelink_options.ini", dir);
        FILE *f = fopen(path, "r");
        if (f) {
            while (fgets(line, sizeof line, f))
                if (!strncmp(line, "button_prompts=", 15)) choice = atoi(line + 15);
            fclose(f);
        }
    }
    if (choice >= 1 && choice <= HOS_PROMPT_N) return choice - 1;
    /* Auto: the first controller SDL opens (it scans every second: up to 1.5 s for one, at the game's start) */
    char name[128] = "";
    uint64_t b = 0;
    int32_t s[4] = {0};
    for (int i = 0; i < 30 && !name[0]; i++) {
        hos_sdl_pads(&b, s);
        hos_sdl_pad_first_name(name, sizeof name);
        if (!name[0]) Sleep(50);
    }
    int face;
    if (!name[0]) face = HOS_PROMPT_SWITCH;   /* (no controller: the keyboard, the game's own icons; or XInput without SDL) */
    else if (contains(name, "dualsense") || contains(name, "ps5")) face = HOS_PROMPT_PS5;
    else if (contains(name, "dualshock") || contains(name, "ps4") || contains(name, "playstation")) face = HOS_PROMPT_PS4;
    else if (contains(name, "steam deck")) face = HOS_PROMPT_STEAMDECK;
    else if (contains(name, "nintendo") || contains(name, "switch") || contains(name, "joy-con")) face = HOS_PROMPT_SWITCH;
    else face = HOS_PROMPT_XBOX;   /* (Xbox pads, and the many that copy their layout) */
    hos_log("prompts: auto: controller \"%s\": %s", name[0] ? name : "(none)", faces[face]);
    return face;
}

static uint32_t rd32le(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static void wr32le(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8), p[2] = (uint8_t)(v >> 16), p[3] = (uint8_t)(v >> 24); }
static unsigned rd16(const uint8_t *p) { return p[0] << 8 | p[1]; }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static void wr16(uint8_t *p, unsigned v) { p[0] = (uint8_t)(v >> 8), p[1] = (uint8_t)v; }

/* the glyph of a code point in a format 4 subtable (st: its start, n its bytes), 0 none */
static unsigned cmap4_glyph(const uint8_t *st, size_t n, unsigned code) {
    const unsigned segs = rd16(st + 6) / 2;
    if (14 + 8 * (size_t)segs + 2 > n) return 0;
    const uint8_t *ends = st + 14, *starts = ends + 2 * segs + 2, *deltas = starts + 2 * segs, *ranges = deltas + 2 * segs;
    for (unsigned i = 0; i < segs; i++) {
        if (rd16(ends + 2 * i) < code) continue;
        if (rd16(starts + 2 * i) > code) return 0;
        const unsigned ro = rd16(ranges + 2 * i);
        if (!ro) return (code + rd16(deltas + 2 * i)) & 0xFFFF;
        const uint8_t *g = ranges + 2 * i + ro + 2 * (code - rd16(starts + 2 * i));
        if (g + 2 > st + n) return 0;
        const unsigned gid = rd16(g);
        return gid ? (gid + rd16(deltas + 2 * i)) & 0xFFFF : 0;
    }
    return 0;
}

/* each Switch button's segment pointed at its pad input's icon; how many */
static int cmap4_bind(uint8_t *st, size_t n) {
    const unsigned segs = rd16(st + 6) / 2;
    if (14 + 8 * (size_t)segs + 2 > n) return 0;   /* (as cmap4_glyph: the ranges' last entry too) */
    uint8_t *ends = st + 14, *starts = ends + 2 * segs + 2, *deltas = starts + 2 * segs, *ranges = deltas + 2 * segs;
    int done = 0;
    for (int b = 0; b < HOS_SW_N; b++) {
        const int pad = hos_binding(HOS_BIND_PAD, b, 0);
        if (pad < 0 || pad >= HOS_PAD_N) continue;   /* (unbound: the default icon stays) */
        const unsigned gid = cmap4_glyph(st, n, PAD_BASE + (unsigned)pad);
        if (!gid) continue;
        for (unsigned i = 0; i < segs; i++)
            if (rd16(starts + 2 * i) == switch_code[b] && rd16(ends + 2 * i) == switch_code[b] && !rd16(ranges + 2 * i)) {
                wr16(deltas + 2 * i, (gid - switch_code[b]) & 0xFFFF);
                done++;
                break;
            }
    }
    return done;
}

/* the controls into the decrypted font's format 4 subtables; how many buttons */
static int bind_font(uint8_t *otf, size_t n) {
    if (n < 12) return 0;
    const unsigned tables = rd16(otf + 4);
    for (unsigned t = 0; t < tables && 12 + 16 * (size_t)(t + 1) <= n; t++) {
        const uint8_t *rec = otf + 12 + 16 * t;
        if (memcmp(rec, "cmap", 4)) continue;
        const uint32_t off = rd32(rec + 8), len = rd32(rec + 12);
        if (off > n || len > n - off || len < 4) return 0;
        uint8_t *cmap = otf + off;
        const unsigned subs = rd16(cmap + 2);
        uint32_t seen[8];
        int nseen = 0, done = 0;
        for (unsigned s = 0; s < subs && 4 + 8 * (size_t)(s + 1) <= len; s++) {
            const uint32_t so = rd32(cmap + 4 + 8 * s + 4);
            if (so > len || len - so < 14 || rd16(cmap + so) != 4) continue;   /* (so + 14 wrapped past 4 GB) */
            int dup = 0;   /* (platforms 0 and 3 share one subtable) */
            for (int k = 0; k < nseen; k++) dup |= seen[k] == so;
            if (dup) continue;
            if (nseen < 8) seen[nseen++] = so;
            const unsigned sl = rd16(cmap + so + 2);
            done = cmap4_bind(cmap + so, sl <= len - so ? sl : len - so);
        }
        return done;
    }
    return 0;
}

/* a zstd frame's header for raw blocks of 128 KB: the 4-byte content size, and a window of 128 KB (raw blocks never look back:
   a single-segment frame's window, the whole content, is more than decoders take: zstd's own refuses 244 MB) */
static void zstd_head(uint8_t head[10], size_t n) {
    wr32le(head, 0xFD2FB528u);
    head[4] = 0x80;   /* (FCS 4 bytes, not single segment, no checksum, no dictionary) */
    head[5] = 7 << 3;   /* (window 2^(10+7)) */
    wr32le(head + 6, (uint32_t)n);
}

/* one raw block of a frame (zstd_head): k bytes (at most 128 KB), last for the frame's last */
static int zstd_block(FILE *o, const uint8_t *data, size_t k, int last) {
    const uint32_t bh = (uint32_t)(k << 3) | (last ? 1u : 0u);
    const uint8_t b3[3] = {(uint8_t)bh, (uint8_t)(bh >> 8), (uint8_t)(bh >> 16)};
    return fwrite(b3, 1, 3, o) == 3 && fwrite(data, 1, k, o) == k;
}

/* data as a zstd frame of raw blocks (zstd_head) */
static int write_zstd_raw(const char *path, const uint8_t *data, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    uint8_t head[10];
    zstd_head(head, n);
    int ok = fwrite(head, 1, 10, f) == 10;
    size_t at = 0;
    do {
        const size_t k = n - at < 131072 ? n - at : 131072;
        ok &= zstd_block(f, data + at, k, at + k == n);
        at += k;
    } while (at < n);
    ok &= fclose(f) == 0;
    return ok;
}

static uint8_t *read_asset(const char *path, const char *magic, long *n) {   /* (the whole file, if it starts with magic: NULL any) */
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *t = *n > 8 ? (uint8_t *)malloc((size_t)*n) : NULL;
    const int got = t && fread(t, 1, (size_t)*n, f) == (size_t)*n;
    fclose(f);
    if (!got || (magic && memcmp(t, magic, 4))) {
        free(t);
        return NULL;
    }
    return t;
}

/* What the game is given, decided once: the face, and which of the build's files serve it */
enum { SERVE_NONE, SERVE_FACES, SERVE_LABELS };   /* the game's own; prompts/<face>/ (prompt_assets.py); prompts.txt (button_glyphs.py) */
static volatile LONG setup_state;   /* setup's: 0 not looked, 1 looking, 2 looked with prompts/, 3 none */
static int setup_serve;
static const char *setup_from = "";

/* What the font was given, for the renderer's HUD cross letters (gpu/vk/prompt_tex.h): HOS_PROMPTS_TEX_VALUE, -1 not
   decided yet */
static volatile LONG tex_value = -1;

/* The renderer told what the font was given (the labels' family, 0 when they do not serve it, and Switch A, B, X and Y's
   inputs); rx_backend.c rx_start calls it again once the renderer is there, for a font opened before that */
void hos_prompts_announce(void) {
    const LONG v = InterlockedCompareExchange(&tex_value, -1, -1);
    if (v >= 0) rx_option_set(HOS_PROMPTS_TEX_ID, (int)v);
}
static void announce(int family) {
    int a = hos_binding(HOS_BIND_PAD, HOS_SW_A, 0), b = hos_binding(HOS_BIND_PAD, HOS_SW_B, 0);
    int x = hos_binding(HOS_BIND_PAD, HOS_SW_X, 0), y = hos_binding(HOS_BIND_PAD, HOS_SW_Y, 0);
    InterlockedExchange(&tex_value, HOS_PROMPTS_TEX_VALUE(family, a, b, x, y));
    hos_prompts_announce();
}

/* the game folder and the face, found once; returns what serves the game (SERVE_*). No prompts/ (built before them): the
   game's own, and no controller asked for */
static int setup(char *dir, size_t cap, int *face) {
    static char d[MAX_PATH];
    static int f;
    if (InterlockedCompareExchange(&setup_state, 1, 0) == 0) {
        char path[MAX_PATH];
        int ok = game_dir(d, sizeof d), serve = SERVE_NONE;
        if (ok) {
            snprintf(path, sizeof path, "%sprompts", d);
            ok = GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
        }
        if (ok) {
            f = choose_face(d, &setup_from);
            snprintf(path, sizeof path, "%sprompts/%s/External.bfotf", d, faces[f]);
            if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) {
                serve = SERVE_FACES;
            } else {
                snprintf(path, sizeof path, "%sprompts/prompts.txt", d);
                if (face_family[f] && GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) serve = SERVE_LABELS;
            }
            hos_log("prompts: %s (%s): %s", faces[f], setup_from,
                    serve == SERVE_FACES ? "the face's icons" : serve == SERVE_LABELS ? "the labels' font"
                                                                                      : "the game's own button font");
        }
        setup_serve = serve;
        InterlockedExchange(&setup_state, ok ? 2 : 3);
        /* (the HUD cross and the ocarina's notes: the renderer's labels only with the labels' font, announced once it is
           made: hos_prompts_redirect. The faces' textures draw their own) */
        if (serve != SERVE_LABELS) announce(0);
    }
    while (setup_state == 1) Sleep(1);
    snprintf(dir, cap, "%s", d);
    *face = f;
    return setup_serve;
}

static uint64_t fnv(uint64_t h, const void *p, size_t n) {
    for (size_t i = 0; i < n; i++) h = (h ^ ((const uint8_t *)p)[i]) * 0x100000001b3ull;
    return h;
}

typedef struct { uint32_t off, len, idx; const uint8_t *data; } Run;   /* (idx: its place in textures.bin) */
static int run_cmp(const void *a, const void *b) {
    const Run *x = (const Run *)a, *y = (const Run *)b;
    return x->off != y->off ? (x->off < y->off ? -1 : 1) : (x->idx > y->idx) - (x->idx < y->idx);
}
static int run_order(const void *a, const void *b) {
    const uint32_t x = (*(const Run *const *)a)->idx, y = (*(const Run *const *)b)->idx;
    return (x > y) - (x < y);
}

static void add_run(Run **runs, size_t *nruns, size_t *cap, uint32_t off, uint32_t len, const uint8_t *data) {
    if (*nruns == *cap) *runs = (Run *)realloc(*runs, (*cap *= 2) * sizeof **runs);
    (*runs)[*nruns] = (Run){off, len, (uint32_t)*nruns, data};
    (*nruns)++;
}

/* prompts/Common.bntx.zs: the game's textures (prompts/Common.bntx) with the blocks of prompts/<face>/textures.bin that this
   pad's controls choose (nx2/prompt_assets.py: "HPTX", u32 count; each: u8 Switch button (0xff: always), u8 pad input, u16,
   u32 runs; each run: u32 offset, u32 length, the bytes; a later entry over an earlier). Written again only when the face, the
   controls or the blocks changed (prompts/Common.key) */
/* out: the game's file (game) with the runs written over it (a later one over an earlier where they meet), as raw zstd blocks;
   written again only when its key (keypath: the hash h of what chose the runs) changed */
static int write_patched(const char *game, const char *out, const char *keypath, uint64_t h, Run *runs, size_t nruns) {
    qsort(runs, nruns, sizeof *runs, run_cmp);
    char keyline[32] = "", want[32];
    FILE *f;
    if ((f = fopen(keypath, "r"))) {
        if (!fgets(keyline, sizeof keyline, f)) keyline[0] = 0;
        fclose(f);
    }
    snprintf(want, sizeof want, "%016llx", (unsigned long long)h);
    int ok = !strcmp(keyline, want) && GetFileAttributesA(out) != INVALID_FILE_ATTRIBUTES;
    if (!ok) {   /* the game's file through, the chosen runs written over it, out as raw zstd blocks */
        FILE *in = fopen(game, "rb"), *o = fopen(out, "wb");
        uint8_t *chunk = (uint8_t *)malloc(131072);
        ok = in && o && chunk;
        if (ok) {
            fseek(in, 0, SEEK_END);
            const uint64_t n = (uint64_t)ftell(in);
            fseek(in, 0, SEEK_SET);
            uint8_t head[10];
            zstd_head(head, n);
            ok = n < 0xFFFFFFFFull && fwrite(head, 1, 10, o) == 10;
            size_t first = 0;   /* (the first run that may reach this chunk) */
            const Run **here = (const Run **)malloc((nruns ? nruns : 1) * sizeof *here);
            ok = ok && here;
            for (uint64_t pos = 0; ok && pos < n;) {
                const size_t k = n - pos < 131072 ? (size_t)(n - pos) : 131072;
                ok = fread(chunk, 1, k, in) == k;
                while (first < nruns && runs[first].off + runs[first].len <= pos) first++;
                size_t nh = 0;   /* (the runs in this chunk, written in their order: a later one over an earlier) */
                for (size_t r = first; r < nruns && runs[r].off < pos + k; r++)
                    if (runs[r].off + runs[r].len > pos) here[nh++] = &runs[r];
                qsort(here, nh, sizeof *here, run_order);
                for (size_t i = 0; i < nh; i++) {
                    const Run *r = here[i];
                    const uint64_t a = r->off > pos ? r->off : pos;
                    const uint64_t z = r->off + r->len < pos + k ? r->off + r->len : pos + k;
                    memcpy(chunk + (a - pos), r->data + (a - r->off), (size_t)(z - a));
                }
                ok = ok && zstd_block(o, chunk, k, pos + k == n);
                pos += k;
            }
            free(here);
        }
        if (in) fclose(in);
        if (o) ok &= fclose(o) == 0;
        free(chunk);
        if (ok && (f = fopen(keypath, "w"))) {
            fputs(want, f);
            fclose(f);
        }
    }
    return ok;
}

static int build_textures(char *out, size_t cap) {
    char dir[MAX_PATH], path[MAX_PATH];
    int face;
    if (setup(dir, sizeof dir, &face) != SERVE_FACES) return 0;
    snprintf(path, sizeof path, "%sprompts/%s/textures.bin", dir, faces[face]);
    long tn;
    uint8_t *t = read_asset(path, "HPTX", &tn);
    if (!t) return 0;   /* (built without the textures: the game's) */
    int bind[HOS_SW_N];
    for (int b = 0; b < HOS_SW_N; b++) bind[b] = hos_binding(HOS_BIND_PAD, b, 0);
    uint64_t h = fnv(fnv(fnv(0xcbf29ce484222325ull, &face, sizeof face), bind, sizeof bind), t, (size_t)tn);
    /* the runs these controls choose */
    const uint32_t count = rd32le(t + 4);
    size_t at = 8, nruns = 0, cap_runs = 256;
    Run *runs = (Run *)malloc(cap_runs * sizeof *runs);
    for (uint32_t e = 0; e < count && at + 8 <= (size_t)tn; e++) {
        const int sw = t[at], pad = t[at + 1];
        const uint32_t nr = rd32le(t + at + 4);
        const int on = sw == 0xff || (sw < HOS_SW_N && bind[sw] == pad);
        at += 8;
        for (uint32_t r = 0; r < nr && at + 8 <= (size_t)tn; r++) {
            const uint32_t off = rd32le(t + at), len = rd32le(t + at + 4);
            if (len > (size_t)tn - at - 8) break;
            if (on) add_run(&runs, &nruns, &cap_runs, off, len, t + at + 8);
            at += 8 + len;
        }
    }
    snprintf(out, cap, "%sprompts/Common.bntx.zs", dir);
    snprintf(path, sizeof path, "%sprompts/Common.bntx", dir);
    char keypath[MAX_PATH];
    snprintf(keypath, sizeof keypath, "%sprompts/Common.key", dir);
    const int ok = write_patched(path, out, keypath, h, runs, nruns);
    hos_log("prompts: %s textures, %zu runs for this pad's controls%s", faces[face], nruns,
            ok ? "" : ": could not be written");
    free(runs);
    free(t);
    return ok;
}


/* the face the game was given (faces[]), -1 none: the Insert menu names the pad inputs as that controller does. -1 too
   until the game has asked for a prompt file: the menu asks from the present thread, and choose_face can wait for SDL */
int hos_prompts_face(void) {
    char dir[MAX_PATH];
    int face;
    if (setup_state < 2) return -1;
    setup(dir, sizeof dir, &face);
    return setup_state == 2 ? face : -1;
}

/* the Talk ring's place for each of A B X Y (0 east, 1 south, 2 north, 3 west: nx2/prompt_assets.py RING_PLACES): where its pad
   input is among the face buttons, else its own place on the Switch when free, else the first one free */
static void ring_places(const int *bind, int place[4]) {
    static const int of_pad[4] = {1, 0, 3, 2};   /* (HOS_PAD_SOUTH, EAST, WEST, NORTH) */
    int taken[4] = {0};
    for (int s = 0; s < 4; s++) {
        const int p = bind[s] >= 0 && bind[s] < 4 ? of_pad[bind[s]] : -1;
        place[s] = p >= 0 && !taken[p] ? p : -1;
        if (place[s] >= 0) taken[place[s]] = 1;
    }
    for (int s = 0; s < 4; s++) {
        if (place[s] >= 0) continue;
        int p = s;   /* (A B X Y's own places are 0 1 2 3) */
        if (taken[p])
            for (p = 0; taken[p]; p++) {}
        place[s] = p;
        taken[p] = 1;
    }
}

/* prompts/Common.blarc.zs: the game's layouts (prompts/Common.blarc) with
   - the Talk ring's A B X Y where their pad inputs are (prompts/ring.bin, nx2/prompt_assets.py: "HPRG", u32 count; each: u8
     group, u8 Switch button placed, u8 place, u8, u32 runs, the runs);
   - the ocarina hint's icons moved apart for the wide ones bound (prompts/<face>/hint.bin, nx2/prompt_assets.py HINTS: "HPHN",
     u32 count of pad inputs, each one's icon's extra width (f32), u32 panes; each: u32 offset, u8 slot, 3 bytes, f32 x): each
     icon the one before's extra further on, the last one where it is;
   none when both are as the game has them (the game's own file) */
static int build_layouts(char *out, size_t cap) {
    char dir[MAX_PATH], path[MAX_PATH];
    int face;
    if (setup(dir, sizeof dir, &face) != SERVE_FACES) return 0;
    int bind[HOS_SW_N], place[4];
    for (int b = 0; b < HOS_SW_N; b++) bind[b] = hos_binding(HOS_BIND_PAD, b, 0);
    ring_places(bind, place);
    const int ring_moved = !(place[0] == 0 && place[1] == 1 && place[2] == 2 && place[3] == 3);
    size_t nruns = 0, cap_runs = 64;
    Run *runs = (Run *)malloc(cap_runs * sizeof *runs);
    uint64_t h = fnv(0xcbf29ce484222325ull, place, sizeof place);
    long tn = 0, hn = 0;
    snprintf(path, sizeof path, "%sprompts/ring.bin", dir);
    uint8_t *t = ring_moved ? read_asset(path, "HPRG", &tn) : NULL;
    if (t) {
        const uint32_t count = rd32le(t + 4);
        size_t at = 8;
        for (uint32_t e = 0; e < count && at + 8 <= (size_t)tn; e++) {
            const int placed = t[at + 1], where = t[at + 2];
            const uint32_t nr = rd32le(t + at + 4);
            const int on = placed < 4 && place[placed] == where;
            at += 8;
            for (uint32_t r = 0; r < nr && at + 8 <= (size_t)tn; r++) {
                const uint32_t off = rd32le(t + at), len = rd32le(t + at + 4);
                if (len > (size_t)tn - at - 8) break;
                if (on) add_run(&runs, &nruns, &cap_runs, off, len, t + at + 8);
                at += 8 + len;
            }
        }
        h = fnv(h, t, (size_t)tn);
    }
    /* the hint's notes, in its order (Switch L R Y X A: up, down, left, right, A) */
    static const int notes[5] = {HOS_SW_L, HOS_SW_R, HOS_SW_Y, HOS_SW_X, HOS_SW_A};
    snprintf(path, sizeof path, "%sprompts/%s/hint.bin", dir, faces[face]);
    uint8_t *hint = read_asset(path, "HPHN", &hn);
    float *xs = NULL;
    int spread = 0;
    if (hint) {
        const uint32_t npads = rd32le(hint + 4);
        const size_t panes_at = 8 + 4 * (size_t)npads;
        float extra[5], shift[6] = {0};
        for (int i = 0; i < 5; i++) {
            const int p = bind[notes[i]];
            extra[i] = 0;
            if (p >= 0 && (uint32_t)p < npads && panes_at <= (size_t)hn) memcpy(&extra[i], hint + 8 + 4 * p, 4);
        }
        for (int i = 3; i >= 0; i--) shift[i] = shift[i + 1] - extra[i];   /* (an icon is drawn from its pane's left) */
        shift[5] = shift[0];   /* (the text with the first icon) */
        spread = shift[0] != 0;
        const uint32_t count = panes_at + 4 <= (size_t)hn ? rd32le(hint + panes_at) : 0;
        if (spread && count <= ((size_t)hn - panes_at - 4) / 12) {
            xs = (float *)malloc(count * sizeof *xs);
            for (uint32_t k = 0; k < count; k++) {
                const uint8_t *e = hint + panes_at + 4 + 12 * k;
                memcpy(&xs[k], e + 8, 4);
                xs[k] += shift[e[4] < 6 ? e[4] : 5];
                add_run(&runs, &nruns, &cap_runs, rd32le(e), 4, (const uint8_t *)&xs[k]);
            }
            h = fnv(fnv(h, shift, sizeof shift), hint, (size_t)hn);
        }
    }
    int ok = 0;
    if (nruns) {
        char keypath[MAX_PATH];
        snprintf(out, cap, "%sprompts/Common.blarc.zs", dir);
        snprintf(path, sizeof path, "%sprompts/Common.blarc", dir);
        snprintf(keypath, sizeof keypath, "%sprompts/Common.blarc.key", dir);
        ok = write_patched(path, out, keypath, h, runs, nruns);
        hos_log("prompts: the Talk ring's A B X Y at places %d %d %d %d, the ocarina hint %s%s", place[0], place[1], place[2],
                place[3], xs ? "spread" : "as is", ok ? "" : ": could not be written");
    }
    free(xs);
    free(hint);
    free(runs);
    free(t);
    return ok;
}

/* builds prompts/External.bfotf.zs for this run; 1 when there is one */
static int build(char *out, size_t cap) {
    char dir[MAX_PATH], path[MAX_PATH];
    int face;
    if (setup(dir, sizeof dir, &face) != SERVE_FACES) return 0;
    /* (a mod's size table is served, not ours: the faces' fonts, larger than the game's, do not fit it) */
    if (hos_mods_has(SIZES_PATH, ".rsizetable.zs")) {
        hos_log("prompts: a mod has the resource size table: the game's own icons in texts");
        return 0;
    }
    snprintf(path, sizeof path, "%sprompts/%s/External.bfotf", dir, faces[face]);
    long n;
    uint8_t *b = read_asset(path, NULL, &n);
    if (!b || n < 16 || n % 4) {
        hos_log("prompts: no %s: the game's own icons", path);
        free(b);
        return 0;
    }
    const uint32_t key = rd32le(b) ^ MAGIC;
    for (long i = 8; i < n; i += 4) wr32le(b + i, rd32le(b + i) ^ key);
    const int bound = bind_font(b + 8, (size_t)n - 8);
    for (long i = 8; i < n; i += 4) wr32le(b + i, rd32le(b + i) ^ key);
    snprintf(out, cap, "%sprompts/External.bfotf.zs", dir);
    const int ok = write_zstd_raw(out, b, (size_t)n);
    free(b);
    hos_log("prompts: %s icons, %d buttons on this pad's controls%s", faces[face], bound, ok ? "" : ": could not be written");
    return ok;
}

/* mods.c: the file for a RomFS path the faces replace (key: lower case, '/'), 1 with one. Asked only when no mod has
   the file: a mod's own wins */
int hos_prompts_romfs(const char *key, char *out, size_t cap) {
    static volatile LONG state[3];   /* the font, the textures, the layouts: 0 not built, 1 being built, 2 built, 3 none */
    static char path[3][MAX_PATH];
    const size_t kn = strlen(key);
    if (!strncmp(key, SIZES_PATH, sizeof SIZES_PATH - 1) && kn > 14 && !strcmp(key + kn - 14, ".rsizetable.zs")) {
        char dir[MAX_PATH];   /* (the game's size table with room for the faces' fonts, larger than its: nx2/prompt_assets.py) */
        int face;
        if (setup(dir, sizeof dir, &face) != SERVE_FACES) return 0;
        snprintf(out, cap, "%sprompts/rsizetable.zs", dir);
        return GetFileAttributesA(out) != INVALID_FILE_ATTRIBUTES;
    }
    const int which = !strcmp(key, FONT_KEY) ? 0 : !strcmp(key, TEXTURES_PATH) ? 1 : !strcmp(key, LAYOUTS_PATH) ? 2 : -1;
    if (which < 0) return 0;
    static int (*const builders[3])(char *, size_t) = {build, build_textures, build_layouts};
    if (InterlockedCompareExchange(&state[which], 1, 0) == 0)
        InterlockedExchange(&state[which], builders[which](path[which], MAX_PATH) ? 2 : 3);
    while (state[which] == 1) Sleep(1);
    if (state[which] != 2) return 0;
    snprintf(out, cap, "%s", path[which]);
    return 1;
}

/* nn_fs.c OpenFile, for a read: the labels' font to open instead of guest's, 1 when there is one. Decided at the font's
   first open; a later open of it gets the same answer */
int hos_prompts_redirect(const char *guest, char *out, size_t cap) {
    const char *rel = strstr(guest, ":/");
    if (!rel) return 0;
    rel += 2;
    while (*rel == '/') rel++;
    if (_stricmp(rel, FONT_PATH)) return 0;
    static volatile LONG state;   /* 0 not decided, 1 being decided, 2 decided */
    static char cache[MAX_PATH];  /* (the file made, empty: not the labels') */
    if (InterlockedCompareExchange(&state, 1, 0) != 0) {
        while (state != 2) Sleep(0);
    } else {
        char game[MAX_PATH], mod[MAX_PATH];
        int face;
        if (setup(game, sizeof game, &face) == SERVE_LABELS) {
            const size_t gn = strlen(game);
            const char sep = gn ? game[gn - 1] : '\\';
            const int fam = face_family[face];
            int binding[HOS_SW_N];
            for (int i = 0; i < HOS_SW_N; i++) binding[i] = hos_binding(HOS_BIND_PAD, i, 0);
            if (hos_mods_romfs(rel, mod, sizeof mod)) {   /* (the faces never serve the font here: a mod's) */
                hos_log("prompts: a mod gives %s (%s): it is used, not the %s labels", FONT_PATH, mod, family_names[fam]);
            } else {
                char dir[MAX_PATH], path[MAX_PATH], note[600];
                snprintf(dir, sizeof dir, "%sprompts", game);
                snprintf(path, sizeof path, "%s%ccache", dir, sep);
                CreateDirectoryA(path, NULL);
                snprintf(path, sizeof path, "%s%ccache%cExternal.%s.bfotf.zs", dir, sep, sep, family_names[fam]);
                if (prompts_make(dir, family_names[fam], binding, path, note, sizeof note)) {
                    snprintf(cache, sizeof cache, "%s", path);
                    hos_log("prompts: %s labels (%s): %s; the game reads %s", family_names[fam], setup_from, note, path);
                } else {
                    hos_log("prompts: %s; the game's own button font", note);
                }
            }
            /* (the HUD cross's letters follow what the font was given: the family when the font was made, else the game's own) */
            announce(cache[0] ? fam : 0);
        }
        InterlockedExchange(&state, 2);
    }
    if (!cache[0]) return 0;
    snprintf(out, cap, "%s", cache);
    return 1;
}
#endif
