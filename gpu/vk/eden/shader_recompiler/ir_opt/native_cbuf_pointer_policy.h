// SPDX-License-Identifier: MIT
// (relink) When a graphics stage's global memory access, tracked to a constant buffer other than c0, stays on the run-time
// address search instead of being rebased on that buffer (global_memory_to_storage_buffer_pass.cpp CollectStorageBuffers).
// tests/test_native_cbuf_pointer_policy.py
#pragma once

#include <cstdint>

namespace native_cbuf_pointer_policy {

/// Two cases leave the access global:
/// - a geometry stage (vertex, tessellation, geometry, task, mesh) whose address is partly loaded from memory: rebasing it on
///   one constant buffer word loses the loaded path (the far foliage and mesh programs took float constants at c5+0x60 for a
///   buffer and drew white or sky-blue plants). Geometry stages only: in the fragment stage it drew black rectangles in the
///   sky and lifted the castle's lighting;
/// - any graphics stage of a native program (fragment too) whose candidate word is not a mapped GPU pointer: a native
///   argument table mixes pointers with handles, sizes, strides and floats (da7a7ab28b8e73d9's fragment stage took c5+0's
///   0x4180000000000200, 16.0f and a 0x200 scalar, for a pointer).
/// c0 (the driver's bank) and compute stages keep their paths.
inline bool leave_global(bool native_program, bool graphics_stage, bool geometry_stage, uint32_t cbuf_index,
                         bool address_loads_memory, bool mapped_pointer) noexcept {
    if (cbuf_index == 0) {
        return false;
    }
    return (geometry_stage && address_loads_memory) || (graphics_stage && native_program && !mapped_pointer);
}

} // namespace native_cbuf_pointer_policy
