# Notices

Project ReLink is free software under the GNU General Public License, version 3 or later (GPL-3.0-or-later); the license
text is in `LICENSE`.

Project ReLink is a modified version of Longshot (https://git.magicbean.dev/MagicBeanDev/Longshot), which is itself a fork
of Hookshot (https://github.com/NotRexed/Hookshot) by NotRexed; both are released under the GPL-3.0-or-later. ReLink's
changes to their code were made in November and December 2026; in December 2026 ReLink also took in Longshot's own
later changes and those of its contributors.

    Hookshot: Copyright (C) 2026 NotRexed and the Hookshot contributors
    Longshot: Copyright (C) 2026 the Longshot contributors

Through them it also includes code from other projects under the GPL (Eden, suyu, TOTKPort's renderer) and parts under
licenses that work with the GPL (Sirit, the Vulkan Memory Allocator, SDL, Opus, stb (stb_dxt among them), ARM's ASTC Encoder (Apache-2.0), zbic, the a64-kit tools, AMD FidelityFX's FSR library shipped with its license, AMD's FidelityFX SDK sources and API headers (MIT), zstd's decoder (BSD), the
Libertinus fonts (SIL Open Font License 1.1) and Kenney's Input Prompts fonts (CC0)); each
keeps its copyright notices and license in its files and folders.

With Longshot's later changes it also includes ReShade's FX compiler (`third_party/reshade_fx`, BSD-3-Clause), the Tracy
profiler's client (`third_party/tracy`, BSD-3-Clause), stb_image (`third_party/stb_image`, MIT or public domain), RenHDrum
(`third_party/renhdrum`, MIT OR Apache-2.0), RenoDX's tone mapping (`LICENSE-renodx.md`, MIT), the texture decoders of
`gpu/vk/texdecode` (MIT, `LICENSE-MIT`), Kenney's Input Prompts keyboard font (`third_party/kenney_input_keyboard`, CC0)
and four CRT shaders from libretro's slang-shaders (`third_party/crt_shaders`: public domain, MIT and GPL-2.0-or-later,
as its `PROVENANCE.md` lists them); each keeps its copyright notices and license in its folder.

With Longshot's game logic, mod system and menu (December 2026) it also includes zstd (`third_party/zstd`, BSD), QuickJS-ng
(`third_party/quickjs-ng`, MIT), oxc's formatter and runtime helper (`third_party/oxc-formatter`, `third_party/oxc-runtime`:
MIT, with the notices oxc's code comes with in `THIRD-PARTY-LICENSE`), shaderc with glslang, SPIRV-Tools and SPIRV-Headers
(their notices in `third_party/shaderc`: Apache-2.0, BSD-3-Clause, BSD-2-Clause and MIT), the OpenXR headers
(`third_party/openxr`, Apache-2.0 OR MIT), NVIDIA Streamline's headers (`third_party/streamline`, MIT), Intel XeSS's API
headers (`third_party/xess`, MIT), the Atkinson Hyperlegible Next font (`third_party/fonts`, SIL Open Font License 1.1),
Arm optimized-routines' maths (`third_party/arm-optimized-routines`, MIT OR Apache-2.0 WITH LLVM-exception) and musl's
(`third_party/musl`, MIT, with Sun's notices for the code musl takes from FreeBSD in `game/crates/libm/SUN-NOTICES`),
and Rust crates from crates.io under their own licenses (MIT, Apache-2.0 and others: `Cargo.lock` lists them); each keeps its
copyright notices and license in its folder or package. TOTKPort's notice for the parts of `host/` and `builder/rt` after
a64-kit is `host/NOTICE.TOTKPort.md`.

With Longshot 4.0 (December 2026) it also includes the MAKO Scaler's spatial upscaler, adapted in
`gpu/vk/shaders/mako_scale.comp` from `third_party/mako` (eugeniosegala/MAKO, GPL-3.0-or-later, Copyright (C)
2025-2026 Eugenio Segala and contributors; its `PROVENANCE.md` pins the original).

The code's comments credit the people whose work it took in by name; where that work was first published in another
project, this is where: TomShafford's heap retry fix (a Hookshot fork, GPL-3.0); ozwaldorf's pane planner, used for the
HUD's layouts on every screen shape (Hookshot pull request 2843); HypeZ85's DLSS NR parameters (Hookshot pull request
1590), brought to Longshot by TheDevil; auz466's frame rate gate for the Lichii emulator (zortos293/Lichii pull request
1289, GPL-3.0); mooki's co-op actor spawner (upstream pull request 68); thegrandao's sprint (upstream pull request 196);
YunaraDebugs' readback pages (upstream pull request 430); sardigital's language choice (SkyboundTotk pull request 16); the ray tracing brought into Longshot 4.0 by HumanBean: winterelfeas' ambient occlusion, sun shadows, global illumination
and reflections (upstream pull request 727), Drommedhar's emissive lights (upstream pull request 1151) and the lamp shadows
of upstream pull request 2755, whose author it does not name (GPL-3.0); Sacrappy's measured PCIe link probe and present
slot line, ideas only, no code (HeyListen, GPL-3.0).

The Travel page's list of places (`gpu/vk/oot_tp_places.h`) follows the destination list of the Fast Travel mod
(https://github.com/afiaka87/oots2-release), released under the MIT License:

    MIT License

    Copyright (c) 2026 HanSoloBlaster, afiaka87

    Permission is hereby granted, free of charge, to any person obtaining a copy
    of this software and associated documentation files (the "Software"), to deal
    in the Software without restriction, including without limitation the rights
    to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
    copies of the Software, and to permit persons to whom the Software is
    furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in all
    copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
    OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
    SOFTWARE.

The launcher's typeface is Rubik (`assets/fonts`), embedded in the launcher and used under the SIL Open Font License, Version 1.1, whose full text is in `assets/fonts/OFL-Rubik.txt`:

    Copyright 2015 The Rubik Project Authors (https://github.com/googlefonts/rubik)

Project ReLink is an unofficial fan project, not affiliated with or endorsed by Nintendo. The Legend of Zelda and Ocarina
of Time are trademarks of Nintendo.
