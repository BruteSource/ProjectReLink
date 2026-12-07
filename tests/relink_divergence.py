"""(relink) The checks ReLink does not run: each checks a part ReLink keeps its own of, or an infrastructure it does not use,
by the maintainer's choice of 2026-12-06 (tests/run_all.py skips them, with the reason, unless named or --no-skip).

A name here that is no test any more stops run_all, so the list stays the size of what it covers. A check of ReLink's own
DLSS or mesh fallback goes in its own test file, not here."""

DLSS = ("ReLink keeps its own DLSS and frame generation (gpu/vk/vk_dlss.cpp: rigid motion, the see-through mask, the "
        "sharpening, the HUD-less input): this checks the other implementation")
MESH = ("ReLink keeps its own mesh shader fallback (the cards without mesh shaders, with its 0.7.9.4 fixes): this checks the "
        "other implementation")
FORGE = "ReLink's issues, pull requests and CI are on GitHub (.github/), not a Forgejo forge: this checks the forge's files"

DIVERGES = {
    # (DLSS)
    "tests/test_builtin_spv.py": DLSS,
    "tests/test_dlss_checks.py": DLSS,
    "tests/test_dlss_feature_size.py": DLSS,
    "tests/test_dlss_fg_exit.py": DLSS,
    "tests/test_dlss_fg_requirements_log.py": DLSS,
    "tests/test_dlss_fg_through.py": DLSS,
    "tests/test_dlss_native_transition.py": DLSS,
    "tests/test_dlss_nr_actions.py": DLSS,
    "tests/test_dlss_nr_chain.py": DLSS,
    "tests/test_dlss_nr_composite.py": DLSS,
    "tests/test_dlss_nr_exit.py": DLSS,
    "tests/test_dlss_nr_forwarder.py": DLSS,
    "tests/test_dlss_nr_fp16_files.py": DLSS,
    "tests/test_dlss_nr_lifecycle.py": DLSS,
    "tests/test_dlss_nr_runtime.py": DLSS,
    "tests/test_dlss_pre_bloom.py": DLSS,
    "tests/test_dlss_prewarm.py": DLSS,
    "tests/test_dlss_why.py": DLSS,
    "tests/test_dlssg.py": DLSS,
    "tests/test_dlssg_runtime.py": DLSS,
    "tests/test_dlssg_hudless.py": DLSS,
    "tests/test_framegen_auto_dlss.py": DLSS,
    "tests/test_framegen_holds_2d.py": DLSS + " (its DLSS rows and DLSS FG maker; every other row passes)",
    "tests/test_framegen_by_row.py": DLSS,
    "tests/test_framegen_dlss_cap.py": DLSS,
    "tests/test_hdr_encode.py": DLSS,
    "tests/test_hidden_mesh_depth.py": DLSS + " (the order of the skinned draws' checks in draw())",
    "tests/test_nr_metrics.py": DLSS,
    "tests/test_perf_report.py": DLSS + " (the report's DLSS recreation count)",
    "tests/test_reactive_mask.py": DLSS,
    "tests/test_rgba16f_scene_dlss.py": DLSS,
    "tests/test_sandbox_dlss_user_folder.py": DLSS,
    "tests/test_upscaler_rows.py": DLSS,
    "tests/test_vsync_row.py": DLSS + " (frame generation's frame count)",
    # (the mesh fallback)
    "tests/test_fallback_buffer_cleanup.py": MESH,
    "tests/test_mesh_conv.py": MESH,
    "tests/test_mesh_fallback.py": MESH,
    "tests/test_mesh_fallback_capacity.py": MESH,
    "tests/test_mesh_fallback_failed_once.py": MESH,
    "tests/test_mesh_fallback_global_attrs.py": MESH,
    "tests/test_mesh_fallback_shared_warp.py": MESH,
    "tests/test_gcn_mesh_shared_warp.py": MESH,
    "tests/test_mesh_stage_buffer_zero.py": MESH,
    "tests/test_pass_timing_fallback.py": MESH,
    "tests/test_rt_capture_in_fallback.py": MESH + " (the ray-traced scene's capture of a mesh draw; ReLink drops it: test_relink_rt_mesh_capture.py)",
    "tests/test_rt_mesh_fit.py": MESH + " (the records' fit the ray-traced scene reads)",
    "tests/test_rt_mesh_records_layout.py": MESH + " (the records' layout the ray-traced scene reads)",
    "tests/test_translator_stamp_inputs.py": MESH + " (the compute mesh path's record layout in the stamp)",
    # (the infrastructure)
    "tests/test_bug_report.py": FORGE + " (the builder's report link fills a Forgejo issue form)",
    "tests/test_check_pr_description.py": FORGE,
    "tests/test_linux_docker_packages.py": FORGE + " (the CI's Docker image)",
    "tests/test_vulkan_fixtures_ci.py": FORGE,
    "tests/test_windows_on_linux.py": FORGE,
    "tests/test_recomplauncher_json.py": ("ReLink's recomplauncher.json builds with nx2 (the 0.7.9.4 release zip), not "
                                          "relink-builder: this checks the other one"),
    # (the docs and the website)
    "tests/test_no_game_title.py": ("ReLink names its game (README, workflows, RecompLauncher manifest) and has no "
                                    "website/src/lib/public-copy.ts: the rule never to name it is not ReLink's"),
    "tests/test_guide_screenshots.py": ("the player guide's captures (docs/user/images/guide) were of the launcher the tree "
                                        "came with, not ReLink's, and were not taken"),
}
