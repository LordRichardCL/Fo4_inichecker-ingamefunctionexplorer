# Fallout 4 Engine Inspector

An in-game window for Fallout 4 that answers three questions:

- **Do my INI tweaks do anything?** Every line of your INI files is checked against the game's own code and against the
  value the running game is using.
- **What is the game doing?** Search the game's 269,826 functions, see what each one uses and what uses it, and count how
  often it runs while you play.
- **Which mod changed what?** Lists the game functions that other mods' DLLs have replaced or patched.

![The INI checker, with sample files](docs/ini_checker.png)

![The function explorer](docs/functions.png)

> **Status: untested in the game.** On Windows the finished plugin runs start to finish in a stand-in that copies how
> F4SE 0.6.23 and Fallout 4 1.10.163 start up. Nobody has run it in the real game yet, so back up your saves.

## Requirements

- Fallout 4 **1.10.163** (the version before the 2024 "next-gen" update). On other versions the plugin doesn't load.
- [F4SE](https://f4se.silverlock.org/) 0.6.23

## Install

1. Open the [latest build](../../actions/workflows/build.yml?query=branch%3Amain+is%3Asuccess) and download
   **EngineInspector-mod** at the bottom of its page. You need to be signed in to GitHub.
2. Install the zip with your mod manager, or copy its `F4SE` folder into the game's `Data` folder.
3. Start the game through F4SE and press **F7**.

The key and the text size are in `Data\F4SE\Plugins\EngineInspector.ini`.

### If something goes wrong

Look at `Documents\My Games\Fallout4\F4SE\EngineInspector.log`. A good start ends with "Ready". If the file isn't there,
look for EngineInspector in `f4se.log` in the same folder. To remove the mod, delete `EngineInspector.dll`; it stores
nothing in your saves.

## What the INI checker looks for

| Result | Meaning |
|---|---|
| Never used | The game loads the setting, but no code was found that looks at it. `bUseThreadedParticleSystem` is one. |
| Not what it seems | It's read, but doesn't do what people think. `iNumHWThreads` is raised to at least 4 and then forgotten. |
| Wrong file | Each setting is loaded either from `Fallout4Custom.ini` or from `Fallout4Prefs.ini`, never both. |
| Wrong section | The setting exists under another `[Section]`. |
| Overridden, duplicate line, repeated section | Another line wins. |
| Bad value | For example `bSomething=true`: the game only reads numbers, so that means 0. |
| Changed in game | The files say one thing and the running game uses another. |

Your INI files are never changed.

### Without starting the game

`inicheck.exe` (the **inicheck** download on the same page) does the same check from a command prompt. It can't show live
values, and it doesn't know about 270 of the 2,330 settings by name. With `--data` it includes the INI files of active
mods, in the order of `Plugins.txt`.

    inicheck
    inicheck "D:\Profiles\Main" --data "D:\Fallout 4\Data" --out report.txt

## Limits

- "Never used" means that no code in the decompilation refers to the setting. One that is only reached indirectly could
  be missed.
- About two thirds of the functions have no name yet and show up as `sub_<offset>`.
- The function list only knows direct references. Calls through a class's function table are missing.
- Counting calls changes the game's code while it runs. Save first, and count a few functions at a time.

## Build

Windows, with Visual Studio 2022 and CMake:

    cmake -S . -B build
    cmake --build build --config Release

`tools/build_database.py` makes the two files in `data/` from a clone of
[f4_decomp](https://github.com/momusdigital/f4_decomp).

## Credits

Names, addresses and references come from the community's Fallout 4 decompilation, coordinated on
[f4decomp.com](https://f4decomp.com) and dedicated to the public domain (CC0) by its contributors. This repository
contains no game code or assets, and isn't affiliated with Bethesda. It uses Dear ImGui and MinHook; see
[THIRD_PARTY.md](THIRD_PARTY.md).
