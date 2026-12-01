# OpenGAM

OpenGAM (Open-Source GPU Architecture Model) is an open-source GPU architecture model. It is
licensed under the Apache License 2.0.

The public C API is declared in [`include/opengam.h`](include/opengam.h). The exported entry
points are `gamInit`, `gamDeinit`, `gamModelGetVersion`, `gamGpuGetCount`, `gamGpuGet`,
`gamGpuCreate`, `gamGpuDestroy`, `gamGpuReset`, `gamGpuGetAttribute`,
`gamGpuReadPhysicalMemory`, `gamGpuWritePhysicalMemory`, `gamGpuReadMemory`,
`gamGpuWriteMemory`, `gamMmuSetPageTableRoot`, `gamMmuTranslate`, `gamMmuInvalidateAsid`,
and `gamMmuInvalidatePage`. `gamInit(int flags)` loads process
settings and applies the log destination; it does not register a GPU. `flags` must be 0,
and a second successful call does not reload settings or create a GPU. `gamDeinit` tears
that state down and is idempotent. `gamGpuGetCount` and `gamGpuGet` enumerate physical
GPUs after a successful `gamInit`. `gamGpuCreate` registers a software GPU,
`gamGpuDestroy` removes one, and `gamGpuReset` resets one GPU's state. `gamGpuCreate`
takes `flags`, which must be 0. `GAMgpu` is an opaque handle for one physical GPU, and
`GAM_MAX_GPUS` is 16. `gamModelGetVersion` stays callable without `gamInit` and after
deinit. Function-pointer types for loading the library dynamically (for example with
`dlopen`) are in [`include/opengam_typedefs.h`](include/opengam_typedefs.h). Building the
tree produces the shared library `libopengam.so` on Linux, or `libopengam.dylib` on macOS.
Linux and macOS are the supported platforms.

Software builds page tables in device memory using the `GAM_PAGE_*` format macros and
`gamGpuWritePhysicalMemory`, programs a root per address-space slot with
`gamMmuSetPageTableRoot`, and then reads and writes through that address space with
`gamGpuReadMemory` and `gamGpuWriteMemory`. The GMMU TLB is not coherent with page-table
writes, so software invalidates with `gamMmuInvalidatePage` or `gamMmuInvalidateAsid`.

Settings come from catalog defaults, then `gamModelSettings.cfg`, then `OPENGAM_*`
environment variables. If `OPENGAM_SETTINGS_FILE` is set to a valid path, that file is used.
Otherwise the file is `OPENGAM_CONFIG_DIR` (default `/etc/opengam`) plus
`/gamModelSettings.cfg`. A missing file is not an error. Unknown or invalid keys are
reported and skipped.

## Branches

- `develop` is the default development branch and the default pull-request review target. Ordinary
  feature work lands here after review.
- `master` is the release / published-push branch. Published history on `master` is not rewritten.
  Ordinary feature PRs must not target `master`.

Releases are a periodic, explicit port of `develop` onto `master`. There is no automatic merge from
`develop` to `master`. See [doc/branch-and-release.md](doc/branch-and-release.md).

## Dependencies

- CMake 3.16 or newer
- A C++17 compiler (GCC or Clang)
- Ninja, if you want the default generator (`build.sh` uses Ninja when `ninja` is on PATH)
- The official GoogleTest v1.17.0 release, checked out as a git submodule at
  `third_party/googletest`

On Ubuntu:

```bash
sudo apt-get install cmake g++ ninja-build
```

On macOS, install the Xcode Command Line Tools for the compiler, and CMake and Ninja (for example
with Homebrew: `brew install cmake ninja`).

Clone the repository with submodules:

```bash
git clone --recurse-submodules https://github.com/GPGPU-PerfX/OpenGAM.git
```

If the tree was cloned without submodules, initialize them before configuring a build:

```bash
git submodule update --init
```

## Building

```bash
./build.sh rel
```

This configures a Release build and produces `build/libopengam.so` on Linux, or
`build/libopengam.dylib` on macOS. A fresh build tree uses Ninja when `ninja` is on PATH. The build
also produces internal static libraries, `build/libutil.a`, `build/libsettings.a`,
`build/libsm.a`, `build/libtpc.a`, `build/libgpc.a`, `build/libmemory.a`,
`build/libgmmu.a`, `build/libcp.a`, and `build/libcore.a`, used by the shared
library and the unit tests. They are not installed and are not part of the public
C ABI. GoogleTest is compiled into the CMake build directory
(`build/googletest` by default), not into `third_party/`. Other modes:

```bash
./build.sh dbg              # Debug
./build.sh dbg_asan         # Debug with AddressSanitizer and UndefinedBehaviorSanitizer
./build.sh rel install      # Build, test, and install to ./install
./build.sh clean            # Remove the build directory and ./install
```

To install somewhere other than `./install`, pass an absolute `--prefix`:

```bash
./build.sh rel install --prefix=/usr/local
```

`./build.sh install` does not install GoogleTest or the internal `util`, `settings`,
`sm`, `tpc`, `gpc`, `memory`, `gmmu`, `cp`, and `core` static libraries.
Logging and assertions in `util` are enabled for `dbg` and `dbg_asan`, and compiled out for
`rel`. `./build.sh --help` lists the same options. Arguments may appear in any order. You can also
invoke CMake directly:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

## Testing

Build first, then run the tests against that `build/` tree:

```bash
./build.sh dbg
./run_tests.sh
```

The same sequence works after `./build.sh rel` or `./build.sh dbg_asan`. `./run_tests.sh` does not
configure or rebuild. It runs the `gamUnittests` binary in `build/`. If that binary is missing, it
exits with a short message to build first. Extra arguments are passed through, so
`./run_tests.sh --gtest_filter=GamModelGetVersionTest.*` runs one module. You can also run
`./build/gamUnittests` directly. `./build.sh <mode> check` is a shorthand that builds and then runs
`./run_tests.sh`. `./build.sh <mode> install` runs the tests before installing.

## Continuous integration

Pushes and pull requests to `develop` and `master` run GitHub Actions on Ubuntu 24.04 and
macos-latest. The workflow installs the dependencies above, checks out the GoogleTest submodule, and
runs `./build.sh rel`, `./build.sh dbg`, and `./build.sh dbg_asan`, each followed by
`./run_tests.sh`.

## Contributing

See [AGENTS.md](AGENTS.md) for the repository layout, public ABI rules, and the expected
pull-request target.

An optional pre-commit hook formats staged first-party C/C++ files with `.clang-format`.
Install it with `cp scripts/pre-commit.sh .git/hooks/pre-commit && chmod +x .git/hooks/pre-commit`.
Use `git commit --no-verify` to skip the hook. See [AGENTS.md](AGENTS.md) for details.
