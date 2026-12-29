# soloiv

[![CI](https://github.com/mmbell/soloiv/actions/workflows/ci.yml/badge.svg)](https://github.com/mmbell/soloiv/actions/workflows/ci.yml)

soloiv is a GTK4-based radar data display and editing tool for DORADE sweep files.

It is a modernized derivative of [soloii](https://github.com/NCAR/lrose-soloii),
originally developed by Dick Oye at NCAR/EOL/RSF in the 1990s-2000s.
The original soloii used GTK 1.x and required 32-bit builds; soloiv has been
ported to GTK4 with a CMake build system and runs natively on 64-bit platforms.

## Building

Requirements:
- GTK4 development libraries
- CMake 3.16+
- C and C++ compilers (Apple Clang / GCC)
- LROSE `libRadx` for the sweep I/O backend (see below)
- HDF5 (incl. `hdf5_cpp`), netCDF, and udunits — pulled in transitively by Radx

On macOS with Homebrew:
```
brew install gtk4 cmake hdf5 netcdf udunits
```

On Ubuntu/Debian:
```
sudo apt install libgtk-4-dev cmake build-essential \
                 libhdf5-dev libnetcdf-dev libudunits2-dev
```

### Sweep I/O backend (Radx)

All sweep I/O — DORADE **and** CfRadial (netCDF v1/v2) — is routed through the
maintained LROSE `libRadx` C++ library via a thin `extern "C"` shim
(`translate/radx_shim.cc`, `translate/radar_io.c`). The build expects an LROSE
install providing `libRadx` / `libNcxx` / `libtoolsa` (static or shared) and
the `Radx/` headers. By default it looks in `~/lrose` (an lrose-core source
install) and `/usr/local/lrose` (the Linux binary packages from the
[lrose-core releases](https://github.com/NCAR/lrose-core/releases)); override
with:
```
cmake -B build -S . -DLROSE_PREFIX=/path/to/lrose
```

Build options:
- `SOLOIV_IO_BACKEND` (`radx` default | `custom`) — selects the I/O backend.
- `SOLOIV_DORADE_VIA_RADX` (`ON` default) — read/write DORADE through Radx,
  retiring the legacy in-tree byte parser. The legacy parser stays compiled
  and can be re-enabled at **runtime** by setting the `SOLOIV_DORADE_LEGACY`
  environment variable — an instant fallback with no rebuild. CfRadial always
  uses Radx (there is no legacy reader for it).

Build:
```
cmake -B build -S .
cmake --build build
```

The executable will be at `build/perusal/soloiv`.

### Tests

The CMake presets build with the test suite on: `default` (Debug) and
`debug-asan` (Debug + AddressSanitizer/UBSan).
```
cmake --preset default
cmake --build --preset default
ctest --preset default
```
The tests read only the committed fixtures in `tests/fixtures/`. Many start
the real GTK app, so on a headless Linux machine run them under
`xvfb-run -a` with `GTK_A11Y=none`.

Both presets set `SOLOIV_WERROR=ON`, so any compiler warning fails the
build. A plain `cmake -B build` leaves it off, so a newer compiler's new
warnings don't block an ordinary build. With GCC, configure `debug-asan` with
`-DSOLOIV_WERROR=OFF`: GCC's sanitizer instrumentation produces
false-positive warnings. CI does the same.

GitHub Actions runs both presets on Ubuntu 24.04 for every pull request and
every push to `main`; see [.github/workflows/ci.yml](.github/workflows/ci.yml).

See [BUILD_AND_RUN.md](BUILD_AND_RUN.md) for conda setup, NCAR display notes,
and troubleshooting.

## Usage

The environment variable `DORADE_DIR` should point to a directory containing
sweep files. If you start soloiv from a directory containing sweep files,
you do not need to set `DORADE_DIR`. Both DORADE (`swp.*`) and CfRadial
(`cfrad*.nc`) sweeps in that directory are discovered and listed together;
edited sweeps are written back in the same format they were read.

### Navigation corrections (cfac files)

To correct airborne data, name a correction file for each radar:
```
export CFAC_FILES="N42RF-TM > cfac.fore N42RF-TS > cfac.aft"
```
The file holds `name = value` lines (`pitch_corr = 0.42`); factors left out
are zero. The radar name can be shortened (`TM`), and CfRadial instrument
names longer than 8 characters are matched on their first 8.
`CFAC_FILES` is read once per session; `DEFAULT_CFAC_FILES` works the same
way but is read again for every sweep.

The beam angles and gate ranges are corrected as the data are read. The
angles in the file are never changed: saving an edit stores the corrections
in the file's metadata, in place of any that were there. A radar that the
list does not name uses the corrections stored in its own files.

## Status

This is an active port from GTK 1.x to GTK4. The application compiles and
launches but many UI features are still being connected. See `SESSION_PLAN.md`
for migration progress.

## License

BSD License - see [LICENSE.txt](LICENSE.txt).

Original soloii copyright (c) 1990-2016, University Corporation for Atmospheric
Research (UCAR). This derivative work is clearly marked per the license terms.

## Original DOI

The DOI for the original lrose-soloii is:
[https://doi.org/10.5065/apfn-y595](https://doi.org/10.5065/apfn-y595)

## Acknowledgments

- Dick Oye (NCAR/EOL/RSF) - original soloii author
- NCAR/UCAR - original development and maintenance
