// (relink) ReLink's own diagnostics in gpu/vk/vk_replay.cpp and vk_texture.cpp, stubbed for the checks that cut functions out of
// those files and run them alone (forced in with -include): the checkpoints' notes, the timeline's signal ring
// (RX_VK_TL_LOG), which thread made a timeline value, the stall watch, the textures made ahead. None of them changes what is
// recorded, submitted or waited for, so the checks see the same commands with or without them.
#pragma once
#include <vulkan/vulkan.h>
#include <atomic>
#include <cstdint>
#include <mutex>

inline void checkpoint_note(VkCommandBuffer, uint64_t, char, const char*, ...) {}
inline void texture_prefetch_some() {}
inline std::atomic<uint64_t> value_seen[256];
inline std::atomic<uint32_t> value_tid[256];
inline std::atomic<uint64_t> value_begun{0}, value_at_present{0};
inline std::atomic<uint64_t> rec_sent_pub{0};
inline void stall_watch_start() {}
struct TlSignal { uint64_t value; int64_t at_us; uint32_t tid; };
inline TlSignal tl_ring[64];
inline uint64_t tl_ring_n = 0;
inline std::mutex tl_mu;
inline bool tl_log_on() { return false; }
inline int64_t tl_now_us() { return 0; }
inline void tl_note_signal(uint64_t) {}
inline void timeline_stall_note(uint64_t, int64_t) {}
inline std::atomic<uint32_t> present_tid{0};
#ifndef _WINDOWS_   // (windows.h not in these checks)
inline uint32_t GetCurrentThreadId() { return 1; }
#endif
