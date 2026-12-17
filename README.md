# Resistance: Fall of Man — native PC port/recomp (99% finished)

A static recompilation of the PS3 game *Resistance: Fall of Man* into a native Windows program. No emulation: the game's PowerPC and SPU code is translated to C/C++ and compiled for your PC, with a Direct3D 12 renderer, keyboard and mouse controls, and higher resolutions.

> ⚠️ **Not Perfect.** I myself have only tested it **on my pc** (Ryzen 5 3600, Radeon RX 6700 XT, 32 GB RAM, Windows 11). People have beaten the whole game on it, but there's still bugs here and there. Some crashes may happen but should be few and far between, most would-be crashes should be saved and turned into a couple second hitch that recovers.

> **This repository contains no game files and no game code.** You need your own copy of the game. The setup builds everything game-specific on your PC from that copy.

## What you need

- A PC running Windows 10 or 11 (64-bit).
- A CPU with AVX2: so basically Intel 4th gen or newer, or any AMD Ryzen. Older CPUs without AVX2 won't run it. If your CPU is from the last 10-15 years it'll work.
- A DirectX 12 GPU. Only been tested on my AMD GPU so far; I don't see why NVIDIA or Intel GPUs wouldn't work, but nobody has confirmed it yet.
- Your own dump of **Resistance: Fall of Man, US disc (BCUS98107), version 1.00**. This is the folder that contains `PS3_GAME`, the same kind of folder RPCS3 uses. A decrypted `.iso` works too. Other regions and patched versions are not supported yet.
- About 10 GB of free disk space for the build tools and the build. Your game folder gets used right where it is, so it doesn't need to be copied anywhere (an `.iso` gets unpacked once though, so that's another 16 GB).
- An internet connection for the setup.

## Install

1. Go to [**Releases**](https://github.com/Psyykosis/Resistance-Fall-of-Man-Recomp/releases/latest) (it's on the right side of this page) and download the **`ResistancePort-...zip`** under Assets. Not the "Source code" ones, those are just GitHub's automatic copies. Unzip it somewhere with no spaces in the path, like `C:\Games`, and you'll get a `ResistancePort` folder.
2. Double-click **`Setup.bat`**. A setup window opens:
   - it'll try to find your game on its own (if RPCS3 already has it, or it's sitting next to the port folder). If it doesn't, click **Pick game folder** and pick your dump (the folder with `PS3_GAME` in it), or **Pick .iso file**;
   - press **Start setup**. It installs the free build tools if you don't have them (Visual Studio 2022 Build Tools, LLVM, CMake, Ninja and Python, through `winget`, so Windows might ask for permission a couple times), decrypts the game's two program files with the keys from RPCS3's public source code, generates the game code from your copy and builds it;
   - there's a progress bar for the build and a time estimate based on your CPU. The first time is usually 20-60 minutes plus the tool installs. If something goes wrong it tells you what, and **Show details** has the full log;
   - when it's done press **Play**.

3. After that just use **`Launcher.exe`**. It has the settings (display mode, resolution, frame rate, anti-aliasing, FOV, audio, mouse sensitivity) and the key bindings. Most of it can be changed in game too, see below.

**Updating:** the launcher checks GitHub when you open it, and when there's a new version an **Update** button shows up above Play. Click it and Setup downloads the update, keeps your settings, key bindings, saves and game, and rebuilds whatever changed, which is way quicker than the first build. Then just hit Play. (This starts with v0.96, so if you're on v0.95 you have to grab v0.96 by hand once: download its zip, unzip it over your old `ResistancePort` folder and run `Setup.bat`.)

**First launch:** the game shows its own one-time "initial setup" screens. The first time you load into a level for example York, the world will render black for maybe 20 seconds or so while the graphics shaders are loading; after that first time, levels should load normally.

## In-game menu

Press **F1** in game (or Back + Start on a controller) to open the port's own menu, styled after the PS3's XMB. It has pretty much everything the launcher has: display, graphics, audio, controls and key bindings, and most of it changes right away without restarting. The couple of settings that do need a restart (render resolution and texture filtering), it'll ask if you want to restart and apply them when you close the menu, and it restarts the game for you. Opening it pauses the game when it can. F1 can be rebound like any other key.

The Audio tab has separate volume for the main menu and in-game, because the main menu is way louder than the levels for some reason, plus a master volume and a mute when you Alt+Tab.

Skulls and Photo Mode tabs are in there too, those are coming soon.

## Controls

This does have keyboard and mouse support. It should be hotswappable but I haven't tested it with controller myself as I don't use controller. Button prompts should show keys for keyboard and should switch back for controller, and certain things I didn't like like how the melee and interact button were the same button on PS3 have been separated into separate keys. You can configure keyboard and mouse controls in the launcher or the in-game menu. Zoom can be hold or toggle (hold is the default), and the zoom amount scales with your FOV so it doesn't zoom in a mile at high FOV.

## Status

This is a work in progress, tested mostly on a single PC. The campaign has been played start to finish:

- It is mostly CPU bound, uses very little GPU. Even with how CPU bound it is, it likely won't skyrocket your usage the way that emulating would. Your temp may go up but still far less than emulating does and all while giving better performance.
- Performance is currently still limited by the game's SPU job system and varies by area; so having a decent CPU helps most.
- There are occasional rare freezes and other bugs. The port watches for some of them and gets the game going again on its own, worst case you'd notice a few second hitch.

If you hit a problem, let me know how to reproduce it and what it was, and if you can, send the `logs\run.log` from that session too (it's in the logs folder), that helps a ton, and I'll see if I can fix it.

## How it works

- `ps3recomp/` is a modified copy of [ps3recomp](https://github.com/sp00nznet/ps3recomp) by sp00nznet (MIT licence). It holds the runtime, the PS3 system libraries (graphics, audio, input, file system, SPU scheduling) and the lifters that translate PowerPC and SPU code into C/C++.
- `project/` is the game-specific part of the port: its hooks, mouse look, the launcher and the debug tools.
- `tools/rfom_regen.py` runs the lifters on your decrypted `EBOOT.elf` and `game.elf`, then re-applies this port's own edits to the generated code (`tools/hooks/`).

## Known Bugs

- General performance drops. That's mostly the game's SPU jobs (the stuff the PS3's SPUs used to handle), right now they kinda run one after another and the main thread just sits there waiting on them. It is basically the known limitation, I haven't found a way around that yet.
- Sometimes you may randomly fall through the floor, it happened about 4 times across 3 days of testing so it's very rare and unknown what causes it yet, but a crutch has been added so that when it does happen it will hopefully put you back in place before you fall to your death, but I haven't been able to reproduce it to test the fix.
- Shadows may flicker on and off at some times, but again it's rare and I am not sure what triggers it or how to reproduce it so I just have to play until it happens.
- In intensive areas, sound may or may not become slightly staticky when FPS/performance drops (most noticeable right when coming out of the crater in York at the very beginning). Another SPU job issue, the sound mixing is one of those jobs so it gets bogged down right along with everything else.
- FSR causing ghosting with some things like the sky at some rare moments.
- Custcenes jittering slightly.

## Some Plans

- Halo style skulls, as toggleable modifiers in the in-game menu. Thunderstorm first.
- Photo mode.

- (ADDED) Revamping how the game runs in terms of windows, so that it doesn't open the CMD log window and doesn't reopen when loading into missions. The CMD is just for debugging and the reopen happens because on the PS3 disc the game is separated into two different programs, the main menu is one program and the level is another program, and on the PS3 when you load into a level from the main menu it opens that next program, the window is just the separate program. I plan on making them both load in one window and removing the CMD log.
- Adding DLSS 5 into the launcher as an optional graphics setting. It may be possible to do yourself with Reshade, but Reshade itself is untested (will be tested eventually) and it may not be able to read the depth buffer properly, so feel free to try Reshade yourself and let me know how it turns out. It should be directed to build_game\ResistanceFoMGame.exe. DLSS 5 would be much more straightforward done through the launcher because it would work through the same pipeline as FSR 3.1, just swapping it out. I cannot test it myself because I do not have an Nvidia GPU at the moment.

## Credits and licences

- ps3recomp, by Ned Heller / sp00nznet: MIT.
- AMD FidelityFX SDK (FSR 3.1), the DLLs in `tools/ffx_bin/`: MIT, © Advanced Micro Devices.
- FFmpeg 7.1.1 (gyan.dev build), downloaded during setup for the game's videos: GPL/LGPL, not part of this repository.
- RPCS3 (`key_vault.cpp`), downloaded during setup and used only to decrypt your own copy.
- The port's own code: MIT, see `LICENSE`.
- Shoutout to [miroslavdanutalexandru-alt](https://github.com/miroslavdanutalexandru-alt), whose [fork](https://github.com/miroslavdanutalexandru-alt/Resistance-Fall-of-Man-Recomp) had an in-game overlay for changing settings first. That's what made me realize this needed one too, and it inspired the in-game menu.

*Resistance: Fall of Man* is © Sony Interactive Entertainment, developed by Insomniac Games. This is an unofficial fan project, not affiliated with or endorsed by Sony or Insomniac. Please own the game you play.

## Questions

Instagram: @psyykosis

Snapchat: @travisstodd2021

## I'd Like To Mention

I haven't been the most active lately on these recomp projects mainly because of price for the subscription to Claude, but I love seeing what the community has done with what I randomly decided to try and throw on Github one day. This project coincided within a month of the 20th anniversary of the game's release, which I only just now realized, and we've made more of a "remaster" at heart than Sony has. I have been considering getting back into these projects. I've added my Instagram and Snapchat to this repository so anyone can get into contact with me if needed. The reddit post I first posted this link at is my friend's profile, I had him post it for me as I don't have reddit anymore. I am excited to see what people do with Resistance 2 and 3!
