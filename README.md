# Fallout 4 Engine Inspector

An in-game window for Fallout 4 that answers six questions:

- **Do my INI tweaks do anything?** Every line of your INI files is checked against the game's own code and against the
  value the running game is using.
- **What does this setting do?** Browse all the game's settings, see their live values, and try a number without
  restarting.
- **What is the game doing?** Search the game's 269,826 functions, see what each one uses and what uses it, and count how
  often it runs while you play.
- **Does a setting make it faster?** A speed test switches a setting between two values while you stand still, and says which
  is faster and by how much, or that there is no real difference.
- **Why does it stutter?** Press F8 and play. The recorder times 41 engine functions and shows what grew when a frame
  took too long: new cells, scripts, NPCs, the Pip-Boy, saving, the graphics card and more.
- **Which mod changed what?** Lists the game functions that other mods' DLLs have replaced or patched.

![The INI checker, with sample files](docs/ini_checker.png)

![The function explorer](docs/functions.png)

![The settings browser](docs/settings.png)

![The performance page, with made-up numbers](docs/performance.png)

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

The keys and the text size are in `Data\F4SE\Plugins\EngineInspector.ini`.

### Testing it

Everything is on the **Test** tab:

1. **Run the checks** takes about 10 seconds and tests the plugin inside your game.
2. Save your game, close the window, press **F8** and play. Press F8 again to stop. The list on the Test tab ticks off what
   you did.
3. On the **Performance** tab, press **Speed test: god rays on or off**, close the window and stand still for 80 seconds. The
   button is only there when god rays are on.
4. Answer the questions and write down anything odd. Answers are kept when you quit.
5. **Save the test report** puts it all in one file, `Documents\My Games\Fallout4\F4SE\EngineInspector_test_report.txt`: the
   checks, your answers, PC details, loaded mods, all settings, and the recordings and crash logs of the last three days.

**If the game crashes,** start it again and save the report. It then includes the log of the session that crashed, and the
crash log if you use a crash logger such as Buffout 4.

If it went down during a recording, the next recording times fewer functions, and after a second time only the frames. So
you get a result either way. **Time everything again** on the Performance tab undoes that. Recordings are saved every 30
seconds and when you quit. The report from an earlier session is kept under a name with `before` and the date.

Your Windows user name is left out where it's part of a folder name. Look the file over before you post it in public.

### If something goes wrong

Look at `Documents\My Games\Fallout4\F4SE\EngineInspector.log`. A good start ends with "Ready". If the file isn't there,
look for EngineInspector in `f4se.log` in the same folder. To remove the mod, delete `EngineInspector.dll`; it stores
nothing in your saves.

## What the INI checker looks for

| Result | Meaning |
|---|---|
| Never used | The game loads the setting, but no code was found that uses it. `bUseThreadedParticleSystem` and `iNumHWThreads` are two. |
| Not what it seems | It's used, but not for what people think. `iPreloadSizeLimit` only matters for videos. |
| Wrong file | Each setting is loaded either from `Fallout4Custom.ini` or from `Fallout4Prefs.ini`, never both. |
| Wrong section | The setting exists under another `[Section]`. |
| Overridden, duplicate line, repeated section | Another line wins. |
| Bad value | For example `bSomething=true`: the game only reads numbers, so that means 0. |
| Changed in game | The files say one thing and the running game uses another. |

Your INI files are never changed. **Make cleaned copies** writes copies with the dead lines switched off to
`Documents\My Games\Fallout4\F4SE\EngineInspector_cleaned`. Lines that a mod might read itself stay on.

### Without starting the game

`inicheck.exe` (the **inicheck** download on the same page) does the same check from a command prompt. It can't show live
values, and it doesn't know about 270 of the 2,330 settings by name. With `--data` it includes the INI files of active
mods, in the order of `Plugins.txt`.

    inicheck
    inicheck "D:\Profiles\Main" --data "D:\Fallout 4\Data" --out report.txt
    inicheck --clean "D:\Cleaned INIs"

## Finding out what makes the game faster

**Settings the game reads while playing:** pick one on the **Settings** tab, type another value, press **Speed test**, close
the window and stand still for about 80 seconds. The game switches between both values 16 times. Neighbouring stretches are
compared with each other, so slow changes such as the time of day cancel out. In simulated tests without any effect, about 4
in 100 still claimed one, so repeat a test that matters. The test also counts whether the game looked at the setting at all.
**God rays on or off**, on the **Performance** tab, is a good first one.

**Settings the game reads when it starts:** record a walk, change the INI file, restart, and record the same walk again. The
**Performance** tab lists your recordings with the settings that changed in between.

A speed test turns V-Sync off while it runs, because the frame rate couldn't rise otherwise. A frame limiter in your graphics
driver or another program still holds it back; the result then says how much less work the game had.

### Is V-Sync slowing you down?

With V-Sync on, which is normal, the game divides your screen's refresh rate by 60 and **rounds up**. It then shows a new
picture only after that many refreshes:

| Screen | One picture every | Frame rate at best |
|---|---|---|
| 60 Hz | refresh | 60 fps |
| 75 Hz | 2nd refresh | 37.5 fps |
| 100 Hz | 2nd refresh | 50 fps |
| 120 Hz | 2nd refresh | 60 fps |
| 144 Hz | 3rd refresh | 48 fps |
| 165 Hz | 3rd refresh | 55 fps |
| 240 Hz | 4th refresh | 60 fps |

The mod tells you when this holds your game below 60, and **Try without V-Sync** on the **Performance** tab shows the
difference right away. To fix it, set the screen to 120 Hz (or 60), or put `iPresentInterval=0` under `[Display]` in
`Fallout4Prefs.ini` and limit the frame rate to 60 in your graphics driver. Keep a limit: the game counts every frame as at
least 8 milliseconds, so above 125 fps it runs too fast.

### What some popular tweaks really do

- `iFPSClamp` isn't a frame limit. It makes the game count every frame as the same length, so the game runs in slow motion or
  too fast whenever your frame rate differs from the number.
- `fPostLoadUpdateTimeMS=2000` makes loading longer. The game keeps running scripts until that time is over, even when they
  have nothing left to do.
- `iNumHWThreads`, `bUseThreadedParticleSystem`, `bUseMultiThreadedTrees` and similar lines do nothing: no code looks at them.
- `iPreloadSizeLimit` only affects the video player.
- `fDirShadowDistance` and `iShadowMapResolution` are only read while the game starts, so changing them later shows nothing.

All of this comes from reading the code in f4_decomp.

## Limits

- "Never used" means that no code in the decompilation refers to the setting. One that is only reached indirectly could
  be missed.
- About two thirds of the functions have no name yet and show up as `sub_<offset>`.
- A function's "used by" list only has direct references. If the function is in a class's function table, that is shown
  as well. Class tables are found through the type information in the exe.
- A setting you change while playing may do nothing until the game reads it again, and many are read only at the start.
- A speed test is about one place and one moment. Changing some settings while playing may upset the game, so use a save you
  can lose. Each setting gets its old value back afterwards.
- Counting calls changes the game's code while it runs. Save first, and count a few functions at a time.

- Recording costs a little speed itself. It times the start and end of functions, so it can say which part of the engine
  took long, not always why. A frame counts as a stutter when it takes at least twice as long as the ones before it, and
  10 ms longer.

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
