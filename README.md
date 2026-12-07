# Los Santos RAGE Engine Converter

![C++](https://img.shields.io/badge/C%2B%2B-17-00599C?logo=cplusplus&logoColor=white)
![Platform](https://img.shields.io/badge/platform-Windows%20x64-0078D4?logo=windows&logoColor=white)
![License](https://img.shields.io/badge/license-MIT-green)

A Windows x64 C++17 utility for converting **Grand Theft Auto V RSC7 resources** between:

- **PC — x64**
- **Xbox 360 — Xenon**
- **PlayStation 3 — Cell**

The project supports RAGE/GTA V resource formats through dedicated readers, writers, decoders, compression code, and platform conversion modules.

> This project is independent and is not affiliated with, endorsed by, or sponsored by Rockstar Games or Take-Two Interactive.

## Features

- RSC7 container conversion
- Endianness and platform data conversion
- LZX compression and decompression support
- Drawable and texture dictionary conversion
- Bounds, navigation, cloth, fragment, skeleton, and geometry handling
- Script, metadata, shader, PSO, and clip conversion modules
- Visual Studio 2022 MSVC v143 x64 build configuration
- Included `xcompress.dll` for supported Xbox 360/Xenon compression operations

## Requirements

- Windows 10 or later
- Visual Studio 2022
- **Desktop development with C++** workload
- MSVC v143 build tools
- Windows 10 SDK
- C++17 support

## Included Runtime Files

The repository and prebuilt Windows output include `xcompress.dll`:

- `bin/x64/Release/xcompress.dll`
- `helper_x86/redist/xcompress.dll`

Keep `xcompress.dll` in the same directory as the executable. Both converter executables require their companion DLL for supported compression operations:

```text
GTAConverter.exe
LosSantosRAGEEngineConverterGUI.exe
xcompress.dll
```

Do not rename or move the DLL away from the executable.

## Building

1. Clone the repository:

```bash
git clone https://github.com/modsbeats/LosSantosConverter_RAGE_Engine.git
cd LosSantosConverter_RAGE_Engine
```

2. Open `GTAConverter.sln` in Visual Studio.

3. Select:

```text
Release | x64
```

4. Select **Build → Build Solution**, or press **Ctrl+Shift+B**.

The executable is normally produced in:

```text
bin\x64\Release\GTAConverter.exe
```

The prebuilt release directory already contains `xcompress.dll` beside the executable.

## Usage

Keep the executable and `xcompress.dll` together, then run the executable from Command Prompt or PowerShell:

```powershell
cd bin\x64\Release
.\GTAConverter.exe
```

Use `--help` to view supported command-line options:

```powershell
.\GTAConverter.exe --help
```

Supported usage and resource types can vary between builds and GTA V format versions.

## Credits and Thanks

Development and research for this project were assisted by ideas, formats, tools, and implementations from the following community projects:

| Project | Maintainer / Developer | License | Purpose |
|---|---|---|---|
| [Xenia](https://github.com/xenia-project/xenia) | Xenia Project | BSD-2-Clause | Xbox 360 emulation and platform research |
| [RPCS3](https://github.com/RPCS3/rpcs3) | RPCS3 Team | GPL-2.0 | PlayStation 3 emulation and platform research |
| [CodeWalker](https://github.com/dfranx/CodeWalker) | dfranx | No license file found | GTA V file and resource exploration |
| [szio](https://github.com/Simo9010/szio) | Simo9010 | No license file found | GTA V resource tooling |
| [Sollumz](https://github.com/Sollumz/Sollumz) | Sollumz | MIT | GTA V modding and Blender resources |
| [LibertyV](https://github.com/koolkdev/LibertyV) | koolkdev | No license file found | RAGE resource viewing and research |
| IVPC2Xbox | Not identified | No license file found | Xbox conversion tool |
| [cdr2ydr](https://github.com/Transmet92/cdr2ydr) | Transmet92 | MIT | PS3-to-PC RAGE resource conversion |
| [fivefury](https://github.com/Hancapo/fivefury) | Hancapo | The Unlicense | Python toolkit for GTA V resource files |
| [RAGE Console Texture Editor](https://github.com/indirivacua/RAGE-Console-Texture-Editor) | indirivacua | No license file found | Console RAGE texture editing |

Special thanks to all maintainers and contributors whose public work helped make RAGE and console resource research more accessible.

> These projects are separate, are not maintained by this repository unless stated otherwise, and remain subject to their own licenses and terms.

## Repository Structure

```text
src/                 Core RSC7, compression, endian, and application code
src/converters/      Platform and resource format conversion modules
src/texdec/          Texture decoding implementation
gui/                 Graphical interface assets
helper_x86/          32-bit helper components
helper_x86/redist/   Redistributable runtime files, including xcompress.dll
tools/               Development and auxiliary tools
vendor/              Bundled third-party dependencies
bin/                 Build output directory
GTAConverter.sln     Visual Studio solution
GTAConverter.vcxproj Visual Studio C++ project
```

## Compatibility

This is an experimental reverse-engineering and modding tool. Resource layouts and compression formats may vary between:

- GTA V and RAGE build versions
- PC, Xbox 360, and PlayStation 3 editions
- Packed and unpacked resource containers
- External and embedded resources

Always keep backups of original files and test converted output in a safe development environment.

## Third-Party Code

Some source code or dependencies remain subject to their own licenses. Review the relevant files and license notices in `vendor/` before redistributing the project.

`xcompress.dll` is an additional third-party runtime component. Verify that you have the necessary redistribution rights before distributing it outside this repository.

No license in a linked project should be treated as permission to reuse or redistribute that project's code. Consult its maintainer or applicable law before using it.

## Responsible Use

Use this software only with files you own or are authorized to modify. Do not distribute proprietary Rockstar assets or other copyrighted game content without the necessary rights.

## Disclaimer

The software is experimental and provided without support or warranty. The maintainers are not responsible for damaged game installations, corrupted saves, lost work, account penalties, or violations of third-party terms.

## License

Los Santos RAGE Engine Converter is licensed under the [MIT License](LICENSE).

Copyright © 2026 modsbeats

## Copyright Notice

Grand Theft Auto V, RAGE, Rockstar Games, Rockstar North, Take-Two Interactive, Xbox 360, and PlayStation 3 are trademarks or registered trademarks of their respective owners. All rights belong to their respective copyright holders.
