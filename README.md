# Contextual Sprint Sneak

### What does it do?

**Contextual Sprint Sneak** makes the Sneak button behave smartly depending on how your character is moving:

- **Standing still / walking** → Press Sneak → you **enter sneak**, just like vanilla.  
- **Running (stick pushed all the way)** → Press Sneak → you **start sprinting instead of sneaking**.

In practice, the same button is used to “crouch when idle/walking” and to “burst into a sprint when already running”.  
Holding the sprint button before you start moving also works: you start sprinting as soon as you move, and again every time you start moving while it is still held.  
It doesn’t change animations, perks, or stamina cost — it only rewrites the input event *before* the game processes it.

Internally, the mod:

- Listens to raw input events.
- Detects when the logical event is **Sneak**.
- Checks the player’s movement state (idle, walking, running, already sprinting).
- If the player is running, converts the Sneak event into a **Sprint** event.
- Otherwise, leaves the event as vanilla Sneak.

No scripts, no menus, no weird dependencies — just clean input logic.

### Sprint in any direction with True Directional Movement

[True Directional Movement](https://www.nexusmods.com/skyrimspecialedition/mods/51614) (TDM) has a vanilla style, in which your character keeps facing the camera with the weapon drawn. In that style the game only accepts a sprint going forward.  
With this mod, holding sprint also works sideways and backwards: your character turns to where you point and sprints there, and you can change direction while sprinting.

- **TDM is optional.** Without it, or in its directional mode, nothing changes.
- **To turn it off**, set `bSprintAnyDirection = false` in `Data/SKSE/Plugins/SprintSneakContextual_Settings.ini` and load a save. Without the file, it is on.
- **It does not act** while blocking, sneaking, aiming, casting, dodging, swimming, mounted, in first person, with a locked target, with auto-move or with the weapon sheathed.
- **Attacks** started in such a sprint are meant to go in its direction. This needs the behavior patch that comes with TDM; without it, the attack turns to the crosshair.
- **After you stop**, your character may keep looking where they were running until the next step. That is how TDM works.
- **Known limit**: mods that ask TDM for the movement direction, such as some dodge mods, may read "forward" during such a sprint.
- **Tested** with a gamepad, on Skyrim AE 1.7.104 and TDM 2.3.1. The keyboard was not tested. It is off in VR and on game versions newer than 1.7.104.

# CommonLibSSE NG

Because this uses [CommonLibSSE NG](https://github.com/CharmedBaryon/CommonLibSSE-NG), it supports Skyrim SE, AE, GOG, and VR.

[CommonLibSSE NG](https://github.com/CharmedBaryon/CommonLibSSE-NG) is a fork of the popular [powerof3 fork](https://github.com/powerof3/CommonLibSSE) of the _original_ `CommonLibSSE` library created by [Ryan McKenzie](https://github.com/Ryan-rsm-McKenzie) in [2018](https://github.com/Ryan-rsm-McKenzie/CommonLibSSE/commit/224773c424bdb8e36c761810cdff0fcfefda5f4a).

# Requirements

- [Visual Studio 2022](https://visualstudio.microsoft.com/) (_the free Community edition_)
- [`vcpkg`](https://github.com/microsoft/vcpkg)
  - 1. Clone the repository using git OR [download it as a .zip](https://github.com/microsoft/vcpkg/archive/refs/heads/master.zip)
  - 2. Go into the `vcpkg` folder and double-click on `bootstrap-vcpkg.bat`
  - 3. Edit your system or user Environment Variables and add a new one:
    - Name: `VCPKG_ROOT`  
      Value: `C:\path\to\wherever\your\vcpkg\folder\is`

<img src="https://raw.githubusercontent.com/SkyrimDev/Images/main/images/screenshots/Setting%20Environment%20Variables/VCPKG_ROOT.png" height="150">

## Opening the project

Once you have Visual Studio 2022 installed, you can open this folder in basically any C++ editor, e.g. [VS Code](https://code.visualstudio.com/) or [CLion](https://www.jetbrains.com/clion/) or [Visual Studio](https://visualstudio.microsoft.com/)
>
- > _for VS Code, if you are not automatically prompted to install the [C++](https://marketplace.visualstudio.com/items?itemName=ms-vscode.cpptools) and [CMake Tools](https://marketplace.visualstudio.com/items?itemName=ms-vscode.cmake-tools) extensions, please install those and then close VS Code and then open this project as a folder in VS Code_

You may need to click `OK` on a few windows, but the project should automatically run CMake!

It will _automatically_ download [CommonLibSSE NG](https://github.com/CharmedBaryon/CommonLibSSE-NG) and everything you need to get started making your new plugin!

# Project setup

By default, when this project compiles it will output a `.dll` for your SKSE plugin into the `build/` folder.

If you want to configure this project to output your plugin files
into your "`mods`" folder:  
(_for Mod Organizer 2 or Vortex_)

- Set the `SKYRIM_MODS_FOLDER` environment variable to the path of your mods folder:  
  e.g. `C:\Users\<user>\AppData\Local\ModOrganizer\Skyrim Special Edition\mods`  
  e.g. `C:\Users\<user>\AppData\Roaming\Vortex\skyrimse\mods`

<img src="https://raw.githubusercontent.com/SkyrimDev/Images/main/images/screenshots/Setting%20Environment%20Variables/SKYRIM_MODS_FOLDER.png" height="150">

## Finding Your "`mods`" Folder

In Mod Organizer 2:

> Click the `...` next to "Mods" to get the full folder path

<img src="https://raw.githubusercontent.com/SkyrimDev/Images/main/images/screenshots/MO2/MO2SettingsModsFolder.png" height="150">

In Vortex:

<img src="https://raw.githubusercontent.com/SkyrimDev/Images/main/images/screenshots/Vortex/VortexSettingsModsFolder.png" height="150">
