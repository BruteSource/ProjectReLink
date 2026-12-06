// NVIDIA DLSS Super Resolution, or (relink) AMD FSR 3.1, in place of OoT's gameplay upscale network (vk_dlss.cpp). DLSS is
// built in only with NVIDIA's NGX SDK (RELINK_NGX, scripts/ngx_sdk.py: Linux and Windows); without it these say DLSS is not
// there. FSR is in every build, where AMD's runtime loads (vk_fsr.h). The names say dlss for either.
#pragma once

#include <vector>
#include "dlss_nr_support.h"
#include "dlss_nr_settings.h"
#include "nr_metrics.h"

#include "vk_internal.h"

namespace mkwvk {

struct TemporalEngine;
struct TemporalFrame;
struct TemporalImage;
struct Texture;

/// Whether this build has DLSS in it (RELINK_NGX)
bool dlss_built();

// ---- DLSS 5 (NVIDIA's neural rendering, NGX feature 18): after the temporal upscaler, before the HUD ----
/// The model's working size this frame, a percent of the picture (the DLSS 5 model resolution row's)
int dlss_nr_scale();
void dlss_nr_idle();
bool dlss_nr_pending();   // (a check asked for (dlss_nr_retry) waits for the recording thread)
/// Before the process exits (mkwvk_close_asked): DLSS 5 made no more, and what it made let go by the recording thread once
/// the frames that used it are done on the GPU, waited for (2 s at most)
void dlss_nr_close();
/// dlss_nr_close was asked: each present lets DLSS 5's memory go (vk_temporal.cpp temporal_idle)
bool dlss_nr_closing();
/// The model over the upscaler's picture (vk_temporal.cpp draw_engine): true with result the picture to show instead of
/// f.output; false, nothing done (off, not available, or failed: the upscaler's picture is shown)
bool dlss_nr_chain(VkCommandBuffer cmd, TemporalFrame& f, bool native_hdr, TemporalImage& result);
/// The menu's DLSS 5 rows show (gpu/vk/settings/dlss5.cpp): NVIDIA's model, nvngx_dlssnr.dll, is in one of the folders NGX
/// searches for DLSS's runtime (runtime_dirs: RX_VK_DLSS_DIR, the game's ngx folder, LOCALAPPDATA's ReLink/ngx), or
/// (Windows) the known community FP16 one in such a folder's fp16 folder (dlss_nr_model.h), on an NVIDIA GPU, in a build
/// with DLSS. Linux: only with RX_VK_DLSS_NR_LINUX=1 (native NGX finds its own runtime). Looked for once a run: a DLL put in
/// while the game runs shows the rows at the next start
bool dlss_nr_offered();
/// The DLSS 5 model row shows (gpu/vk/settings/dlss5.cpp): an RTX 50 with both files, NVIDIA's and the known FP16 one (Windows)
bool dlss_nr_model_offered();
enum DlssNrStatus { NR_WAITING, NR_ACTIVE, NR_PENDING, NR_FAILED };
DlssNrStatus dlss_nr_status();   // (the last evaluation's, for the menu: never inferred from the On row)
dlss_nr::Issue dlss_nr_check(bool refresh = false);   // (the last check's; refresh asks the recording thread to check again)
dlss_nr::Issue dlss_nr_issue();   // (why DLSS 5 does not run now, whether or not it is On)
void dlss_nr_retry();             // (checked again: the menu's DLSS 5 row turned On)
/// What the menu's DLSS 5 rows hold, for the renderer (the recording thread takes a copy each frame)
struct DlssNrControls {
    bool requested = false;
    dlss_nr::Settings model;   // (latched when the model's feature is made: a change makes it again, once it settles)
    int detail = 100, color = 100;   // (the composite's, at once: hundredths of the way to the model's picture, of its colour)
    int highlight = 20;              // (the most the model may brighten or darken a pixel, tenths of a ratio)
    int debug = 0;                   // (RX_VK_DLSS_NR_DEBUG's view for this run, never saved)
    int scale = 100;                 // (the model's working size, a percent of the picture)
    int model_file = 0;              // (the DLSS 5 model row as the run started, dlss_nr::ModelChoice: which file runs)
};
void dlss_nr_publish(const DlssNrControls& controls);
/// Lock-free telemetry for the FPS counter's Dev level; owned_bytes leaves out what NVIDIA's runtime allocates itself
dlss_nr::MetricsView dlss_nr_metrics();
/// Why DLSS cannot be chosen here (the Insert menu's Upscaler row says it), DLSS_OK when it can or is not known yet
// (relink) DLSS_RUNTIME_NOT_ASCII: Linux, DLSS's runtime only in folders whose path is not all ASCII, which NGX does not load
enum DlssWhy { DLSS_OK, DLSS_NOT_BUILT, DLSS_ENV_OFF, DLSS_NEEDS_RTX, DLSS_NEEDS_DRIVER, DLSS_NO_RUNTIME,
               DLSS_RUNTIME_NOT_ASCII, DLSS_NOT_STARTED, DLSS_WHY_COUNT };
DlssWhy dlss_why();
/// Asks NGX once whether DLSS runs on this device, so dlss_why knows before the first upscale (the menu, when it opens).
/// Nothing off an NVIDIA device with NGX's extensions, or in a build without DLSS
void dlss_probe();
/// What is asked for: 0 off, 1 DLSS (in place of the game's gameplay upscale, at any render share), 2 DLAA (anti-aliasing at the render size, the 3D at full scale),
/// 3 AMD FSR (as DLSS), 4 AMD FSR native AA (as DLAA): the Insert menu's Upscaler row (opts.dlss), or RX_VK_DLSS=0 to 4 over
/// it. 0 when dlss_why() (DLSS, DLAA) or fsr_why() (FSR) says it cannot run
int dlss_mode();
bool dlss_wanted();   // (dlss_mode() != 0)
/// DLAA or FSR native AA: the 3D drawn at full scale, whatever the Render resolution row says (rx_option 2 and 3)
bool dlss_full_scale();
/// A feature that was not made is asked for again at the next upscale (vk_dlss.cpp prepare's refusal): the player changed
/// a row the feature is made from (vk_temporal.cpp temporal_reset_failure, with the chain's lock held, as prepare has it).
/// A refusal for want of video memory is also retried after a bounded interval without this.
void dlss_retry();
/// (relink, RX_VK_DLSS_PREWARM) Whether NGX has started, without waiting for it: 1 started, 0 it will not start here, -1
/// not asked yet or being asked now (dlss_probe's thread holds its lock: the replay does not wait for its ~450 ms)
int dlss_ngx_ready();
/// The instance's extensions DLSS needs, added to `want` when the loader has them (all: what it has)
void dlss_instance_extensions(std::vector<const char*>& want, const std::vector<VkExtensionProperties>& all);
/// The device's extensions DLSS needs, added to `want` when the device has them
void dlss_device_extensions(std::vector<const char*>& want, const std::vector<VkExtensionProperties>& all);
/// A draw into a scene-sized target (colour target 0 and the depth target), with the vertex stage's uniform buffer 3 at
/// `camera` (its size): the camera of the frame, when that buffer holds one
void dlss_note_scene_draw(const Texture* color0, uint32_t width, uint32_t height, Texture* depth, uint64_t camera,
                          uint64_t camera_size);
/// A skinned draw into a scene-sized target (vk_draw.cpp finds them by their vertex layout): what DLSS's motion needs to draw
/// it again with this frame's bones and the frame before's (actor motion: Link, the others, what moves by itself)
struct DlssSkin {
    const Texture* depth = nullptr;   // (its depth target: only the scene's are taken)
    uint64_t vbuf = 0, vsize = 0;     // (vertex stream 0)
    uint32_t stride = 0;
    uint32_t pos = 0;                 // (byte offsets in a vertex: the position, RGB32F or RGBA16F)
    uint32_t joints[2]{}, weights[2]{};   // (RGBA16UI or RGBA8UI joints and RGBA8 weights, four a set; sets: 1 or 2)
    int sets = 0;
    uint32_t formats = 0;             // (dlss_actor::Push::formats)
    uint64_t ibuf = 0;
    int itype = 0, count = 0, base_vertex = 0;
    uint64_t bones = 0, bones_size = 0;   // (the palette: 3 x 4 row-major matrices, model space to the camera's world)
    uint64_t object = 0, object_size = 0; // (the object's buffer: its origin at 0x40)
    uint64_t program = 0;
};
void dlss_note_skinned_draw(const DlssSkin& k);
/// (0.7.9.3) A rigid draw into a scene-sized target: no joints, the object's buffer (k.object) starting with its 3 x 4 world
/// matrix. Where that matrix moved since the frame before, the draw is drawn again with both (vk_dlss.cpp actor_motion)
void dlss_note_rigid_draw(const DlssSkin& k);
/// (relink, 0.7.9.3) The see-through mask (vk_dlss.cpp; RX_VK_DLSS_MASK=0: none): vk_draw.cpp's draw before a blended draw into a
/// scene-like target (B10G11R11 with a depth: color0, its view and size), outside a pass (it ends the open one); and end_pass
/// as a pass into such a target ends
void dlss_scene_blended(VkCommandBuffer cmd, Texture* color0, VkImageView view, uint32_t w, uint32_t h);
/// (relink, 0.7.9.3) A draw of the game's post chain (vk_draw.cpp, program key and its first target): the composite (scene,
/// bloom, exposure, ACES) is noted, so the upscalers can take the picture before the game's SMAA
struct NvnState;
void dlss_note_post_draw(VkCommandBuffer cmd, uint64_t key, Texture* color0, uint32_t w, uint32_t h, const NvnState& st);
void dlss_scene_pass_end(VkCommandBuffer cmd, Texture* color0, VkImageView view, uint32_t w, uint32_t h);

/// A gameplay upscale's dispatch (program `key`; vk_draw.cpp's dlss_stand_in finds them: the 4/3 network fd029a317a9a4b94 at
/// the game's usual 3/4, the same-size pass 9dc98871eb7fc101 at full size, and one network of its own for each other share): its input as it samples it (in, in_view) and its output's storage
/// view (out at level 0). known: one of the gameplay networks by its key (the 4/3 one, the full-size pass); else a network of
/// that shape (the fixed shares' own), taken only when its input is this frame's scene and its output the picture, and left
/// to run without a word otherwise. true: DLSS wrote the output (the dispatch is left out); false: the network runs, the
/// reason logged
bool dlss_upscale(VkCommandBuffer cmd, uint64_t key, bool known, Texture* in, VkImageView in_view, Texture* out,
                  VkImageView out_view, uint32_t out_level);

/// Once a frame (the game's present): after 120 frames without DLSS (off, or the upscale not taken) its feature, images and
/// deferred frees are let go, so its video memory comes back. Nothing to do costs one atomic load
void dlss_idle();
/// (relink, 0.7.9.3) the Sharpness row sharpened the upscaler's 3D picture under the HUD in the last frames: the window's pass
/// leaves its own sharpening out
bool upscaler_sharpens();
/// (relink) which Sharpness row is the one in use now: DLSS's and DLAA's own (opts.up_sharpness, upscaler_sharpness in the
/// options file), which sharpens their picture under the HUD (out_pass), or the window's (opts.sharpness)
bool up_sharpness_row();

/// For the renderer's status line (vk_replay.cpp status_tick): while an upscaler draws, its details since the last call
/// into b ("; DLSS: jitter ..., actor motion ..., its images ... MB") and its dlss_mode() (1 to 4); else 0 and b left alone
int dlss_status(char* b, size_t n);

/// The scene's width (axis 0) or height (1) for the host's camera jitter (nx2/oot_jitter.py, HOS_OPT_DLSS_JITTER_W and _H): 0 when
/// there is to be none (DLSS or FSR not drawing, or RX_VK_DLSS_JITTER=0). Axis 2: the jitter sequence's length for DLSS's
/// scale (dlss_jitter_phases, HOS_OPT_DLSS_JITTER_PHASES), or FSR's (FFX's own count)
uint32_t dlss_jitter_size(int axis);
/// (relink) The same as one sample (width, height, phases), all from the same upscale; all zero while there is to be none. The
/// host's jitter_sample (MkwVkRenderer) answers with it
MkwVkJitter dlss_jitter_sample();
/// (relink) Whether a scene of width x height can be the upscalers' input for the gameplay upscale's output as last seen: the
/// output 1 to 3 times its size on each axis (DLAA to Ultra Performance; dlss_checks.h). False until an output is seen. The
/// scene's camera and the draws noted for motion (vk_draw.cpp) take only these sizes
bool dlss_scene_size(uint32_t width, uint32_t height);

/// (relink, 0.7.9.3) NVIDIA DLSS Frame Generation (NGX, RTX 40 series and later; Windows), in place of ReLink's own frame
/// interpolation (vk_framegen.cpp) when the Frame generator row asks for it (opts.fg_kind 1; RX_VK_DLSSG=0 / 1 over it). It
/// takes what DLSS, DLAA or FSR were given for the frame (the depth, the motion, the camera), so it runs only while one of
/// them is the Upscaler; else, and wherever it cannot run, ReLink's own makes the frames.
enum DlssgWhy { DLSSG_OK, DLSSG_UNKNOWN, DLSSG_NOT_BUILT, DLSSG_NEEDS_RTX40, DLSSG_NEEDS_DRIVER, DLSSG_NO_RUNTIME, DLSSG_FAILED,
                DLSSG_WHY_COUNT };
DlssgWhy dlssg_why();
/// The most frames it makes between two of the game's (1 on the RTX 40 series, up to 3 on the RTX 50), when it runs here
int dlssg_max_frames();
/// The Frame generator row (or RX_VK_DLSSG) asks for DLSS Frame Generation
bool dlssg_asked();
/// Records DLSS Frame Generation's frames between the last picture it was given and this one (back: RGBA8, w x h, GENERAL),
/// n of them into out[0..n) (the same format and size, GENERAL), the first one the earliest. reset: the frame before is not
/// this one's (a gap, a first frame). Returns the frames recorded: 0 when it does not run for this frame (not asked, not here,
/// no upscale of ours with this frame's inputs), and the caller makes its own
int dlssg_generate(VkCommandBuffer cmd, VkImage back, VkImageView back_view, const VkImage* out, const VkImageView* out_views,
                   int n, uint32_t w, uint32_t h, bool reset);
/// For the status line: what it made since the last call into b, or nothing
void dlssg_status(char* b, size_t n);

/// (relink) The mip bias the game's mipmapped textures are sampled with while DLSS or FSR scales the 3D up (0 otherwise):
/// log2(render width / output width) - 1, in quarter steps (vk_draw.cpp sampler_make)
float upscaler_lod_bias();

// NVIDIA DLSS Frame Generation through NGX (vk_dlss.cpp): the renderer's frame generation (vk_framegen.cpp) shows and paces
// the frames DLSS-G makes from the temporal chain's depth, motion and camera. Asked for with RX_VK_DLSS_FG=1 for a run.
struct TemporalFrame;
/// Whether it is asked for now: the Insert menu's Frame generation by row (DLSS FG), RX_VK_DLSS_FG=0 / 1 over it (and the
/// build has it)
bool dlss_fg_wanted();
/// (relink) Why the last set it was asked for went to the renderer's own frame generation, for the Insert menu's Frame
/// generation by row (its texts are the menu's, to be translated): FG_SKIP_NONE when DLSS-G made it or nothing is known.
/// most: its runtime's most made frames a set (FG_SKIP_TOO_MANY)
enum FgSkip {
    FG_SKIP_NONE,
    FG_SKIP_OFF,        // (RX_VK_DLSS_FG=0 for the run)
    FG_SKIP_DEVICE,     // (DLSS does not run on this GPU)
    FG_SKIP_START,      // (NGX did not start it: no runtime, an older GPU)
    FG_SKIP_TOO_MANY,   // (more made frames than its runtime makes)
    FG_SKIP_INPUTS,     // (no picture from a temporal Upscaler this frame)
    FG_SKIP_REFUSED,    // (NGX refused the set)
    FG_SKIP_NOT_BUILT,  // (a build without NVIDIA's SDK)
    FG_SKIP_COUNT
};
int dlss_fg_skip(unsigned* most = nullptr);
/// (relink) Why DLSS-G cannot run in this process at all, for the Frame generation by row, which offers DLSS FG only where
/// it can: FG_SKIP_NONE while it can as far as is known (NGX not asked yet, or its yes; NVIDIA Streamline making its frames
/// in this run, vk_dlssg.h), else for the rest of the run
/// FG_SKIP_NOT_BUILT, FG_SKIP_DEVICE (DLSS does not run here, dlss_why says why: RX_VK_DLSS=0 among them), FG_SKIP_OFF
/// (RX_VK_DLSS_FG=0), FG_SKIP_START (NGX's no) or FG_SKIP_REFUSED (its feature given up). Read without a lock, by the menu
int dlss_fg_unavailable();
/// (relink) RX_VK_DLSS_FG=1 for the run: DLSS-G asked for whatever the Frame generation by row says (the row shows it so)
bool dlss_fg_forced();
/// (relink) Whether NGX's DLSS Frame Generation runtime (nvngx_dlssg.dll; libnvidia-ngx-dlssg.so.* on Linux) is in one of
/// the folders NGX looks for its runtimes in (RX_VK_DLSS_DIR, the game folder's ngx, the user's), looked for once a run.
/// The DLSS FG through setting (vk_dlssg.h dlssg_through_row) offers NGX only with it there: under NVIDIA Streamline NGX's
/// DLSS-G is never asked, so this is what says NGX could make the frames after a restart
bool dlss_fg_runtime_found();
/// (relink) NGX asked once a run whether DLSS-G runs here (its runtime, the GPU and the driver), before any present needs
/// it, so the Frame generation by row knows its choices: at the start-up screen on a thread of its own (settings/settings.cpp
/// probe_upscalers_soon), and when the menu opens on the present thread (renderer_tick, present_image_mu held). The answer is
/// logged
void dlss_fg_probe();
/// (relink) Whether the set dlss_fg_frames did not make is the game's frame alone (vk_framegen.cpp framegen_record): DLSS FG
/// asked for, on a temporal Upscaler (vk_temporal.h temporal_wanted), and no picture from it for this set, as in the game's
/// own menus, movies and loading screens. Else (another Upscaler, a refusal, a set of more frames than its runtime makes
/// before NGX's answer) the built-in one makes them, as before. Right after dlss_fg_frames, on its thread
bool dlss_fg_holds();
/// Whether it makes the sets of `frames` made frames (the multiplier less 1) as far as is known: asked for, on a device DLSS
/// runs on, NGX's answer not a no, its feature not given up and its runtime making that many (an RTX 40's makes 1 at the
/// most; the multiplier as it runs stops there, dlss_fg_most). The swapchain's present mode follows it: vk_main.cpp
/// swapchain_dlssg
bool dlss_fg_runs(int frames);
/// (relink) The most made frames its runtime makes a set (NGX's MultiFrameCountMax: 5 on an RTX 50's runtime, 1 on an RTX
/// 40's) while DLSS-G is to make the frames: asked for, on a device DLSS runs on, a temporal Upscaler chosen (its inputs),
/// NGX's answer a yes and its feature not given up. 0 otherwise, and before NGX has answered. Through NVIDIA Streamline
/// (vk_dlssg.h): what its DLSS-G makes at most (1 on an RTX 40, more on an RTX 50). Frame generation's fixed
/// multiplier stops at it + 1 (vk_framegen.h framegen_now): past it NGX was not asked for the sets (FG_SKIP_TOO_MANY) and the
/// renderer's own made every frame
int dlss_fg_most();
/// Frame generation's device extensions, asked of NGX, added to `want` when the device has them
void dlss_fg_device_extensions(std::vector<const char*>& want, const std::vector<VkExtensionProperties>& all);
/// The chain's frame (vk_temporal.cpp, after its engine's evaluation): its depth and motion copied, its camera kept, for the
/// next present. projection and view_projection: the scene's, jittered by clip_jitter; motion: the chain had the frame before's
void dlss_fg_inputs(VkCommandBuffer cmd, const TemporalFrame& f, const float projection[16], const float view_projection[16],
                    const float clip_jitter[2], bool motion);
/// (relink) The HUD for DLSS-G's frames, this present's (vk_framegen.cpp hud_source). The game draws its HUD
/// into the same picture as the scene: given that picture alone, DLSS-G can move the hearts, the minimap and the
/// prompts with the scene in the frames it makes. hudless: the picture from before the game drew its HUD, cropped and
/// encoded as the frame, and the frame itself to the bit wherever no HUD is (NGX's HUD-less colour), the back buffer's
/// size and format. ui: the HUD alone, its colour premultiplied by how opaque it is (RGBA8, the same size), for NGX's
/// UI recomposition (dlss_fg_uir); null without it
struct DlssFgHud {
    VkImage hudless = VK_NULL_HANDLE;
    VkImageView hudless_view = VK_NULL_HANDLE;
    VkImage ui = VK_NULL_HANDLE;
    VkImageView ui_view = VK_NULL_HANDLE;
};
/// Whether DLSS-G is given the HUD-less picture (RX_VK_DLSS_FG_HUDLESS, read once: on; =0 the whole picture alone, as
/// before), and the HUD copies are made for it where AMD FSR 3.1 does not ask for them (vk_framegen.cpp framegen_hud_wanted)
bool dlss_fg_hudless_wanted();
/// Whether NGX's UI recomposition is asked at its feature's creation, and the HUD alone given with the HUD-less picture
/// (RX_VK_DLSS_FG_UIR=1, read once: off. DLSS-G then makes its frames from the scene alone and lays the HUD back over them)
bool dlss_fg_uir();
/// At the present (vk_framegen.cpp framegen_record): `count` frames between the last picture and this one (color, the
/// window's, w x h RGBA8) into out[0..count). Returns count, or 0 when it did not make them (the renderer's own methods do).
/// blend: there is a picture before this one; sequence: the present's count (one skipped makes a new history); hud: this
/// present's HUD-less picture (and the HUD alone), null when there is none this present (no gameplay upscale: a menu, a
/// movie; in Native HDR, its encode not made; RX_VK_DLSS_FG_HUDLESS=0)
int dlss_fg_frames(VkCommandBuffer cmd, VkImage color, VkImageView color_view, VkFormat color_format,
                   uint32_t w, uint32_t h, int count,
                   const VkImage* out, const VkImageView* out_views, bool blend, uint64_t sequence,
                   const DlssFgHud* hud);
/// Frame generation at Off or Auto (no fixed multiplier: dlss_fg_frames is not asked): its feature, if made, let go and its
/// memory back, as when the Frame generation by row changes. Each such present (vk_replay.cpp); nothing to do is one load
void dlss_fg_idle();
/// Before the process exits (mkwvk_close_asked, after dlss_nr_close, which has the presents let go of things): made no more,
/// and its feature let go by the recording thread once the frames that used it are done on the GPU, waited for (2 s at most)
void dlss_fg_close();
/// Each present after dlss_fg_close (vk_temporal.cpp temporal_idle, the chain's lock held): what DLSS FG made let go
void dlss_fg_let_go();

} // namespace mkwvk
