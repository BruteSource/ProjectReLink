# Common problems

Find what you see below and follow its steps: each one names the exact message, file or setting to look for. Nothing
fits, or the fix didn't work? [Still stuck?](#still-stuck) says where the log is and how to ask.

- [Starting the game](#starting-the-game)
- [In game: graphics](#in-game-graphics)
- [In game: performance and freezes](#in-game-performance-and-freezes)
- [In game: controls, saves and language](#in-game-controls-saves-and-language)
- [Still stuck?](#still-stuck)

## Starting the game

### The game opens and closes, shows a black screen, or the log says "device lost"

1. **Update your graphics driver.** On Linux, update Mesa or the NVIDIA driver.
2. **Check your graphics card.** ReLink needs **Vulkan 1.3**; see [the requirements](requirements.md). A
   driver update can't add it to an older card that doesn't have it.
3. **AMD cards** have known crashes. To try the other drawing path, add the line `RX_VK_MESH_SHADERS=compute` to your
   profile's [`relink_env.txt`](advanced.md#switches-relink_envtxt) (usually a little slower; delete the line to
   undo it).
4. **Read the end of the log.** **Settings → Troubleshooting → Open logs** in the launcher shows the game's last run;
   its last lines usually say what failed.

[Search crash reports](https://github.com/pixl27/ProjectReLink/issues?q=crash) · [Search black-screen reports](https://github.com/pixl27/ProjectReLink/issues?q=black+screen)

### Windows, Intel: the game closes in the first scene

The log names `igvk64.dll`, Intel's driver.

1. **Update the graphics driver.**
2. **Keep the Debug tab's Intel shader compiles row on Auto or One at a time.** Side by side builds faster on a CPU with
   many cores, but Intel's driver can crash the game then.
3. **On integrated graphics with 4 CPU threads or fewer,** set **Quality preset** to **Minimum (4GB)**, and leave
   **ASTC as RGBA8** off: its larger textures take memory the graphics share with the rest of the PC.

If it still crashes, [report it](#still-stuck) with a log from a run with `HOS_VIDEO_LOG=1` in `relink_env.txt`, and
the FPS on the title screen and in the first scene.

[Search Intel reports](https://github.com/pixl27/ProjectReLink/issues?q=intel)

### Linux: the game doesn't start, or the picture is broken

1. **Check Vulkan and mesh shaders.** `vulkaninfo | grep mesh` should list `VK_EXT_mesh_shader`. The game needs a
   Vulkan 1.3 driver, ideally with mesh shaders.
2. **Update Mesa or the NVIDIA driver** if it doesn't.
3. **NVIDIA on a real-time kernel** (one with `rt` in its name, such as CachyOS's `linux-cachyos-rt-bore`): if the NVIDIA
   kernel module is not loaded, a driver compatibility or loading issue may be involved. Check the driver and kernel module
   logs, try a supported NVIDIA driver or a standard kernel, and check that a Vulkan driver is installed and loaded.
   `vulkaninfo --summary` lists the available Vulkan devices.
4. **The log warns that `/dev/udmabuf` is denied:** the game runs, but imports GPU memory more slowly, much more on AMD.
   Give your user access.

[Search Linux reports](https://github.com/pixl27/ProjectReLink/issues?q=linux)

### Linux: Play closed before the game's log appeared

Wait for the game to exit, then open `relink_startup.log` in the [game folder](updates-and-saves.md#where-the-files-go)'s `logs` folder: it has up to 64 KiB of the game's
startup errors and its exit status. Started from a terminal, the game prints there instead.

[Search startup reports](https://github.com/pixl27/ProjectReLink/issues?q=startup)

### Linux: a low-memory warning, or the desktop freezes while loading

1. **Close other programs** and check `free -h`: the `Mem` and `Swap` rows are separate. Below 10 GiB of RAM the game
   warns even with plenty of swap. On an AMD APU that shares its RAM with the graphics (a BC-250, some handhelds), the
   memory the BIOS keeps for the GPU counts too: the log's `boot: LOW MEMORY` line says what was counted. A card that
   isn't an AMD APU, or a system that won't say, counts its RAM alone.
2. **Don't keep retrying** a load that locks up the PC. After restarting, keep the failed run's log, and check
   `journalctl -k -b -1` for an out-of-memory kill or a GPU reset.

[Search memory reports](https://github.com/pixl27/ProjectReLink/issues?q=memory)

### Windows: an out-of-memory notice, or a crash with `0xc00000fd` (stack overflow)

Windows has run out of memory: RAM plus the page file. The log has `mem: ... at the commit limit` lines before it. The
game waits up to 5 seconds for memory to come back; when it doesn't, it shows the notice and closes. A crash report that
says `0xc00000fd` with those lines is the same thing, from a version before the wait.

1. **Let Windows manage the page file.** In System > About > Advanced system settings > Performance > Advanced >
   Virtual memory, choose "Automatically manage paging file size for all drives", or give it at least 16 GB.
2. **Close other large programs**, such as browsers and other games, while you play.
3. **Choose a lower Quality preset** in the menu (<kbd>F1</kbd>): it uses less memory.

[Search memory reports](https://github.com/pixl27/ProjectReLink/issues?q=memory)

## In game: graphics

### Parts of the picture are missing, or a message says your card has no mesh shader support

Without mesh shaders, ReLink draws through its compute fallback, which leaves some draws out.

1. **Update your graphics driver:** a card and driver with mesh shaders draw everything. NVIDIA RTX 20 series and
   newer, AMD RX 6000 series and newer, and Intel Arc have them.
2. **Check your card** against [the requirements](requirements.md).

[Search graphics reports](https://github.com/pixl27/ProjectReLink/issues?q=graphics)

### One place has a wrong texture, or a floor or wall is missing

1. **Look for `relink_damaged_files.txt`** in the [game folder](updates-and-saves.md#where-the-files-go). The build writes it when your dump of the game is
   incomplete (about 23.3 GB instead of 23.8 GB), listing each damaged file and what was put in its place.
2. **Look in `relink_log.txt` for `is damaged in this copy of the game`.** A game built from `romfs` and `exefs`
   folders (unpacked by another tool, or by hand) rather than from the `.nup` gets no `relink_damaged_files.txt`. The game then reads a similar
   texture in place of each damaged one as it plays, writes nothing to your game files, and logs one line per file.
   Without it, one damaged floor texture cost about a third of the frame rate in the starting forest and the castle
   town's market.
3. **Dump the game again** and build from the new dump. The file and the lines go once the dump is whole.

[Search texture reports](https://github.com/pixl27/ProjectReLink/issues?q=texture)

### AMD: blocky textures, solid rectangles in the sky, or dark courtyard surfaces

1. **Turn on ASTC as RGBA8:** open the menu (<kbd>F1</kbd>), go to the **Debug** tab, open **Developer** and turn on
   **ASTC as RGBA8**. Restart the game. It keeps those textures as decoded RGBA8 instead of re-encoding them.
2. **Watch the memory.** It can use much more graphics memory, and stalls when the card runs out. To undo it, turn the
   row off and restart.

If the row can't be changed, the start sets it for the run (a `RELINK_SET` line in `relink_env.txt` naming
`system/developer:astc_as_rgba8`): remove that line.

[Search AMD reports](https://github.com/pixl27/ProjectReLink/issues?q=amd)

### Windows: HDR is on, but the game stays SDR

The **HDR** row on the **Graphics** tab's **HDR** page in the menu (<kbd>F1</kbd>) says why under its help ("The picture stays
SDR: ..."), and `relink_log.txt` has the same in its `vk: HDR:` line.

1. **"HDR is off for this display":** turn on **Use HDR** for the display the game is on, in Windows' **Settings >
   System > Display**.
2. **"Windows has HDR on, but the graphics driver offers the game no HDR output":** Windows' desktop is in HDR, but
   the driver doesn't offer HDR to Vulkan games. Updating the driver may not be enough: reinstall it with a clean
   install (NVIDIA: run the driver's installer from nvidia.com, choose **Custom**, tick **Perform a clean
   installation**), then restart the PC. A clean install resets the driver's settings, such as the output colour
   depth. If the line stays, [report it](#still-stuck) with your graphics card, your display and `relink_log.txt`.
3. **Update the graphics driver** if neither fits.

[Search HDR reports](https://github.com/pixl27/ProjectReLink/issues?q=hdr)

## In game: performance and freezes

### It stutters the first time you see something

The build prepares every pipeline on the game's list of known ones. One not on it yet is built the first time the game
needs it, a short stutter, and it is smooth the next time you pass. You can help remove it for everyone: [send your pipeline list](reporting-and-contributing.md#send-your-pipeline-list)
(**Debug → Developer → Save my pipeline list** in the menu). If it stutters everywhere, see
[Low FPS](#low-fps-or-it-slows-down-after-a-while).

If it stutters everywhere, for a long time, and the log says `the shaders' preparation was skipped at the build`: delete
`relink_prepare_skipped` from the game folder's `cache` folder so the next start prepares them, or build again with
**Prepare shaders now** ticked.

[Search stutter reports](https://github.com/pixl27/ProjectReLink/issues?q=stutter)

### Windows, NVIDIA: it stutters on every start, in places you have seen

The driver's shader cache is too small to keep them all (the first start builds about 2 GB; the driver's default often holds
only 1 GB, and it throws shaders out as it fills). To raise it: open
the **NVIDIA Control Panel**, then **Manage 3D settings**, and set **Shader Cache Size** to **Unlimited** (or 10 GB). The
log's `vk: driver shader cache: NVIDIA's holds at most` line says what the game found. On Linux the game raises the
driver's limit itself.

[Search stutter reports](https://github.com/pixl27/ProjectReLink/issues?q=stutter)

### Low FPS, or it slows down after a while

1. **Match the preset to your card.** In the menu's **Graphics** tab, pick the **Quality preset** for your graphics
   memory: Minimum (4GB), Low (6GB), Balanced (8GB) and so on. If the log says
   `vk: over the driver's video-memory allowance`, choose a lower one: its smaller render resolution needs less video
   memory.
2. **Walk through the same spot twice.** Note whether the slowdown clears the second time, or lasts until you restart.
3. **Compare fairly.** Turn off **Frame generation**, so the FPS counts the game's own frames, and keep the resolution,
   upscaler and frame rate cap the same between runs.
4. **Keep the log from the slow run** (and from the earlier version, after an update), and say where the FPS dropped.
   Every 600 frames it writes a `vk: status:` line with the video memory in use against what the driver allows.
5. **To find out why,** follow [Report slow performance](performance-report.md): the game measures itself while it is
   slow.

[Search performance reports](https://github.com/pixl27/ProjectReLink/issues?q=performance)

### A movie stutters, falls behind its sound, or starts on a black picture

On a CPU with 4 logical processors or fewer, the decoder uses 2 threads; `HOS_DAV1D_THREADS=<n>` in `relink_env.txt`
sets another count. Run once with `HOS_VIDEO_LOG=1` in `relink_env.txt` and attach the log: its `video:` lines say how
long each picture took to decode.

[Search movie reports](https://github.com/pixl27/ProjectReLink/issues?q=movie)

### Steam Deck: the game freezes and closes in the starting area or first dungeon

`journalctl -k` shows `gfx_0.0.0 timeout`. Add the line `RX_VK_MESH_NOCULL=2c56dc1006942f74` to `relink_env.txt` in
the game folder: it turns off the culling pass that runs for seconds there, and every model is still drawn.

[Search Steam Deck reports](https://github.com/pixl27/ProjectReLink/issues?q=steam+deck)

## In game: controls, saves and language

### The menu won't open

Press <kbd>F1</kbd>: it always works. <kbd>Insert</kbd> and <kbd>Esc</kbd> do too, unless **Controls → Menu shortcut**
was changed. On a controller, press Select and Start together (unless **Controls → Menu with Select+Start** is off), or
Home (the default **Controls → Controller menu button**). To open it with a DualShock 4's or DualSense's touchpad click, set that row to Touchpad and turn off
**Touchpad opens Map and Pause**.

[Search menu reports](https://github.com/pixl27/ProjectReLink/issues?q=menu)

### A and B are swapped, or a button does the wrong thing

1. **Check the layout.** In the menu, open **Controls → Controls** and check **Layout preset**. Auto follows the first
   controller. Nintendo puts A on the right. Xbox / PC and Swap Face put it on the bottom.
2. **Rebind a button** on that page: choose its row and the Gamepad or Keyboard column, press <kbd>Enter</kbd>, then the
   new button. <kbd>Esc</kbd> cancels, <kbd>Delete</kbd> clears it, and **Reset to defaults** puts them all back.
3. **Wrong icons?** **Button prompts** on the same page picks the icons the game shows. It doesn't change what a button
   does.

The [controls](graphics-and-controls.md#controls) cover the keyboard, the mouse and rumble.

[Search controller reports](https://github.com/pixl27/ProjectReLink/issues?q=controller)

### A controller button opens the pause menu, or the menu opens by itself

Controller software can turn a pad's buttons into keys. Steam Input's **Desktop Layout** does this for a game started
outside Steam (as a Steam Deck in Desktop Mode does): the pad's A becomes <kbd>Enter</kbd>, B and Menu become
<kbd>Esc</kbd> and View becomes <kbd>Tab</kbd>, and the game sees them as keys beside the pad. The game's pause (Plus)
is <kbd>Tab</kbd> and the pad's Start. If you bound Plus to <kbd>Enter</kbd> yourself, choose **Controls → Controls →
Plus** and clear its <kbd>Enter</kbd> binding, or turn Steam's non-game controller layout off: **Steam → Settings →
Controller → Desktop Layout → Edit → Disable Steam Input**.

[Search pause menu reports](https://github.com/pixl27/ProjectReLink/issues?q=pause+menu)

### The game is in the wrong language

Change **Gameplay → Game language** in the menu and restart. It
is kept with your profile's settings, so an update keeps it too. A version from before that still had a `language.txt`
in its game folder: the update moves its language into your settings and removes the file.

[Search language reports](https://github.com/pixl27/ProjectReLink/issues?q=language)

## Still stuck?

1. **Make a bug report.** Open the menu (<kbd>F1</kbd>), go to **Gameplay** and choose **Bug report**. It saves a folder
   in `bug-reports` in the game folder, and opens it, with the log, a picture and `report.txt`, which ends with a link that opens the
   report form already filled in. Your home folder and user name are taken out.
2. **Or find the log yourself,** if the game doesn't get that far: `relink_log.txt` in the game folder's `logs` folder is the last
   run, and `relink_log.1.txt` to `.4.txt` the four before it. On Linux, `relink_startup.log` has the startup
   errors. The logs are safe to send: your home folder is written `~` and your user name `<user>`.
3. **Search the reports.** [Someone may have had it already](https://github.com/pixl27/ProjectReLink/issues?q=is%3Aissue),
   with a workaround.
4. **Ask on [ReLink's issues page](https://github.com/pixl27/ProjectReLink/issues).** The team and other players are there.
5. **Report it** with the [report form](https://github.com/pixl27/ProjectReLink/issues/new): your version,
   where you were in the game, your graphics card and driver, the log and a screenshot.
   [What to include](reporting-and-contributing.md) has the details.

Never share game files, keys or saves.
