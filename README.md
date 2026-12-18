<p align="center">
  <img src="port/assets/icon/opence-icon.png" alt="OpenCE" width="240">
</p>


<p align="center">
  <a href="https://github.com/SutlabSol/OpenCE-Launcher/releases/latest"><img src="https://img.shields.io/github/v/release/SutlabSol/OpenCE-Launcher?display_name=release&label=Download&style=for-the-badge" alt="Download"></a>
  <a href="https://halocombatevolved.com/"><img src="https://img.shields.io/badge/Play-in_browser-blue?style=for-the-badge" alt="Play in browser"></a>
  <a href="https://discord.gg/9gqcHyr5km"><img src="https://img.shields.io/badge/Discord-join-5865F2?style=for-the-badge&logo=discord&logoColor=white" alt="Discord"></a>
  <a href="https://zenith.hosting/host/opence"><img src="https://cdn.zenith.hosting/buttons/deploy-with-zenith.svg" alt="Deploy with Zenith" height="28"></a>
</p>

<h2 align="center">
Halo: Combat Evolved for Linux, Windows, Android and the web
</h2>

<p align="center">
<a href="https://github.com/OpenCommunityEdition/OpenCE">OpenCommunityEdition/OpenCE</a> is the Halo: Combat Evolved Xbox decompilation project targeting Linux, 
Windows, Android and web browsers.
  <br>
  <br>
  <strong>No game data is included. You need your own copy of Halo: Combat Evolved for the original Xbox to get started.</strong>
</p>
<hr>
<p align="center">
  Halo is a trademark of Microsoft. OpenCE is a fan project, not made or endorsed by Microsoft, Bungie, 343 Industries, or Halo Studios, and does not include any game assets or content.
</p>
<hr>
<br>

## Getting started

## OpenCE Launcher (`spv3.4` branch — `v3.4.17`)

### What OpenCE Launcher adds to OpenCE

**OpenCE Launcher `v3.4.17`** refines SPV3.4 menu readability and Co-op lobby UX: bright `#F7FCFF` menu labels with a subtle slate drop-shadow over deeper silver-blue bokeh, official floating SPV3 highlight focus bars (solid left bar + translucent gap + frosted pill + `||` right ticks), full 3-slice pill button stretching with `>= 10px` Lobby and `>= 14px` setup button gaps, swapping the Co-op Lobby `SKULLS` button for `SERVER SETTINGS` (`APPLY`/`CANCEL` round-trip back to live lobby), and replacing the rainbow-striped `quitdialog` bitmap with a smooth frosted steel-blue SPV3 Quit / Launchpad modal — building on `v3.4.16` (studio bokeh menu backdrops, 10 Server Setup rows, solo-matched Co-op & Firefight `SKULLS` screen, lifted 4-grenade HUD, and `mux_msb` meter fix), `v3.4.15` (official frosted SPV3 menu styling, Campaign mission tabs, 8-arena Firefight hosting flow, 15-skull & Firefight Skulls configurator, team-colored MRT VISR, and non-swaying 13-layer visor), `v3.4.14` (Dec 15 SPV3.4 Firefight update), `v3.4.13`'s loose scenery anti-freeze, explosion corpse cross-cluster visibility, symmetrical SPV3 HUD/vehicle HUD layout, and centered `LAUNCHPAD` Escape-Quit dialogs, `v3.4.12`'s moveable scenery collision/co-op sync, `v3.4.11`'s Co-op Firefight lives & Game Over fixes, `v3.4.10`'s Linux CI test fix, `v3.4.9`'s POSIX `_stricmp`/`_strnicmp` fix, `v3.4.8`'s Android `SDL_PumpEvents` guard, and `v3.4.7`'s fixes for mode-isolation, Lua 5.4.9 sandbox, cache/tag validation, OpenSauce/physics, co-op sync, and Launchpad/menu edge cases on top of upstream **`OpenCE 1.0.9`** (`eb443518`) on the dedicated `spv3.4` branch, with an SPV3.4-focused Launchpad experience, QTypePro vector typography & remastered native SPV3 Co-op/Multiplayer/Lobby/Browser/Quit menus, SHB high-res HUD, full 13-bitmap Visor & post-processing stack, canonical 19-rig Ragdoll Physics + loose props + swaying plants + `[transform_fix]`, online SPV3 Co-op & Firefight, and Phase 1 sub-engine isolation, while keeping Original Xbox and stock OpenCE 1.0.9 modes isolated:

- **Unified Launchpad & SPV3.4 Installer:** Choose between **Original Xbox**, **OpenCE**, and **Halo SPV3.4** at startup — even before any `.map` files are installed — with built-in `.iso`/`.xiso` extraction, direct `.zip`/existing-folder SPV3.4 linking into `spv34_maps/`, ZIP64/deflate-bomb hardening, and clean Launchpad source cache resets.
- **High-Res QType Typography & Remastered SPV3 Menus:** Renders SPV3 typography with runtime `QTypePro-CondBook.ttf` vector fonts, sharp metric-scaled glyph clipping, and SPV3-styled Co-op/Multiplayer hub, Server Browser, Lobby, and Quit modal menus alongside native `ui.yelo` screens (including `<missing string>` boot intro cleanup and native SPV3 hardware cursor support).
- **SHB High-Res HUD, Visor & Cross-Platform GLSL Effects:** Supports SPV3 high-res SHB HUD schematics, restored weapon pickup icons/prompts, 13-bitmap HudV5 Visor overlay with framerate-independent sway, **DOOM Mode** (`doom.bin`), **Photo Mode** (`photo.bin`), 6 **SPV3 Quality Presets**, Volumetrics, Screen-Space Reflections (SSR), Adaptive HDR, MXAO, DoF, Motion Blur, Lens Flare/Dirt, CAS Sharpening, Film Grain, Debanding, Colorblind Daltonization, and VISR/Thermal/Reflex/Sprint post-processing.
- **Canonical 19-Rig Ragdoll Physics, World Physics & `[transform_fix]`:** Simulates canonical SPV3 body weights across 19 rigs alongside loose scenery props, swaying flora/plants, detonation wakeups, strict C89/NaN-safe solvers, checkpoint/save-state resets, and OpenSauce unit-transform guards.
- **Native OpenSauce (`.yelo`), Dual Lua 5.4.9 & SPV3.4 Co-op/Firefight:** Runs prefix-free `.yelo` and SPV3.4 maps with 64 MiB tag caching, OpenSauce HS globals/functions, sandboxed Chimera (`ce_lua_vmem`) & `opence.*` Lua 5.4.9 scripts, and synced SPV3.4 Co-op Campaign + Firefight (auto-detected across all SPV3 Firefight arenas, with Co-op `FIREFIGHT OPTIONS` for mode/skulls/skull-less/gametype/shared lives, remote Co-op Health Regen, teammate flashlight mirroring, and 4-frame Friendly Fire toggle state).
- **Full OpenCE 1.0.9 Parity in Xbox & OpenCE Modes:** Includes Network Protocol 45 capability negotiation (43/44/45 crossplay), PCSS/Fast Modern Soft shadows, Draw Distance (`1024`/`2048`/`4096`), SDR/HDR Bloom, Forge Phase 1, Discord Rich Presence, LAN Connect by IP, Enemy Vehicle Entry, OP moderation, and CE Restart Game fixes.
- **Automatic Launcher Update Notices:** Official CI builds check `SutlabSol/OpenCE-Launcher` at launch and prompt users to download and apply updates when a newer build is published.

<p align="center">
  <img src="docs/images/launchpad.jpg" alt="OpenCE Launchpad" width="760" />
</p>
<p align="center"><em>OpenCE Launchpad title selector for Original Xbox, OpenCE, and Halo SPV3 with Content Setup</em></p>

<p align="center">
  <img src="docs/images/spv3-menu.jpg" alt="Halo SPV3 native main menu" width="760" />
</p>
<p align="center"><em>Halo SPV3 native main menu with Campaign, Firefight, Co-op / Multiplayer, Customization, and Settings</em></p>

1. Start `halo.exe` on Windows, `halo` on Linux, or the Android app — the pre-engine **OpenCE Launchpad** opens with procedural artwork and a **Content Setup** flow (no `.map` files required).
2. Click an uninstalled **Original Xbox** / **OpenCE** card to select your Xbox Halo disc image (`.iso` or `.xiso`) to extract `maps/`, or click **SPV3** to open the SPV3 Installer (`SPV3 .ZIP` / `SPV3 FOLDER` + `EXTRACT`).

Xbox data goes in `maps`. Custom Edition, OpenSauce, SPV3, and MCC content use their own folders:

| Content | Folder in the game data directory |
| --- | --- |
| Original Xbox maps | `maps` |
| Halo Custom Edition maps | `custom_maps` |
| Standalone OpenSauce maps (`.yelo`) | `yelo_maps` |
| Halo SPV3.4 maps & assets | `spv34_maps` |
| MCC maps and packages | `mcc_maps` |

Keep these folders separate. Halo PC or MCC data does not replace the Xbox data needed to start OpenCE.

## Download

Official `spv3.4` and `main` releases for Windows, Linux, and Android are published on [SutlabSol/OpenCE-Launcher Releases](https://github.com/SutlabSol/OpenCE-Launcher/releases). Release builds are recommended for regular play; debug builds stop at the first failed assertion and log it.

The game checks [SutlabSol/OpenCE-Launcher](https://github.com/SutlabSol/OpenCE-Launcher/releases) at startup (including from the Launchpad) and prompts players in-app when a newer build is available.

For installation, controls and platform requirements, see the [Windows](port/windows/README.md), [Linux](port/linux/README.md), [Android](port/android/README.md) or [browser](port/web/README.md) guide. Settings are available in the menus and `config.toml`.

Each release also has `SHA256SUMS`, the SHA-256 of each of its files, and
`SHA256SUMS.sig`, that file's Ed25519 signature by the project's release
key, whose public key is [deploy/release-key.pub](deploy/release-key.pub).
`sha256sum -c --ignore-missing SHA256SUMS` checks the downloads, and
`tools/release_sign.sh verify SHA256SUMS` (OpenSSL 3) the signature.

The Linux README also covers the controls, every setting and the multiplayer features. These are almost the same on all platforms. The settings are in `config.toml` next to the game, and many are in the menus too.

The Arch-based distribution release is available on the [AUR](https://aur.archlinux.org/packages/opence-bin).


## MCC maps and campaigns

OpenCE supports Halo 1 MCC maps, including Workshop multiplayer maps and campaign packages. Compatibility is experimental; some maps or scripted features may not work correctly.

### Windows and Linux

1. Install Halo: Combat Evolved through your copy of MCC on Steam.
2. Subscribe to the Halo 1 Workshop maps or campaigns you want and let Steam finish downloading them.
3. Start OpenCE and open the MCC map or campaign selector.

**Steam Discovery and Campaign Missions are enabled by default.** Existing configurations retain your previous choices. Find these settings under **Settings > Online > Map Sharing > MCC Packages** in Modern menus, or **Settings > Network Setup > Map Sharing > MCC Packages** in the other menu styles.

OpenCE reads installed Workshop packages directly. When a map needs MCC's shared base resources, it can also read them directly from your installed MCC copy. **You do not normally need to extract or copy those resources yourself.** Package-supplied resources take priority, and Steam does not need to stay open while you play.

If a newly downloaded package is missing, reopen the map list or restart OpenCE. If your Steam installation is not detected, set its installation or library folder in the existing `[paths]` section of `config.toml`:

```toml
[paths]
steam = 'C:\Steam'
```

### Android

Download MCC's shared files and Halo 1 Workshop maps directly in OpenCE:

1. Open **Settings > Online > Steam Workshop** in Modern menus, or **Settings > Network Setup > Steam Workshop** in the other menu styles.
2. Sign in with a Steam account that owns **Halo: The Master Chief Collection** and **Halo: Combat Evolved Anniversary**, then complete Steam Guard approval if requested.
3. Use **MCC File Status** to download the shared resources, then **Browse Workshop** to find and install Halo 1 maps or campaigns.

When you join an MCC game while signed in, OpenCE can install its Workshop package and missing shared resources directly from Steam. It checks the package against the host's copy; if it differs or the download fails, the existing host-download prompt remains available. See the [Steam Workshop guide](docs/steam_workshop.md).

**Manual installation remains a fallback:** copy a complete Workshop package folder or ZIP from your PC. Quit OpenCE, long-press its launcher icon, choose **Import MCC maps**, then select **Workshop package**. Import required base resources using **Singleplayer shared resources** or **Multiplayer shared resources**. See the [Android import guide](port/android/README.md#importing-mcc-packages).

Workshop packages are stored on your PC under `steamapps/workshop/content/976730/<workshop ID>`. Keep their maps, package resources, JSON metadata and artwork together.

### Browser

Import your Xbox data first, then use **Custom maps** to import CE files or an MCC package folder. See the [browser import guide](port/web/README.md#custom-edition-and-mcc-imports) for supported layouts and storage limits.

### Local installation

Copy the complete downloaded Workshop folder from `steamapps/workshop/content/976730/<workshop ID>` into `mcc_maps`. Keep its contents unchanged: OpenCE reads the nested maps, metadata and previews, showing the authored mod and level names instead of the numeric folder name. Steam Discovery is not required for local packages.

The manual method still works: create `mcc_maps/MyCampaign` and place `.map` files directly inside it, with any supplied `bitmaps.map` and `sounds.map`. Metadata and previews are optional; without them, the menu uses folder/map names and its placeholder picture. Do not mix resources from different packages.

If Steam Discovery is unavailable or disabled, required base resources can be copied from your MCC installation into these locations:

| MCC installation file | OpenCE destination |
| --- | --- |
| `halo1/maps/bitmaps.map` | `mcc_maps/_shared/singleplayer/bitmaps.map` |
| `halo1/maps/custom_edition/bitmaps.map` | `mcc_maps/_shared/multiplayer/bitmaps.map` |
| `halo1/maps/custom_edition/sounds.map` | `mcc_maps/_shared/multiplayer/sounds.map` |

These are MCC's resources, including its own `custom_edition` directory. Self-contained packages do not need shared resources. See the [package layout guide](docs/mcc_maps.md#installation-and-menus) for manual layouts and supported metadata.

### Selecting a map

Choose **MCC Singleplayer** or **MCC Multiplayer** in the Level Select menu, open the package and select a level on the default PC menu. This is unfortunately not possible on the original Xbox menu.

Campaign Missions is on by default and uses the package's metadata for mission order and progression. Supported titles and previews appear automatically.

## Custom Edition maps

Copy your Custom Edition maps into `custom_maps`, together with `bitmaps.map`, `sounds.map` and `loc.map` from either your Custom Edition or MCC (halo1/maps/custom_edition) installation. Select them under **Custom Singleplayer** or **Custom Multiplayer**.

The Gearbox multiplayer maps, such as Ice Fields and Death Island, can also be copied from your Custom Edition installation. They are not bundled with OpenCE. Maps that require OpenSauce are unsupported.

See the [Custom Edition guide](docs/custom_edition_caches.md) for format support and limitations.

## Playing online

- **Supports up to 128 players** on up to 128 machines and up to 4 players on each device in split screen.

- **Every platform plays together:** Windows, Linux, Android and the browser all support cross-play! On a local network, the native builds can play LAN. Browser players can play each other in rooms over WebRTC ([port/web/README.md](port/web/README.md)).

- **Peer-to-peer internet hosting:** join through the server browser or an invite link. A host lists a game as public in the server browser, or keeps it private for players with the invite link. With the Discord integration, the host can also send the invite through Discord.

- **Online co-op campaign:** with settings for friendly fire, player collisions and the number of enemies as a multiplier based on per player or static. 

- **New gametypes:** SWAT, Infection, Gun Game and Hardcore (Slayer, CTF, Oddball and King), in Select Gametype's OPENCE bank; Edit Gametypes' OPENCE OPTIONS gives any gametype their rules ([port/linux/README.md](port/linux/README.md), "OpenCE gametypes").

- **Voice & text chat:** push to talk (V) or an open microphone (can be changed in the menu's audio settings). Press T for text chat.

- **Map sharing:** a player who does not have the game's Custom Edition map downloads it from the other players.

- **Moderation:** the host can kick and ban players from the scoreboard menu or the `kick` and `ban` console commands. Players can vote to kick. 

- **Scrollable Scoreboard:** the mouse wheel or PageUp / PageDown scrolls through list of players in large multiplayer lobbies. 

- **A new netcode:** each machine moves its own player at once, and the host makes the decision for the game. Refer to [port/linux/NETCODE.md](port/linux/NETCODE.md).

- **Official dedicated server hosting:** [Zenith Hosting](https://zenith.hosting/host/opence) is the official host for OpenCE Fleet. Get your own dedicated servers in one click, managed from one dashboard.

[![Deploy with Zenith](https://cdn.zenith.hosting/buttons/deploy-with-zenith.svg)](https://zenith.hosting/host/opence)

### Hosting and sharing

The host's existing **Map Sharing** setting covers both Custom Edition maps and MCC packages. It is enabled by default. There is no separate **Share MCC Packages** option or manual package approval list to configure.

- **Custom Edition:** missing maps and required CE resource files can download from the game's players.

- **MCC:** Android players signed in with Steam can download Workshop packages directly from Steam. Otherwise, the joining player is offered a download from the host. Workshop packages can also offer a link to their Steam page, with a browser fallback on desktop.

- **MCC base resources stay local:** packages may depend on them, but those shared base files are not supplied by the host. Each player needs matching local resources, discovered from MCC on desktop, downloaded from Steam or imported on Android, or imported in the browser.

Downloaded MCC packages are validated before use. **Download Maps** controls whether a joining player accepts map downloads; transfers from the host ask for confirmation. Steam installs can update an existing Workshop package.

### Dedicated servers

Run `halo --server` (`halo.exe --server` on Windows). Dedicated servers support Xbox, Custom Edition and MCC maps, including MCC campaign co-op. Use `sv_maps` to list available maps and their paths.

See the [dedicated server guide](docs/dedicated_server.md) for setup, rotations, administration and deployment. OpenCE also documents [Zenith Hosting](https://zenith.hosting/host/opence) for managed dedicated servers.

## Customising the game

Settings include display and frame-rate options, FOV, smooth motion, controller bindings, touch controls, menu styles and optional visual effects. The [settings reference](port/linux/README.md) lists their defaults and platform availability.

**Display**

| Option | What it does | Default |
| --- | --- | --- |
| DISPLAY MODE, RESOLUTION, WINDOW SIZE | Fullscreen, borderless or windowed, at any resolution (F11 switches) | Borderless, at the display's resolution |
| RESOLUTION SCALING | Draw at the window's resolution, or at the Xbox's 640x480 and scale it up | Native resolution |
| V-SYNC, FRAME RATE LIMIT | Wait for the display, or run free up to a frame cap; works with G-Sync and FreeSync | V-sync on |
| SMOOTH MOTION | A frame for every refresh of the display (60, 120, 240 Hz and more), blended between the game's 30 ticks a second | On |
| INSTANT AIM | In first person, the view turns the frame the mouse moves, not up to two ticks later | On |
| MAIN MENU | Custom Edition's menus, or the original Xbox menus (no server browser, internet play or these settings there; Y or Tab on the Xbox main menu switches back) | PC |
| FOV, VIEWMODEL FOV | Field of view of the view and of the weapon and hands, from 80 to 150 degrees | Stock |

**Image quality**

| Option | What it does | Default |
| --- | --- | --- |
| ANTI-ALIASING | FXAA, SMAA, MSAA or SSAA | Off, as on the Xbox |
| TEXTURE FILTERING | Anisotropic filtering, from 2 to 16 - provides sharper floors, walls and terrain at an angle | Off, as on the Xbox |
| PER-PIXEL LIGHTING | Lights models for each pixel, without the facets of the Xbox's per-vertex lighting | Off |
| MODEL DETAIL | Keep more model detail at a distance at high resolutions, or always the most detailed | Stock |
| HDR, HDR DISPLAY | Keeps explosions, plasma and the sun's glare past white and tone maps them; on an HDR monitor, shows them brighter than white | Off |
| HIGH-RES HUD, HIGH-RES TEXT | The HUD from hand-drawn redraws at 8x the size, and text in the Overpass font, sharp at any resolution | On |

**Dynamic lighting and dynamic shadows**
| DYNAMIC LIGHTING | Choose which projectiles, muzzle flashes, shields and vehicles light nearby surfaces under Video Setup → Graphics → Dynamic Lighting | Off |
| SHADOW MODE | Under Graphics → Shadows on desktop, choose Hard for crisp edges or Soft for filtered edges. Enabled lights can cast shadows across objects and level geometry. The mode takes effect on the next map load | Classic |
| SHADOW RESOLUTION | Classic object shadows scale up to 1024 pixels. Hard and Soft offer 128, 256, 512, 1024, or 2048 per side | 128 |
| SUN SHADOWS, DISTANT SUN SHADOWS | Cast shadows in the direction of the map’s sun. Distant Sun Shadows extends their reach, including when zoomed in | Off |

**Extras**

| Option | What it does | Default |
| --- | --- | --- |
| LEGS | See your own legs when you look down in first person | Off |
| ARM SHIELDS | The energy shield's flare on your first-person arms too | Off |
| SHIELD GLOW, GLOW INTENSITY | Energy shields light up what is around them as they flare | Off |
| SHIELD COLOR | Your own shield in a multiplayer armor color, as your machine draws it | Default |
| OVERSHIELD | The overshield's own color, rising up the body as it charges | Off |
| PASSENGER THIRD PERSON | Third-person view for Warthog and Scorpion passengers (Campaign-only) | Off |

## Mods

Loose-tag mods go in `mods` and can be enabled or reordered from the menu. They apply to Xbox and Custom Edition maps; MCC packages use their own authored resources. 

Each mod is a folder of Halo PC tag files, as the Halo Editing Kit and Invader make them, with a `mod.toml` describing it. Every mod in the folder is on by default. 

Mods in the main menu turns them on and off and sets their order. Think of it like a resource pack list, the mod at the top plays over the ones below it. The game also refuses mods that say they cannot be played together.

See the [mod guide](docs/mods.md).

## Building and contributing

Install Python, Ninja and the tools listed in your platform's guide, then run:

```sh
python configure.py --release
ninja windows
```

Use `ninja linux`, `ninja android_apk` or `ninja web` for the other platforms. Add `--portable` when configuring native builds intended for other computers. The Xbox SDK is not required.

Start with the [code reader's guide](docs/reading/README.md), [repository requirements](AGENTS.md) and [coding standards](CODINGSTANDARDS.md). Platform guides cover build options; the repository requirements list the regression checks.

Release downloads include `SHA256SUMS` for verification. Where signing is configured, verify `SHA256SUMS.sig` with `tools/release_sign.sh verify SHA256SUMS` using OpenSSL 3 and the [release key](deploy/release-key.pub).

### Publishing a release

Title the pull request into `main` with the version, for example `OpenCE 1.0.9` or `OpenCE 1.0.9a`.
An optional `release` or `hotfix` after the version stays out of the release title.
Versions increase in order from `1.0.9` to `1.0.9a`, `1.0.9b`, then `1.0.10`.

Write the changelog in the PR description. To keep instructions for reviewers out of the
release notes, put them above a `# Changelog` or `# OpenCE 1.0.9 Changelog` heading.
Everything below that heading is published. Without one, the whole description is published.

After the merge, the Build workflow reads the PR once and publishes when all four platforms pass.
The `build-<number>` tag keeps older installations and dedicated servers updating.
If a push to `main` has no matching release PR, publication stops. For an emergency release,
run Build on `main` with both the version and changelog inputs.

## Credits

The decompilation is of the Xbox build 2342 (`cachebeta.exe`, SHA-256
`4cc87b45f721270392a96f1674ed2b5cd4a7bb4355faeab4531d1cf1884d9520`).
OpenCE starts from the decompilation of
[bnunu/halo-1](https://github.com/bnunu/halo-1), which is a fork of
[punpckhdq/halo](https://github.com/punpckhdq/halo). The artists of the
high-res redraws are in [AUTHORS.md](AUTHORS.md). The maintainers of OpenCE are Jonas Volman (@bnunu), MrBruh (@cybersecurity), Chester (@chestahh) and Guven (@GuvenHuso). Everyone else who has contributed is on the
[contributors page](https://github.com/OpenCommunityEdition/OpenCE/graphs/contributors).

The high-res HUD (the HIGH-RES HUD setting) is built on the HUD work of
Aerocatia and Jessie in
[Halo PC Restored](https://github.com/Aerocatia/halopc-restored); many
thanks to both of them for it.

## Licence

OpenCE is free software: you can give it to others and change it under the
terms of the GNU Affero General Public License as published by the Free
Software Foundation, version 3 of the License or (at your option) any later
version (`AGPL-3.0-or-later`). It comes with no warranty. The full text is in
[LICENSE](LICENSE).

- **From the change.** The AGPL applies from the commit that made the change,
  and to each release built from that commit or a later one. Earlier
  releases, and the source at every earlier commit, were released under
  [CC0 1.0](LICENSES/CC0-1.0.txt) and stay that way.

- **What OpenCE builds on.** The decompilation of
  [punpckhdq/halo](https://github.com/punpckhdq/halo) is under the AGPL 3.0
  from 17 October 2026, and under CC0 1.0 before that date.
  [bnunu/halo-1](https://github.com/bnunu/halo-1) is under CC0 1.0.

- **Contributions** are under `AGPL-3.0-or-later`. A change taken from a
  project under GPL 3.0 keeps that licence and its notices; the GPL 3.0 and
  the AGPL 3.0 let the two be combined (section 13 of each).

- **Hosts and servers.** If you change the game and let other persons play
  with your version over a network (for example, as the host of an internet
  game, or on a web site), the AGPL asks you to offer them the source of
  your version (section 13). The game as released has its source here, and
  each release's source is its tag (`build-<n>`).

- **Third-party code, fonts and art** keep their own licences, which are
  next to them (`port/third_party`, `port/assets/fonts`,
  `port/assets/icons`, `port/assets/text_filter`). The release downloads and
  the web site's `licenses.txt` carry their notices.

- **The talking timer's voice** is recorded by Rose on Toast
  (https://www.instagram.com/NyxFinSharkCat/), under CC BY 4.0
  (`port/assets/sound/talking_timer`).

- **Halo is not covered.** The licence covers the work of OpenCE's authors.
  It gives no rights in Halo, its maps or anything else that Microsoft owns.


## Disclaimer
OpenCE (Open Community Edition) is an unofficial fan project. It is not endorsed by or affiliated with Microsoft, Xbox Game Studios, Halo Studios, Activision or Bungie. Halo and Halo: Combat Evolved are trademarks of Microsoft Corporation; Halo © Microsoft Corporation.
No game data is included. You must provide your own copy of the game.
