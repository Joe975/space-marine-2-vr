# Install and play

Everything a player needs: requirements, the installer, what to expect, and where to report
problems. Developers building from source: [DEVELOPING.md](DEVELOPING.md).

## What you need

- **Space Marine 2 on Steam**, on the exact game version the release supports. The installer
  window checks it. Steam updates the game on its own, and the mod refuses to start on a version
  it doesn't know (its hooks are tied to one build), so after a game patch you wait for a mod
  update. There's no way to roll the game back. Supported now: **patch 16.1**, the Steam build of
  9 December 2026 (`CLIENT 16.1.PATCH.1573851` in the window title, `Retail.exe` timestamp
  `0x6b0f432c`).
- **A PC VR headset with SteamVR set as the OpenXR runtime.** It's been played on a Valve Index,
  and a little on a Meta Quest 3 over Steam Link. OpenXR is the default and should reach other
  headsets through SteamVR.
- **Valve Index controllers for motion controls.** Index is the main tested setup. Quest and Rift S
  Touch controllers have their own layout ([Touch controllers](CONTROLS.md#touch-controllers-quest-rift-s)),
  played a little on a Quest 3. A Quest plays over Steam Link, with SteamVR as the OpenXR runtime.
  The chase camera and the third-person views need an Xbox-compatible gamepad instead.
- **A strong GPU.** It's developed on an RTX 4090 at Ultra Performance DLSS. Campaign fights run at
  a median of about 27-35 stereo pairs/s there (each pair is one game frame shown to both eyes),
  and the quiet test room about 45. SteamVR reprojection fills the gaps. Slower cards haven't
  been measured.
- **DLSS or TAA, in the game's own video settings** (Resolution Upscaling). Use DLSS if your card
  has it: it's sharper, and about 12% faster in my one comparison on the 4090. AMD, Intel and older
  NVIDIA cards can try TAA. That's new, and it has only been tested on the 4090, so nobody knows yet
  how it runs on those cards. FSR doesn't work: the headset shows the flat game until you pick DLSS
  or TAA, and then 3D returns without a restart.
  The mod doesn't change your graphics settings, so set them before you play. Frame
  Generation is the exception: since 1.0.5 the mod keeps it off in VR, whatever the menu says, and
  leaves your saved setting alone. Each eye renders at your monitor's resolution, so a 1080p monitor gives 1080 rows per eye
  against the 2240 an Index shows at SteamVR's 100%: soft, whichever DLSS mode you pick. For a
  sharper image on a smaller monitor, turn on DSR (NVIDIA) or VSR (AMD) in your graphics driver and
  set your Windows desktop to 3840x2160 before you start. Go no higher: above 4096x2160 the headset
  shows the flat game. Changing resolution during a session also flattens the headset until you
  restart the game. Native
  render resolution costs about a fifth of the frame rate on the 4090 at 4K (56 fps against
  69-70 with DLSS Performance). Which DLSS mode you pick hardly matters, the game is CPU-bound;
  Quality looks best for the same frame rate. Lower graphics presets buy very little either, so I
  recommend high settings: going from Low to DLSS Quality and the preset below the top took a
  mission on the 4090 from about 29 to 26 stereo pairs/s, and it looks far better.

## Steps

1. Download `SM2VR-<version>.zip` from [Releases](https://github.com/Joe975/space-marine-2-vr/releases) and extract it anywhere outside
   the game folder.
2. Double-click `SM2VR.cmd`. Windows may warn you first, because the mod isn't signed: press
   **More info**, then **Run anyway**. `SM2VR.cmd` is a short text file you can read in Notepad. A
   window opens with five steps. Work down them; each one says what's wrong and how to fix it.
   1. **Game found**: finds Space Marine 2 through Steam.
   2. **Steam and SteamVR ready**: Steam running, SteamVR the OpenXR runtime.
   3. **Game version supported**: your game build matches this release.
   4. **Install**: backs up your saves, then builds the VR data pack from your own game files.
   5. **Play in VR**: starts SteamVR if it isn't running. Pick **Play: motion controls** (first person, Index controllers as your hands) or
      **Play: chase camera** (gamepad). You can switch views every time you play without
      reinstalling. On a motion controls launch, F8 in game switches between first person, diorama and
      shoulder; the last two use a gamepad. It does nothing in the chase camera.
3. The first start takes 3-4 minutes. Put the headset on when the window says it's waiting for
   the headset.

When you close the game the mod's files are removed from the game folder, so a normal Steam launch
never sees them. If the game or the PC crashes, the files are removed the next time you open
`SM2VR.cmd`.

**Saves.** The mod plays on your normal saves. Before installing and before each update it copies
them to `%LOCALAPPDATA%\sm2vr\player\save-backups`. To restore one, close the game and copy its
`storage` folder back over `%LOCALAPPDATA%\Saber\Space Marine 2\storage`.

**Uninstall.** Press Uninstall in the window, then delete the folder. Save backups and logs stay in
`%LOCALAPPDATA%\sm2vr\player` until you delete them.

**Another mod already uses `dxgi.dll`** (ReShade, Special K, OptiScaler): SM2VR won't overwrite it.
Remove that mod first.

## Offline only

Play the campaign offline. Modded launches start the game without Easy Anti-Cheat; the mod doesn't
patch or bypass it, and a normal Steam launch is untouched. Don't try to use the mod online.

## Known issues

It's playable, not finished. What you'll most likely hit:

- Occasional crashes while a level loads. The headset shows the flat game image for several
  seconds after a load before 3D comes back.
- Now and then a launch stalls before the headset view starts. Close it and play again.
- In the armoury the Marine can go black until you pick another item.
- VR can drop out partway through a campaign mission.
- Frame rate in big fights ([what you need](#what-you-need)), so expect reprojection.
- Some props and decals are missing from the right eye.
- Controller vibration doesn't reach the VR controllers yet (three headset tests). A gamepad
  rumbles normally.
- Several default-on features (height scaling on recenter, the starting height after
  loading, gaze camera, guard guide, room walking) have only been tested by scripts, not played
  much in the headset yet.

**Left-handed?** Set **Main hand** in the SM2VR app before you press Play. Weapons, holsters,
gestures and buttons change sides ([LEFT_HANDED](LEFT_HANDED.md)).

**Sprint and dodge on the right stick, stims on right A?** Tick **Alternative control scheme** in the app before you
press Play ([Controls](CONTROLS.md#alternative-control-scheme)). Off by default.

**Comfort.** The body turns with your head and you move with the stick, with snap turn (or smooth turn: the app's Turning box). Walking
around your room moves the Marine too. Against a wall the Marine stops and your view stops soon
after, while your head carries on: step back. If you get motion sick easily, start with short
sessions, or try the chase camera. To turn room walking off, set `room_enabled=0` in
`%LOCALAPPDATA%\sm2vr\player\config\index_camera_guard.calibration`; it applies within a second.

Use at your own risk. No warranty of any kind.

## Reporting bugs

Open a [GitHub issue](https://github.com/Joe975/space-marine-2-vr/issues). Press **Make crash report** in the installer window and attach
the zip it puts on your desktop (logs only, no memory dumps; logs can contain your Windows user
name). Say which view you played and what you were doing.
