# Radiata Stories Native

An unofficial, work-in-progress Windows x64 port. This is a **playable preview**, not the full game. The download contains the native application and a local installer. **No game assets or disc image are included.** You need your own clean US copy of Radiata Stories (SLUS-21262) as a standalone **CHD v5 or uncompressed ISO**.

## Install

1. Open the [latest release](https://github.com/Tairros-proj/Radiata-Stories-Native/releases/latest) and download the Windows x64 ZIP.
2. Extract the entire ZIP to a writable folder. Open **Native**.
3. Double-click **Extract Native Assets.cmd** and select your CHD or ISO, or drag the file onto that script. Wait for the installer to finish verifying and converting the data.
4. Double-click **Launch Radiata Stories.cmd**. You no longer need the disc image to play this installation.

Use 64-bit Windows 10/11, Direct3D 11 graphics, an audio output device, the Windows Gabriola font and at least **8 GB free for CHD** or **3 GB for ISO**. The installer runs locally. It automatically unpacks a CHD into temporary storage, verifies the decoded disc and removes the temporary image after conversion. Your original file is left unchanged. No emulator, PS2 BIOS, separate Python installation or development environment is required.

Supported CHDs contain a single DVD or gapless Mode 1 track. Multi-disc containers, parent-dependent CHDs, other regions and modified game data are not supported.

## What works

The story is playable through Earth Valley, stopping before the Escort Mission. This is not a complete playthrough of Radiata Stories. The full party roster is available for testing via **F8**, not through normal story recruitment. Equipment and most item effects are implemented. Visuals, timing and combat behavior are still being compared with the original game.

See [controls and current limitations](launcher/README.txt) and the [custom artwork guide](launcher/ASSET%20GUIDE.txt). For a playable download, choose the **Windows x64** ZIP; GitHub's source archives are for building the game yourself.

## Files and repairs

- Keep the entire **Native** folder together. The installer verifies its input and checks the generated files against the package manifest.
- Run **Extract Native Assets.cmd** again to restore missing files. It stops if existing files have changed. Back them up and move them out of **data/Original** before retrying.
- Put replacements in **data/Custom** using the same relative paths. See **ASSET GUIDE.txt** for details.
- Back up **saves** and **settings.txt** before changing installations. Do not redistribute your disc image or the generated game data.

## Build from source

Use a short writable path on Windows. Install Visual Studio with the x64
desktop C++ workload, Windows SDK, CMake with the Visual Studio generator,
Python 3.10 x64 and the Windows Gabriola font. The reference build used VS 2026.
Supply the following development libraries separately:

- SDL3 3.4.18: Windows x64 shared SDK with its CMake configuration.
- FFmpeg x64 shared SDK: headers under include and DLLs and import libraries
  under bin. See the [reference SDK](https://github.com/System233/ffmpeg-msvc-prebuilt/releases/tag/n7.1-241205) (LGPL shared amd64). Reference versions: avcodec 61, avformat 61, avutil 59,
  swresample 5 and swscale 8.
- raylib 5.5: headers and a Release x64 static raylib.lib.
- **FriBidi for Windows x64** (tested with 1.0.14): obtain
  `libfribidi-0.dll` from a trusted Windows x64 FriBidi distribution. Add
  its containing folder to PATH **before starting Python**. Pillow uses
  FriBidi through RAQM to render four profile labels. Installing Pillow
  alone does not supply this DLL on Windows. It is only needed at build time.
- Put the libchdr source tree (rtissera/libchdr commit
  [72db197125ab29f1ef3bec4066884ec0e10851c8](https://github.com/rtissera/libchdr/tree/72db197125ab29f1ef3bec4066884ec0e10851c8)) in deps/libchdr.
  It supplies both the CHD reader and miniz. For ISO only you can instead
  pass --miniz with the directory containing miniz 3.1.2's miniz.c and miniz.h.

In a fresh Python environment, from this folder in PowerShell, adjust the paths:

```powershell
python -m pip install Pillow==10.4.0 numpy==2.2.6
$env:PATH = 'C:\deps\FriBidi;' + $env:PATH
python -B build.py --check-labels
```

Replace `C:\deps\FriBidi` with the directory containing `libfribidi-0.dll`.
This PATH change applies to the current PowerShell session only. The check
renders all four labels in memory with the Windows Gabriola font and verifies
their SHA-256 hashes. It needs no game disc or C++ tools. If it fails, check
the DLL architecture, font and Pillow version before continuing.

Run the build in the **same PowerShell session**. The check also runs
automatically before compilation or disc extraction for both CHD and ISO:

```powershell
python -B build.py 'D:\Discs\Radiata Stories (USA).iso' `
  --sdl3 'C:\deps\SDL3\cmake' --ffmpeg 'C:\deps\ffmpeg' `
  --raylib 'C:\deps\raylib\src' --raylib-lib 'C:\deps\raylib\build\raylib\Release\raylib.lib'
```

Use your own supported US SLUS-21262 ISO or standalone v5 CHD. Reserve at
least 12 GB of free working space. If CMake is not on PATH use --cmake
with the full path to cmake.exe. The script builds the required programs,
converts the disc data, and verifies both application and asset checksums
before creating **Native**. Run **Native/Launch Radiata Stories.cmd**.
Use --output with a new folder to build another copy. It will not overwrite
an existing installation. The disc and Python are not used during play.

## Source layout

- **src/native_frontend** — game entry point, controls, menus, field and battle logic.
- **src/native_scene** and **src/native_renderer** — scene playback, animation,
  combat simulation, geometry, shaders and Direct3D presentation.
- **src/audio** — media codecs. Two synthesis files are generated locally from
  the verified disc during the build and excluded from version control.
- **extractor** — conversion modules, path and checksum catalogs, and CHD helper.
- **launcher** — Windows integrity check and launch scripts.

## License

The original code for this port is licensed under the [GNU General Public License, version 3 only](LICENSE) (GPL-3.0-only). It comes without warranty. The license does **not** apply to Radiata Stories, its assets, or any data extracted from your disc. Do not commit or redistribute those files.

Third-party code and libraries retain their own licenses. See [notices](notices) for credits and license texts. This project is not affiliated with or endorsed by Square Enix or tri-Ace.
