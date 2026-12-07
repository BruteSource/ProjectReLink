# System requirements

**Your game copy:** program `0400486024DEC000` · update **v131072** · build `e0f3ccfa`. Use a `.nup` file, or the
`romfs` and `exefs` folders, and keep it where it is: the game reads its files from it. Other game versions are not
supported.

| | Minimum | Recommended |
|---|---|---|
| **Operating system** | **64-bit Windows 10 / 11** (ReLink's releases are for Windows). | Same. |
| **Processor** | A 6-core CPU, such as an AMD Ryzen 5 2600 or Intel Core i5-8400 (older CPUs: see below). | AMD Ryzen 7 7800X3D or Intel Core i5-13600K. |
| **Graphics card** | **Vulkan 1.3.** NVIDIA GeForce GTX 1060 6 GB or GTX 1650, or AMD Radeon RX 5500 XT. | **Vulkan 1.3 with mesh shaders.** NVIDIA GeForce RTX 4070 or AMD Radeon RX 7800 XT. [Common problems](common-issues.md) has each maker's known issues. |
| **Mesh shaders** | Not required: without them, ReLink draws through a slower compute fallback. | **Strongly recommended:** NVIDIA RTX 20 series and newer, or AMD RX 6000 series and newer. |
| **Video memory (VRAM)** | **4 GB**, with the in-game Minimum (4GB) quality preset. | **12 GB or more.** |
| **System memory (RAM)** | **16 GB.** See the memory note below. | **32 GB or more.** |
| **Storage** | **About 5 GB free** for the build (the builder keeps about 2 GB of it for quick updates; [how it adds up](../dev/reference/build.md#disk-space)), besides your game copy. A hard drive works, but builds are much slower. | **An SSD with about 5 GB free.** |

**Memory:** recent runs used roughly 13 to 19 GiB for the game alone, depending on the build, the driver and the scene,
so even a 16 GB PC can need swap. Leave room for the desktop and other programs. Swap can prevent an out-of-memory exit,
but it is not extra RAM: heavy swapping can make the whole desktop unresponsive.

- **4 GB of video memory** should also work, with the in-game *Minimum (4GB)* quality preset.
- **No mesh shaders** (before NVIDIA's RTX 20 series or AMD's RX 6000 series): the game still runs, more slowly.
- **No AVX2** (some older or budget CPUs): releases won't build. In the launcher, choose the **Main** channel instead:
  it compiles for your CPU, and takes longer.
- **12 GB of memory:** use a lower quality preset, close other programs, and keep swap (the page file) on. Swap avoids
  a crash when memory runs short, but is slow.
- **An AMD APU with shared memory** (a BC-250, a handheld): the start-up memory notice counts the memory the BIOS keeps
  for the graphics with the RAM Linux reports, so a 16 GB board shared between the two does not get it.
- **A hard drive:** it works, but builds are slower. About 2 GB of it stays for quick updates
  ([how it adds up](../dev/reference/build.md#disk-space)).

**Drivers:** an up-to-date graphics driver with Vulkan 1.3. 
**We do not host, store, or distribute game files.** You need your own supported copy, and ReLink builds it on your
PC. Next: [ReLink's releases](https://github.com/pixl27/ProjectReLink/releases).
