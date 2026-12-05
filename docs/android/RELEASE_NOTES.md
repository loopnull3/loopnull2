# LoopNative 0.1.0

The first LoopNative build: Hokkaido android-0.7.1 with the LoopNative engine added and Banana
Native modified into LoopNative Pack, tuned for the Galaxy Z Flip5 (Snapdragon 8 Gen 2, Adreno 740, 8 GB) and
the Galaxy S26 / S26+ with Exynos 2600 (Xclipse 960, 12 GB).

**Not yet tested on a Flip5 or an S26.** See [LOOPNATIVE.md](../../LOOPNATIVE.md) for the honest status.

## New

- **LoopNative engine** (Game properties › Engine): the emulator core started with the phone's
  and the game's tuning. Auto picks it for profiled games and on 8 GB phones.
- **Guest memory on storage:** a game's RAM in a sparse file on internal storage instead of in
  RAM, for games larger than the phone's memory (Ocarina of Time, Mario Kart World).
- **Thermal governor:** 30 fps before the phone throttles, every other frame skipped when very
  hot, the cap lifted once it has cooled.
- **Prepare and the LoopNative report:** reads each module of the game's code once (LZ4 and
  ZBIC), finds its NVN entry point and the instructions a native runner intercepts, and shows how
  the game fits this phone.
- **Title profiles** for Ocarina of Time, Mario Kart World, Pokémon Pokopia, Fire Emblem:
  Fortune's Weave, Donkey Kong Bananza and Star Fox.
- **Galaxy S26 Exynos profile:** 0.5x-0.75x renders upscaled with AMD FSR, a custom RADV driver
  recommended, 12 GB memory planning, a thermal governor tuned for the S26.
- **Upscaling by GPU maker:** AMD FSR on Xclipse, Qualcomm SGSR on Adreno, whenever LoopNative
  renders below 1x.
- **Smooth motion (optional):** FSR 3 frame generation per game.
- **Build all shaders now (Hokkaido engine)** in Game properties: the emulator's shader precache
  on Android. The game's compute shaders are found in its files once; each start then builds
  them, and the graphics pipelines saved from earlier play, on the loading screen.
- **Auto-map two Joy-Cons** (Settings › Controls › a player): the left half of a player's
  controls from one controller and the right half from another, for a pair of Joy-Cons, which
  Android lists as two controllers. Controller ports no longer depend on the order the
  controllers connected in.
- **A second player:** a controller in no mapping becomes the next free player at a button
  press during a game. When a game asks which user a player is (Minecraft, at + on the second
  controller), a list asks who is playing and the game gets the pick (create a second user in
  Profile Manager first); closing the list is a cancel. The game runs on while the list is up.
  Each user has an account id of its own: Minecraft, told the first player's for the second,
  did not keep the second player. Two players on one screen work on the S26 now.
- **A clear limited by its clear rectangle** clears that rectangle only. Minecraft with two
  players on one screen clears one player's half of the HUD's target each frame: cleared
  whole, each HUD showed every other frame.
- **Cache storage size:** a game that asks how large the cache storage it created is gets
  that size, not zero (Minecraft asks at start).
- **Pink in texture arrays (pack engine, RADV; a fix under test):** far terrain in Ocarina of
  Time and Mario Kart World is drawn from a larger level of its texture array where the small
  levels sample as pink on the S26 (`DM_VK_ASTC_ARRAY_CAP=0` turns it off).
- **A crash is named in the log:** when the app closes from a native crash, the log's last lines
  say which signal, where (library and offset), on which thread, and what that thread was building
  (a pipeline or a shader), instead of just stopping.
- **A program whose analysis reads data past its code is named in the log:** which branch
  leads there (`Flow analysis: the word at ...`). Minecraft has one such vertex program; with
  Samsung's driver its pipelines fail to build.
- **A save data's free space is its own:** the size it was created with or extended to, less
  what its files hold, not the whole storage's 26 GiB (Minecraft, told that for a save data of
  288 MiB, says there is no room to make a world; whether this is why is not known yet).
- **Vibration goes to the controller** when it has a motor; the phone vibrates in its place
  only for a controller without one.
- Korean translation of everything LoopNative shows.

## From Hokkaido 0.8.0

- **45 emulation fixes** Hokkaido ported from Lichii, Fritchii and Eglantine, taken one by one
  with their authors: images and buffers no longer freed while the GPU uses them, the upload
  ring checking its first region before it wraps, geometry bound again after a submit in a
  draw, CPU writes kept over older GPU data, unused buffers freed, one set of SMAA and FSR 3
  images, texel buffer views within the GPU's limits, recovery from failed texture memory,
  shader-written depth rounded to 24 bits on GPUs without D24 (Xclipse with RADV), Ocarina of
  Time's R2P instructions no longer slowing RADV's shader compiles, GPU threads that sleep instead
  of spinning, a fence thread that stops reliably, safer video decoding, guest values checked in
  the GPU services, NUP temporary files removed on a crash, the built-in font when an installed
  one can't be read.
- **ASTC recompression** (Settings › Graphics): on GPUs without ASTC, such as Xclipse, decoded
  textures are compressed again: BC3 (default), BC1 (half BC3's memory), or uncompressed.
- **Volume** up to 200 % and the **speed limits** up to 1000 %.

## LoopNative Pack (Banana Native v0.3.55-preview, modified)

- **Banana Native v0.3.55-preview** in place of v0.3.51, as Hokkaido 0.8.0 has it: one common host
  library with a small profile per game, Fast Fusion, Orbitals and Kirby and the Forgotten Land
  listed (experimental), a Compiling shaders screen at the start, less heat with a frame cap, and
  42 community fixes (Prepare, pool textures, sparse buffers, depth rounding). Its shader tools
  are new, so a prepared game's shaders are built once more (Build all shaders now, or while
  playing); a game's code is rewritten once at its next start. LoopNative's own fixes (pink
  textures, D24 depth bias, the copy audit, sparse tiles) are carried over; the decoder fix for
  Mario Kart World is upstream's now.
- The engine that rebuilds a game's files: Prepare rewrites its code and translates its shaders
  into a pack, then runs the code natively with NVN on Vulkan.
- **8 GB class** (Galaxy Z Flip5): RAM saver: Strong, less vegetation, memory pools placed in
  256 MiB parts and a 1280x720 render from a game's first start.
- **Shaders before the first start:** a prepared game without shaders asks once whether to build
  them all first, so its first sessions don't stutter while each shader is built.
- **Memory class** for phones of 12 GB or less (LoopNative Pack options › Memory class): memory
  pools are placed in 256 MB parts; the texture cache keeps measuring its own limit. On a 12 GB
  phone Auto then starts games on the pack whose profile asks for more RAM (Mario Kart World).
- **Auto by phone:** the pack only where the profile's required RAM fits and, on Xclipse, a RADV
  driver is installed; Ocarina of Time on the Galaxy S26 with RADV.
- **Ocarina of Time looks sharper on phones above 8 GB** (not yet run on a phone): it starts at
  Resolution **Balanced**, a fixed 1280x720 3D scene, where the game's own dynamic resolution fell
  to 854x480 in play on an S26 for little GPU time saved; a Resolution you choose stays. With RAM
  saver: Strong its textures keep half their size instead of a quarter (about 90 MB more).
- **Galaxy Z Flip5 (8 GB class)** (not yet run on a phone): Mario Kart World starts at a 30 fps cap, the game's own 30 fps mode at
  full speed, as its races run below 60 on this chip (23.6-30 fps on the same GPU upstream); a cap you choose stays. The texture
  cache is cleaned up over several frames instead of stopping the game for about a second each time.
- **Why a game closed:** when a LoopNative Pack game closes without being stopped, the main screen says why, as Banana Native's
  own launcher does (for example that Android closed it because the phone ran out of memory), and the log keeps the reason.
- Game properties › **LoopNative Pack options**, **Import a Banana Native pack**, **Build all
  shaders now**.
- **Diagnostic switches** (in LoopNative Pack options): Banana Native switches for one game, to
  test a change on the phone without another build.
- **White picture and white blocks fixed** (Mario Kart World, Ocarina of Time on RADV): the shader
  tools write min / max / clamp with the Switch's NaN results.
- **Pink textures:** ASTC blocks that hold no ASTC data become transparent instead of pink; a
  texture read while the game rewrites it keeps its last whole content.
- A constant depth bias is kept where a D24 target is made D32F.
- **Mario Kart World** stopping after a race, before the result movie (upstream saw it in about
  one race in five): Banana Native's fix from its v0.3.52 preview is in. Not yet run on a phone.
- Shaders built before these fixes are dropped once and built again while you play.
- The game hosts are built from Banana Native's source with these patches.

## App

- App ID `dev.loopnull.loopnative`, name LoopNative: it installs next to Hokkaido.
