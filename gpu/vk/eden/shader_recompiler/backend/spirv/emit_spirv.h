// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <vector>

#include "common/common_types.h"
#include "shader_recompiler/backend/bindings.h"
#include "shader_recompiler/backend/spirv/mma_layout.h"
#include "shader_recompiler/frontend/ir/program.h"
#include "shader_recompiler/profile.h"
#include "shader_recompiler/runtime_info.h"

namespace Shader::Backend::SPIRV {

constexpr u32 NUM_TEXTURE_SCALING_WORDS = 4;
constexpr u32 NUM_IMAGE_SCALING_WORDS = 2;
constexpr u32 NUM_TEXTURE_AND_IMAGE_SCALING_WORDS =
    NUM_TEXTURE_SCALING_WORDS + NUM_IMAGE_SCALING_WORDS;

struct RescalingLayout {
    alignas(16) std::array<u32, NUM_TEXTURE_SCALING_WORDS> rescaling_textures;
    alignas(16) std::array<u32, NUM_IMAGE_SCALING_WORDS> rescaling_images;
    u32 down_factor;
};
struct RenderAreaLayout {
    std::array<f32, 4> render_area;
};
constexpr u32 RESCALING_LAYOUT_WORDS_OFFSET = offsetof(RescalingLayout, rescaling_textures);
constexpr u32 RESCALING_LAYOUT_DOWN_FACTOR_OFFSET = offsetof(RescalingLayout, down_factor);
constexpr u32 RENDERAREA_LAYOUT_OFFSET = offsetof(RenderAreaLayout, render_area);
// (relink) guest memory's page table, a u64 device address pushed to every compute program that reads global memory, after the blocks
// above. It was a constant in the SPIR-V, and the address changes from run to run: the drivers' pipeline caches never hit
constexpr u32 GUEST_PAGES_PUSH_OFFSET = sizeof(RescalingLayout) + sizeof(RenderAreaLayout);
// (relink) a task program's first workgroup: NVN draws tasks [first, first + count), Vulkan from 0. The address of the draw's first
// (a u32, 16 bytes per draw of an indirect draw, read at + DrawIndex * 16) is pushed here
constexpr u32 MESH_FIRST_PUSH_OFFSET = GUEST_PAGES_PUSH_OFFSET + 8;
// (relink) the mesh shader fallback's buffers, after it: the task payloads and the vertex records (u64 device addresses).
// Paths without the fallback never push them.
constexpr u32 MESH_FALLBACK_PUSH_OFFSET = MESH_FIRST_PUSH_OFFSET + 8;
constexpr u32 MESH_FALLBACK_PAYLOAD_PUSH_OFFSET = MESH_FALLBACK_PUSH_OFFSET;
constexpr u32 MESH_FALLBACK_RECORDS_PUSH_OFFSET = MESH_FALLBACK_PUSH_OFFSET + 8;
constexpr u32 MESH_FALLBACK_PUSH_END = MESH_FALLBACK_PUSH_OFFSET + 16;
// (relink, issue 640) the fallback's first task workgroup (or mesh workgroup, for a mesh program without a task) of the batch being
// dispatched, a u32 in RescalingLayout's padding after down_factor: a draw of more workgroups than the slots hold runs as several
// dispatches, each from 0, and the program reads its workgroup index plus this. Only the fallback's task and mesh stages declare it
constexpr u32 MESH_FALLBACK_BASE_PUSH_OFFSET = RESCALING_LAYOUT_DOWN_FACTOR_OFFSET + 4;
static_assert(MESH_FALLBACK_BASE_PUSH_OFFSET + 4 <= sizeof(RescalingLayout));
// (relink) the fallback's mesh workgroups a draw can run: each gets a record slot and a payload. The vertex stage draws
// this many slots and holds the ones no mesh workgroup wrote to outside the clip volume.
constexpr u32 MESH_FALLBACK_CAPACITY = 1024;
// (relink, mma_layout.h mesh_fallback_shared_warp) the shared warp's words in workgroup memory: an if with a warp operation
// inside has the lanes that entered it and those that reached it; a ballot or a vote its lanes and those that arrived; a shuffle
// a value a lane and those that arrived, or one value where the source lane is a constant
constexpr u32 WARP_REGION_WORDS = 2;
constexpr u32 WARP_BALLOT_WORDS = 2;
constexpr u32 WARP_SHUFFLE_WORDS = 33;
constexpr u32 WARP_BROADCAST_WORDS = 2;
constexpr u32 WARP_WAIT = 1u << 16;   // (a wait for other lanes gives up after this many reads: a wrong word, not a hung GPU)
// (its counters, four words right past the records buffer's regular end, which vk_draw.cpp fallback_buffers_of adds and
// clears when the shared warp or the attribute pool is on: the waits that gave up, with RX_VK_MESH_SHARED_WARP_CHECK the
// answers compared with the subgroup's and those that differed, and the attribute pool's waits for a slot that gave up
// (mma_layout.h mesh_fallback_global_attributes). They only grow and wrap; fallback_warp_counters logs them)
constexpr u32 WARP_COUNTER_BYTES = 16;
constexpr u32 WARP_COUNTER_WAITS = 0;
constexpr u32 WARP_COUNTER_COMPARED = 4;
constexpr u32 WARP_COUNTER_DIFFERENT = 8;
constexpr u32 WARP_COUNTER_POOL_WAITS = 12;

[[nodiscard]] std::vector<u32> EmitSPIRV(const Profile& profile, const RuntimeInfo& runtime_info, IR::Program& program, Bindings& bindings);
[[nodiscard]] inline std::vector<u32> EmitSPIRV(const Profile& profile, IR::Program& program) {
    Bindings binding;
    return EmitSPIRV(profile, {}, program, binding);
}
// (relink, AMD RDNA 3/4) whether HMMA_nx2 in the program runs on the WMMA 16x16x16 tiles (mma_layout.h mma_wmma16):
// every subgroup full and the tiles fit the shared memory of the device. Otherwise EmitSPIRV gives it the software multiply
[[nodiscard]] bool Wmma16Fits(const Profile& profile, const IR::Program& program);

} // namespace Shader::Backend::SPIRV
