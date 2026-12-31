# OpenThread (`openthread`)

## Project Overview

OpenThread is an open-source implementation of the Thread networking protocol, released by Google. It is designed to be OS- and platform-agnostic with a small memory footprint, supporting system-on-chip (SoC), network co-processor (NCP), and radio co-processor (RCP) designs, and is a Thread Certified Component.

The core stack is written in C99 and C++17 (`-fno-exceptions -fno-rtti`), with Python and Bash used for testing and tooling. The repository uses CMake (primary) and GN as build systems, with strict code quality, formatting, static analysis, and code-size checks enforced in CI.

## Repository Layout

- `include/openthread/`: Public C API headers (including `platform/`; must remain config-independent with no `#if OPENTHREAD_CONFIG_*` guards).
- `src/core/`: Core Thread protocol stack (`api/`, `backbone_router/`, `border_router/`, `coap/`, `common/`, `config/`, `crypto/`, `diags/`, `instance/`, `mac/`, `meshcop/`, `net/`, `radio/`, `thread/`, `thread_direct/`, `utils/`).
- `src/cli/`, `src/ncp/`, `src/posix/`, `src/lib/`: CLI application, NCP/RCP implementation, POSIX host platform, and shared host libraries (`hdlc/`, `pcapng/`, `platform/`, `spinel/`, `url/`).
- `examples/platforms/`: Reference platform implementations, including `simulation/`.
- `tests/`: Unit tests (`tests/unit/`), single-process multi-node Nexus simulations (`tests/nexus/`), Toranj integration tests (`tests/toranj/`), and Thread certification scripts (`tests/scripts/thread-cert/`).
- `script/`: Bootstrap, build, formatting, and CI verification scripts.

## Building and Running

The project uses CMake and GN as build systems, with helper scripts in `script/` for common configurations.

### Prerequisites

- **Compilers:** `gcc` and `clang` (supporting C99 and C++17)
- **Build tools:** `cmake`, `ninja-build`, `make`
- **Formatting and linting tools:** `clang-format` (v19.1.7), `clang-tidy` (v19.1.7), `yapf` (v0.43.0), `prettier` (v2.0.4 via `npx`), `shellcheck`, `shfmt`, `iwyu`

Install the full development environment:

```bash
./script/bootstrap
```

Or install only the pinned formatting and linting tools used by `script/make-pretty` (pass `--iwyu` if running `script/check-iwyu-public-header`):

```bash
./script/install-pretty-tools.sh
```

### Building with CMake Presets

The project provides CMake presets in `CMakePresets.json`.

**Configure:**

```bash
cmake --preset simulation
```

**Build:**

```bash
cmake --build --preset simulation
```

### Building with Scripts

The `script/` directory contains scripts for common build configurations:

- **Simulation Build** (single default build vs. full CI configuration matrix, which removes `build/`):
  ```bash
  script/cmake-build simulation
  ```
  ```bash
  script/check-simulation-build
  ```
- **POSIX Build:**
  ```bash
  script/check-posix-build
  ```
- **ARM Build** (clones `openthread/ot-nrf528xx` into `/tmp/ot-arm-build-cmake`; requires `arm-none-eabi-gcc` and network access):
  ```bash
  script/check-arm-build
  ```
- **GN Build:**
  ```bash
  script/check-gn-build
  ```

## Testing

### Unit Tests

After building with the simulation preset, run all unit tests with CTest:

```bash
ctest --preset simulation
```

Or run a specific unit test:

```bash
ctest --test-dir build/simulation --output-on-failure -R <test_name>
```

For more details, see [tests/unit/README.md](tests/unit/README.md).

### Nexus Tests

Nexus simulates multiple OpenThread nodes within a single process using virtual time, enabling fast, deterministic network tests with optional Python packet verification.

**Build Nexus tests:**

```bash
top_builddir=nexus_test ./tests/nexus/build.sh
```

`tests/nexus/build.sh` also accepts preset configs (`trel`, `fixed_pool`, `psa`, `asan`, `long_routes`, `time_sync`, `wasm`, `no_tests`) and extra CMake arguments after `--`:

```bash
top_builddir=nexus_test ./tests/nexus/build.sh fixed_pool
top_builddir=nexus_test ./tests/nexus/build.sh -- -DOT_DNS_CLIENT_OVER_TCP=OFF
```

Note that `tests/nexus/build.sh` links every Nexus test executable, which uses significant build time and disk space. When iterating on a single test after an initial build (or configuring CMake with `-DOT_NEXUS_BUILD_TESTS=ON`; note `no_tests` omits test targets), build just the target you need (for example, `ninja -C nexus_test nexus_<name>`).

**Run core Nexus C++ tests via CTest:**

```bash
ctest --test-dir nexus_test -L core --output-on-failure
```

**Run default cert / packet-verification tests (or a single test by name):**

```bash
top_builddir=nexus_test ./tests/nexus/run_nexus_tests.sh
top_builddir=nexus_test ./tests/nexus/run_nexus_tests.sh <test_name>
```

For more details, see [tests/nexus/README.md](tests/nexus/README.md).

### Toranj Tests

Toranj runs real-time multi-node CLI and NCP integration tests in Python (`tests/toranj/start.sh`). See [tests/toranj/README.md](tests/toranj/README.md) for usage.

## Development Conventions

### C++17 Baseline and Embedded Constraints

- OpenThread enforces C99 and C++17 (`-fno-exceptions -fno-rtti`).
- `src/core/` must remain freestanding: avoid C++ Standard Library / STL headers, heap allocation, virtual functions, unbounded recursion, and global or scoped static object construction.
- In C++ code (`src/core/`), use `[[nodiscard]]` and `[[fallthrough]]` (`[[maybe_unused]]` may also be used for unused or conditionally used parameters and variables). In C files, public C headers (`include/openthread/`), and headers shared with C, continue using `OT_MUST_USE_RESULT`, `OT_FALL_THROUGH`, and `OT_UNUSED_VARIABLE`.
- CI compiles with `-Werror` and enables Clang `-Wlifetime-safety-permissive`. Every PR is also checked for ARM Cortex-M4 `.text` code-size impact (`script/check-size`), so avoid unnecessary template bloat or heavy abstractions in `src/core/`.

### Core Idioms and Ownership

- Use a single point of return with `VerifyOrExit`, `SuccessOrExit`, or `ExitNow` jumping to an `exit:` label; wrap intentionally ignored `Error` returns in `IgnoreError(...)`.
- Prefer RAII ownership wrappers (`OwnedPtr<Message>` with `PassOwnership()`, `OwningList` with `Push(OwnedPtr<Type> &&)` and `RemoveAndFree*()`). `MessagePool::Allocate()` and `Message::Clone()` take `OwnedPtr<Message> &` (raw-pointer overloads have been removed).

### Public C API (`include/openthread/`)

- Never add `#if OPENTHREAD_CONFIG_*` preprocessor guards in `include/openthread/`; public headers must be configuration-independent.
- Increment `OPENTHREAD_API_VERSION` in `include/openthread/instance.h` whenever modifying any file under `include/openthread/`.

### Code Style

Code style is enforced by `script/make-pretty`. Before opening or updating a pull request, verify formatting passes cleanly.

**Check code style:**

```bash
script/make-pretty check
```

**Format code:**

```bash
script/make-pretty
```

Targeted actions (`clang`, `clang-format`, `clang-tidy`, `markdown`, `python`, `shell`) can be passed for faster iteration (for example, `script/make-pretty check clang-format` or `script/make-pretty markdown`).

Key style points:

- **Indentation:** 4 spaces.
- **Naming:**
  - `UpperCamelCase` for C++ types (classes, structs, enums), methods, and functions; `ot<Module><Action>` for public C APIs.
  - `lowerCamelCase` for variables.
  - Prefixes: `g` for globals, `s` for statics, `m` for members, `a` for arguments, `k` for constants and enumerators.
- **Comments:** Doxygen is used for API documentation.

For more details, see [STYLE_GUIDE.md](STYLE_GUIDE.md).

### Additional Verification Scripts

Run these scripts when applicable (they are enforced in CI and are separate from `script/make-pretty`):

- **Keep CMake and GN file lists in sync** after adding, removing, or renaming files under `src/core/`, `src/cli/`, or `include/openthread/` (`check-core-makefiles` requires a clean git working tree):
  ```bash
  ./script/update-makefiles.py
  ./script/check-core-makefiles
  ```
- **Update and verify header include guards** after adding or renaming `.h` or `.hpp` files under `src/`, `include/openthread/`, or `tests/` (`check-header-guards` requires a clean git working tree):
  ```bash
  ./script/update-header-guards.py
  ./script/check-header-guards
  ```
- **Verify `OPENTHREAD_API_VERSION` bump** after editing `include/openthread/` (fetches `HEAD^` from `origin` for single-commit PR checks):
  ```bash
  ./script/check-api-version
  ```
- **Verify public header self-containment** (requires `iwyu`, installed via `./script/install-pretty-tools.sh --iwyu`):
  ```bash
  ./script/check-iwyu-public-header
  ```
- **Run Clang static analyzer** (requires `clang-tools-14` / `scan-build-14`):
  ```bash
  ./script/check-scan-build
  ```
- **Check Markdown links** (installs `linkspector` and `reviewdog` on first run):
  ```bash
  ./script/check-markdown-links bootstrap
  ./script/check-markdown-links run --reporter local --filter-mode nofilter
  ```

### Commits and Pull Requests

- Format commit titles as `[<module>] <lowercase imperative summary>` (no `fix:`/`feat:` prefixes, no trailing period) and wrap all commit message lines to 72 characters.
- The project follows the "Fork-and-Pull" model. All contributions require a Contributor License Agreement (CLA), and all GitHub Actions checks must pass before merging.

For more details, see [CONTRIBUTING.md](CONTRIBUTING.md).
