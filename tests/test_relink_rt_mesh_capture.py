"""(relink) The ray-traced scene does not capture a native mesh draw through ReLink's own compute fallback.

The scene part reads a fallback's records as a heap behind 8 header words (gpu/vk/shaders/rt_scene_mesh.comp record_word,
vk_rt_scene.cpp's MeshPush.header = 8); ReLink's own fallback lays them out by workgroup slot (emit_spirv.h
MESH_FALLBACK_CAPACITY). A capture would read other words as corners, so draw()'s CaptureGuard drops the capture the scene
part asked for (rt::scene_mesh_drop, which also counts the draw's number) instead of running the fallback for it, and the
mesh-shader draws stay out of the ray-traced scene. fallback_records_now gives the scene part no records (0) either,
so a fallback draw's records (a card without mesh shaders, the static shadow map's batch) are never read in the other
layout. This checks the source says so."""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]


def block(text, marker):
    start = text.index(marker)
    depth = 0
    for i in range(text.index("{", start), len(text)):
        depth += {"{": 1, "}": -1}.get(text[i], 0)
        if depth == 0:
            return text[start:i + 1]
    raise ValueError(marker)


def main():
    draw = (ROOT / "gpu/vk/vk_draw.cpp").read_text(encoding="utf-8")
    guard = block(draw, "~CaptureGuard() {")
    bad = []
    if "rt::scene_mesh_capture_wanted()" not in guard:
        bad.append("CaptureGuard no longer asks whether the scene part wanted the capture (its wish is not consumed)")
    if "rt::scene_mesh_drop();" not in guard:
        bad.append("CaptureGuard does not drop the capture the scene part asked for")
    if re.search(r"\bdraw\(cmd", guard) or "rt_capture_only = " in guard:
        bad.append("CaptureGuard runs ReLink's fallback for the scene part, whose records it would misread")
    if not re.search(r"uint64_t fallback_records_now\(\) \{ return 0; \}", draw):
        bad.append("fallback_records_now hands the scene part ReLink's fallback records, which it would misread")
    scene = (ROOT / "gpu/vk/vk_rt_scene.cpp").read_text(encoding="utf-8")
    for at in [m.start() for m in re.finditer(r"const uint64_t records = fallback_records_now\(\);", scene)]:
        if "if (!records" not in scene[at:at + 300]:
            bad.append("a reader of fallback_records_now in vk_rt_scene.cpp does not stop at 0")
    spirv = (ROOT / "gpu/vk/eden/shader_recompiler/backend/spirv/emit_spirv.h").read_text(encoding="utf-8")
    if "MESH_FALLBACK_HEADER_WORDS" in spirv:
        bad.append("emit_spirv.h has a fallback with a records header now: the capture may be possible, look again")
    shader = (ROOT / "gpu/vk/vk_shader.h").read_text(encoding="utf-8")
    if not re.search(r"inline uint32_t mesh_fallback_layout\(\) \{ return 0; \}", shader):
        bad.append("vk_shader.h's mesh_fallback_layout is not ReLink's record after record (0)")
    for line in bad:
        print("FAIL: " + line)
    if bad:
        sys.exit(1)
    print("PASS: the ray-traced scene drops a native mesh draw's capture with ReLink's fallback")


if __name__ == "__main__":
    main()
