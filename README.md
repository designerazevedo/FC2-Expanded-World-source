# FC2 Expanded World — source code of the compiled files

This folder has the source of every DLL in the Nexus Mods packages of **FC2 Expanded World** (version 0.7.7) (Far Cry 2, mod 414). The packages contain no executables, scripts or nested archives. The only compiled code is the 11 FCSE plugins in `plugins/`, and this folder accounts for all 11:

| DLL in the package | Where it comes from | How to rebuild it |
|---|---|---|
| `berserker.dll`, `imagem.dll`, `lanterna.dll`, `luzglobal.dll`, `maos.dll`, `mundo.dll`, `neon.dll`, `sangue.dll` | Written for this mod: `plugins/<name>/` | `plugins/<name>/build.cmd` |
| `CombatOverhaul.dll` | The farcry-sdk Combat Overhaul (public domain), with this mod's changes: `combat-overhaul/` | `combat-overhaul/build.ps1` |
| `SkyOverhaul.dll` | The official Sky Overhaul 1.7.0 DLL (Nexus Mods, Far Cry 2 mod 377; source in the public-domain farcry-sdk) with data values replaced: `sky-overhaul/` | `python sky-overhaul/apply_patch.py <official SkyOverhaul.dll> SkyOverhaul.dll` |
| `BloodDiamond.dll` | Blood Diamond 2.1 by johbowfor (https://github.com/johbowfor/Blood-Diamond, tag `2.1`), with this mod's changes: `blood-diamond/` | Apply the patch to the 2.1 tag, bake the assets with the project's own tools, build with CMake (see below) |

## What the plugins do

- **berserker**: some enemy soldiers drop their gun and charge with a machete. Also makes civilians flee from gunfire and handles bodies.
- **imagem**: image post-processing (bloom halo and colour).
- **lanterna**: flashlight beam and lens.
- **luzglobal**: screen-space global illumination, FXAA anti-aliasing, sharpening and clothes that get wet in the rain.
- **maos**: first-person hand adjustments.
- **mundo**: world features of the expanded map (bus station and Mike's Bar fast travel, map teleport option, ambient life, menu names by language).
- **neon**: neon light signs.
- **sangue**: bullet wounds and blood decals.

All of them use the FCSE plugin API (`fcse-include/`, from the public-domain farcry-sdk).

## Requirements

- Windows, **Visual Studio 2022 Build Tools** with "Desktop development with C++" (x86 toolset, CMake). Far Cry 2 is 32-bit, so everything is built as x86.
- Python 3, only for the Sky Overhaul patch and the Blood Diamond asset bake.

## Building

```
build_all.cmd
```

This builds the 8 plugins and CombatOverhaul.dll. Each `plugins/<name>/build.cmd` also works on its own and writes `<name>.dll` next to it.

The shader headers (`*_ps.h`, `*_vs.h`) are included already compiled. `build.cmd` contains the `fxc` command that regenerates them from the `.fx` files.

## Reproducibility check

Each DLL was rebuilt from this folder with the commands above and compared byte by byte with the DLL shipped in the package. They have the same size, and the only differing bytes are the build timestamp and debug identifier that MSVC writes into every build:

| DLL | Differing bytes |
|---|---|
| berserker.dll | 35 of 356,864 |
| imagem.dll | 6 of 153,088 |
| lanterna.dll | 6 of 316,416 |
| luzglobal.dll | 6 of 152,064 |
| maos.dll | 6 of 128,000 |
| mundo.dll | 4 of 210,944 |
| neon.dll | 6 of 340,480 |
| sangue.dll | 6 of 160,256 |
| CombatOverhaul.dll | 6 |
| SkyOverhaul.dll | 0 (`apply_patch.py` checks the MD5 of the input and of the result) |

## Sky Overhaul

`SkyOverhaul.dll` is not rebuilt. It is the official 1.7.0 DLL with values changed in place. `skyoverhaul-1.7.0-expanded-world.patch` lists every changed byte (offset, old, new), and `apply_patch.py` refuses any input that is not the official 1.7.0 DLL. The changes are:

- **Thunder distance:** the rumble comparison reads 4000 m instead of 15000 m, so thunder is only heard from storms close enough to see (offset `0x8a39`; `generator-scripts/trovao.py`).
- **Sky intensity:** `kSunIntensity` goes from 41.4 to 22, which removes the white-out with a low sun (offset `0xa8d50`; `forca_ceu.py`).
- **Less rain:** the two weather tables, weather families and storm cell strength (`clima.py`).
- **Shader tables:** the table that recognises materials by shader CRC (`kShineShaders`, from `shine_registers.inc` in the Sky Overhaul source) and the final-pass CRCs are remapped to the CRCs of this mod's recompiled shaders. Without this, wet surfaces and sky colour would not apply to them (`gerar.py`).

The scripts in `generator-scripts/` are what produced these changes. They are included for reference and read game data that is not part of this folder.

## Blood Diamond

`full-package.patch` (Full package) and `no-textures-package.patch` (No Textures package) are diffs against the Blood Diamond 2.1 tag. They change:

- the shader table (`blood_materials9.h`), regenerated for this mod's shaders;
- the limits of the shader and material caches, raised from 1024 to 32768;
- the wound overlay, for this mod's character meshes (Full package only);
- the bake tools, so that they read the mod's character models.

To build:

```
git clone https://github.com/johbowfor/Blood-Diamond.git
cd Blood-Diamond
git checkout 2.1
git apply ../blood-diamond/full-package.patch
```

Then bake the character assets with the project's `tools/` scripts as its README explains, from a game install with this mod applied. The baked assets come from the game's files, so they are not included here. Finally, build with CMake (x86, Release):

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

## Credits

- farcry-sdk, Combat Overhaul, Sky Overhaul, FCSE: https://github.com/jbebe/farcry-sdk (public domain).
- Blood Diamond: johbowfor, https://github.com/johbowfor/Blood-Diamond.
