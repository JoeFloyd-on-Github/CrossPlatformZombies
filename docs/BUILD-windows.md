# Building on Windows (MSVC)

Native x64 build with the Visual Studio 2022 compilers, CMake and Ninja, driven from a command prompt or VS Code.
The Visual Studio IDE is never opened. Qt comes from the Qt installer (or `aqtinstall`). GDAL, PROJ, curl and
zlib come from vcpkg, which builds them from `vcpkg.json` the first time you configure.

## One-time setup

1. **Visual Studio 2022 (Community is fine)** with the *Desktop development with C++* workload, including
   *C++ CMake tools for Windows*. That component provides `cmake` and `ninja`.
2. **Git**.
3. **vcpkg** (somewhere without spaces, e.g. `C:\vcpkg`):
   ```bat
   git clone https://github.com/microsoft/vcpkg C:\vcpkg
   C:\vcpkg\bootstrap-vcpkg.bat -disableMetrics
   ```
4. **Qt 6.8 for MSVC 2022 64-bit** with the *Qt Shader Tools* module. Either:
   - the Qt online installer (needs a Qt account): tick *MSVC 2022 64-bit* and *Additional Libraries > Qt Shader Tools*; or
   - `aqtinstall` (no account; it's what CI uses):
     ```bat
     pip install aqtinstall
     aqt install-qt windows desktop 6.8.3 win64_msvc2022_64 -m qtshadertools -O C:\Qt
     ```
5. **Two environment variables** (System Properties > Environment Variables, or `setx`, then open a new prompt):
   ```bat
   setx VCPKG_ROOT C:\vcpkg
   setx QT_ROOT_DIR C:\Qt\6.8.3\msvc2022_64
   ```

Keep the checkout in a path without non-ASCII characters (some file paths are passed to GDAL as narrow strings).

## Build from a command prompt

Open **x64 Native Tools Command Prompt for VS 2022** from the Start menu. It only runs `vcvars64.bat`, which
puts `cl`, `link`, `cmake` and `ninja` on the PATH; it doesn't start Visual Studio or its updater. Then:

```bat
cd path\to\CrossPlatformZombies
cmake --preset windows
cmake --build --preset windows
ctest --preset windows
```

- **The first `cmake --preset windows` runs vcpkg.** It builds GDAL, PROJ, SQLite, curl and their dependencies,
  which takes about 30–60 minutes. Later configures reuse them; vcpkg keeps a binary cache in
  `%LOCALAPPDATA%\vcpkg\archives`.
- **Everything ends up in `build-win\bin`:**
  - the programs `zsim.exe`, `CrossPlatformZombies.exe` and the tests;
  - GDAL's DLLs (copied by vcpkg's toolchain);
  - Qt's DLLs, plugins and QML modules (`windeployqt` runs after each app build; `-DCPZ_WINDEPLOYQT=OFF` skips it);
  - GDAL's and PROJ's data files in `gdal-data\` and `proj-data\`, which `zsim fetch` needs for EPSG codes
    and reading OSM files.
- **The folder is self-contained.** Zip `build-win\bin` to run it on another Windows machine; that machine may
  also need the Visual C++ runtime, `vc_redist.x64.exe`.
- **`windows-debug`** is an optimised build with debug info, in `build-win-dbg`, for stepping through in a debugger.

Running:

```bat
build-win\bin\zsim --pack data\fairfax-3km-pack --humans 10000 --step 60 --days 0.5
build-win\bin\CrossPlatformZombies --pack data\fairfax-3km-pack
```

Region packs (`data\<pack>`), avatar packs and saves are the same files on every platform: copy `data\` across from
Linux instead of fetching again. A pack's `cache\world.bin` is rebuilt if it doesn't match.

The app uses Direct3D 11 by default. To compare back ends, set `QSG_RHI_BACKEND=opengl`, `vulkan` or `d3d12`.
When it's started from a console, its printed messages (`--screenshot`, load errors) appear there.

## Build from VS Code

Install the **CMake Tools** and **C/C++** extensions, then open the folder. CMake Tools reads `CMakePresets.json`.
Pick the *Windows x64 ... Release* configure preset; because the preset asks for an external x64 toolset, CMake Tools
sets up the MSVC environment itself. You don't need the Native Tools prompt, and Visual Studio isn't launched.
Build with F7 (or *CMake: Build*). The environment variables above must be set before VS Code starts.

## Using a GDAL that isn't from vcpkg

OSGeo4W or conda GDAL builds also work: configure without the vcpkg toolchain and point CMake at it, e.g.
`-DGDAL_DIR=...` or add it to `CMAKE_PREFIX_PATH`. Then either point `CPZ_GDAL_DATA` and `CPZ_PROJ_DATA` at its
`share\gdal` and `share\proj` folders, or set `GDAL_DATA` and `PROJ_DATA` in the environment. Put its DLLs on
the PATH, too.

## Troubleshooting

- **`Could NOT find Qt6`**: `QT_ROOT_DIR` isn't set in this prompt, or points at the wrong folder. It should be the
  folder holding `bin\qmake.exe` and `lib\cmake\Qt6`.
- **aqt puts Qt's folders straight into the `-O` folder and ends with an IO error about `mkspecs\qconfig.pri`:**
  - This happens with old aqtinstall releases, such as 3.1.18, the last one for Python 3.8. They don't know Qt 6.8.3's
    archive names.
  - Either use a newer aqtinstall on a newer Python, or move everything in the `-O` folder into
    `6.8.3\msvc2022_64`. The files are complete, and Qt's CMake packages work from any folder.
- **A vcpkg error about the toolchain or `VCPKG_ROOT`**: open a new prompt after `setx`; existing prompts keep
  the old environment.
- **Compile errors in our code**: MSVC's standard headers include each other differently from GCC's, so a missing
  `#include <...>` shows up only here. Add the header the error names.
- **`zsim fetch` fails on EPSG:4326 or OSM files**: `build-win\bin\proj-data\proj.db` or
  `gdal-data\osmconf.ini` is missing. Re-run the build, or set `PROJ_DATA` and `GDAL_DATA`.

## What was changed for Windows

- `/utf-8`, `/permissive-` and `/bigobj` for every target, and all programs in one `bin` folder (top-level `CMakeLists.txt`).
- Saves store their 64-bit counters as `std::int64_t`. `long` is 4 bytes on Windows but 8 on Linux, so before this
  change saves would not have loaded across systems. Files written on Linux are unchanged, so no new save version.
  `SimArchive` now refuses `long` in a Windows build, `long double` and `wchar_t` everywhere.
- `gisdata/Platform.cpp`: the program's folder (to find `gdal-data` and `proj-data`), a UTF-8 console for `zsim`,
  and console output for the GUI app. It is the only file that includes `<windows.h>`.
