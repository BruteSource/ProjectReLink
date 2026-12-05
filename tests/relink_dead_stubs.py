"""What ReLink's dead images' list, destroy_later and texture_frame's loop over the dead read besides upstream's, for the tests
that cut them out of gpu/vk/vk_texture.cpp: the images recycled as spares (RX_VK_SPARE_*), a render target's stand-ins (issue 21)
and the background decodes (igpu-fix). All of it off here: what those tests check is the rest.

add(fixture) puts GLOBALS before the fixture's `struct Texture {`, TEXTURE_FIELDS at its start, and LOOP_LOCALS before the
loop over the dead when it has it."""

GLOBALS = r"""
// ---- (relink) tests/relink_dead_stubs.py: what ReLink's dead list adds, off here ----
#ifndef RELINK_DEAD_STUBS
#define RELINK_DEAD_STUBS
struct VkImageCreateInfo { int sType = 0; };
constexpr int VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO = 14;
struct AsyncTex { std::atomic<bool> cancelled{false}; };
[[maybe_unused]] static std::atomic<int64_t> st_async_cancelled{0};
[[maybe_unused]] static std::mutex stand_in_mu;
[[maybe_unused]] static bool recycle_on() { return false; }
[[maybe_unused]] static const uint64_t kSpareBytes = 192ull << 20;
[[maybe_unused]] static int64_t st_newest_evicted, st_newest_kept, st_newest_tight, st_recycled, st_fresh;
template <class F> [[maybe_unused]] static void reap(F&& f) { f(); }
#endif
"""

TEXTURE_FIELDS = r"""
    std::shared_ptr<AsyncTex> async;   // (relink: its background decode, none here)
    bool sparse = false;
    VkImageCreateInfo ci{};   // (relink: sType set when it may be recycled)
    struct StandIn { VkImage image{}; VmaAllocation allocation{}; std::vector<VkImageView> views; };
    std::vector<StandIn> stand_ins;   // (relink, issue 21)
"""

SPARES = r"""
struct Spare { VkImageCreateInfo ci; VkImage image; VmaAllocation allocation; uint64_t frame, bytes; };
[[maybe_unused]] static std::vector<Spare> spares;
[[maybe_unused]] static uint64_t spare_bytes;
"""

LOOP_LOCALS = r"""
    // (relink: texture_frame's locals the loop reads: no spares kept, no limit a frame)
    [[maybe_unused]] const bool tight = false, strict = false, newest = false, keep_tight = false;
    [[maybe_unused]] const uint64_t spare_cap = kSpareBytes, frame_no_here = 0;
    [[maybe_unused]] int destroyed = 0;
    [[maybe_unused]] const int per_frame = 1 << 30;
"""

INCLUDES = "#include <atomic>\n#include <memory>\n#include <mutex>\n#include <vector>\n"


def add(fixture, frame_no=True):
    """The fixture with the stubs in (see above). frame_no: the loop's own frame_no is declared (False: the fixture has one)"""
    head = "struct Texture {"
    at = fixture.index(head)
    line_end = fixture.index("\n", at) + 1
    fixture = fixture[:at] + GLOBALS + fixture[at:line_end] + TEXTURE_FIELDS + fixture[line_end:]
    texture_end = fixture.index("\n};\n", fixture.index(head)) + 4
    fixture = fixture[:texture_end] + SPARES + fixture[texture_end:]
    loop = "    for (auto it = dead.begin(); it != dead.end()"
    if loop in fixture:   # (the loop cut in: its locals before it)
        local = LOOP_LOCALS + ("    [[maybe_unused]] const uint64_t frame_no = frame_no_here;\n" if frame_no else "")
        at = fixture.index(loop)
        fixture = fixture[:at] + local + fixture[at:]
    first_include = fixture.index("#include")
    return fixture[:first_include] + INCLUDES + fixture[first_include:]
