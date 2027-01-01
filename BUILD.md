# Building from source

You need your own image of the **Japanese** disc (T-9112G). No part of the game is in this repository.

## What is where

| Folder | What it holds |
|---|---|
| `satrecomp/` | [satrecomp](https://github.com/tmcleroy/satrecomp) by tmcleroy at commit `dff0f0926182`, **modified by the Kitsuge Team in December 2026**. The first commit that adds this folder holds it untouched, so the next one shows every change. |
| `installateur/jeu/` | The port of this game: native code, HD and 60 fps work, achievements. |
| `installateur/src/` | The installer and the portable version (C#). |
| `installateur/outils/` | The tool that checks the disc, reads its code and rebuilds the backdrops. |
| `installateur/adresses.txt` | The addresses of the game's code blocks. It holds no code. |
| `deps/` | The libchdr and switchres sources that are linked in, unmodified. |
| `assets/icon/` | The icon of the port. |

Comments are mostly in French.

## Tools

- Windows 10 or 11, and [MSYS2](https://www.msys2.org) in `D:\msys64` or `C:\msys64` (or its folder in the `MSYS2` variable), with these packages:
  `mingw-w64-x86_64-` `gcc`, `cmake`, `ninja`, `python`, `SDL3`, `zlib`, `zstd`.
- The .NET SDK, for its C# compiler, and .NET Framework 4.8.
- Python 3. Pillow and NumPy are only needed to redraw the installer's pictures (`habillage.py`, `fonds_dif.py`).

## Steps

Put your disc image in `disc/SteepSlopeSliders.cue` and its `.bin`, then, from the root of the repository, in Git Bash:

1. `bash installateur/objets.sh` compiles the port without any game code.
2. `bash installateur/pieces.sh` compiles `fabrique.exe` for your disc.
3. `python installateur/reprend_fonds.py SteepSlopeSlidersHD-1.0.6-Windows-x64.zip` takes the HD backdrops back from the released zip. They are stored as differences from the disc's own pictures, and are too heavy for the repository.
4. `python installateur/kit.py`, then `python installateur/paquets.py`.
5. `PORTABLE=1 bash installateur/construit.sh e8fb623039d2070944ea82091bbc9560f4bc4f282a42552b3b7403e8e905e19d` makes `work/installateur/portable/SteepSlopeSlidersHD.exe`. Without `PORTABLE=1`, it makes the installer. The long number is the SHA-256 of the game 1.0.6: if you change the port, use the one of your own build, or the program refuses it.
6. `python installateur/portable.py` checks `recomplauncher.json` against the [official schema](https://github.com/elripalda/RecompLauncher/blob/main/docs/recomplauncher.schema.json) and makes the zip.

`SteepSlopeSlidersHD.exe --prepare --game=disc.cue` builds the game from the disc, and `--play` starts it.

## Licence

The GNU General Public License v3.0 (`LICENSE`), except:

- the third-party parts, which keep their own licences (`satrecomp/THIRD_PARTY_NOTICES.md`, `deps/`);
- the cover picture of the game (`installateur/ressources/jaquette.jpg`) and the pictures of the game in `images/`, which belong to their owners.
