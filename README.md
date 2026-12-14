# WingFlight 1.0

WingFlight is an SKSE plugin for Skyrim Special Edition and Anniversary Edition.
Fly with manual wingbeats or automatic hovering, steer around obstacles and
customize the size and position of each pair of wings.

## Flight in 1.0

- In sprint flight with flapping wings, hold Jump to glide with your wings spread.
  Dive to build speed, then pull up to trade speed for height. Hold Descend to
  fold your wings and dive without moving the camera.
- With steerable Animated Wings Ultimate (AWU) wings in third person, tap Stunt
  (X by default) while turning to roll. For a loop, build speed, hold Jump and
  pull the camera up. A slow entry can stall the climb.
- Fast glides leave faint wingtip trails. Skim a lake to kick up spray and leave
  a wake.
- For movement driven by individual downstrokes, enable the experimental
  **Wingbeat propulsion** option under **Flight > Motion**. It is off by default.

## Installation and settings

The installer applies one pose set to both male and female characters.
**WingFlight** includes a complete set and does not require Flying Animations -
Resource (FAR). **FAR** uses that mod's hover, forward flight and sprint poses.
Both options keep WingFlight's sideways, backward and braking poses. Install
FAR separately if you choose its poses or the optional combat and casting
animations. When switching sets in MO2, choose **Replace** to clear old files.

The control panel defaults to English. For Simplified Chinese, enable Chinese
font support in SKSE Menu Framework and use a compatible font. Choose
**Controls > Interface language > 简体中文**, then **Apply and Save**.
Restart Skyrim to update the sidebar labels.

See [CHANGELOG.txt](CHANGELOG.txt) for release changes and [CUSTOM_WINGS.txt](CUSTOM_WINGS.txt) for custom wing configuration.

[Download on Nexus Mods](https://www.nexusmods.com/skyrimspecialedition/mods/194587)

Player settings are saved to `Data/SKSE/Plugins/Wingflight/Settings.ini`
(normally MO2 Overwrite). The first startup imports the installed `Wingflight.ini`;
later startups preserve player values, add missing settings and remove retired
settings using the current layout. Edit the player file for INI-only options,
then restart the game. Per-wing appearance is saved separately in
`Data/SKSE/Plugins/Wingflight/Appearance/Presets.ini`.
Both files are generated player data and should be excluded from release packages.

NPC Flight includes an optional Give Wings to Wingless Followers setting
(off by default), with an AWU wing-style selector. It creates temporary wings
only after the player enters full flight and only for followers without an
equipped/active wing source. This feature requires installed Animated Wings
Ultimate and its Wingflight providers; other flight features do not gain an
AWU dependency. Followers land before temporary wings are removed. Player wing
appearance settings do not change NPC wing size or position.

## Building from source

```sh
git clone --recurse-submodules https://github.com/RoVerehr/Wingflight.git
cd Wingflight
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

Requires Visual Studio 2022 with C++ tools and CMake. See [build notes](BUILDING-PUBLIC.md) for details.

Code is licensed under [GPL-3.0-or-later](COPYING) with the included [exceptions](EXCEPTIONS.md). You may use, modify and redistribute it under these terms.

Thanks to the authors of CommonLibSSE-NG, AWU, FAR, OAR and the other libraries used by Wingflight.
