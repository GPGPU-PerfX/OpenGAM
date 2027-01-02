# OpenGAM contributor guide

OpenGAM (Open-Source GPU Architecture Model) is a public, from-scratch open-source GPU
architecture model.

It is licensed under the Apache License 2.0.

This file is the working guide for changes in this repository:

- layout
- how to build
- public ABI rules
- review targets

## Layout

- `include/opengam.h` — the public C API. All exported functions are declared here.
  Opaque handles such as `GAMgpu` are grouped in a dedicated section of this header.
- `include/opengam_typedefs.h` — function-pointer types (`PFN_*`) for loading those
  entry points dynamically (for example with `dlopen`).
- `include/opengam_registers.h` — the public register reference: offsets and fields of the
  GPU register space used with `gamGpuReadRegister` and `gamGpuWriteRegister`. It is
  installed, and `opengam.h` does not include it. It is the single definition of each
  caller-visible offset and field; internal bank headers derive from it.
- `src/opengam.cpp` — the shared-library implementation of that ABI.
- `src/util/` — internal utilities: logging, assertions, alignment helpers, and
  `high:low` register-field helpers (`gam_field.h`).
  - Built as the static library `libutil.a` (the archive name follows the platform).
  - Linked privately into `libopengam` and into `gamUnittests`.
  - Headers are not installed.
  - Symbols are not exported from the shared library.
- `src/util/settings/` — the internal process settings manager, part of util.
  - `codegen/settings.json` is the catalog of keys, defaults, ranges, owning modules,
    and `OPENGAM_*` environment names.
  - `codegen/settings_codegen.py` generates `generated/gam_settings_generated.h` and
    `generated/gam_settings_generated.cpp` at configure time.
  - Built as the static library `libsettings.a` on top of `libutil.a`.
  - Linked privately into `libopengam` and into `gamUnittests`.
- `src/core/` — internal process-level core types, including `GlobalManager`, `Gpu`, and
  `GpuRegistry`.
  - Built as the static library `libcore.a` (the archive name follows the platform).
  - Linked privately into `libopengam` and into `gamUnittests`.
  - Headers are not installed.
  - Symbols are not exported from the shared library.
- `src/gpc/` — internal Graphics Processing Cluster type `gam::gpc::Gpc`.
  - Built as the static library `libgpc.a`.
  - Linked privately into `libopengam` and into `gamUnittests`.
  - Headers are not installed.
  - Symbols are not exported from the shared library.
- `src/tpc/` — internal Texture Processing Cluster type `gam::tpc::Tpc`.
  - Built as the static library `libtpc.a`.
  - Linked privately into `libopengam` and into `gamUnittests`.
  - Headers are not installed.
  - Symbols are not exported from the shared library.
- `src/sm/` — internal Streaming Multiprocessor type `gam::sm::Sm` and Cooperative Group
  Array type `gam::sm::Cga`.
  - A `Cga` holds the rank-indexed table of the SMs on which the members of one resident
    cluster run and the cluster barrier state. Remote shared-memory accesses are routed
    through it to the target SM. The CTA distributor owns it and places every member of a
    cluster inside one GPC.
  - Built as the static library `libsm.a`.
  - Linked privately into `libopengam` and into `gamUnittests`.
  - Headers are not installed.
  - Symbols are not exported from the shared library.
- `src/memory/` — internal physical-memory types: `gam::memory::PhysicalMemory`,
  `gam::memory::DeviceMemory`, `gam::memory::L2Cache`, and `gam::memory::Aperture`.
  - Each GPU owns one `PhysicalMemory` object. It owns the device-memory store (flat
    physical address space `[0, size)`, with physical address 0 valid) and holds the
    system-memory bus port (interface storage, 4 KiB request split, optional bus-router callbacks, and host
    callback dispatch).
    `DeviceMemory` is the owned backing store for device memory, not a second access path
    from `Gpu`, `Gmmu`, `CmdProcessor`, or MMIO.
  - When the system-memory port is connected through `gamGpuSetSystemMemoryInterface`,
    reads and writes with a system-memory aperture that miss the PCI fabric go through the embedder callbacks.
    Bus addresses that hit an enabled BAR window are routed by the fabric and do not reach the callbacks.
  - Built as the static library `libmemory.a`.
  - Linked privately into `libopengam` and into `gamUnittests`.
  - Headers are not installed.
  - Symbols are not exported from the shared library.
- `src/bar/` — internal BAR1 / BAR2 window type `gam::bar::Bar`.
  - Each GPU owns BAR1 and BAR2. A BAR holds the committed bind state (mode, TARGET, and
    the page directory aperture and base copied from an instance block on a virtual-mode
    commit) and the BAR size from settings.
  - Virtual mode translates each 4 KiB of a BAR offset through
    `Gmmu::translateFromPageDirectoryBase`, then accesses physical memory by leaf
    aperture. Physical mode treats the BAR offset as a physical address in TARGET.
  - Virtual-mode translations use the GMMU's PDB-tagged TLB. There is no separate BAR TLB yet.
  - A virtual-mode write fails with `GAM_ERROR_NOT_PERMITTED` and writes no byte when any page of the range is
    mapped read-only.
  - Built as the static library `libbar.a`.
  - Linked privately into `libopengam` and into `gamUnittests`.
  - Headers are not installed.
  - Symbols are not exported from the shared library.
- `src/fabric/` — internal PCI fabric type `gam::fabric::PciFabric`.
  - Owned by `GlobalManager`, not by any GPU. Records each registered GPU's BAR1 and BAR2 bus bases and sizes and
    supplies bus-router callbacks used by `PhysicalMemory`.
  - System-memory accesses ask the fabric before the host callback. A hit becomes an inbound BAR access on the target
    GPU. A miss uses the existing host system-memory callback. Loopback to the initiator's own BAR fails. Inbound hits
    disable bus routing on the target for one hop so a system-memory leaf does not re-enter the fabric.
  - Sources live under `src/fabric/` and are compiled into `libcore.a` because the fabric routes into `Gpu`.
  - Headers are not installed.
  - Symbols are not exported from the shared library.
- `src/gmmu/` — internal GPU Memory Management Unit types, including
  `gam::gmmu::Gmmu` and `gam::gmmu::Tlb`.
  - The GMMU is a page-table walker. It keeps no page-table root of its own and holds a
    non-owning pointer to the GPU's PhysicalMemory. The walker reads each level through
    that PhysicalMemory using the level's own aperture. An invalid PDE, a clear PTE valid
    bit, or a failed physical read returns `GAM_ERROR_NOT_MAPPED`. A peer PTE is decoded
    then rejected with `GAM_ERROR_INVALID_VALUE` until a peer path exists.
  - `walkFromPageDirectoryBase` walks from a given page directory base without the
    TLB. `translateFromPageDirectoryBase` looks up the TLB first and walks on a miss.
    BAR windows and channels use that translate path.
  - Every translate names an `AccessType` (`Read` or `Write`). After the lookup or walk,
    the private `checkPageAccess` checks it against the leaf PTE attributes on both the
    TLB hit and miss paths. Only the read-only attribute is enforced: a write to a
    read-only page returns `GAM_ERROR_NOT_PERMITTED`, and the translation is still cached.
    Directory-entry attribute bits are ignored. Privileged, atomic-disabled, uncached,
    access-counting-disabled, and memory kind are decoded into `PageAttributes` and cached
    in the TLB but not checked.
  - Each GMMU owns a `FaultBuffer` with two register-controlled rings (non-replayable and
    replayable). When a caller supplies a fault-client context and the non-replayable ring
    is enabled, an unmapped or read-only violation appends a 32-byte fault entry through
    BAR2 virtual translation. Ring bases are BAR2 virtual addresses. Existing synchronous
    error codes and channel `setFaulted` remain. An MMU fault also stops scheduling of the
    faulting channel's TSG until unbind or reset.
  - `gam_instance_block.h` defines the 4 KiB instance-block format (the hardware
    layout,
    with the channel host state in bytes 0x000 to 0x1FF
    and the page directory base at byte 0x200) and
    `gam_page_table.h` the page-table format. Both are internal and are not
    installed. `readInstanceBlockPageDirectoryBase` reads and checks the page
    directory base of an instance block; the BUS bank and the command processor
    share it.
  - Each GMMU owns one shared TLB tagged by page-directory identity (aperture
    and page-directory physical address) plus virtual page. A TLB hit returns
    the cached leaf page plus the page offset. A miss walks the page tables and
    fills the TLB on success. The TLB is not coherent with device-memory
    page-table writes. After a page-table change, software must invalidate
    through the MMU registers, or a later translate may return a stale
    translation.
  - Built as the static library `libgmmu.a`.
  - Linked privately into `libopengam` and into `gamUnittests`.
  - Headers are not installed.
  - Symbols are not exported from the shared library.
- `src/cp/` — internal command-processor types, including
  `gam::cp::CmdProcessor` and `gam::cp::Channel`.
  - The command processor is owned by a GPU and owns 32 channel slots, channel IDs
    0 through 31. It binds channels by decoding a runlist from device memory
    (`submitRunlist`), stores each channel's USERD address from the runlist entry,
    marks channels pending on doorbells, and on a doorbell (or after a successful
    submit for already-pending channels) fetches GPFIFO entries and decodes
    push-buffer methods. Host methods implemented today are SET_OBJECT (binds the
    copy-engine or compute class on subchannels 0 through 4), NOP, WFI, semaphore
    address and payload, semaphore release, and memory-operation words A through D
    (TLB invalidate, targeted TLB invalidate, and memory barrier, which is a no-op).
    WFI is also a no-op. Engine methods on subchannels 0 through 4 are forwarded to the
    GPU's copy engine or compute engine according to the subchannel class binding.
    Scheduling a validated compute grid queues it for the GPU worker thread; completion
    semaphores are written after that worker finishes the grid. A channel stopped on an
    unsatisfied Host semaphore acquire is retried by the GPU worker without requiring another
    doorbell or runlist submit, including when the semaphore is later written by a compute
    completion release, another engine or Host release, or a host memory write. It translates a
    channel's virtual address through the page directory named by its bound instance block.
  - `gam_runlist.h` defines the internal 16-byte runlist entry format (TSG headers
    and channel entries). `gam_gpfifo.h`, `gam_pushbuffer.h`, and `gam_userd.h`
    define the GPFIFO entry, push-buffer header, and USERD layouts. A runlist holds
    at most 64 entries and at most 32 TSGs.
  - Built as the static library `libcp.a`.
  - Linked privately into `libopengam` and into `gamUnittests`.
  - Headers are not installed.
  - Symbols are not exported from the shared library.
- `src/ce/` — internal copy-engine type `gam::ce::CopyEngine`.
  - Built as the static library `libce.a`.
  - Linked privately into `libopengam` and into `gamUnittests`.
  - Headers are not installed.
  - Symbols are not exported from the shared library.
- `src/compute/` — internal compute-engine type `gam::compute::ComputeEngine`
  and QMD v5.0 decode/validate helpers.
  - The shader shared-memory window is per-channel state set with the
    `SET_SHADER_SHARED_MEMORY_WINDOW_A` and `_B` methods.
  - Built as the static library `libcompute.a`.
  - Linked privately into `libopengam` and into `gamUnittests`.
  - Headers are not installed.
  - Symbols are not exported from the shared library.
- `src/mmio/` — internal register-space types, including `gam::mmio::RegisterFile`,
  `gam::mmio::ChipIdentificationBank`, `gam::mmio::BusBank`, `gam::mmio::MmuBank`, and
  `gam::mmio::RunlistBank`.
  - Each GPU owns one register file, a 16 MiB space of 32-bit registers. It holds a fixed
    bank table sorted by base offset. A bank handles one hardware unit, receives
    bank-relative offsets, and dispatches to named registers; there is no flat backing
    store.
  - Each bank has a handwritten layout header (`gam_reg_mc.h`, `gam_reg_bus.h`,
    `gam_reg_mmu.h`, `gam_reg_runlist.h`, `gam_reg_func.h`) that derives its bank-relative
    offsets from `include/opengam_registers.h`.
  - The register file holds non-owning pointers to the GPU's PhysicalMemory, GMMU,
    command processor, and BAR1 / BAR2 windows. The GMMU, the command processor, and the
    BAR windows must outlive the register file. The function-register bank commits BAR1
    and BAR2 bindings into those BAR objects. The BUS bank holds software scratch
    registers. The MMU bank programs TLB invalidates on the GMMU. The RUNLIST bank
    submits runlists and doorbells to the command processor.
  - Built as the static library `libmmio.a`.
  - Linked privately into `libopengam` and into `gamUnittests`.
  - Headers are not installed.
  - Symbols are not exported from the shared library.
- Internal C++ namespaces mirror the directory layout:
  - `gam::util` in `src/util/`.
  - `gam::util::settings` in `src/util/settings/`.
  - `gam::core` in `src/core/`.
  - `gam::gpc` in `src/gpc/`.
  - `gam::tpc` in `src/tpc/`.
  - `gam::sm` in `src/sm/`.
  - `gam::memory` in `src/memory/`.
  - `gam::gmmu` in `src/gmmu/`.
  - `gam::ce` in `src/ce/`.
  - `gam::compute` in `src/compute/`.
  - `gam::cp` in `src/cp/`.
  - `gam::bar` in `src/bar/`.
  - `gam::fabric` in `src/fabric/`.
  - `gam::mmio` in `src/mmio/`.
  - Test helper types use `tests::helper`, which mirrors `tests/helper/`.
    Those types are not in `gam::`.
  - Each hardware block has its own namespace and directory. The GPC, TPC, SM,
    memory, GMMU, command-processor, and register-space namespaces stay flat; ownership is
    expressed by object membership, not by nested namespaces.
- `opengam.def` — the public export list on Linux (GNU version script).
- `opengam_macos.exports` — the public export list on macOS (ld64 exported-symbols list).
  Names use the leading underscore the Mach-O linker expects.

- `tests/` — unit-test modules, linked into the `gamUnittests` binary.
  - `tests/helper/` holds test-only helpers such as
    `tests::helper::GamTestPageAllocator`, `tests::helper::GamTestPageTableBuilder`, and
    `tests::helper::GamTestInstanceBlock`. Those types live in `tests::helper`,
    which mirrors `tests/helper/`, and are not in `gam::`. Those sources are
    linked into `gamUnittests` only and are not linked into `libopengam`.
  - Public C ABI tests include only the public headers (`opengam.h` /
    `opengam_typedefs.h`).
  - Internal util tests include the headers under `src/util/` and call that library
    directly.
  - Internal settings tests include the headers under `src/util/settings/` and call that
    library directly.
  - Tests that use process-level core types include the headers under `src/core/`.
  - Tests that use GPC, TPC, or SM types include the headers under `src/gpc/`,
    `src/tpc/`, and `src/sm/`.
  - Tests that use device-memory types include the headers under `src/memory/`.
  - Tests that use GMMU types include the headers under `src/gmmu/`.
  - Tests that use command-processor types include the headers under `src/cp/`.
  - Tests that use register-space types include the headers under `src/mmio/`.
- `third_party/googletest-1.17.0.tar.gz` — official GoogleTest v1.17.0 source archive.

- `CMakeLists.txt` — builds `libopengam.so` (soname `libopengam.so.0`) on Linux, and
  `libopengam.dylib` on macOS.
  - Linux and macOS are the only supported platforms for now.
  - `src/util/CMakeLists.txt` builds the internal `util` static library.
  - `src/util/settings/CMakeLists.txt` builds the internal `settings` static library.
  - `src/core/CMakeLists.txt` builds the internal `core` static library.
  - `src/gpc/CMakeLists.txt` builds the internal `gpc` static library.
  - `src/tpc/CMakeLists.txt` builds the internal `tpc` static library.
  - `src/sm/CMakeLists.txt` builds the internal `sm` static library.
  - `src/memory/CMakeLists.txt` builds the internal `memory` static library.
  - `src/gmmu/CMakeLists.txt` builds the internal `gmmu` static library.
  - `src/cp/CMakeLists.txt` builds the internal `cp` static library.
  - `src/bar/CMakeLists.txt` builds the internal `bar` static library.
  - `src/fabric/CMakeLists.txt` exports fabric header include paths; fabric sources are built into `libcore.a`.
  - `src/mmio/CMakeLists.txt` builds the internal `mmio` static library.
  - GoogleTest is extracted into `generated/googletest-1.17.0` and compiled into
    `build/googletest`.
- `build.sh` — the developer build entry point.
- `run_tests.sh` — runs `build/gamUnittests` against the existing `build/` tree.
- `scripts/pre-commit.sh` — optional Git hook that formats staged first-party C/C++
  files with the repository `.clang-format`.
- `scripts/check-clang-format.sh` — check-only formatter used by CI; does not rewrite
  files.
- `.github/workflows/ci.yml` — GitHub Actions builds and tests on Ubuntu 24.04 and
  macos-latest, plus a clang-format check on first-party C/C++.

- `doc/` — project documentation, including the branch and release policy in
  `doc/branch-and-release.md`.

## Building

Clone with `git clone`. Configure will fail with a short message if
`third_party/googletest-1.17.0.tar.gz` is missing.

The supported entry point is `build.sh`, which can be run from any directory.

- A fresh build tree uses the Ninja generator when `ninja` is on PATH.
- `./build.sh clean` is required to switch generators.
- GoogleTest is extracted into `generated/googletest-1.17.0` and compiled into
  `build/googletest` when using the default build directory.
- GoogleTest is not installed with `./build.sh install`.
- The internal `util` static library is also not installed.

Build dependencies are:

- CMake 3.16 or newer
- a C++17 compiler (GCC or Clang)
- Ninja, when using the default generator
- Python 3, used to generate the settings sources from `settings.json`

On Ubuntu: `sudo apt-get install cmake g++ ninja-build python3`.

On macOS: the Xcode Command Line Tools, plus CMake and Ninja (for example
`brew install cmake ninja`).

```bash
./build.sh rel        # Release
./build.sh dbg        # Debug
./build.sh dbg_asan   # Debug with AddressSanitizer and UndefinedBehaviorSanitizer
./build.sh rel install
./build.sh clean        # Remove the build, generated, and ./install directories
```

`install` places headers and the library in `./install` unless an absolute `--prefix=<path>` is
given, for example `./build.sh rel install --prefix=/usr/local`.

- It runs the tests before installing.
- It does not install GoogleTest or the internal `util` static library.

`./build.sh --help` lists the same options.

Equivalent CMake invocation:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

The library is C++17, built with exceptions and RTTI disabled, and with hidden visibility
by default.

Only the symbols named in `opengam.def` or `opengam_macos.exports` are exported.

`dbg` and `dbg_asan` define `OGAM_ENABLE_DEBUG` for the internal util library, which enables
the logging and assertion macros.

In `rel` those macros are compiled out and do not evaluate their arguments.

## Testing

Build first, then run the tests against that `build/` tree:

```bash
./build.sh dbg
./run_tests.sh
```

The same sequence works after `./build.sh rel` or `./build.sh dbg_asan`.

`./run_tests.sh` does not take a build mode and does not rebuild. It runs `build/gamUnittests`.

- If that binary is missing, it exits with a short message to build first.
- Extra arguments are passed through, so `./run_tests.sh --gtest_filter=GamModelGetVersionTest.*`
  runs one module.
- Util coverage lives in `GamUtilAlignTest`, `GamUtilLogTest`, `GamUtilAssertTest`, and
  `GamUtilFieldTest`.
- Init, GPU, settings, and topology coverage lives in `GamInitTest`, `GamGpuTest`,
  `GamGpuRegistryTest`, `GamUtilSettingsLoadTest`, `GamTopologyTest`, `GamGpuTopologyTest`,
  `GamGpuRegistryTopologyTest`, and `GamGpcTpcCreateTest`.
- GMMU coverage lives in `GamGmmuTest`, `GamGmmuWalkTest`, `GamGmmuTlbTest`,
  `GamTlbTest`, `GamGmmuCreateTest`, and `GamGpuRegistryGmmuTest`.
- Device-memory coverage lives in `GamDeviceMemoryTest`,
  `GamDeviceMemoryCreateTest`, and `GamGpuDeviceMemoryTest`.
- Command-processor coverage lives in `GamCmdProcessorTest`,
  `GamCmdProcessorCreateTest`, and `GamGpuRegistryCmdProcessorTest`.
- Copy-engine coverage lives in `GamCopyEngineTest`.
- Runlist register coverage lives in `GamRunlistTest`.
- System-memory bus coverage lives in `GamSystemMemoryInterfaceTest`,
  `GamPhysicalMemoryBusTest`, `GamRunlistSystemMemoryTest`, and
  `GamBarSystemMemoryTest`.
- Register-space coverage lives in `GamRegisterFileTest`, `GamRegisterTest`,
  `GamRegisterInitTest`, and `GamGpuRegistryRegisterFileTest`.
- BAR coverage lives in `GamFunctionBankBarTest`, `GamBarTest`,
  `GamHostWindowInitTest`, and `GamDataPathConcurrencyTest`.
- MMU invalidate coverage lives in `GamMmuInvalidateTest` and
  `GamMmuInvalidateInitTest`.
- Fault-buffer coverage lives in `GamFaultBufferTest`.
- The output destination is selected by `OPENGAM_LOG_FILE` (`stderr`, `stdout`, or a file path).
  The default is both stderr and stdout.
- Accumulated records can be copied with `dumpLogsToMemory` and `dumpLogsToFile`.
- You can also run `./build/gamUnittests` directly.

`./build.sh <mode> check` builds and then runs `./run_tests.sh`.

Pushes and pull requests to `develop` and `master` run `.github/workflows/ci.yml` on Ubuntu 24.04
and macos-latest.

The workflow:

- calls `./build.sh rel`, `./build.sh dbg`, and `./build.sh dbg_asan`, each followed by
  `./run_tests.sh`

## Public ABI

- The ABI is a stable C interface.
- `include/opengam.h` exposes no C++ types.
- C++ exceptions must not cross the ABI boundary.

- Entry points use the `GAMAPI` calling convention, written as
  `GAMresult GAMAPI gamModelGetVersion(int* version)`.
- Function-pointer typedefs use the same order, as in
  `typedef GAMresult GAMAPI (*PFN_gamModelGetVersion_v10)(int* version);`.
- `GAMAPI` is empty on Linux and macOS.

- The numeric values of public `GAMresult` codes match the CUDA driver API
  (`CUresult`) codes of the same meaning.
  - `GAM_SUCCESS` is 0.
  - `GAM_ERROR_INVALID_VALUE` is 1.
  - `GAM_ERROR_OUT_OF_MEMORY` is 2.
  - `GAM_ERROR_NOT_INITIALIZED` is 3.
  - `GAM_ERROR_DEINITIALIZED` is 4.
  - `GAM_ERROR_MAP_FAILED` is 205.
  - `GAM_ERROR_UNMAP_FAILED` is 206.
  - `GAM_ERROR_ALREADY_MAPPED` is 208.
  - `GAM_ERROR_NOT_MAPPED` is 211.
  - `GAM_ERROR_INVALID_HANDLE` is 400.
  - `GAM_ERROR_ILLEGAL_STATE` is 401.
  - `GAM_ERROR_ILLEGAL_ADDRESS` is 700.
  - `GAM_ERROR_MISALIGNED_ADDRESS` is 716.
  - `GAM_ERROR_LAUNCH_FAILED` is 719.
  - `GAM_ERROR_NOT_PERMITTED` is 800.
  - `GAM_ERROR_UNKNOWN` is 999.

- The published entry points are `gamInit`, `gamDeinit`, `gamModelGetVersion`,
  `gamGpuGetCount`, `gamGpuGet`, `gamGpuCreate`, `gamGpuDestroy`,
  `gamGpuReset`, `gamGpuGetAttribute`, `gamGpuReadPhysicalMemory`,
  `gamGpuWritePhysicalMemory`, `gamGpuReadRegister`, `gamGpuWriteRegister`,
  `gamGpuReadBar`, `gamGpuWriteBar`, and `gamGpuSetSystemMemoryInterface`.

- `gamInit(int flags)` loads process settings and applies the log destination.
  It does not register a GPU.
  - `flags` must be 0. Any other value returns `GAM_ERROR_INVALID_VALUE`.
  - The call is idempotent: a second successful call does not reload settings or
    create a GPU.
  - After `gamDeinit`, `gamInit(0)` may be called again.

- `gamDeinit(void)` destroys any remaining registered GPUs and tears down
  settings and logging.
  - The call is idempotent: uninitialized or already deinitialized returns
    `GAM_SUCCESS`.
  - After deinit, APIs that require init return `GAM_ERROR_DEINITIALIZED`.

- `GAMgpu` is an opaque integer handle for one physical GPU (one PCIe function).
  Do not assume the value equals an ordinal or any other visible index. Opaque
  handles are declared together in a dedicated section of `include/opengam.h`.
- `GAM_MAX_GPUS` is 16, the process-wide software cap on registered GPUs.

- `gamGpuGetCount(int* count)` writes the number of registered physical GPUs.
  The count is 0 after initialization until a GPU is created, and may also be 0
  if every GPU has been destroyed while the library is still initialized.
- `gamGpuGet(GAMgpu* gpu, int ordinal)` writes the handle for the GPU at
  `ordinal`.
  - Both require a prior successful `gamInit`.
  - A null out-pointer, or an ordinal outside `0 .. count-1`, returns
    `GAM_ERROR_INVALID_VALUE`.

- `gamGpuCreate(GAMgpu* gpu, int flags)` creates a software GPU at the lowest free slot,
  builds its GPC, TPC, and SM tree from process settings, creates physical memory (device
  store and system-memory bus port) from the process `DeviceMemorySize` setting, creates a
  GMMU, creates a command processor, creates a register file, and writes its handle. This is
  the only way to register a GPU.
  - Requires a prior successful `gamInit`.
  - `flags` must be 0. A null `gpu` is rejected. On failure `*gpu` is not
    written, no GPU is registered, and no handle is consumed.
  - Reaching `GAM_MAX_GPUS` returns `GAM_ERROR_INVALID_VALUE`.
  - An allocation failure returns `GAM_ERROR_OUT_OF_MEMORY`.
  - Destroying every GPU is allowed; the library stays initialized and the
    count may be 0.

- `gamGpuDestroy(GAMgpu gpu)` unregisters and destroys that GPU, its register
  file, its command processor, its GMMU, its physical memory, and its GPC, TPC, and SM
  tree. The handle becomes invalid. Handle value 0, a handle that was never issued, or a
  handle that was already destroyed returns `GAM_ERROR_INVALID_HANDLE`. This does not
  deinitialize the library.

- `gamGpuReset(GAMgpu gpu)` resets that GPU's state. It first restores every register to
  its reset value, then resets the command processor, which unbinds every channel and
  clears every pending doorbell, then clears the GMMU TLB, then resets device memory
  (releases touched pages), and then walks the GPC, TPC, and SM tree, calling `reset()`
  on each node. It does not destroy or rebuild the tree, the physical memory, the command
  processor, the GMMU, or the register file, it does not change the device-memory size or
  topology counts, and it does not clear the system-memory bus port. The object and handle
  remain valid. Handle value 0, a handle
  that was never issued, or a handle that was already destroyed returns
  `GAM_ERROR_INVALID_HANDLE`. Translation state, including TLB contents, is internal and
  is cleared by reset. Channel bindings, pending doorbells, and device-memory contents
  are also internal and are cleared by reset. A valid handle currently returns
  `GAM_SUCCESS`. TODO: Drain and free GPU-owned work through this entry point when the
  GPU model owns outstanding work. This call is not a substitute for `gamGpuDestroy` or
  `gamDeinit`.

- `gamGpuGetAttribute(uint64_t* value, GAMgpuAttribute attribute, GAMgpu gpu)`
  writes a read-only hardware attribute of that GPU into `*value`. Attribute
  values are fixed after the GPU is created. This is a host-side query for
  facts the caller should not have to discover by walking BAR or MMIO; it is
  not a wrapper around registers.
  - `GAM_GPU_ATTRIBUTE_DEVICE_MEMORY_SIZE` (1) is the size in bytes of the
    device physical address space, which starts at physical address 0.
  - Identifier 2 is reserved and is not a queryable attribute. Querying it
    returns `GAM_ERROR_INVALID_VALUE`.
  - `GAM_GPU_ATTRIBUTE_MAX` is 3, the exclusive upper bound of published
    attribute identifiers. It is not itself a queryable attribute.
  - Only `DEVICE_MEMORY_SIZE` is queryable. Control, status, and doorbell
    state is in the register space, not in attributes.
  - A null `value`, or an unknown `attribute` (including identifier 2 and
    `GAM_GPU_ATTRIBUTE_MAX`), returns `GAM_ERROR_INVALID_VALUE`. On
    failure `*value` is not written.

- `gamGpuReadPhysicalMemory(GAMgpu gpu, uint64_t physAddr, void* dst, size_t size)`
  copies `size` bytes from physical address `physAddr` into `dst`.
  `gamGpuWritePhysicalMemory(GAMgpu gpu, uint64_t physAddr, const void* src, size_t size)`
  copies `size` bytes from `src` into physical address `physAddr`. These calls
  access the device physical address space directly; they do not translate
  through the GMMU.
  - The call succeeds only when the entire range
    `[physAddr, physAddr + size)` lies in `[0, memSize)`. A partial
    out-of-range access is rejected in full: the call returns
    `GAM_ERROR_INVALID_VALUE` and does not modify `dst` or device memory.
  - The range check is `physAddr <= memSize && size <= memSize - physAddr`
    and does not compute `physAddr + size`.
  - Accesses may be unaligned and may cross a 4 KiB page boundary. Bytes that
    have not been written read as 0.
  - A zero `size` succeeds when the pointer is non-null and
    `physAddr <= memSize`, and does not access memory. A null pointer returns
    `GAM_ERROR_INVALID_VALUE` regardless of `size`.
  - Physical out-of-range access does not return `GAM_ERROR_NOT_MAPPED`.

- `gamGpuReadRegister(GAMgpu gpu, uint32_t offset, uint32_t* value)` writes the
  32-bit register at byte offset `offset` into `*value`.
  `gamGpuWriteRegister(GAMgpu gpu, uint32_t offset, uint32_t value)` writes
  `value` to that register. Offsets and fields are declared in
  `include/opengam_registers.h`.
  - The register space of each GPU is 16 MiB, offsets 0 through `0xFFFFFC`. The
    size is an internal constant, not a GPU attribute.
  - A null `value`, an offset that is not a multiple of 4, an offset at or above 16 MiB,
    an offset that does not name a register, a write to a read-only register, or a read
    of a write-only register returns `GAM_ERROR_INVALID_VALUE`. On failure `*value` is
    not written and no register changes. No other result code is used for these cases.
  - Reserved bits are ignored on write and read as 0.
  - Every effect of a write completes inside the call, under the GPU mutex.
  - The register space has five banks: the chip identification bank at `0x0000`, with
    the read-only chip identification register `GAM_REG_MC_BOOT_0` at offset 0; the
    BUS bank at `0x1000`, with 64 read-write software scratch registers
    `GAM_REG_BUS_SW_SCRATCH(i)` at `0x1100 + 4 * i` that reset to 0 (`0x1000` through
    `0x10FC` do not name registers); the MMU bank at `0x2000`, with
    `GAM_REG_MMU_INVALIDATE_PDB_LO` (`0x2000`), `GAM_REG_MMU_INVALIDATE_PDB_HI`
    (`0x2004`), `GAM_REG_MMU_INVALIDATE_VA_LO` (`0x2008`),
    `GAM_REG_MMU_INVALIDATE_VA_HI` (`0x200C`), and `GAM_REG_MMU_INVALIDATE` (`0x2010`);
    the RUNLIST bank at `0x3000`, described below; and the function-register window at
    `0x00B80000`, with BAR1 bind registers `GAM_REG_FUNC_BAR1_BIND_LO` (`0x00B80F60`) and
    `GAM_REG_FUNC_BAR1_BIND_HI` (`0x00B80F64`), and BAR2 bind registers
    `GAM_REG_FUNC_BAR2_BIND_LO` (`0x00B80F70`) and `GAM_REG_FUNC_BAR2_BIND_HI`
    (`0x00B80F74`). The function-register window base is the published function-register
    physical offset of this GPU class in the BAR0 register space.
    Writes to the page-directory and virtual-address registers only stage values. A
    write that sets `GAM_REG_MMU_INVALIDATE_TRIGGER` (bit 0) completes the invalidate
    in the same call, then the trigger bit reads 0. `ALL_VA` (bit 1) skips the staged
    virtual address; `ALL_PDB` (bit 2) skips the staged page directory; both bits
    together flush the entire TLB. When `ALL_VA` is 0, exactly one 4 KiB page is
    invalidated. `ACK` (bits 4:3) accepts only
    `GAM_REG_MMU_INVALIDATE_ACK_POLL_TRIGGER` (0). The page-directory aperture field is bit 1
    only (0 device memory, 1 system memory); bit 0 is reserved. Coherent and non-coherent
    system-memory roots share one TLB identity. A failed trigger returns
    `GAM_ERROR_INVALID_VALUE`, leaves the TLB unchanged, and leaves the last committed control
    word unchanged.
  - The RUNLIST bank holds, in address order, `GAM_REG_RUNLIST_SUBMIT_BASE_LO`
    (`0x3000`, APERTURE 1:0, PTR 31:8 = runlist physical address >> 8),
    `GAM_REG_RUNLIST_SUBMIT_BASE_HI` (`0x3004`, address bits 63:32),
    `GAM_REG_RUNLIST_SUBMIT` (`0x3008`, LENGTH 15:0, OFFSET 31:16), read-only
    `GAM_REG_RUNLIST_SUBMIT_INFO` (`0x300C`, PENDING 15:15), and write-only
    `GAM_REG_RUNLIST_DOORBELL` (`0x3010`, CHANNEL_ID 11:0, FUNCTION_ID 21:16). The base
    registers only stage values. Writing `SUBMIT` is the trigger: it decodes the whole
    runlist of 16-byte TSG headers and channel entries, then binds every listed channel
    to its instance block and unbinds every other channel, in the same call, so
    `SUBMIT_INFO.PENDING` always reads 0. LENGTH 0 unbinds every channel. The submit-base
    aperture accepts 0 (device memory), 2 (coherent system memory), and 3 (non-coherent
    system memory). OFFSET must be 0. Channel-entry instance-block apertures 0 and 1 are
    device memory (value 1 is a hardware alias), and 2 and 3 are system memory. Channel-entry
    USERD apertures accept 0, 2, and 3; value 1 is rejected. Instance-block page-directory
    apertures 0, 2, and 3 are accepted at translate time (1 unbinds). A rejected submit returns
    `GAM_ERROR_INVALID_VALUE`,
    changes no binding, and keeps the last submitted `SUBMIT` value and the staged base. A
    submit does not read instance blocks; a channel reads its page directory base from its
    instance block each time it translates. A doorbell
    write marks the channel pending, even when it is unbound; CHANNEL_ID above 31 or a
    nonzero FUNCTION_ID is rejected. Pending survives submits and is cleared only by
    reset.
  - `GAM_REG_MC_BOOT_0` fields are architecture (28:24), implementation
    (23:20), major revision (7:4), and minor revision (3:0). The value is
    fixed when the GPU is created and is not changed by reset.
  - Offsets are OpenGAM's own and are not the register layout of another GPU.
    New registers are added without changing the offset or the fields of an
    existing register.

- `gamGpuCreate`, `gamGpuDestroy`, `gamGpuReset`, `gamGpuGetAttribute`,
  `gamGpuReadPhysicalMemory`, `gamGpuWritePhysicalMemory`, `gamGpuReadRegister`,
  `gamGpuWriteRegister`, `gamGpuReadBar`, `gamGpuWriteBar`, and
  `gamGpuSetSystemMemoryInterface` return `GAM_ERROR_NOT_INITIALIZED` or
  `GAM_ERROR_DEINITIALIZED` under the same conditions as `gamGpuGetCount` and `gamGpuGet`. An
  invalid handle, including handle value 0, a handle that was never issued, or a handle that
  was already destroyed, returns `GAM_ERROR_INVALID_HANDLE`.

- BAR1 and BAR2 are bound with the function-register bank bind registers.
  - Shared `BIND_LO` fields are `PENDING` (0:0, read-only, always 0 after a write returns),
    `OUTSTANDING` (1:1, read-only, always 0 after a write returns), `MODE` (9:9, 0 physical,
    1 virtual), `TARGET` (11:10, 0 = device memory, 2 = coherent system memory, 3 =
    non-coherent system memory), and `PTR` (31:12, instance block address bits 31:12).
    BAR1 `BIND_HI` holds address bits 63:32. BAR2 `BIND_HI` holds address bits 51:32
    (20 bits); bits above that are ignored and read back as 0.
  - A write to `BIND_LO` only stages it. A write to `BIND_HI` commits the staged
    `BIND_LO` with the written `BIND_HI` inside the same call.
  - A physical-mode commit always succeeds when `TARGET` is valid and does not read the
    instance block. Physical mode is the reset state. Later `gamGpuReadBar` /
    `gamGpuWriteBar` calls treat the BAR offset as a physical address in `TARGET`.
  - A virtual-mode commit reads the 4 KiB, 4 KiB aligned instance block from the aperture
    named by `TARGET`. System-memory instance blocks require a connected system-memory
    bus. The instance block uses the hardware layout: its page directory base is at word
    128. The word at byte 0x200 holds the page directory aperture (1:0; 0 = device memory, 1 =
    invalid/unbind, 2/3 = system memory), `USE_VER2_PT_FORMAT` (10:10, must be 1), and page
    directory bits 31:12; the word at byte 0x204 holds page directory bits 63:32.
    `USE_VER2_PT_FORMAT` selects OpenGAM's own four-level, 48-bit format of 4 KiB pages.
    All other bytes are reserved and ignored, including the channel host state in bytes
    0x000 to 0x1FF, the volatile bit (2), the fault-replay bits (4 and 5), the
    big-page-size bit (11), and the subcontext page directory bases from byte 0x298. An
    all-zero instance block does not set `USE_VER2_PT_FORMAT`, so it is rejected.
  - A rejected bind target, page-directory aperture 1, an instance block without
    `USE_VER2_PT_FORMAT`, or a device-memory instance block or device-memory page directory
    that does not lie entirely in device memory, fails the commit with
    `GAM_ERROR_INVALID_VALUE`. `BIND_HI` and the committed binding do not change; the
    staged `BIND_LO` keeps its value.
  - A successful virtual-mode commit copies the page directory aperture and base. A later
    change to the instance block takes effect only at the next successful commit.
  - TODO: Allow a virtual-mode bind that names an invalid instance block to succeed and
    fail later accesses, matching the hardware unreachable-BAR idiom.

- `gamGpuReadBar(GAMgpu gpu, GAMbar bar, uint64_t offset, void* dst, size_t size)` and
  `gamGpuWriteBar(GAMgpu gpu, GAMbar bar, uint64_t offset, const void* src, size_t size)`
  access a BAR memory window by offset. `bar` must be `GAM_BAR_1` or `GAM_BAR_2`.
  - A null pointer or an unknown `bar` returns `GAM_ERROR_INVALID_VALUE` regardless of
    `size`.
  - `[offset, offset + size)` must lie in the BAR size. Otherwise the call returns
    `GAM_ERROR_INVALID_VALUE`.
  - In virtual mode every page is translated from the committed page directory base before
    any byte is copied. A page that does not translate returns `GAM_ERROR_NOT_MAPPED` and
    changes neither the destination nor memory. A write to a range with any read-only page
    returns `GAM_ERROR_NOT_PERMITTED` and writes no byte; reads of read-only pages succeed.
    System-memory leaves are allowed and go through the system-memory bus port.
  - In physical mode the offset is a physical address in the committed `TARGET` aperture.
  - Virtual-mode accesses use the PDB-tagged TLB. After a page-table change, software must
    invalidate through the MMU registers, or a later access may return a stale
    translation. There is no separate BAR TLB yet.
  - A zero `size` succeeds without accessing memory when the pointer is non-null and
    `offset` is within the BAR size.

- `gamGpuSetSystemMemoryInterface(GAMgpu gpu, const GAMsystemMemoryInterface*
  systemMemoryInterface, uint32_t flags)` connects or disconnects the system-memory bus of
  one registered GPU.
  - `flags` must be 0. Any other value returns `GAM_ERROR_INVALID_VALUE` and leaves the
    existing port unchanged.
  - A non-null `systemMemoryInterface` is copied by value. Both `read` and `write` must be
    non-null; otherwise the call returns `GAM_ERROR_INVALID_VALUE` and leaves the existing
    port unchanged. `userData` is returned to the callbacks unchanged.
  - A null `systemMemoryInterface` disconnects the port.
  - There is no interface that registers host memory regions. Mapping bus addresses to host
    memory belongs to the embedder.
  - OpenGAM calls the callbacks from the thread that entered the library, or from the GPU worker thread that executes queued compute grids and retries Host semaphore acquires, while holding the
    per-GPU lock. Each request has `size` greater than 0, does not cross a 4 KiB bus-address
    boundary, and passes `accessFlags` of 0 or `GAM_SYSTEM_MEMORY_ACCESS_NONCOHERENT`.
  - Callbacks must not call any OpenGAM function. Any non-`GAM_SUCCESS` return is a bus
    failure. A data-path access with no connected port, or with a failing callback, returns
    `GAM_ERROR_NOT_MAPPED`. Submit and bind paths that need the bus and fail return
    `GAM_ERROR_INVALID_VALUE`.
  - `gamGpuReset` keeps the port. `gamGpuDestroy` drops it.
  - `GAM_SYSTEM_MEMORY_ACCESS_NONCOHERENT` (bit 0) is the only defined access flag. Coherent
    and non-coherent accesses behave the same inside OpenGAM except for the flag passed to
    the callback.

- `gamModelGetVersion` stays callable without `gamInit` and after `gamDeinit`.
- It writes a packed version of `(1000 * major + 10 * minor)`.
- The current model version is 0.3, which is 30.
- A null out-pointer returns `GAM_ERROR_INVALID_VALUE`.

- Process settings come from catalog defaults, then `gamModelSettings.cfg`, then
  `OPENGAM_*` environment variables.
- If `OPENGAM_SETTINGS_FILE` is set to a valid path, that file is used.
  Otherwise the file is `OPENGAM_CONFIG_DIR` (default `/etc/perfx`) plus
  `/gamModelSettings.cfg`.
- A missing configuration file is not an error.
- Unknown or invalid keys are reported and skipped.
- Topology counts are process settings, not public ABI constants, and are not
  `GAM_MAX_GPUS`.
  - Configuration keys: `GpcCount`, `TpcCountPerGpc`, and `SmCountPerTpc`.
  - Environment variables: `OPENGAM_GPC_COUNT`, `OPENGAM_TPC_COUNT_PER_GPC`, and
    `OPENGAM_SM_COUNT_PER_TPC`.
  - Catalog defaults are 1, 1, and 1, which builds one GPC with one TPC and one
    SM.
  - Internal software caps, not declared in `include/opengam.h`, are 32 GPCs
    per GPU, 16 TPCs per GPC, and 16 SMs per TPC.
  - A valid value is in `[1, cap]`. `0` or a value above the cap is invalid and
    is skipped at load.
- Device-memory capacity is a process setting, not a public ABI constant.
  - Configuration key: `DeviceMemorySize`, in bytes.
  - Environment variable: `OPENGAM_DEVICE_MEMORY_SIZE`.
  - The catalog default is 1 GiB (`1024 * 1024 * 1024` bytes).
  - A valid value is a multiple of 4 KiB in the range 256 MiB through 141 GiB
    inclusive. Other values are invalid and are skipped at load.
  - The size is read from process settings when a GPU is created and is fixed
    for that GPU's device memory.
- BAR1 and BAR2 sizes are process settings, not public ABI constants.
  - Configuration keys: `Bar1Size` and `Bar2Size`, in bytes.
  - Environment variables: `OPENGAM_BAR1_SIZE` and `OPENGAM_BAR2_SIZE`.
  - Catalog defaults are 256 MiB for BAR1 and 32 MiB for BAR2.
  - A valid value is a power of two and a multiple of 4 KiB in the range 4 KiB through
    64 GiB inclusive. Other values are invalid and are skipped at load.
  - The sizes are read from process settings when a GPU is created and are fixed for that
    GPU's BAR windows. They are queryable with `GAM_GPU_ATTRIBUTE_BAR1_SIZE` and
    `GAM_GPU_ATTRIBUTE_BAR2_SIZE`.
- OpenGAM does not expose public GPC, TPC, SM, GMMU, address-space, TLB,
  command-processor, channel, or device-memory handles, and it does not provide a
  public map, unmap, page-table-root, translate, or TLB invalidate ABI. Inbound BAR
  access goes through `gamGpuReadBar` / `gamGpuWriteBar` after a function-register bind.
  Channels are bound only through runlists submitted with the RUNLIST registers.
- `gamGpuCreate` builds a uniform tree: every GPC has the same TPC count, and
  every TPC has the same SM count.
- `gamGpuCreate` also creates one physical-memory object, one GMMU under the
  GPU, one command processor, BAR1 and BAR2 windows, and one register file. The GMMU is a page-table walker
  that keeps no page-table root of its own; every walk starts from a page directory
  base read from an instance block. Each GMMU owns one shared TLB tagged by page-directory identity
  (aperture and page-directory physical address) plus virtual page. It has 8
  sets and 4 ways. The set index is virtual address bits 14:12. These capacities
  are internal constants, not process settings, and are not declared in
  `include/opengam.h`. A hit returns the cached leaf physical page plus the page
  offset. A miss walks the page tables and, on success, fills the TLB.
  Replacement in a full set is deterministic FIFO per set. A hit does not update
  replacement state. A fill of an existing `(page-directory identity, virtual
  page)` updates the leaf physical page in place and does not update replacement
  state.
- The TLB is not coherent with device-memory page-table writes. After a page-table
  change made through `writeTableEntry` or a direct device-memory write, software must
  invalidate through the MMU registers, or a later translate may return a stale
  translation. Submitting a runlist, rebinding a channel, or rewriting an instance block
  does not invalidate the TLB; a later lookup under a reused page-directory identity may
  stay stale until software invalidates through the MMU registers. A full TLB shootdown
  clears every entry and leaves device memory unchanged. It is not a GPU reset. OpenGAM
  does not expose a public TLB handle or a `gamMmu*` invalidate ABI; callers program
  invalidates with `gamGpuWriteRegister`.
- The command processor owns 32 channels per GPU. A channel is bound when the
  last successful runlist lists it, and holds the physical address of its instance
  block. Translation for a channel reads the page directory base from that instance
  block on every call, as a context load would, and then calls the GMMU translate
  path. An unbound channel, an out-of-range virtual address, or an instance block
  that fails the instance-block checks returns `GAM_ERROR_INVALID_VALUE`. Several
  channels may share one instance block. The internal caps, not declared in
  `include/opengam.h`, are 32 channels, 32 TSGs, and 64 runlist entries per GPU.
- Physical address 0 is a valid page directory base and a valid device-memory
  address; it is not an identity-map sentinel and is not used to mean "unset".
- Device memory is a flat physical address space `[0, size)`. Any in-range
  physical address may be read or written. Out-of-range accesses fail. OpenGAM
  does not allocate or free device-memory pages; software chooses physical
  addresses and writes page tables through the read and write interfaces.
- The walker reads 8-byte, 8-byte-aligned entries through PhysicalMemory using each
  level's own aperture. A clear PDE aperture, a clear PTE valid bit, or a failed physical
  read returns `GAM_ERROR_NOT_MAPPED`. A peer PTE returns `GAM_ERROR_INVALID_VALUE`.
- OpenGAM uses a 48-bit virtual address and a 4-level, 4 KiB page table:
  - Level 0 (root): VA bits 47:39
  - Level 1: bits 38:30
  - Level 2: bits 29:21
  - Level 3 (leaf PTE): bits 20:12
  - Page offset: bits 11:0
- Each PDE is a 64-bit entry: bits 2:1 are the aperture (0 invalid, 1 device memory, 2
  coherent system memory, 3 non-coherent system memory); bits 51:12 are the next table
  page address. PDE validity is the aperture, not a separate valid bit.
- Each PTE is a 64-bit entry: bit 0 is valid; bits 2:1 are the aperture (0 device memory, 1
  peer, 2 coherent system memory, 3 non-coherent system memory); bits 51:12 are the leaf
  page address; bits 63:61 are the peer ID when the aperture is peer and are ignored until
  a peer path exists.
- The number of page-table pages is limited only by the GPU's device-memory
  capacity. That capacity is not declared in `include/opengam.h`.
- `gamGpuDestroy` and `gamDeinit` destroy the register file, the tree, the
  command processor, the GMMU, and the physical memory with the GPU.
- `gamGpuReset` first calls `reset()` on the register file, then on the
  command processor, then on the GMMU, then on device memory, and then on each GPC, TPC, and SM. The
  command-processor reset unbinds every channel and clears every pending doorbell.
  The GMMU reset clears the TLB. The device-memory reset releases touched pages.
  Reset does not destroy or rebuild the tree, the physical memory, the command
  processor, the GMMU, or the register file, it does not change the device-memory size or
  topology counts, and it does not clear the system-memory bus port.
- The register file is created after the command processor, because register
  banks control the other units, and is reset before them. Its reset returns the host
  window to physical mode before device memory is cleared.

## Calling contract

### Process-wide serialization

- The `GlobalManager` mutex serializes `gamInit`, `gamDeinit`, `gamGpuCreate`,
  `gamGpuDestroy`, `gamGpuReset`, `gamGpuGetCount`, and `gamGpuGet`, and every
  access to the GPU registry, including the handle lookup used by
  `gamGpuGetAttribute`, `gamGpuReadPhysicalMemory`, `gamGpuWritePhysicalMemory`,
  `gamGpuReadRegister`, `gamGpuWriteRegister`, `gamGpuReadBar`, `gamGpuWriteBar`, and
  `gamGpuSetSystemMemoryInterface`.
- The logger has its own mutex. Log callbacks must not log, because the logger
  holds its mutex around the callback. System-memory callbacks must not call any OpenGAM
  function, because the per-GPU mutex is already held.

### GPU lifetime

- The caller guarantees that no other call is in flight on a GPU while that GPU
  is destroyed or reset, and that no call is in flight on any GPU during
  `gamDeinit`.
- Under that guarantee, a GPU resolved from its handle stays valid for the
  duration of the caller's use. OpenGAM does not reference-count GPU objects.

### Locks

- Each GPU has a non-recursive mutex, taken once at the GPU boundary on each
  of `gamGpuGetAttribute`, `gamGpuReadPhysicalMemory`, `gamGpuWritePhysicalMemory`,
  `gamGpuReadRegister`, `gamGpuWriteRegister`, `gamGpuReadBar`, `gamGpuWriteBar`,
  `gamGpuSetSystemMemoryInterface`, and `gamGpuReset`. Components take no locks of their
  own. A BAR bind commit and its instance-block read complete inside one
  `writeRegisterLocked` critical section. System-memory bus callbacks run under that same
  per-GPU lock.
- Internal paths that already hold the GPU mutex use the `Locked` suffix, never
  `Held`. `*Locked` paths must not take the same mutex again.
- Lock order is the `GlobalManager` mutex, then the per-GPU mutex, then the
  logger mutex. Data-path entry points release the `GlobalManager` mutex
  before taking the per-GPU mutex. Only `gamGpuReset` holds the
  `GlobalManager` mutex when it takes the per-GPU mutex. `gamGpuDestroy` and
  `gamDeinit` do not take the per-GPU mutex.
- No path takes the `GlobalManager` mutex while holding a per-GPU mutex. No
  path holds two per-GPU mutexes at once.
- The logger mutex is a leaf: a holder must not take another lock, and a log
  callback must not log.

### Components

- `Gmmu`, `Tlb`, `PhysicalMemory`, `CmdProcessor`, and `RegisterFile` and its banks take no
  locks. They rely on the caller and on the GPU that owns them for serialization.
- OpenGAM does not share one GPU across processes.

When adding a new public function, do all of the following in the same change:

1. Declare it in `include/opengam.h`.
2. Implement it in the library.
3. Add its name to the `global:` list in `opengam.def` and as `_<function>` in
   `opengam_macos.exports`.
4. Add a versioned `PFN_<function>_v<version>` typedef plus a `PFN_<function>` latest-version
   macro in `include/opengam_typedefs.h`.

The `<version>` suffix is the packed model version that introduced the signature.

When adding a new opaque handle type, declare it in the opaque-handle section of
`include/opengam.h`. Do not place handle typedefs in `include/opengam_typedefs.h`.

Do not change the meaning of existing symbols, result codes, or the version encoding.

- Public comments, commit messages, and documentation must stay self-contained.
- Do not describe this tree in terms of any private project.

## Branches and pull requests

- Ordinary work lands on `develop` after review.
- `master` is the release branch.
- Do not open ordinary feature pull requests against `master`.
- Do not force-push `develop` or `master`.

The full policy is in [doc/branch-and-release.md](doc/branch-and-release.md).

- Prefer a clear, minimal change in each pull request.
- Keep comments complete enough that the public header and export list can be read without the
  implementation in hand.

## Writing

First-party markdown in this repository is wrapped at 100 character columns.

This applies to:

- `AGENTS.md`
- `README.md`
- other first-party `*.md` files at the repository root or under `doc/` and `.github/`

Wrap prose at a word boundary at or before column 100.

- Do not wrap `LICENSE` or files under `third_party/`.
- Do not break URLs.
- A line may exceed 100 characters when a URL, a table row, or a fenced code line cannot be
  wrapped without breaking it.

Agents must keep this wrap when they edit or add first-party markdown.

Commit and pull-request titles are descriptive.

- Do not use bracket tags such as `[feature]` or `[bugfix]`.

Commit and pull-request message bodies are wrapped at 100 character columns.

First-party C and C++ is formatted with the `.clang-format` at the repository
root.

- The column limit is 120 characters for both code and comments.
- This includes Doxygen comments in public and internal headers.
- Wrap comment prose at a word boundary at or before column 120.
- Leave a short comment that already fits on one line as a single line.
- Do not break URLs.
- Pointer stars attach to the type, as in `void*` and `int*`.
- Do not format files under `third_party/`.

In first-party C++ class and struct declarations:

- Every member variable has exactly one clear comment line immediately above the
  declaration, then a blank line after the declaration.
- Every member-function declaration is documented the same way: one clear comment
  line immediately above the declaration, then a blank line after it.
- Those comments are English and factual. Do not put the comment on the same line
  as the declaration.

Do not use C++ `friend` declarations.

- A class must not grant another class or function access to its private or
  protected members with `friend`.
- If a class has a static `create` factory, keep the constructor private and
  make the factory public so callers do not need friend access.

First-party comments and documentation must use official wording.

- Do not use informal development-phase terms such as "this cut".
- When later work needs to be noted, use a TODO comment.

In first-party C++ interface function definitions that return or thread a
`GAMresult`:

- Declare a single `GAMresult result = GAM_SUCCESS;` at the start of the
  function and reuse it.
- Do not introduce additional `GAMresult` locals such as `initResult` or
  `createResult`.
- Do not use `const` if the variable is reassigned.
- Do not put a blank line between an assignment to `result` and the
  immediately following `if` that uses it.

Internal APIs that can fail should return `GAMresult`.

- Object outputs use a `T**` out-parameter named with a leading `p`, such as
  `ppGpu`.

Every layer's error-return path emits `GAM_LOG_ERROR` at that layer, even if a
caller or callee will also log the same failure. The log must show which
location and which step failed.

- Do not suppress an upper-layer log to avoid duplicates.
- A single function emits one `GAM_LOG_ERROR` for a given error-return path.
- The message is one fluent, lowercase sentence that describes the failed
  operation of that interface, followed by `result=%d`.
- Do not branch on the error code to choose the message. The result value
  already distinguishes the cause.
- Warn-and-continue conditions use `GAM_LOG_WARN`.
- A missing settings file is not an error and stays silent.
- Do not log logger-internal failures through the logger.
- `GAM_LOG_*` macros are compiled out in `rel`. Return codes remain the contract.

A pre-commit hook in `scripts/pre-commit.sh` formats staged first-party C/C++ files
with that style and re-stages them so the commit contains the formatted result.
`scripts/check-clang-format.sh` is the check-only counterpart used by CI: it runs
`clang-format --dry-run --Werror` on every tracked first-party C/C++ file and does not
rewrite anything. Files under `third_party/` are skipped in both scripts.

Install it once with:

```bash
cp scripts/pre-commit.sh .git/hooks/pre-commit && chmod +x .git/hooks/pre-commit
```

The hook leaves files under `third_party/` unchanged. Use `git commit --no-verify` to
skip it. If `clang-format` or `.clang-format` is missing, the hook prints a warning
and continues without formatting.

Pointer names follow the role of the declaration.

- Public C ABI functions use ordinary parameter names, such as `int* version`.
- The definition of a public C ABI function must use the same parameter names as
  the public header.
- In internal headers and their implementations, pointer parameters and pointer
  variables take a leading `p`, such as `pPath`, `pSize`, `pBuffer`, and
  `pCallback`.
- This applies to raw pointers (`const char*`, `void*`, `FILE*`, `std::size_t*`)
  and to function pointers.
- A stack array such as `char path[PATH_MAX]` keeps a name without the `p`
  prefix.
- Unit tests may keep local names unless they must match an internal
  declaration.

Name prefixes follow the role of the identifier.

- Environment variables use the `OPENGAM_` prefix, e.g. `OPENGAM_LOG_FILE`.
- CMake options use the `OGAM_` prefix, e.g. `OGAM_ENABLE_SANITIZERS`.
- The Debug-config compile definition for the internal util library is `OGAM_ENABLE_DEBUG`.
- Macros and other identifiers in code, including internal ones, use the `GAM_`
  prefix, e.g. `GAMAPI`, `GAM_LOG_*`, and `GAM_ASSERT`.

In library `.cpp` files, place a 120-character `//` line of `=` characters,
with a blank line before it, in front of each function definition.
