# Gunblade NY / L.A. Machineguns VR

An unofficial VR version of two Sega arcade shooters for Meta Quest: Gunblade NY (1995) and L.A. Machineguns (1998).
Standalone, in full 3D around you, with the controllers as the guns. It is based on the arcade emulator
[Supermodel](https://github.com/trzy/Supermodel).

**The app contains no game data.** You need your own ROM files of the games. You can play one without having the other.

## Installing

Download `gunbladeny-lamachineguns-vr.apk` from the [releases](https://github.com/phaseIV/gunbladeny-lamachineguns-vr/releases).

1. Install the app with SideQuest or `adb install gunbladeny-lamachineguns-vr.apk`. The headset must be in developer mode.
2. Start the app once (Library > Unknown Sources > Sega Machineguns VR). It shows the folder where the games have to go. Then close it.
3. Copy your ROM files into that folder:

       adb push gunblade.zip lamachin.zip /sdcard/Android/data/segamachineguns.vr/files/
4. Start the app again. With two games you choose one by pointing at it and pulling the trigger; a single game starts by itself.

Removing the app also removes the ROM files, high scores and settings in its folder.

### Which ROMs work

| File | Game |
|---|---|
| `gunblade.zip` | Gunblade NY, Revision A |
| `lamachin.zip` | L.A. Machineguns: Rage of the Machines, Japan |

Leave the files zipped, with these exact names. What must be inside the zip files is listed in
`Config/Games.xml`.

### Starting takes a moment

- **Gunblade NY** takes about 17 seconds to its first scene, every time.
- **L.A. Machineguns** does the memory test of the arcade machine at the first start, about half a minute. After that it is skipped.

## Controls

| | Right hand: player 1 | Left hand: player 2 |
|---|---|---|
| Aim | point | point |
| Fire | trigger | trigger |
| Insert a coin | B | Y |
| Start | A | X |

Click a stick or press the menu button to recenter. To change games, close the app and start it again.

You sit where the camera of the arcade game is, and can look and lean around freely. Aiming works within the original arcade screen;
the city beyond it is extra scenery.

**Warning:** these games have flashing lights and explosions, and the helicopter moves by itself. Don't play them if you are sensitive to
flashing light.

## What differs from the arcade

- See-through parts are drawn smoothly instead of as a checkerboard of dots.
- The flash over your half of the screen when you are hit in Gunblade NY is softer.
- You see more of the city than the arcade screen showed. The games were not made for that: in Gunblade NY, people disappear beside the
  original screen.
- The size of the world in Gunblade NY is an estimate.

Known: L.A. Machineguns drops below 72 pictures a second in busy scenes, and the score and sights of Gunblade NY can touch scenery that
comes very close.

## When something goes wrong

The app writes `log.txt` (this run) and `log-previous.txt` (the run before) in `Android/data/segamachineguns.vr/files/`. Add them to a
report. If the app says that there are no games, the ROM files are not in the right folder or have another name. If a game does not start,
its zip is incomplete, damaged or another version: `log.txt` names the missing files.

## Building

On a Mac, with the Android module of Unity (SDK platform 34, build-tools 36, NDK and OpenJDK). It is found by itself, else set
`ANDROID_PLAYER` to its folder.

    Quest/bench/build_quest.sh app       # the app: build/quest/gunbladeny-lamachineguns-vr.apk
    Quest/bench/build_quest.sh install   # also installs it, with the ROM files from roms/
    Quest/bench/build_quest.sh           # the test programs: build/bench/bench and build/bench/live

- `Quest/app/`: the app. `StereoScene` draws L.A. Machineguns (Model 3), `SpaceScene` Gunblade NY (Model 2), `platform.c` has OpenXR,
  input and sound
- `Quest/bench/`: tests of speed and pictures on the headset, without wearing it
- `Quest/tests/`: compares the translated PowerPC code with the interpreter
- `Src/`: Supermodel, with changes: a translator from PowerPC to ARM64 code, less waiting in the SHARC chip, and access to the 3D scene

## Credits

This build is based on [Supermodel](https://github.com/trzy/Supermodel) and AI. Compiled by phaseIV.

### What was used

- **[Supermodel](https://github.com/trzy/Supermodel)** by Bart Trzynadlowski, Nik Henson, Ian Curtis, Ville Linde, Stefano Teso, Matthew
  Daniels and the other members of the Supermodel team (GPLv3): the emulation of both machines, and the base of the two renderers.
  Its full acknowledgments are in `Docs/README.txt`.
- **[MAME](https://www.mamedev.org)** (BSD 3-Clause): Supermodel's Model 2 support is based on its code. The 3D part is by R. Belmont,
  Olivier Galibert, ElSemi, Angelo Salese and Matthew Daniels; all authors and the licence are in `Docs/README.txt`.
- **[Supermodel for libretro](https://github.com/libretro/supermodel)** (GPLv3): the translator from PowerPC to ARM64 code, repaired and
  adapted here.
- **Musashi 3.3** by Karl Stenerud (its own licence, non-commercial use): the sound board's 68000 processor.
- **YAZE-AG** by Frank D. Cringle and Andreas Gerlich: the base of Supermodel's Z80 processor.
- **[ymfm](https://github.com/aaronsgiles/ymfm)** by Aaron Giles (BSD 3-Clause), **[minimp3](https://github.com/lieff/minimp3)** by lieff
  (CC0), **[TinyXML-2](https://github.com/leethomason/tinyxml2)** by Lee Thomason (zlib licence) and **minizip** by Gilles Vollant, Even
  Rouault and Mathias Svensson (zlib licence): libraries that come with Supermodel.
- **[stb_truetype](https://github.com/nothings/stb)** by Sean Barrett (public domain), in the version of
  [Dear ImGui](https://github.com/ocornut/imgui): the letters of the selection screen.
- **[OpenXR](https://www.khronos.org/openxr/) headers and loader 1.1.49** by the Khronos Group (Apache 2.0): the connection to the
  headset. Licence in `third_party/openxr`.
- **[SDL2](https://libsdl.org)** headers (zlib licence): needed for building. Licence in `third_party/SDL2`.
- **native_app_glue** from the Android NDK (Apache 2.0): needed for building, not included here.
- **AI**: used to write the VR version (both renderers and the app), the speed-ups and the tests.

### Licence

GNU General Public License version 3, as Supermodel: see `Docs/LICENSE.txt`. This is a modified version of Supermodel at commit
`01007ef`, changed in December 2026. Third-party parts keep their own licences.

Unofficial fan project, free and non-commercial. Gunblade NY and L.A. Machineguns belong to Sega.
