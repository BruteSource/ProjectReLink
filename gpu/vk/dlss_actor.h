// (relink) NVIDIA DLSS's actor motion (vk_dlss.cpp): what is worked out on the CPU for a skinned draw drawn again, kept
// apart so tests/test_dlss_actor.cpp checks it without a GPU. Header only, no Vulkan.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace dlss_actor {

/// A draw's name across frames: its model (vertex and index buffers, count, base vertex, program) and which of the frame's
/// draws of that model it is (the same model drawn twice: the n-th draw of it is matched with the n-th the frame before)
inline uint64_t key(uint64_t vbuf, uint64_t ibuf, int count, int base_vertex, uint64_t program, int nth) {
    uint64_t h = 0x5bd1e995;
    for (uint64_t v : {vbuf, ibuf, (uint64_t)(uint32_t)count, (uint64_t)(uint32_t)base_vertex, program}) {
        h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
        h *= 0xff51afd7ed558ccdull;
    }
    return (h & ~0xffull) | (uint64_t)std::clamp(nth, 0, 255);
}
inline bool same_model(uint64_t a, uint64_t b) { return a >> 8 == b >> 8; }

/// (relink) A copy of a model, for pair_by_place: where it is (place_of) and which draw of the model it is (its n-th)
struct Placed {
    float place[3];
    int nth;
};

/// (relink) Which of the frame before's copies of a model each of this frame's copies is, by place: for each of `now`, an
/// index into `then`, or -1 (none: the camera's motion then, never another copy's). All copies are paired at once, the
/// nearest pairs first, and never further apart than `reach` (in world units, moved between the two frames). On a tie (the
/// same geometry drawn twice for one object, both at one place) the same n-th draw pairs first. The pairing by draw order
/// (each copy with the frame before's same n-th) is kept when it is as good: every pair of it within the reach, and either
/// more copies paired than nearest first, or as many with the distance moved over all of them no longer (a total over
/// fewer pairs is not comparable: two copies 0.9 apart both moving 0.5 pair one by nearest first, at 0.4, and two by
/// draw order, at 0.5 each, which is right). So the reach is all that keeps draw order from pairing a row of copies each
/// with its neighbour (a stone's frame before the next one's, after a stone changes model): it must stay under the copies'
/// spacing, as actor_motion keeps it (2 at the most, the Gossip Stones stand 2.3 apart).
/// By draw order alone, the four Gossip Stones drawn in another order took each other's places as their own frame before,
/// and DLSS Frame Generation drew a stone part way to the next one. Taking the nearest free copy in draw order also failed:
/// in a row of evenly spaced stones, a stone whose own frame before is missing (not drawn, or drawn by the other model the
/// game uses for them) took its neighbour's. Nearest first alone fails the other way: two copies 0.6 apart that both move
/// 0.35 have the first one's new place nearest the second's old one, and nearest first swaps them where draw order (0.35
/// each, against 0.25 and 0.95) was right
inline std::vector<int> pair_by_place(const std::vector<Placed>& now, const std::vector<Placed>& then, float reach) {
    struct Candidate {
        double d;     // (squared)
        bool other;   // (not the same n-th: on a tie at one place, the same n-th pairs first)
        int i, j;
    };
    std::vector<Candidate> candidates;
    const double r2 = (double)reach * (double)reach;
    for (int i = 0; i < (int)now.size(); i++)
        for (int j = 0; j < (int)then.size(); j++) {
            double d = 0.0;
            for (int c = 0; c < 3; c++) {
                const double e = (double)now[i].place[c] - (double)then[j].place[c];
                d += e * e;
            }
            if (std::isfinite(d) && d <= r2) candidates.push_back({d, now[i].nth != then[j].nth, i, j});
        }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        return a.d != b.d ? a.d < b.d : a.other != b.other ? !a.other : a.i != b.i ? a.i < b.i : a.j < b.j;
    });
    std::vector<int> pairs(now.size(), -1);
    std::vector<char> taken(then.size(), 0);
    const auto distance = [&](int i, int j) {
        double d = 0.0;
        for (int c = 0; c < 3; c++) {
            const double e = (double)now[i].place[c] - (double)then[j].place[c];
            d += e * e;
        }
        return std::sqrt(d);
    };
    int nearest_n = 0;
    double nearest_total = 0.0;
    for (const Candidate& c : candidates)
        if (pairs[c.i] < 0 && !taken[c.j])
            pairs[c.i] = c.j, taken[c.j] = 1, nearest_n++, nearest_total += distance(c.i, c.j);
    // (by draw order: kept when it is no worse, as above. A copy without a same n-th then is left unpaired by it)
    std::vector<int> by_order(now.size(), -1);
    std::vector<char> used(then.size(), 0);
    int order_n = 0;
    double order_total = 0.0;
    for (int i = 0; i < (int)now.size(); i++) {
        int j = 0;
        while (j < (int)then.size() && then[j].nth != now[i].nth) j++;
        if (j == (int)then.size()) continue;
        const double d = distance(i, j);
        if (used[j] || !(d <= (double)reach)) return pairs;   // (not within the reach: nearest first; NaN fails here too)
        by_order[i] = j, used[j] = 1, order_n++, order_total += d;
    }
    if (order_n > nearest_n || (order_n == nearest_n && order_total <= nearest_total + 1e-6)) return by_order;
    return pairs;
}

/// (relink) Where a skinned draw is, to tell copies of one model apart: its origin plus the mean of its bones'
/// translations. pose: the origin (12 bytes, then 4 of padding), then nbones 3 x 4 row-major matrices, as the actor pass
/// keeps it (world = sum(w B p) + origin). A model placed by its origin differs there; copies placed by their bones at one
/// origin differ in the bones (the game's copies of one model share an origin on a grid of 10 units, the Gossip Stones
/// among them); the sum is the place either way. Bones with a translation that is not finite are left out
inline void place_of(const uint8_t* pose, uint32_t nbones, float place[3]) {
    float o[3];
    std::memcpy(o, pose, sizeof o);
    double t[3] = {0.0, 0.0, 0.0};
    uint32_t used = 0;
    for (uint32_t b = 0; b < nbones; b++) {
        float m[12];
        std::memcpy(m, pose + 16 + (size_t)b * 48, sizeof m);
        if (!std::isfinite(m[3]) || !std::isfinite(m[7]) || !std::isfinite(m[11])) continue;
        t[0] += m[3], t[1] += m[7], t[2] += m[11];
        used++;
    }
    for (int c = 0; c < 3; c++) place[c] = o[c] + (used ? (float)(t[c] / used) : 0.0f);
}

/// shaders/dlss_actor.vert's push constants (the fragment stage's the same)
struct Push {
    uint64_t vertices;   // (the vertex stream's device address)
    uint64_t indices;    // (the index buffer's, 4-aligned down: first says where the draw's indices start in it)
    uint64_t origins[2]; // (the draw's origin, xyz: this frame's and the frame before's, copied into the pose buffers)
    uint64_t bones[2];   // (its palettes: 3 x 4 row-major matrices, 12 floats a bone)
    uint32_t nbones;
    uint32_t stride;     // (in words)
    uint32_t count;      // (the vertices in the stream: an index past them draws nothing)
    uint32_t first;      // (in indices, from the address)
    uint32_t itype;      // (0: 8-bit, 1: 16-bit, 2: 32-bit indices)
    int32_t base_vertex;
    uint32_t pos, sets;  // (bytes in a vertex: the position; the joint and weight sets, 1 or 2)
    uint32_t joints[2], weights[2];
    uint32_t formats;    // (kHalfPosition, kByteJoints << set, kOneJoint)
    uint32_t tolerance;  // (depth steps from the scene's within which a pixel is the draw's)
};
static_assert(sizeof(Push) == 6 * 8 + 14 * 4 && sizeof(Push) <= 128, "dlss_actor.vert's push constants");

/// Where a draw's indices are for the shader: the address 4-aligned down, and its first index from there
inline void index_start(uint64_t address, int itype, uint64_t* aligned, uint32_t* first) {
    *aligned = address & ~3ull;
    *first = (uint32_t)((address & 3) >> (itype < 0 ? 0 : itype > 2 ? 2 : itype));
}

/// Push::formats: the position is RGBA16F (else RGB32F); a set's joints are RGBA8UI (else RGBA16UI); kOneJoint: the first
/// set is one R8UI joint a vertex and no weights (each vertex wholly on one bone: the models the game skins rigidly)
constexpr uint32_t kHalfPosition = 1, kByteJoints = 2, kOneJoint = 8;
/// (a diagnostic, RX_VK_DLSS_ACTOR_MARK) the draw writes a fixed motion of 48 px to the right where it would write its own:
/// with RX_VK_DLSS_DEBUG=motion the picture then shows which pixels the draw was found to cover
constexpr uint32_t kMark = 16;
/// (0.7.9.3) A rigid draw: no joints in its vertices, its one "bone" is the object's 3 x 4 world matrix (the object buffer's
/// first 48 bytes) and its origin is none (the matrix holds the move). Each vertex wholly on that matrix
constexpr uint32_t kRigid = 32;
/// (relink) The frame chain's encoding (vk_temporal.cpp, vk_draw.cpp skin_check), a bit per set: set n is a single influence
/// (kSingle << n: an R8 weight, its joint R8UI with kByteJoints << n, else R16UI), two influences (kPair << n: an RG8 weight
/// pair and an RG8UI joint pair), or no weights, its one joint weighing 1 (kNoWeight << n, with kSingle). NOT YET what
/// shaders/dlss_actor.vert reads: it reads kOneJoint and kRigid, the same bits as kSingle and kPair, so the two encodings must
/// be one before the chain's actor motion draws with it (the shader's SPIR-V rebuilt: ledger)
constexpr uint32_t kSingle = 8;
constexpr uint32_t kPair = 32;
constexpr uint32_t kNoWeight = 128;

/// A rigid draw's world matrix (3 x 4, row major) against the frame before's of the same model: whether it is the identity
/// (the scene's fixed geometry, drawn in world space: its motion is the camera's), how far its translation moved, whether
/// any of its 12 words changed
inline bool identity_3x4(const float* m, float eps = 1e-5f) {
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 4; c++)
            if (std::fabs(m[r * 4 + c] - (r == c ? 1.0f : 0.0f)) > eps) return false;
    return true;
}
inline float moved_by(const float* a, const float* b) {
    const float dx = a[3] - b[3], dy = a[7] - b[7], dz = a[11] - b[11];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}
inline bool same_3x4(const float* a, const float* b) { return std::memcmp(a, b, 48) == 0; }
/// The index of the frame before's matrix (of n, 12 floats each) nearest a, by translation, within reach; -1: none (a model
/// first seen, or every one of them too far to be this object)
inline int nearest(const float* a, const float* before, size_t n, float reach) {
    int best = -1;
    float bd = reach;
    for (size_t i = 0; i < n; i++) {
        const float d = moved_by(a, before + i * 12);
        if (d <= bd) bd = d, best = (int)i;
    }
    return best;
}

/// The cameras' buffer, 36 words: this frame's camera (as drawn, jittered), the frame before's (its jitter taken off), this
/// frame's jitter in clip space, the render size
constexpr uint32_t kHeadWords = 36;

} // namespace dlss_actor
