# No Man's Sky Head Tracking

![No Man's Sky running with this mod](https://raw.githubusercontent.com/itsloopyo/no-mans-sky-headtracking/main/assets/readme-clip.gif)

An unofficial head tracking mod for No Man's Sky that moves the view with your
head while your mouse or controller keeps aiming, driven by a webcam, phone, or
any OpenTrack compatible tracker, with no VR headset required.

## Features

- **Decoupled look and aim** - head tracking moves the view; aim stays on your mouse or controller
- **6DOF positional tracking** - lean and peek with head position
- **Works with any OpenTrack compatible tracker** - free options available for PC, iOS and Android

## Requirements

- [No Man's Sky](https://store.steampowered.com/app/275850/No_Mans_Sky/),
  64-bit `Binaries\NMS.exe` on a compatible store:
  - **Steam** 
  - **Xbox Game Pass / Microsoft Store**
- A tracking source: [OpenTrack](https://github.com/opentrack/opentrack/releases)
  with a webcam or other supported device, or a phone app that sends the
  OpenTrack UDP protocol itself.
- Windows 10 or 11, 64-bit.

## Installation

### Lopari

Download [Lopari](https://lopari.app), choose **No Man's Sky**, and click
**Play with head tracking**.

### Standalone Installer

1. Download the latest installer ZIP from the
   [Releases page](https://github.com/itsloopyo/no-mans-sky-headtracking/releases).
2. Extract it anywhere.
3. Double-click `install.cmd`. It auto-detects No Man's Sky on Steam, GOG and
   Xbox Game Pass. If you own it on more than one store, it installs into the
   copy it finds first - run it again with that copy's folder as an argument to
   cover the other one.
4. Configure OpenTrack to output UDP to `127.0.0.1:4242` (see
   [Setting Up OpenTrack](#setting-up-opentrack)).
5. Launch the game.

If the installer cannot find your copy of the game, point it at the install
folder yourself, either with an environment variable:

```powershell
$env:NO_MANS_SKY_PATH = "D:\Games\No Man's Sky"
```

or as a positional argument:

```powershell
install.cmd "D:\Games\No Man's Sky"
```

For an Xbox Game Pass copy the folder to point it at is the one holding
`Binaries`, which is the `Content` folder rather than the one named after the
game:

```powershell
install.cmd "D:\XboxGames\No Man's Sky\Content"
```

### Manual Installation

The `-nexus.zip` from the same release holds `XINPUT9_1_0.dll` plus
`README.md`, `LICENSE` and `THIRD-PARTY-NOTICES.md`. Copy `XINPUT9_1_0.dll` into
the `Binaries` folder next to `NMS.exe`. The mod creates `CameraUnlock.ini`
beside it the first time the game starts, and an existing one is kept. There is
no separate mod loader to install: No Man's Sky imports `XINPUT9_1_0.dll` and
Windows searches the game folder before `System32`, so the game loads the shim
on startup and the shim forwards
`XInputGetState` and `XInputSetState` on to the genuine copy in `System32`,
leaving controller input untouched. To remove a manual install, delete
`XINPUT9_1_0.dll`. Your settings stay in `CameraUnlock.ini` for the next
install.

## Setting Up OpenTrack

The mod listens for OpenTrack pose data on UDP port `4242`, on every network
interface. One datagram is six little-endian 64-bit floats in the order
`x, y, z, yaw, pitch, roll`: position in centimeters, rotation in degrees, 48
bytes. Anything longer is accepted too, with the first 48 read. Anything that sends that to that port drives the view.
OpenTrack's **UDP over network** output sends exactly this, and the steps below
set it up.

1. Install [OpenTrack](https://github.com/opentrack/opentrack/releases).
2. Pick a tracker under **Input**, using the notes below.
3. Set **Output** to **UDP over network**, host `127.0.0.1`, port `4242`.
4. Press **Start**. Tracking and the game can start in either order.

### VR Headset Setup

1. Connect the headset over Air Link, Virtual Desktop, or a link cable.
2. Start SteamVR.
3. Set OpenTrack's **Input** to the SteamVR tracker.
4. Leave **Output** on **UDP over network**, host `127.0.0.1`, port `4242`.

### Webcam Setup

OpenTrack ships a `neuralnet tracker` input that reads a plain webcam, with no
markers and no IR hardware. Select it under **Input**, pick your camera in its
settings, and use the output settings above. How well it tracks depends on your
camera and your lighting, so try it before buying anything.

### Phone App Setup

A phone app can reach the mod directly, with no OpenTrack on the PC, if it
sends the datagram described above. Point it at this PC's IP address (run
`ipconfig` to find it) on port `4242`. Not every phone tracker speaks this
protocol, so check yours for an OpenTrack or UDP output option first.

What decides direct send versus a relay is how much filtering the app does
before the packet leaves the phone. The mod's smoothing is sized to take the
edge off a clean signal rather than to rescue a noisy one, so a raw or lightly
filtered feed sent direct will jitter. The test is quick: send direct, hold your
head still, and if the view drifts or shakes, route it through OpenTrack
instead. Point the app at OpenTrack's **UDP over network** *input* on some other
port, say 5252, and let OpenTrack's filters and curves clean the feed up before
its output forwards to `127.0.0.1:4242`.

I made [Headcam](https://headcam.app) so decent tracking was free for anybody
with a phone already in their pocket. It filters on-device, so it can send
direct. Any app that filters enough noise works the same way.

Anything arriving from outside `127.0.0.0/8` counts as a remote connection and
is smoothed with `RemoteSmoothing` rather than `LocalSmoothing`. That includes a
tracker on this very PC that sends to the machine's own LAN address, because the
mod reads the source address and not the machine.

### Centering

Centering belongs to your tracker. The mod applies the pose it receives exactly
as it arrives, so a stream of zeros holds the view where the game itself puts
it. Press the center control in your tracker and it zeroes its own output:
OpenTrack has a **Center** bind, SteamVR has its own reset, and Headcam has a
CENTER button.

## Controls

Yaw automatically follows the walking horizon on foot and uses the camera's
local axis in a ship or during a spacewalk.

Each action has a nav-cluster key and a chord by default, use whichever your
keyboard has. Both are set in `[Hotkeys]`, where you can change or remove
either: in `CameraUnlock.ini` for this game, or in `Defaults.ini` while this
game's rows say `default` (see [Configuration](#configuration)).

| Action                | Nav-cluster | Chord           |
|-----------------------|-------------|-----------------|
| Toggle tracking       | `End`       | `Ctrl+Shift+Y`  |
| Cycle tracking mode   | `Page Up`   | `Ctrl+Shift+G`  |
| Cycle aim mode        | `Insert`    | `Ctrl+Shift+U`  |

`Page Up` / `Ctrl+Shift+G` cycles tracking mode:

1. Normal head-tracked gameplay
2. Positional tracking disabled, rotational tracking enabled
3. Rotational tracking disabled, positional tracking enabled
4. Back to normal

The mode you pick is saved to `CameraUnlock.ini` and is the mode the next launch
starts in. `End` turns tracking on and off for the current session only; whether
it is on at startup is `[General] EnableOnStartup`.

### Aiming down sights

Head tracking stays on while you aim, unless you pick stock sights below. The
weapon stays where your mouse or controller points it, so with your head turned
it sits off to one side with its sights still lined up, and your rounds land
where those sights point. Turning your head and leaning sideways or up and down
are scaled to the zoom, so aiming does not magnify them. Leaning in and back is
not scaled: it moves your eye the same distance at any zoom.

`Insert` / `Ctrl+Shift+U` cycles four ways of aiming, and the mod saves the one
you pick, so it holds the next time you start the game:

1. **Sights locked** (default) - the multitool is drawn from your leaned eye,
   so leaning never takes your eye off the sights.
2. **Free look with a marker** - the multitool is drawn from where your eye is
   without the lean, so it stays put and your head moves freely around it. The
   mod draws no marker of its own in this game: the game's own crosshair is the
   marker, and the mod already moves it to where your shot lands in every mode.
   So this mode looks the same as true free look.
3. **True free look** - the same. To see down the sights you have to put your
   head behind them, as you would in VR. It is hard.
4. **Stock sights** - while the sights are up your head stops turning and
   leaning the view, so the sights sit in the centre as they do without head
   tracking. Tilting your head still tilts the view. When you lower the weapon
   the view goes back to where you are looking.

Switching slides the multitool between the two eyes rather than jumping. Where
the multitool is drawn in the first three modes does not depend on whether you
are aiming, so it holds whether or not the sights are up. Stock sights acts only
while the game's aim zoom is in, and the view eases there and back rather than
jumping.

## Configuration

<!-- cameraunlock:config -->
The mod reads its settings from `Binaries\CameraUnlock.ini` in the game folder, and creates the file when it starts and finds none. Edit it with any text editor.

A setting set to `default` takes its value from `Defaults.ini`, which every head tracking mod that keeps its settings in `CameraUnlock.ini` reads. Head tracking mods that keep their settings in another file do not read it. Changing a setting in `Defaults.ini` changes it in every game that has it set to `default`. Writing a value in place of `default` changes that setting for this game only. When the mod saves a setting that a hotkey changed in game, it writes the new value in place of `default`, so that setting no longer follows `Defaults.ini` in this game until you set it to `default` again.

`Defaults.ini` is `%AppData%\CameraUnlock\Defaults.ini` on Windows; `$XDG_CONFIG_HOME/CameraUnlock/Defaults.ini` on Linux, or `~/.config/CameraUnlock/Defaults.ini` where `XDG_CONFIG_HOME` is not set, under Wine and Proton too; and `~/Library/Application Support/CameraUnlock/Defaults.ini` on macOS. The mod's log, where it writes one, names the file it read.

When the mod starts and finds no `Defaults.ini`, it creates one holding the built-in values, unless Windows runs the game as a packaged app. The mod never changes `Defaults.ini` after that. Edit it with any text editor.

The built-in value of each setting set to `default` below:

- `UdpPort=4242`
- `EnableOnStartup=true`
- `RotationEnabled=true`
- `LocalSmoothing=0.0`
- `RemoteSmoothing=0.15`
- `PositionEnabled=true`
- `TrueFreeLook=false`
- `FreeLookMarker=false`
- `StockSights=false`
- `PositionLimitX=0.3`
- `PositionLimitY=0.2`
- `PositionLimitYDown=0.2`
- `PositionLimitZ=0.4`
- `PositionLimitZBack=0.1`
- `ToggleKey=End, Ctrl+Shift+Y`
- `CycleTrackingModeKey=PageUp, Ctrl+Shift+G`
- `TrueFreeLookKey=Insert, Ctrl+Shift+U`

With every setting at its default, the file reads:

```ini
; No Man's Sky head tracking settings.
; Comments start with ; and go on their own line. Text after a value is part of the value.
; Hotkeys are key names such as End, PageUp or Ctrl+Shift+Y. Separate several with commas; leave empty for none.
; A setting set to default takes its value from Defaults.ini, which every head tracking mod
; that keeps its settings in CameraUnlock.ini reads: %AppData%\CameraUnlock\Defaults.ini on
; Windows, $XDG_CONFIG_HOME/CameraUnlock/Defaults.ini (normally ~/.config/CameraUnlock) on
; Linux, under Wine and Proton too, and ~/Library/Application Support/CameraUnlock/Defaults.ini
; on macOS. The log names the file it read. Change a setting in Defaults.ini to change it in
; every game that has it set to default, or write a value here instead of default to change it
; for this game only.

[CameraUnlock]
; Written by the mod. Leave this section in place.
ConfigFormat=1

[Network]
; UDP port the mod receives tracker data on (OpenTrack protocol).
UdpPort=default

[General]
; true: head tracking is on when the game starts. ToggleKey turns it on and off.
EnableOnStartup=default
; true: turning your head turns the view.
; Tracking mode at startup, with PositionEnabled. The mode hotkey changes both.
RotationEnabled=default

[Smoothing]
; Smoothing when the tracker runs on this PC. 0 is the least, 1 the most.
LocalSmoothing=default
; Smoothing when the tracker is another device on the network, such as a phone.
; 0 is the least, 1 the most.
RemoteSmoothing=default

[Position]
; true: moving your head moves the view.
; Tracking mode at startup, with RotationEnabled. The mode hotkey changes both.
PositionEnabled=default
; false: while you aim down the sights, leaning keeps your eye on the sights.
; true: the weapon stays put and your head moves freely around it (true free look).
TrueFreeLook=default
; true, with TrueFreeLook=true: an aim marker shows where your shot will land while you aim down the sights.
; It does nothing while TrueFreeLook is false.
FreeLookMarker=default
; true: while you aim down the sights your head stops moving the view, apart from tilting it,
; so the sights sit in the centre as they do without head tracking. At the hip nothing changes.
StockSights=default
; How far, in metres, leaning left or right can move the view.
PositionLimitX=default
; How far, in metres, raising your head can move the view.
PositionLimitY=default
; How far, in metres, lowering your head can move the view.
PositionLimitYDown=default
; How far, in metres, leaning forward can move the view.
PositionLimitZ=default
; How far, in metres, leaning back can move the view.
PositionLimitZBack=default

[Hotkeys]
; Turns head tracking on and off.
ToggleKey=default
; Changes the tracking mode: rotation and position, rotation only, position only.
CycleTrackingModeKey=default
; Cycles the aim mode: sights locked, free look with a marker, true free look, stock sights
; (TrueFreeLook, FreeLookMarker, StockSights).
TrueFreeLookKey=default

[Logging]
; true: write HeadTracking.log beside NMS.exe. It starts fresh every launch.
WriteLog=true

[Debug]
; Everything in this section is for tracking down a fault; leave it as it is unless you
; were asked to change it.
; true: write engine-discovery detail to HeadTracking.log. Turn it on for a bug report.
Diagnostics=false
; true: log which instructions read the live camera transform, using a CPU data
; breakpoint. The game crawls while each burst is armed. ReadWatch and WriteWatch share
; one debug register, so only the first of the two to start is armed.
ReadWatch=false
; true: log which instructions write the live camera transform, the same way.
WriteWatch=false
; true: serve the clean camera to one candidate caller at a time, cycling every few
; seconds, and log each one, to find which consumer aims something that aims wrongly.
AimCallerSweep=false
; true: the same sweep the other way round, serving the tracked camera to one candidate
; at a time, to find what decides visibility.
CullCallerSweep=false
; Stops AimCallerSweep or CullCallerSweep on the candidate it is serving and logs it.
SweepFreezeKey=Ctrl+Shift+J
; true: count every caller of the camera accessor and write the counts to the log
; every five seconds.
CallerCensus=false
; true: use AimTransformCallers, AimCopyCallers and TrackedTransformCallers in place of
; the build's own callers, and read them again whenever this file changes.
LiveCallerOverrides=false
; true: locate the first-person weapon transform and write one report to the log.
WeaponProbe=false
; true: hold each engine camera global clean in turn, to find which one places the
; first-person weapon.
CleanGlobalCycle=false
; true: hunt for the crosshair's screen position in memory.
CrosshairProbe=false
; true: walk the crosshair around a fixed square instead of following the aim, to tell
; a crosshair that does not move apart from one that moves to the wrong place.
ReticleSweep=false
; Caller addresses, relative to NMS.exe, for LiveCallerOverrides: those served the clean
; camera through the accessor. Empty keeps the build's own.
; AimTransformCallers=
; Those served the clean camera through the copy. Empty keeps the build's own.
; AimCopyCallers=
; Those served the tracked camera through the accessor. Empty keeps the build's own.
; TrackedTransformCallers=
; Byte offset into the camera transform that ReadWatch covers.
; ReadWatchOffset=0x0
; Address, relative to NMS.exe, of the once-a-frame scene sample in place of the build's
; own. Empty keeps the build's own; 0x0 turns the sample off.
; SceneSampleRva=
```
<!-- /cameraunlock:config -->

## Troubleshooting

- **Mod not loading.** Check that `HeadTracking.log` exists in `Binaries`. If it
  does not, verify `XINPUT9_1_0.dll` sits in `Binaries` next to `NMS.exe`. If
  the game crashes on launch or the controller stops working, run
  `uninstall.cmd` and the genuine system `XINPUT9_1_0.dll` takes over again
  immediately.
- **No tracking response.** Confirm OpenTrack is started and its **Output** is
  **UDP over network** to `127.0.0.1:4242`, not a mouse or joystick output.
  Check `HeadTracking.log` for the tracker connection line. If your game build
  is one this mod has no profile for, the log says so and lists, on its
  `Resolver:` lines, what the mod found in the game by itself and what each
  thing it did not find costs. Where it cannot find the camera at all it stays
  dormant rather than hooking against stale offsets.
- **Nothing moves in third person (Steam).** On some older Steam builds the
  mod knows only where the first-person camera writes the frame, so the view
  follows your head while you are looking through your own eyes and not in the
  third-person on-foot view. `HeadTracking.log` says so on those builds:
  `no third-person site pinned for this build`. On the Xbox Game Pass build
  every camera writes through one shared routine, so there the view follows
  your head in third person too.
- **Jittery or unstable tracking.** Raise `[Smoothing] LocalSmoothing` if your
  tracker runs on this PC, or `RemoteSmoothing` if it is a phone or other device
  on the network. Both run `0.0` (none) to `1.0` (heavy). A phone sending raw
  pose direct is the usual cause; route it through OpenTrack so its filters can
  clean the feed up.
- **Wrong rotation axis.** If an axis moves the view the opposite way to your
  head, invert that axis in your tracker. The mod applies the pose as the
  tracker sends it and has no inversion or sensitivity settings of its own.
- **The weapon is off to one side when I aim down sights.** Your head is
  turned: the weapon stays on your aim and you are looking past it. Turn back to
  it, or move your aim to where you are looking.
- **I can't see down the sights, they are misaligned.** You are in one of the
  free look modes and your head is leaned off them. Move your head back behind
  them, or press `Insert` / `Ctrl+Shift+U` until `HeadTracking.log` says
  `Aim mode: sights locked`.
- **The view swings when I raise or lower the sights.** You are in stock sights
  with your head turned: the view goes to your aim while the sights are up and
  back to where you are looking when they come down. Press `Insert` /
  `Ctrl+Shift+U` for another mode if you want head tracking to carry on through
  the aim.
- **Filing a bug report.** Set `[Debug] Diagnostics=true` in `CameraUnlock.ini`,
  relaunch, reproduce, and attach `HeadTracking.log`.

## Updating

Download the new release and run `install.cmd` again. Your config is preserved.

## Uninstalling

Run `uninstall.cmd`. This removes the mod DLL and its log files, and leaves
`CameraUnlock.ini` in `Binaries` so your settings are there if you install
again.
The shim is the whole mod here, so there is no separate loader left behind, and
the DLL and its logs come off whether or not the install marker is present.

## Building from Source

Requires Visual Studio 2022 with the C++ build tools, CMake 3.20 or newer, and
[pixi](https://pixi.sh).

```powershell
git clone --recursive https://github.com/itsloopyo/no-mans-sky-headtracking
cd no-mans-sky-headtracking
pixi run build-release
pixi run package
```

## Community & Support

- Discord: [Loop's Head Tracking Hangout](https://discord.com/invite/dxyZdyFNT9) - setup help, bug reports, and new-release announcements
- [Lopari](https://lopari.app) - free Windows launcher with one-click install and launch for the released head-tracking mods
- [Headcam](https://headcam.app) - free app that turns your iPhone or Android phone into the head tracker

## License

MIT License - see [LICENSE](LICENSE) for details.

## Credits

- No Man's Sky developed and published by Hello Games.
- [OpenTrack](https://github.com/opentrack/opentrack) for the tracking protocol.
- [MinHook](https://github.com/TsudaKageyu/minhook) for function hooking.
- [cameraunlock-core](https://github.com/itsloopyo/cameraunlock-core), the
  shared tracking core.
- See [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md) for full attributions.

## Disclaimer

This mod is not affiliated with, endorsed by, or supported by Hello Games. Use
at your own risk.
