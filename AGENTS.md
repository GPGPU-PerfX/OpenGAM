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
- `src/opengam.cpp` — the shared-library implementation of that ABI.
- `src/util/` — internal utilities: logging, assertions, and alignment helpers.
  - Built as the static library `libutil.a` (the archive name follows the platform).
  - Linked privately into `libopengam` and into `gamUnittests`.
  - Headers are not installed.
  - Symbols are not exported from the shared library.
- `src/util/settings/` — the internal process settings manager, part of util.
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
- `src/sm/` — internal Streaming Multiprocessor type `gam::sm::Sm`.
  - Built as the static library `libsm.a`.
  - Linked privately into `libopengam` and into `gamUnittests`.
  - Headers are not installed.
  - Symbols are not exported from the shared library.
- `src/memory/` — internal device physical memory type `gam::memory::DeviceMemory`.
  - Each GPU owns one device-memory object, a flat physical address space
    `[0, size)`. Physical address 0 is valid.
  - Built as the static library `libmemory.a`.
  - Linked privately into `libopengam` and into `gamUnittests`.
  - Headers are not installed.
  - Symbols are not exported from the shared library.
- `src/gmmu/` — internal GPU Memory Management Unit types, including
  `gam::gmmu::Gmmu`, `gam::gmmu::AddressSpace`, and `gam::gmmu::Tlb`.
  - The GMMU is a page-table walker. It owns 16 internal address spaces
    (ASIDs 0 through 15) and holds a non-owning pointer to the GPU's device
    memory. The walker reads page-table entries from that memory by physical
    address.
  - Each GMMU owns one shared ASID-tagged TLB. A TLB hit returns the cached
    leaf page plus the page offset. A miss walks the page tables and fills
    the TLB on success. The TLB is not coherent with device-memory
    page-table writes. After a page-table change, software must invalidate,
    or a later translate may return a stale translation.
  - Built as the static library `libgmmu.a`.
  - Linked privately into `libopengam` and into `gamUnittests`.
  - Headers are not installed.
  - Symbols are not exported from the shared library.
- `src/cp/` — internal command-processor types, including
  `gam::cp::CmdProcessor`, `gam::cp::Context`, and `gam::cp::Channel`.
  - The command processor is owned by a GPU. It creates contexts bound to
    GMMU address spaces and channels that inherit a context's ASID.
  - A context is bound to one internal ASID in the range 0 through 15.
    Creating a 17th context fails. A GPU may have at most 32 channels.
  - Built as the static library `libcp.a`.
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
  - `gam::cp` in `src/cp/`.
  - Test helper types use `tests::helper`, which mirrors `tests/helper/`.
    Those types are not in `gam::`.
  - Each hardware block has its own namespace and directory. The GPC, TPC, SM,
    memory, GMMU, and command-processor namespaces stay flat; ownership is
    expressed by object membership, not by nested namespaces.
- `opengam.def` — the public export list on Linux (GNU version script).
- `opengam_macos.exports` — the public export list on macOS (ld64 exported-symbols list).
  Names use the leading underscore the Mach-O linker expects.

- `tests/` — unit-test modules, linked into the `gamUnittests` binary.
  - `tests/helper/` holds test-only helpers such as
    `tests::helper::GamTestPageAllocator`. Those types live in `tests::helper`,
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
- `third_party/googletest` — official GoogleTest v1.17.0, checked out as a git submodule.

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
  - GoogleTest is compiled into the CMake build directory (`build/googletest` by default).
- `build.sh` — the developer build entry point.
- `run_tests.sh` — runs `build/gamUnittests` against the existing `build/` tree.
- `scripts/pre-commit.sh` — optional Git hook that formats staged first-party C/C++
  files with the repository `.clang-format`.
- `.github/workflows/ci.yml` — GitHub Actions builds and tests on Ubuntu 24.04 and macos-latest.

- `doc/` — project documentation, including the branch and release policy in
  `doc/branch-and-release.md`.

## Building

Clone with `git clone --recurse-submodules`, or run `git submodule update --init`
after a plain clone.

Configure will fail with a short message if `third_party/googletest` is missing.

The supported entry point is `build.sh`, which can be run from any directory.

- A fresh build tree uses the Ninja generator when `ninja` is on PATH.
- `./build.sh clean` is required to switch generators.
- GoogleTest is compiled into `build/googletest` when using the default build directory.
- GoogleTest is not installed with `./build.sh install`.
- The internal `util` static library is also not installed.

Build dependencies are:

- CMake 3.16 or newer
- a C++17 compiler (GCC or Clang)
- Ninja, when using the default generator

On Ubuntu: `sudo apt-get install cmake g++ ninja-build`.

On macOS: the Xcode Command Line Tools, plus CMake and Ninja (for example
`brew install cmake ninja`).

```bash
./build.sh rel        # Release
./build.sh dbg        # Debug
./build.sh dbg_asan   # Debug with AddressSanitizer and UndefinedBehaviorSanitizer
./build.sh rel install
./build.sh clean        # Remove the build directory and ./install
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
- Util coverage lives in `GamUtilAlignTest`, `GamUtilLogTest`, and `GamUtilAssertTest`.
- Init, GPU, settings, and topology coverage lives in `GamInitTest`, `GamGpuTest`,
  `GamGpuRegistryTest`, `GamUtilSettingsLoadTest`, `GamTopologyTest`, `GamGpuTopologyTest`,
  `GamGpuRegistryTopologyTest`, and `GamGpcTpcCreateTest`.
- GMMU coverage lives in `GamGmmuTest`, `GamGmmuWalkTest`, `GamGmmuTlbTest`,
  `GamTlbTest`, `GamGmmuCreateTest`, and `GamGpuRegistryGmmuTest`.
- Device-memory coverage lives in `GamDeviceMemoryTest`,
  `GamDeviceMemoryCreateTest`, and `GamGpuDeviceMemoryTest`.
- Command-processor coverage lives in `GamCmdProcessorTest`,
  `GamContextTest`, `GamChannelTest`, `GamCmdProcessorCreateTest`, and
  `GamGpuRegistryCmdProcessorTest`.
- The output destination is selected by `OPENGAM_LOG_FILE` (`stderr`, `stdout`, or a file path).
  The default is both stderr and stdout.
- Accumulated records can be copied with `dumpLogsToMemory` and `dumpLogsToFile`.
- You can also run `./build/gamUnittests` directly.

`./build.sh <mode> check` builds and then runs `./run_tests.sh`.

Pushes and pull requests to `develop` and `master` run `.github/workflows/ci.yml` on Ubuntu 24.04
and macos-latest.

The workflow:

- checks out the GoogleTest submodule
- then calls `./build.sh rel`, `./build.sh dbg`, and `./build.sh dbg_asan`, each followed by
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
  - `GAM_ERROR_UNKNOWN` is 999.

- The published entry points are `gamInit`, `gamDeinit`, `gamModelGetVersion`,
  `gamGpuGetCount`, `gamGpuGet`, `gamGpuCreate`, `gamGpuDestroy`,
  `gamGpuReset`, `gamGpuGetAttribute`, `gamGpuReadPhysicalMemory`,
  `gamGpuWritePhysicalMemory`, `gamGpuReadMemory`, `gamGpuWriteMemory`,
  `gamMmuSetPageTableRoot`, `gamMmuTranslate`, `gamMmuInvalidateAsid`, and
  `gamMmuInvalidatePage`. The entry points added in 0.2 use `PFN_*_v20`
  function-pointer types.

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

- `gamGpuCreate(GAMgpu* gpu, int flags)` creates a software GPU at the lowest
  free slot, builds its GPC, TPC, and SM tree from process settings, creates
  device memory from the process `DeviceMemorySize` setting, creates a GMMU
  with 16 internal address spaces, creates a command processor, and writes
  its handle. This is the only way to register a GPU.
  - Requires a prior successful `gamInit`.
  - `flags` must be 0. A null `gpu` is rejected. On failure `*gpu` is not
    written, no GPU is registered, and no handle is consumed.
  - Reaching `GAM_MAX_GPUS` returns `GAM_ERROR_INVALID_VALUE`.
  - An allocation failure returns `GAM_ERROR_OUT_OF_MEMORY`.
  - Destroying every GPU is allowed; the library stays initialized and the
    count may be 0.

- `gamGpuDestroy(GAMgpu gpu)` unregisters and destroys that GPU, its command
  processor, its GMMU, its device memory, and its GPC, TPC, and SM tree. The
  handle becomes invalid. Handle value 0, a handle that was never issued, or
  a handle that was already destroyed returns `GAM_ERROR_INVALID_HANDLE`. This
  does not deinitialize the library.

- `gamGpuReset(GAMgpu gpu)` resets that GPU's state. It first resets the
  command processor, which destroys all channels and contexts and releases
  ASID assignments, then clears the GMMU TLB and programmed page-table roots,
  then resets device memory (releases touched pages), and then walks the GPC,
  TPC, and SM tree, calling `reset()` on each node. It does not destroy or
  rebuild the tree, the device memory, the command processor, the GMMU, or
  the 16 address-space objects, and it does not change the device-memory size
  or topology counts. The object and handle remain valid. Handle value 0, a
  handle that was never issued, or a handle that was already destroyed
  returns `GAM_ERROR_INVALID_HANDLE`.
  Translation state, including TLB contents, is internal and is cleared by
  reset. Context, channel, and device-memory contents are also internal and
  are cleared by reset. A valid handle currently returns `GAM_SUCCESS`.
  TODO: Drain and free GPU-owned work through this entry point when the GPU
  model owns outstanding work. This call is not a substitute for
  `gamGpuDestroy` or `gamDeinit`.

- `gamGpuGetAttribute(uint64_t* value, GAMgpuAttribute attribute, GAMgpu gpu)`
  writes a read-only hardware attribute of that GPU into `*value`. Attribute
  values are fixed after the GPU is created. This is a host-side query for
  facts the caller should not have to discover by walking BAR or MMIO; it is
  not a wrapper around registers.
  - `GAM_GPU_ATTRIBUTE_DEVICE_MEMORY_SIZE` (1) is the size in bytes of the
    device physical address space, which starts at physical address 0.
  - `GAM_GPU_ATTRIBUTE_ADDRESS_SPACE_COUNT` (2) is the number of GMMU
    address-space slots. Valid ASIDs are 0 through this value minus 1.
  - `GAM_GPU_ATTRIBUTE_MAX` is the exclusive upper bound of published
    attribute identifiers. It is not itself a queryable attribute.
  - Only `DEVICE_MEMORY_SIZE` and `ADDRESS_SPACE_COUNT` are queryable.
    Control, status, and doorbell registers stay for a later MMIO path.
  - A null `value`, or an unknown `attribute` (including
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

- The page-table format is public. `include/opengam.h` defines
  `GAM_PAGE_SIZE` (4096), `GAM_VIRTUAL_ADDRESS_BITS` (48),
  `GAM_PAGE_TABLE_LEVEL_COUNT` (4), `GAM_PAGE_TABLE_INDEX_BITS` (9),
  `GAM_PAGE_TABLE_ENTRY_SIZE` (8), `GAM_PAGE_TABLE_ENTRY_VALID` (bit 0), and
  `GAM_PAGE_TABLE_ENTRY_ADDRESS_MASK` (bits 63:12). The internal constants in
  `src/gmmu/gam_page_table.h` are checked against these macros with
  `static_assert`. Software builds page tables in device memory with
  `gamGpuWritePhysicalMemory`; OpenGAM does not allocate table or data pages.

- `gamMmuSetPageTableRoot(GAMgpu gpu, int asid, uint64_t rootPhysAddr)`
  programs the root of one address-space slot.
  - `rootPhysAddr` must be page aligned. The root is not checked against
    device memory; a walk through a root outside device memory returns
    `GAM_ERROR_NOT_MAPPED`.
  - Success invalidates that ASID's TLB entries, even when the root is
    unchanged. Failure changes neither the root nor the TLB.
- `gamMmuTranslate(uint64_t* physAddr, GAMgpu gpu, int asid, uint64_t virtAddr)`
  looks up the TLB and, on a miss, walks the page tables and fills the TLB.
  - It returns `GAM_ERROR_NOT_MAPPED` when the ASID has no root, when the
    valid bit of any PDE or PTE on the walk is clear, or when a table entry
    lies outside device memory.
  - The leaf physical address is not checked against device memory.
  - On failure `*physAddr` is not written.
- `gamMmuInvalidateAsid(GAMgpu gpu, int asid)` drops every TLB entry of that
  ASID. `gamMmuInvalidatePage(GAMgpu gpu, int asid, uint64_t virtAddr)` drops
  the entry of the 4 KiB page that contains `virtAddr`. Neither changes the
  root or device memory.
- The TLB is not coherent with device memory. After rewriting a PDE or PTE
  that may be cached, software calls `gamMmuInvalidatePage` or
  `gamMmuInvalidateAsid`; until then, translation and virtual access may use
  the earlier result.
- `gamGpuReadMemory(GAMgpu gpu, int asid, uint64_t virtAddr, void* dst, size_t size)`
  and
  `gamGpuWriteMemory(GAMgpu gpu, int asid, uint64_t virtAddr, const void* src, size_t size)`
  access memory through one address space.
  - Every page of the range is translated first, with TLB fills, under the
    per-GPU mutex. Bytes are copied only when every page translates and every
    translated byte lies in device memory. Otherwise the call returns
    `GAM_ERROR_NOT_MAPPED` and does not modify `dst` or device memory.
  - A translated page that lies outside device memory returns
    `GAM_ERROR_NOT_MAPPED`.
  - The copy uses the translations taken before it starts, so a write that
    overwrites page-table entries does not redirect the rest of the same
    access. Written bytes never invalidate the TLB.
  - Accesses may be unaligned and may cross page boundaries.
  - The range `[virtAddr, virtAddr + size)` must lie in `[0, 2^48)`. The check
    does not compute `virtAddr + size`.
  - A zero `size` succeeds without translating when the pointer is non-null
    and `asid` and `virtAddr` are valid.
  - Large accesses keep one translated address per page and return
    `GAM_ERROR_OUT_OF_MEMORY` if that table cannot be allocated.
- For the `gamMmu*` and virtual-memory entry points, a null pointer, an `asid`
  outside 0 through 15, an unaligned root, or a virtual address or range
  outside the 48-bit space returns `GAM_ERROR_INVALID_VALUE`. These arguments
  are checked only at the public ABI.
- TODO: Report translation failures through a fault model, and add
  permission, aperture, and page-size fields in the reserved entry bits, when
  those capabilities are modeled. There are no faults, no permission bits,
  and no large pages.

- `gamGpuCreate`, `gamGpuDestroy`, `gamGpuReset`, `gamGpuGetAttribute`,
  `gamGpuReadPhysicalMemory`, `gamGpuWritePhysicalMemory`, `gamGpuReadMemory`,
  `gamGpuWriteMemory`, and the `gamMmu*` entry points return `GAM_ERROR_NOT_INITIALIZED`
  or `GAM_ERROR_DEINITIALIZED` under the same conditions as `gamGpuGetCount`
  and `gamGpuGet`. An invalid handle, including handle value 0, a handle that
  was never issued, or a handle that was already destroyed, returns
  `GAM_ERROR_INVALID_HANDLE`.

- `gamModelGetVersion` stays callable without `gamInit` and after `gamDeinit`.
- It writes a packed version of `(1000 * major + 10 * minor)`.
- The current model version is 0.2, which is 20.
- A null out-pointer returns `GAM_ERROR_INVALID_VALUE`.

- Process settings come from catalog defaults, then `gamModelSettings.cfg`, then
  `OPENGAM_*` environment variables.
- If `OPENGAM_SETTINGS_FILE` is set to a valid path, that file is used.
  Otherwise the file is `OPENGAM_CONFIG_DIR` (default `/etc/opengam`) plus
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
- OpenGAM does not expose public GPC, TPC, SM, GMMU, address-space, TLB,
  command-processor, context, channel, or device-memory handles. Address
  spaces are named by integer `asid` slots. It does not provide a public map
  or unmap ABI; software writes page tables itself.
- `gamGpuCreate` builds a uniform tree: every GPC has the same TPC count, and
  every TPC has the same SM count.
- `gamGpuCreate` also creates one device-memory object, one GMMU under the
  GPU, and one command processor. The GMMU is a page-table walker and owns 16
  internal address spaces, ASIDs 0 through 15. All 16 are equivalent walked
  spaces. Each GMMU also owns one shared ASID-tagged TLB. The TLB is tagged
  by `(ASID, virtual page)`. It has 8 sets and 4 ways. The set index is
  virtual address bits 14:12. These capacities are internal constants, not
  process settings, and are not declared in `include/opengam.h`. A hit
  returns the cached leaf physical page plus the page offset. A miss walks
  the page tables and, on success, fills the TLB. Replacement in a full set
  is deterministic FIFO per set. A hit does not update replacement state. A
  fill of an existing `(ASID, virtual page)` updates the leaf physical page
  in place and does not update replacement state.
- The TLB is not coherent with device-memory page-table writes. After a
  page-table change made through `writeTableEntry` or a direct device-memory
  write, software must invalidate, or a later translate may return a stale
  translation. A successful `setPageTableRoot` invalidates that ASID in the
  TLB, even when the new root equals the old root. Destroying a context
  invalidates that ASID and leaves the programmed root in place. Destroying
  a channel does not invalidate. `invalidateAllAsids` clears every TLB
  entry for every ASID and leaves programmed roots and device memory
  unchanged. It is a full TLB shootdown, not a GPU reset. The per-ASID and
  per-page invalidations are public as `gamMmuInvalidateAsid` and
  `gamMmuInvalidatePage`; `invalidateAllAsids` is internal.
- The command processor binds a context to one free ASID and that ASID's
  address space. A channel is created under a context and inherits that
  context's ASID. Multiple channels may share one context. Translation for a
  channel uses the command processor, which looks up the channel's ASID and
  calls the GMMU walker. The internal caps, not declared in
  `include/opengam.h`, are 16 contexts per GPU and 32 channels per GPU.
- Each address space holds a programmed page-table root. An unprogrammed root
  is a translation failure that returns `GAM_ERROR_NOT_MAPPED`. Physical
  address 0 is a valid root and a valid device-memory address; it is not an
  identity-map sentinel and is not used to mean "unset".
- Device memory is a flat physical address space `[0, size)`. Any in-range
  physical address may be read or written. Out-of-range accesses fail. OpenGAM
  does not allocate or free device-memory pages; software chooses physical
  addresses and writes page tables through the read and write interfaces.
- The walker reads 8-byte, 8-byte-aligned entries from the GPU's device
  memory by physical address. An entry outside device memory or with the
  valid bit clear ends the walk with `GAM_ERROR_NOT_MAPPED`.
- OpenGAM uses a 48-bit virtual address and a 4-level, 4 KiB page table:
  - Level 0 (root): VA bits 47:39
  - Level 1: bits 38:30
  - Level 2: bits 29:21
  - Level 3 (leaf PTE): bits 20:12
  - Page offset: bits 11:0
- Each PDE and PTE is a 64-bit OpenGAM entry:
  - Bit 0 is the valid bit.
  - Bits 11:1 are reserved and ignored by the walker.
  - Bits 63:12 are the page-aligned physical address of the next table page
    (PDE) or of the translated leaf page (PTE).
- The number of page-table pages is limited only by the GPU's device-memory
  capacity. That capacity is not declared in `include/opengam.h`.
- `gamGpuDestroy` and `gamDeinit` destroy the tree, the command processor,
  the GMMU, and the device memory with the GPU.
- `gamGpuReset` first calls `reset()` on the command processor, then on the
  GMMU, then on device memory, and then on each GPC, TPC, and SM. The
  command-processor reset destroys all channels and contexts, releases ASID
  assignments, and invalidates each released ASID in the TLB. The GMMU reset
  clears the TLB and programmed page-table roots. The device-memory reset
  releases touched pages. Reset does not destroy or rebuild the tree, the
  device memory, the command processor, the GMMU, or the 16 address-space
  objects, and it does not change the device-memory size or topology counts.

## Calling contract

### Process-wide serialization

- The `GlobalManager` mutex serializes `gamInit`, `gamDeinit`, `gamGpuCreate`,
  `gamGpuDestroy`, `gamGpuReset`, `gamGpuGetCount`, and `gamGpuGet`, and every
  access to the GPU registry, including the handle lookup used by
  `gamGpuGetAttribute`, `gamGpuReadPhysicalMemory`, `gamGpuWritePhysicalMemory`,
  `gamGpuReadMemory`, `gamGpuWriteMemory`, and the `gamMmu*` entry points.
- The logger has its own mutex. Log callbacks must not log, because the logger
  holds its mutex around the callback.

### GPU lifetime

- The caller guarantees that no other call is in flight on a GPU while that GPU
  is destroyed or reset, and that no call is in flight on any GPU during
  `gamDeinit`.
- Under that guarantee, a GPU resolved from its handle stays valid for the
  duration of the caller's use. OpenGAM does not reference-count GPU objects.

### Locks

- Each GPU has a non-recursive mutex, taken once at the GPU boundary on each
  of `gamGpuGetAttribute`, `gamGpuReadPhysicalMemory`,
  `gamGpuWritePhysicalMemory`, `gamGpuReadMemory`, `gamGpuWriteMemory`,
  `gamMmuSetPageTableRoot`, `gamMmuTranslate`, `gamMmuInvalidateAsid`,
  `gamMmuInvalidatePage`, and `gamGpuReset`. Every TLB lookup, fill, and
  invalidation runs under that mutex. Components take no locks of their own.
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

- `Gmmu`, `Tlb`, `DeviceMemory`, and `CmdProcessor` take no locks. They rely on
  the caller and on the GPU that owns them for serialization.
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
