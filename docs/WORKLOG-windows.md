# Windows bring-up: status and next steps

Handoff from the Linux session (2026-12-12) to work on the Windows machine. Build instructions: `docs/BUILD-windows.md`.
How the two machines share the repo: `CLAUDE.md` § *Two machines, one repo*.

## Where things stand

- **CI built the Windows version successfully** (commit 3cea23b, run 48939130364, `windows-latest`):
  - **compiler and libraries:** MSVC, Qt 6.8 from aqt, GDAL 3.12 from vcpkg;
  - **tests:** the grid test passed (the only one that needs no data at the time);
  - **packaging:** `windeployqt` ran, and the run uploaded the built `bin` folder.
  - **Linux** passed in the same run. **macOS** failed in *Configure and build* (exit code 2, probably a compile
    error). It has never been built; the log needs a GitHub login: `gh run view 48939130364 --log-failed`. CI now
    treats macOS as experimental, so its failure no longer fails the run.
- **A ready-made Windows build** is attached to that run as the artifact **CrossPlatformZombies-windows-x64**
  (74 MB, kept until 2027-03-12). Download it from the run's page under the repository's *Actions* tab. Unzip it,
  then run `CrossPlatformZombies.exe` or `zsim.exe` from it; that tries the app before a local build is set up.
- **The data tests now run on the 8 km pack** in CI and in `ctest --preset windows`: world cache, homes, sight,
  wall following and items, using `data/fairfax-8km-pack`, the only pack in git. They pass on Linux in about a minute.
- **First local build on the Windows desktop (2026-12-12), at commit ac80109:**
  - **set-up:**
    - VS 2026 Community (MSVC 14.52), with its own CMake and Ninja.
    - vcpkg cloned into `J:\vcpkg`. The first configure took 11 minutes, building GDAL 3.12.4, PROJ, curl and the rest.
    - Qt 6.8.3 in `J:\Qt\6.8.3\msvc2022_64`.
    - `VCPKG_ROOT` and `QT_ROOT_DIR` set as user environment variables. The checkout is `J:\src\CrossPlatformZombies`.
  - **build:** no errors or warnings.
  - **tests:** `ctest --preset windows` passed all 6 (world_cache, homes, sight, wallfollow, items, grids) in 47 s.
  - **zsim:** `zsim.exe --pack data/fairfax-8km-pack --humans 10000 --step 60 --days 0.25` loaded the world
    cache in 0.3 s and ran in 30 s.
  - **app:** `--pack data/fairfax-8km-pack --run --camera 30,40,350 --screenshot` runs on Direct3D 11.
    - The screenshot shows terrain, buildings with windows, road names, people and the side panel.
    - 3D people loaded from `data/avatars/avatars.bin` (115 bodies).
    - The status bar read 14 fps and 279 ms per step (100k people, 1 min steps), seconds after loading. That isn't a
      settled frame rate.
  - **data:** all the zips listed below are extracted into `data\`.
  - **aqt:** aqtinstall 3.1.18, the last release for Python 3.8, unpacked Qt 6.8.3 straight into its `-O` folder and
    stopped with an IO error about `mkspecs\qconfig.pri`. The files were complete, so they were moved into
    `6.8.3\msvc2022_64` by hand (`docs/BUILD-windows.md`, Troubleshooting).

## Not verified yet (items 1–3 done on 2026-12-12, see above)

1. **Local build:** `cmake --preset windows`, `cmake --build --preset windows`, `ctest --preset windows`, inside the
   MSVC environment (`docs/BUILD-windows.md`). The first configure builds GDAL with vcpkg, about 30–60 minutes.
2. **zsim:** `build-win/bin/zsim.exe --pack data/fairfax-8km-pack --humans 10000 --step 60 --days 0.25`. It should
   load the pack and print a CSV row of stats per step. Compare the step times (ms) with the same command on Linux.
3. **App screenshot:**
   `build-win/bin/CrossPlatformZombies.exe --pack data/fairfax-8km-pack --run --camera 30,40,350 --screenshot out.png`,
   then look at `out.png`: terrain, buildings, roads, people and the side panel.
   It prints `Saved ...` when started from a console.
4. **The app by hand, on the GPU:**
   - frame rate (the status bar shows fps);
   - day and night: `--hour 21` (lit windows);
   - the Tuning menu;
   - View > Photo-realistic People. That needs `data/avatars/avatars.bin`, see below.

   The Linux VM has no GPU, so this is the first real measure of rendering speed.
5. **Saves between machines:** a world saved by the app on Linux should load on Windows, and the other way round.
   The save format was made portable in 3cea23b (its 64-bit counters were `long`), but no save has crossed yet.
6. **`zsim fetch` on Windows:** downloads over curl with Windows' own TLS, and `proj.db`/`osmconf.ini` copied into
   `build-win/bin`. Ask the user before downloading anything.
   Try `zsim fetch --out data/test-1km --lat 38.8418 --lon -77.3005 --radius 1000 --name "Test 1 km"`.

If something fails, fix it so Linux still builds (CLAUDE.md), push, and check CI (`gh run list`).

## Data from the Linux machine

Only `data/fairfax-8km-pack` is in git. On the Linux VM the rest was zipped into
`~/GitHub/CrossPlatformZombies/data/_transfer/`, one zip per folder:

| Zip | What | Size |
|---|---|---|
| avatars.zip | `avatars/avatars.bin`, the 3D people (`zsim import-avatars` output; 290 MB unzipped) | 160 MB |
| fairfax-3km-pack.zip | 3 km Fairfax pack (CLAUDE.md's usual test pack) | 7 MB |
| fairfax-3km.zip | the MFC app's CSV files for Fairfax (`zsim --data`) | 4 MB |
| csv-import-pack.zip | pack made by `zsim import-csv` from those CSVs | 4 MB |
| newportnews-20km.zip | 20 km Newport News pack | 79 MB |
| lasvegas-20km.zip | 20 km Las Vegas pack | 121 MB |
| fairfax-20km.zip | 20 km Fairfax pack | 166 MB |
| manhattan-20km.zip | 20 km Manhattan pack | 268 MB |
| hollywood-20km.zip | 20 km Hollywood pack | 320 MB |

1.1 GB in all.

`SHA256SUMS.txt` sits beside them. Extract each into the repo's `data\` folder, so you get `data\<name>\...`. Use
Explorer's *Extract All*, or Windows' own tar (it reads zips; Git Bash's tar doesn't), from Git Bash in the zips' folder:
`for z in *.zip; do /c/Windows/System32/tar.exe -xf "$z" -C /c/src/CrossPlatformZombies/data; done`.
Check them first with `sha256sum -c SHA256SUMS.txt`.

Left out on purpose:
- `cache/` folders (`world.bin` is rebuilt on first load, which takes a minute for a 20 km pack);
- `osm/` Overpass tiles and `osm-extracts/` (2 GB of Geofabrik `.pbf`): only needed to rebuild packs;
- `rocketbox/` (6.9 GB): the avatar sources, only needed to re-run `import-avatars`;
- `runs/` and `screenshots/`: balance-run output.

## Windows notes

- **Git Bash:** Claude Code runs commands in Git Bash. MSVC needs its environment, so wrap build commands:
  `cmd //c "\"<VS>\VC\Auxiliary\Build\vcvars64.bat\" && cmake --build --preset windows"`. Find `<VS>` with
  `"/c/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe" -latest -property installationPath`.
  Visual Studio 2022 or 2026 both work with Qt's MSVC 2022 build.
- **App console output:** the app is a GUI program. It prints only when started from a console, where
  `gisdata::AttachParentConsole` connects it to that console. Output redirected to a file works as usual.
- **Paths:** keep the checkout under a path with only ASCII characters (GDAL file names pass through narrow strings).
- **Large-file I/O:** `std::fstream` and `fopen` are fine for files over 2 GB on MSVC, but `fseek`/`ftell` are not
  (they use 32-bit `long`). Use `_fseeki64`/`_ftelli64` or streams if you ever need to seek in big files.

## Project state (for context)

Latest features, all on `main`:
- side-panel detail and editing; child care; day and night;
- 3D people, off by default;
- Tuning menu for zombies and people (`SimConfig` in QSettings);
- threshold-aware step levels.

The behaviour backlog is in `docs/BEHAVIOR.md` Part B, and known problems are in `docs/ISSUES.md`. `zsim` has no
flags for the Tuning values yet (only the app sets them).
