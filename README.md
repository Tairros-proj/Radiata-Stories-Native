# Radiata Stories Native

An unofficial, work-in-progress Windows x64 port. The first story pass now reaches **Genius joining the party**. This is not the full game. Details along the way are still being refined, and you should expect a lot of bugs after the escort.

This repository contains source and conversion instructions, not game assets or a disc image. Use your own clean US SLUS-21262 disc image: an uncompressed ISO or a standalone CHD v5. Parent-dependent images and modified game data are not supported.

## Install the Windows build

1. Download the **Windows x64 ZIP** from the [latest release](https://github.com/Tairros-proj/Radiata-Stories-Native/releases/latest). The source archives are for building the game yourself.
2. Extract the whole ZIP to a writable location. Open the **Native** folder and double-click **Launch Radiata Stories.cmd**.
3. Choose your CHD or ISO. The game opens once the startup files are ready. Keep the image available while installation finishes in the background. If interrupted, relaunch and select the same disc image to resume.

Use 64-bit Windows 10/11 with Direct3D 11 graphics and an audio output device. Allow 8 GB of free space for CHD installation or 3 GB for ISO. The packaged build does not need an emulator, PS2 BIOS or separate Python installation. See [setup notes](extractor/asset_setup.txt).

## What works

The story includes Earth Valley, the escort back to the castle and the next mission through Genius joining. The full party roster is available for testing via **F8**, not through normal story recruitment. Equipment and most item effects are implemented. See [controls and walkthrough notes](launcher/README.txt).

## Files and repairs

- Keep the entire **Native** folder together. Once installation finishes, you no longer need the image to play.
- To update, close the game and installer, back up your installation and merge the new ZIP's **Native** folder into the existing one. Replace the application files but keep your installed data and `.radiata.assets` receipt. Launch as usual. The launcher checks for new or outdated assets and asks for your disc image only when needed.
- Run **Extract Native Assets.cmd** to install everything before playing or repair missing files. Both paths keep matching assets, back up recognized older versions under `.radiata-backups`, and stop on unrecognized edits. Back up those edits and move them out of **data/Original** before retrying. Do not run both installers at once.
- Put replacements in **data/Custom** using the same relative paths. See the [custom artwork guide](launcher/ASSET%20GUIDE.txt).
- Back up **saves** and **settings.txt** before changing installations. Do not redistribute your disc image or generated game data.

## Build from source

Use Windows x64, Visual Studio with the desktop C++ workload and Windows SDK, CMake with the corresponding Visual Studio generator, and 64-bit Python 3.12. The reference build uses Visual Studio 2026 and CMake 4.5.1. Supply these SDKs separately:

- SDL3 3.4.18: Windows x64 shared SDK with its CMake configuration.
- FFmpeg x64 shared SDK: headers under include and DLLs and import libraries
  under bin. See the [reference SDK](https://github.com/System233/ffmpeg-msvc-prebuilt/releases/tag/n7.1-241205) (LGPL shared amd64). Reference versions: avcodec 61, avformat 61, avutil 59,
  swresample 5 and swscale 8.
- raylib 5.5: headers and a Release x64 static raylib.lib.
- libchdr source at [72db197125ab29f1ef3bec4066884ec0e10851c8](https://github.com/rtissera/libchdr/tree/72db197125ab29f1ef3bec4066884ec0e10851c8) including the bundled miniz 3.1.2.

From the source directory in PowerShell, adjust the paths:

```powershell
py -3.12 -m venv ..\build\venv
$python = '..\build\venv\Scripts\python.exe'
& $python -m pip install -r requirements.txt
& $python -B build.py 'D:\Discs\Radiata Stories (USA).chd' `
  --sdl3 'C:\deps\SDL3\cmake' `
  --ffmpeg 'C:\deps\ffmpeg' `
  --raylib 'C:\deps\raylib\src' `
  --raylib-lib 'C:\deps\raylib\lib\raylib.lib' `
  --libchdr 'C:\deps\libchdr'
```

Use `--cmake` for a custom cmake.exe path. The default is one build job. `--jobs`, `--build-dir` and `--output` are optional. The compiler cache and two disc-derived codec sources go to **../build/cmake**. The application and its self-contained installer go to **../Native**. Choose a new output folder each time; the build refuses to replace an existing installation. Never commit or distribute generated game data.

The build verifies the image for codec generation, compiles the game and converter helpers, packages the installer and checks recipe coverage. It does not launch the game or prepare the playable asset tree.

The build includes the x64 C++ runtime from the chosen Visual Studio installation. If it is not discovered, pass `--vc-redist` with the path to its x64 `Microsoft.VC*.CRT` folder.

## Source layout

- **src/native_frontend** — game entry point, controls, menus, field and battle logic.
- **src/native_scene** and **src/native_renderer** — scene playback, animation,
  combat simulation, geometry, shaders and Direct3D presentation.
- **src/audio** — media codecs. Generated codec files stay in the build directory.
- **extractor** — conversion modules, path and checksum catalogs, and CHD helper.
- **launcher** — Windows integrity check and launch scripts.

## License

The original code for this port is licensed under the [GNU General Public License, version 3 only](LICENSE) (GPL-3.0-only). It comes without warranty. The license does **not** apply to Radiata Stories, its assets, or any data extracted from your disc. Do not commit or redistribute those files.

Third-party code and libraries retain their own licenses. See [notices](notices) for credits and license texts. This project is not affiliated with or endorsed by Square Enix or tri-Ace.
