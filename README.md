# Los Santos RAGE Engine Converter

![C++](https://img.shields.io/badge/C%2B%2B-17-00599C?logo=cplusplus&logoColor=white)
![Platform](https://img.shields.io/badge/platform-Windows%20x64-0078D4?logo=windows&logoColor=white)
![License](https://img.shieldsields.io/badge/license-MIT-green)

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
git clone https://github.com/modsthegoanimator/LosSantosConverter_RAGE_Engine.git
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

## Responsible Use

Use this software only with files you own or are authorized to modify. Do not distribute proprietary Rockstar assets or other copyrighted game content without the necessary rights.

## Disclaimer

The software is experimental and provided without support or warranty. The maintainers are not responsible for damaged game installations, corrupted saves, lost work, account penalties, or violations of third-party terms.

## License

Los Santos RAGE Engine Converter is licensed under the [MIT License](LICENSE).

Copyright © 2026 modsthegoanimator

## Copyright Notice

Grand Theft Auto V, RAGE, Rockstar Games, Rockstar North, Take-Two Interactive, Xbox 360, and PlayStation 3 are trademarks or registered trademarks of their respective owners. All rights belong to their respective copyright holders.
