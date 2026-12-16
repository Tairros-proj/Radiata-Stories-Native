# Radiata Stories Native

An unofficial, work-in-progress Windows x64 port. This is a **playable preview**, not the full game. The download contains the native application and a local installer. **No game assets or disc image are included.** You need your own clean US copy of Radiata Stories (SLUS-21262) as a standalone **CHD v5 or uncompressed ISO**.

## Install

1. Open the [latest release](https://github.com/Tairros-proj/Radiata-Stories-Native/releases/latest) and download the Windows x64 ZIP from **Assets**. The green **Code** button and GitHub’s **Source code** archives contain only this page.
2. Extract the entire ZIP to a writable folder. Open **Native**.
3. Double-click **Extract Native Assets.cmd** and select your CHD or ISO, or drag the file onto that script. Wait for the installer to finish verifying and converting the data.
4. Double-click **Launch Radiata Stories.cmd**. You no longer need the disc image to play this installation.

Use 64-bit Windows 10/11, Direct3D 11 graphics, an audio output device, the Windows Gabriola font and at least **8 GB free for CHD** or **3 GB for ISO**. The installer runs locally. It automatically unpacks a CHD into temporary storage, verifies the decoded disc and removes the temporary image after conversion. Your original file is left unchanged. No emulator, PS2 BIOS, separate Python installation or development environment is required.

Supported CHDs contain a single DVD or gapless Mode 1 track. Multi-disc containers, parent-dependent CHDs, other regions and modified game data are not supported.

## What works

The preview covers the intro and title menu, idle and opening movies, opening story scenes, the first trial battle and its aftermath, and early castle exploration. It includes native saves and Continue. Later story progression is unfinished. See **Native/README.txt** for controls, current features and limitations.

## Files and repairs

- Keep the entire **Native** folder together. The installer verifies its input and checks the generated files against the package manifest.
- Run **Extract Native Assets.cmd** again to restore missing files. It stops if existing files have changed. Back them up and move them out of **data/Original** before retrying.
- Put replacements in **data/Custom** using the same relative paths. See **ASSET GUIDE.txt** for details.
- Back up **saves** and **settings.txt** before changing installations. Do not redistribute your disc image or the generated game data.


## Current Progress Point
Game currently runs up until the end of Earth Valley prior to the Escort Mission
