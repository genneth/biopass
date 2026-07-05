# Fedora RPM Packaging Implementation Plan

> **Status: IMPLEMENTED 2026-07-05** — all 5 tasks executed (subagent-driven, per-task +
> whole-slice review), deliverable `biopass-0^git20260705.a7bfa66-1.fc44.x86_64.rpm`.
> Note: this work now lives on branch **`molly-packaging`** (the owner split the branch after
> implementation; `molly-ir` below refers to what is now molly-packaging's base). Historical
> document — the spec/script in `packaging/fedora/` are the operational source of truth.

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A working, Fedora-conventions-clean `biopass` RPM built from the `molly-ir` branch, ready for rpm-ostree layering (install/PAM wiring is a later slice).

**Architecture:** Teach `auth/Dependencies.cmake` to prefer system packages (onnxruntime, yaml-cpp, spdlog, stb) with FetchContent fallback, add options to build the internal `biopass_{det,reg,as}` libs static and openpnp-capture static, fix install rules to GNUInstallDirs. Then a `packaging/fedora/` dir with a tarball script (git archive + LFS model payloads) and a spec that builds with `%cmake`/`%check`, renames the PAM module to `pam_biopass.so`, and ships models in `/usr/share/biopass/models/`.

**Tech Stack:** CMake ≥3.22, rpmbuild/rpmdevtools/rpmlint in the `dev` toolbox (Fedora 44), git-lfs.

**Approved design:** `~/almon/plans/2026-07-05-biopass-rpm-design.md` (almon repo).

## Global Constraints

- All work happens in the worktree `~/biopass/.worktrees/pr-108` on branch `molly-ir`; commit per task.
- All builds/tests run in the `dev` toolbox: prefix commands `toolbox run -c dev …` (or run inside `toolbox enter dev`). **Nothing installs to the host in this slice.**
- Fedora conventions: system deps via `BuildRequires` (never network at build time when `BIOPASS_SYSTEM_DEPS=ON` + `FETCHCONTENT_SOURCE_DIR_…` provided); `%check` must run the unit tests; `Provides: bundled(openpnp-capture)` for the one static vendored lib; no `/etc/pam.d` edits from the package; models are data → `%{_datadir}/biopass/models/`.
- Upstream-friendliness: every CMake option defaults to current upstream behavior (`BIOPASS_SYSTEM_DEPS=AUTO` falls back to FetchContent; `BIOPASS_SHARED_INTERNAL_LIBS=ON`; `BIOPASS_OPENPNP_STATIC=OFF`).
- Snapshot facts for the spec (current `molly-ir` HEAD):
  - full commit: `4456896077bc52c9ae8ea1be78676755db106c4b`
  - commit date: `20260705`
  - openpnp-capture pin (from `auth/Dependencies.cmake`): `32a9bdd3e8e3a31b12cb6573e7c6076208421651`

---

### Task 1: Toolbox build dependencies

**Files:** none (environment setup; recorded in the spec's BuildRequires in Task 4).

**Interfaces:**
- Produces: a `dev` toolbox that can configure with `BIOPASS_SYSTEM_DEPS=ON` and run `rpmbuild`/`rpmlint`/`spectool`.

- [ ] **Step 1: Install the missing packages**

```bash
toolbox run -c dev sudo dnf install -y rpm-build rpmdevtools rpmlint \
    onnxruntime-devel yaml-cpp-devel spdlog-devel stb_image-devel stb_image_write-devel
```

- [ ] **Step 2: Verify the CMake configs / headers exist**

```bash
toolbox run -c dev ls /usr/lib64/cmake/onnxruntime/onnxruntimeConfig.cmake \
    /usr/lib64/cmake/yaml-cpp /usr/lib64/cmake/spdlog /usr/include/stb/stb_image_write.h
```
Expected: all four paths listed, no errors. (Already present from earlier work: cmake, gcc-c++, make, git-lfs, pam-devel, cli11-devel, turbojpeg-devel.)

---

### Task 2: System-deps mode in `auth/Dependencies.cmake`

**Files:**
- Modify: `auth/Dependencies.cmake` (full rewrite below)

**Interfaces:**
- Consumes: existing variables used by the rest of the build: `ONNXRUNTIME_LIB`, `ONNXRUNTIME_INCLUDE_DIRS`, `STB_INCLUDE_DIRS`, targets `yaml-cpp::yaml-cpp`, `spdlog::spdlog_header_only`, `openpnp-capture`.
- Produces: same variables/targets in system mode; new cache options `BIOPASS_SYSTEM_DEPS` (AUTO/ON/OFF), `BIOPASS_OPENPNP_STATIC` (bool); new variable `ONNXRUNTIME_SYSTEM` (bool — Task 3's install rules consult it).

- [ ] **Step 1: Confirm the failing baseline** — system mode doesn't exist yet:

```bash
cd ~/biopass/.worktrees/pr-108
toolbox run -c dev cmake -S auth -B /tmp/bp-sysdeps -DBIOPASS_SYSTEM_DEPS=ON 2>&1 | tail -3
```
Expected: CMake warning `Manually-specified variables were not used by the project: BIOPASS_SYSTEM_DEPS` (the option is unknown — this is the "failing test").

- [ ] **Step 2: Rewrite `auth/Dependencies.cmake`**

```cmake
# ==============================================================================
# Dependency Management
# ==============================================================================
# BIOPASS_SYSTEM_DEPS: prefer distro packages over FetchContent.
#   AUTO (default) — use a system package when found, else FetchContent
#   ON             — require system packages (distro builds: no network)
#   OFF            — always FetchContent (original behaviour)
set(BIOPASS_SYSTEM_DEPS "AUTO" CACHE STRING "Use system packages for dependencies: AUTO, ON, or OFF")
set_property(CACHE BIOPASS_SYSTEM_DEPS PROPERTY STRINGS AUTO ON OFF)
if(NOT BIOPASS_SYSTEM_DEPS MATCHES "^(AUTO|ON|OFF)$")
    message(FATAL_ERROR "BIOPASS_SYSTEM_DEPS must be AUTO, ON, or OFF")
endif()

include(FetchContent)

# --- ONNX Runtime -------------------------------------------------------------
set(ONNXRUNTIME_VERSION "1.19.2")
set(ONNXRUNTIME_SYSTEM FALSE)
if(NOT BIOPASS_SYSTEM_DEPS STREQUAL "OFF")
    find_package(onnxruntime CONFIG QUIET)
    if(onnxruntime_FOUND)
        set(ONNXRUNTIME_SYSTEM TRUE)
        set(ONNXRUNTIME_LIB onnxruntime::onnxruntime)
        get_target_property(ONNXRUNTIME_INCLUDE_DIRS onnxruntime::onnxruntime INTERFACE_INCLUDE_DIRECTORIES)
        message(STATUS "onnxruntime: system ${onnxruntime_VERSION}")
    elseif(BIOPASS_SYSTEM_DEPS STREQUAL "ON")
        message(FATAL_ERROR "BIOPASS_SYSTEM_DEPS=ON: system onnxruntime not found (install onnxruntime-devel)")
    endif()
endif()
if(NOT ONNXRUNTIME_SYSTEM)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64|ARM64")
        set(ONNXRUNTIME_ARCH "linux-aarch64")
    else()
        set(ONNXRUNTIME_ARCH "linux-x64")
    endif()
    FetchContent_Declare(
        onnxruntime
        URL https://github.com/microsoft/onnxruntime/releases/download/v${ONNXRUNTIME_VERSION}/onnxruntime-${ONNXRUNTIME_ARCH}-${ONNXRUNTIME_VERSION}.tgz
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(onnxruntime)
    set(ONNXRUNTIME_ROOT "${onnxruntime_SOURCE_DIR}")
    set(ONNXRUNTIME_INCLUDE_DIRS "${ONNXRUNTIME_ROOT}/include")
    set(ONNXRUNTIME_LIB_DIR "${ONNXRUNTIME_ROOT}/lib")
    find_library(ONNXRUNTIME_LIB onnxruntime PATHS ${ONNXRUNTIME_LIB_DIR} NO_DEFAULT_PATH)
    message(STATUS "onnxruntime: vendored ${ONNXRUNTIME_VERSION}")
endif()

# --- openpnp-capture (replaces OpenCV for camera capture) ---------------------
# Not packaged in Fedora — always built in-tree. BIOPASS_OPENPNP_STATIC links it
# statically (distro builds ship no private shared lib).
option(BIOPASS_OPENPNP_STATIC "Link openpnp-capture statically" OFF)
if(BIOPASS_OPENPNP_STATIC)
    set(BUILD_STATIC_LIBS ON CACHE BOOL "" FORCE)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
endif()
set(CMAKE_POLICY_VERSION_MINIMUM 3.5 CACHE STRING "" FORCE)
FetchContent_Declare(
    openpnp-capture
    GIT_REPOSITORY https://github.com/openpnp/openpnp-capture.git
    GIT_TAG        32a9bdd3e8e3a31b12cb6573e7c6076208421651
)
FetchContent_MakeAvailable(openpnp-capture)
unset(CMAKE_POLICY_VERSION_MINIMUM CACHE)

# --- stb (image read/write, header-only) --------------------------------------
set(STB_INCLUDE_DIRS "")
if(NOT BIOPASS_SYSTEM_DEPS STREQUAL "OFF")
    find_path(STB_SYSTEM_INCLUDE_DIR stb_image.h PATH_SUFFIXES stb)
    if(STB_SYSTEM_INCLUDE_DIR)
        set(STB_INCLUDE_DIRS "${STB_SYSTEM_INCLUDE_DIR}")
        message(STATUS "stb: system (${STB_INCLUDE_DIRS})")
    elseif(BIOPASS_SYSTEM_DEPS STREQUAL "ON")
        message(FATAL_ERROR "BIOPASS_SYSTEM_DEPS=ON: stb_image.h not found (install stb_image-devel stb_image_write-devel)")
    endif()
endif()
if(NOT STB_INCLUDE_DIRS)
    FetchContent_Declare(
        stb
        GIT_REPOSITORY https://github.com/nothings/stb.git
        GIT_TAG        904aa67e1e2d1dec92959df63e700b166d5c1022
    )
    FetchContent_MakeAvailable(stb)
    set(STB_INCLUDE_DIRS "${stb_SOURCE_DIR}")
endif()

# --- yaml-cpp for config parsing ----------------------------------------------
set(YAMLCPP_SYSTEM FALSE)
if(NOT BIOPASS_SYSTEM_DEPS STREQUAL "OFF")
    find_package(yaml-cpp CONFIG QUIET)
    if(yaml-cpp_FOUND)
        set(YAMLCPP_SYSTEM TRUE)
        message(STATUS "yaml-cpp: system ${yaml-cpp_VERSION}")
    elseif(BIOPASS_SYSTEM_DEPS STREQUAL "ON")
        message(FATAL_ERROR "BIOPASS_SYSTEM_DEPS=ON: system yaml-cpp not found (install yaml-cpp-devel)")
    endif()
endif()
if(NOT YAMLCPP_SYSTEM)
    set(YAML_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(YAML_CPP_BUILD_CONTRIB OFF CACHE BOOL "" FORCE)
    set(YAML_CPP_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
    set(YAML_CPP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(YAML_CPP_INSTALL OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
        yaml-cpp
        GIT_REPOSITORY https://github.com/jbeder/yaml-cpp.git
        GIT_TAG        yaml-cpp-0.9.0
    )
    FetchContent_MakeAvailable(yaml-cpp)
endif()

# --- CLI11 for command line parsing (always system) ---------------------------
find_package(CLI11 REQUIRED)

# --- spdlog for logging (consumed header-only) --------------------------------
set(SPDLOG_SYSTEM FALSE)
if(NOT BIOPASS_SYSTEM_DEPS STREQUAL "OFF")
    find_package(spdlog CONFIG QUIET)
    if(spdlog_FOUND)
        set(SPDLOG_SYSTEM TRUE)
        message(STATUS "spdlog: system ${spdlog_VERSION}")
    elseif(BIOPASS_SYSTEM_DEPS STREQUAL "ON")
        message(FATAL_ERROR "BIOPASS_SYSTEM_DEPS=ON: system spdlog not found (install spdlog-devel)")
    endif()
endif()
if(NOT SPDLOG_SYSTEM)
    FetchContent_Declare(
        spdlog
        GIT_REPOSITORY https://github.com/gabime/spdlog.git
        GIT_TAG v1.13.0
    )
    FetchContent_MakeAvailable(spdlog)
endif()
```

- [ ] **Step 3: Configure + build in system mode**

```bash
toolbox run -c dev cmake -S auth -B /tmp/bp-sysdeps \
    -DBIOPASS_SYSTEM_DEPS=ON -DBIOPASS_OPENCV_GREY_CAPTURE=OFF -DBUILD_TESTS=ON 2>&1 | grep -E 'onnxruntime|stb|yaml-cpp|spdlog|Error'
toolbox run -c dev cmake --build /tmp/bp-sysdeps -j8
```
Expected configure: `onnxruntime: system 1.22.2`, `stb: system (/usr/include/stb)`, `yaml-cpp: system 0.8.0`, `spdlog: system 1.15.3`.
Expected build: success. **If compile errors mention onnxruntime symbols** — this is the anticipated 1.19→1.22 API drift called out in the design (blocking gate). Enumerate every error, fix the call sites in `auth/face/**` minimally (the C++ `Ort::` API is source-stable between these versions for session/tensor use; drift, if any, is likely in deprecated helpers). Any such fix is part of this task and must keep the FetchContent (OFF) configure working too.

- [ ] **Step 4: Run unit tests against the system-deps build**

```bash
toolbox run -c dev ctest --test-dir /tmp/bp-sysdeps --output-on-failure
```
Expected: `3/3 tests passed` (antispoof_policy_test, ir_liveness_analyzer_test, auth_config_test).

- [ ] **Step 5: Regression-check the default (FetchContent) path still configures**

```bash
toolbox run -c dev cmake -S auth -B /tmp/bp-vendored -DBIOPASS_SYSTEM_DEPS=OFF 2>&1 | tail -3
```
Expected: configure completes (network fetch OK in toolbox); no need to build fully.

- [ ] **Step 6: Commit**

```bash
cd ~/biopass/.worktrees/pr-108
git add auth/Dependencies.cmake
git commit -m "build: BIOPASS_SYSTEM_DEPS option — prefer system onnxruntime/yaml-cpp/spdlog/stb over FetchContent"
```
(Include any ORT 1.22 call-site fixes in this commit, mentioned in the body.)

---

### Task 3: Static internal libs + GNUInstallDirs install rules

**Files:**
- Modify: `auth/CMakeLists.txt` (option + install rules at the tail)
- Modify: `auth/face/detection/CMakeLists.txt:1`, `auth/face/recognition/CMakeLists.txt:1`, `auth/face/antispoofing/CMakeLists.txt:1` (lib type)
- Modify: `auth/pam/CMakeLists.txt` (helper install destination)

**Interfaces:**
- Consumes: `ONNXRUNTIME_SYSTEM` from Task 2.
- Produces: cache option `BIOPASS_SHARED_INTERNAL_LIBS` (bool, default ON); install layout `${CMAKE_INSTALL_BINDIR}/biopass-helper`, `${CMAKE_INSTALL_LIBDIR}/security/libbiopass_pam.so` (Task 4's spec renames it to `pam_biopass.so`).

- [ ] **Step 1: Add the option in `auth/CMakeLists.txt`** — insert immediately after `include(Dependencies.cmake)`:

```cmake
option(BIOPASS_SHARED_INTERNAL_LIBS "Build biopass_{det,reg,as} as shared libraries" ON)
if(BIOPASS_SHARED_INTERNAL_LIBS)
    set(BIOPASS_INTERNAL_LIB_TYPE SHARED)
else()
    set(BIOPASS_INTERNAL_LIB_TYPE STATIC)
endif()
```

- [ ] **Step 2: Use the type in the three internal libs** — first line of each:

`auth/face/detection/CMakeLists.txt`:
```cmake
add_library(biopass_det ${BIOPASS_INTERNAL_LIB_TYPE}
```
`auth/face/recognition/CMakeLists.txt`:
```cmake
add_library(biopass_reg ${BIOPASS_INTERNAL_LIB_TYPE}
```
`auth/face/antispoofing/CMakeLists.txt`:
```cmake
add_library(biopass_as ${BIOPASS_INTERNAL_LIB_TYPE}
```

- [ ] **Step 3: Replace the install rules at the tail of `auth/CMakeLists.txt`** — the current block hardcodes `/usr/bin`, `/usr/lib/biopass`, `/lib/security` and always copies vendored ONNX libs. Replace the three `install(...)` stanzas with:

```cmake
include(GNUInstallDirs)
if(BIOPASS_SHARED_INTERNAL_LIBS)
    install(
        TARGETS biopass_det biopass_reg biopass_as
        COMPONENT applications
        LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}/biopass"
    )
endif()
install(
    TARGETS biopass_pam
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}/security"
)
if(NOT ONNXRUNTIME_SYSTEM)
    install(
        DIRECTORY ${ONNXRUNTIME_LIB_DIR}/
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/biopass"
        FILES_MATCHING PATTERN "*.so*"
    )
endif()
```

And in `auth/pam/CMakeLists.txt` change the helper install rule:
```cmake
install(TARGETS biopass-helper RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
```

- [ ] **Step 4: Build static + stage an install; verify layout and linkage**

```bash
toolbox run -c dev cmake -S auth -B /tmp/bp-static \
    -DBIOPASS_SYSTEM_DEPS=ON -DBIOPASS_SHARED_INTERNAL_LIBS=OFF -DBIOPASS_OPENPNP_STATIC=ON \
    -DBIOPASS_OPENCV_GREY_CAPTURE=OFF -DBUILD_TESTS=ON -DCMAKE_INSTALL_PREFIX=/usr
toolbox run -c dev cmake --build /tmp/bp-static -j8
toolbox run -c dev bash -c 'DESTDIR=/tmp/bp-stage cmake --install /tmp/bp-static && find /tmp/bp-stage -type f | sort'
toolbox run -c dev bash -c 'ldd /tmp/bp-stage/usr/bin/biopass-helper | grep -v "/usr/lib64\|linux-vdso\|ld-linux" || echo LINKAGE-CLEAN'
```
Expected files: exactly `usr/bin/biopass-helper` and `usr/lib64/security/libbiopass_pam.so` (no `.a`, no `libbiopass_*.so`, no bundled ONNX). Expected linkage: `LINKAGE-CLEAN` (every DT_NEEDED resolves under /usr/lib64).

- [ ] **Step 5: Run unit tests in the static config**

```bash
toolbox run -c dev ctest --test-dir /tmp/bp-static --output-on-failure
```
Expected: `3/3 tests passed`.

- [ ] **Step 6: Commit**

```bash
cd ~/biopass/.worktrees/pr-108
git add auth/CMakeLists.txt auth/pam/CMakeLists.txt \
    auth/face/detection/CMakeLists.txt auth/face/recognition/CMakeLists.txt auth/face/antispoofing/CMakeLists.txt
git commit -m "build: static internal libs option + GNUInstallDirs install rules"
```

---

### Task 4: Tarball script `packaging/fedora/make-tarball.sh`

**Files:**
- Create: `packaging/fedora/make-tarball.sh` (mode 0755)

**Interfaces:**
- Produces: `~/rpmbuild/SOURCES/biopass-<short>.tar.gz` with prefix `biopass-<short>/` and **real** model payloads (git archive alone exports LFS pointers); prints the `%global commit` / `%global commitdate` lines for the spec.

- [ ] **Step 1: Write the script**

```bash
#!/usr/bin/env bash
# Source0 tarball for biopass.spec: git archive of HEAD with git-lfs payloads
# substituted for their pointer files. Run inside the dev toolbox (needs git-lfs):
#   toolbox run -c dev packaging/fedora/make-tarball.sh [outdir]
set -euo pipefail
root=$(git rev-parse --show-toplevel)
cd "$root"
commit=$(git rev-parse HEAD)
short=${commit:0:7}
cdate=$(git show -s --format=%cd --date=format:%Y%m%d HEAD)
prefix="biopass-${short}"
out="${1:-$HOME/rpmbuild/SOURCES}"
mkdir -p "$out"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
git archive --format=tar --prefix="${prefix}/" HEAD | tar -x -C "$tmp"
git lfs ls-files -n | while read -r f; do
    cp --no-preserve=mode "$root/$f" "$tmp/$prefix/$f"
done
tar -C "$tmp" -czf "$out/${prefix}.tar.gz" "$prefix"
echo "wrote: $out/${prefix}.tar.gz"
echo "spec:  %global commit     $commit"
echo "spec:  %global commitdate $cdate"
```

- [ ] **Step 2: Run it and verify the models are payloads, not pointers**

```bash
cd ~/biopass/.worktrees/pr-108 && chmod +x packaging/fedora/make-tarball.sh
toolbox run -c dev packaging/fedora/make-tarball.sh /tmp/bp-src
toolbox run -c dev bash -c 'tar -xzf /tmp/bp-src/biopass-4456896.tar.gz -C /tmp/bp-src && du -h /tmp/bp-src/biopass-4456896/auth/face/models/*.onnx'
```
Expected: script prints the two `%global` lines matching the Global Constraints facts; each `.onnx` is MB-scale (an LFS pointer would be ~130 bytes).

- [ ] **Step 3: Commit**

```bash
cd ~/biopass/.worktrees/pr-108
git add packaging/fedora/make-tarball.sh
git commit -m "packaging: Fedora Source0 tarball script (git archive + LFS payloads)"
```

---

### Task 5: `biopass.spec` + rpmbuild + validation

**Files:**
- Create: `packaging/fedora/biopass.spec`

**Interfaces:**
- Consumes: Task 2/3 CMake options; Task 4 tarball + `%global` lines.
- Produces: `~/rpmbuild/RPMS/x86_64/biopass-0^git20260705.4456896-1.fc44.x86_64.rpm` — the deliverable of this slice.

- [ ] **Step 1: Write the spec**

```spec
# Rebuild for a new snapshot: run packaging/fedora/make-tarball.sh (dev toolbox),
# paste its two %%global lines below, add a changelog entry.
%global commit      4456896077bc52c9ae8ea1be78676755db106c4b
%global shortcommit %(c=%{commit}; echo ${c:0:7})
%global commitdate  20260705
# Camera-capture pin — keep in sync with auth/Dependencies.cmake
%global openpnp_commit 32a9bdd3e8e3a31b12cb6573e7c6076208421651

# CMake source tree is the auth/ subdirectory
%global _vpath_srcdir auth

Name:           biopass
Version:        0^git%{commitdate}.%{shortcommit}
Release:        1%{?dist}
Summary:        Face authentication for Linux with IR-camera liveness support

License:        MIT
URL:            https://github.com/TickLabVN/biopass
# packaging/fedora/make-tarball.sh — git archive of %%{commit} + git-lfs model payloads
Source0:        %{name}-%{shortcommit}.tar.gz
# Not packaged in Fedora; built in-tree, linked statically (see Provides: bundled)
Source1:        https://github.com/openpnp/openpnp-capture/archive/%{openpnp_commit}/openpnp-capture-%{openpnp_commit}.tar.gz

BuildRequires:  cmake >= 3.22
BuildRequires:  gcc-c++
BuildRequires:  make
BuildRequires:  cli11-devel
BuildRequires:  onnxruntime-devel
BuildRequires:  pam-devel
BuildRequires:  spdlog-devel
BuildRequires:  stb_image-devel
BuildRequires:  stb_image_write-devel
BuildRequires:  turbojpeg-devel
BuildRequires:  yaml-cpp-devel

Provides:       bundled(openpnp-capture) = 0^git.%(c=%{openpnp_commit}; echo ${c:0:7})

%description
PAM-based face authentication using ONNX models (YOLOv8-face detection,
EdgeFace recognition), with IR-camera support: pulsed-flood-torch liveness
validation and IR enrollment for Windows Hello style 2D-IR cameras.
The package ships the PAM module (pam_biopass.so), the biopass-helper
binary it execs, and the ONNX models. PAM stack wiring is left to the
administrator — see the PAM documentation in %%doc.

%prep
%autosetup -n %{name}-%{shortcommit}
tar -xzf %{SOURCE1}

%build
%cmake \
    -DBIOPASS_SYSTEM_DEPS=ON \
    -DBIOPASS_SHARED_INTERNAL_LIBS=OFF \
    -DBIOPASS_OPENPNP_STATIC=ON \
    -DBIOPASS_OPENCV_GREY_CAPTURE=OFF \
    -DBUILD_TESTS=ON \
    -DFETCHCONTENT_SOURCE_DIR_OPENPNP-CAPTURE=$(pwd)/openpnp-capture-%{openpnp_commit}
%cmake_build

%install
%cmake_install
# PAM module naming convention (pam_*.so)
mv %{buildroot}%{_libdir}/security/libbiopass_pam.so \
   %{buildroot}%{_libdir}/security/pam_biopass.so
# ONNX models (arch-independent data)
install -Dm0644 auth/face/models/*.onnx -t %{buildroot}%{_datadir}/%{name}/models/

%check
%ctest

%files
%license LICENSE
%doc README.md docs/PAM.md
%{_bindir}/biopass-helper
%{_libdir}/security/pam_biopass.so
%dir %{_datadir}/%{name}
%dir %{_datadir}/%{name}/models
%{_datadir}/%{name}/models/*.onnx

%changelog
* Sun Jul 05 2026 Gen Zhang <genneth@gmail.com> - 0^git20260705.4456896-1
- Initial package: molly-ir snapshot (IR unlock, pulse_only liveness)
- System onnxruntime/yaml-cpp/spdlog/stb; static openpnp-capture (bundled)
```

- [ ] **Step 2: Stage sources and fetch Source1**

```bash
cd ~/biopass/.worktrees/pr-108
toolbox run -c dev bash -c 'mkdir -p ~/rpmbuild/SOURCES && packaging/fedora/make-tarball.sh && spectool -g -C ~/rpmbuild/SOURCES packaging/fedora/biopass.spec'
```
Expected: tarball written; spectool downloads `openpnp-capture-32a9bdd….tar.gz` into `~/rpmbuild/SOURCES`.

- [ ] **Step 3: Build the RPM**

```bash
toolbox run -c dev rpmbuild -ba packaging/fedora/biopass.spec 2>&1 | tail -20
```
Expected: `%check` section shows `3/3 tests passed`; exits 0; writes `~/rpmbuild/RPMS/x86_64/biopass-0^git20260705.4456896-1.fc44.x86_64.rpm` (+ debuginfo/debugsource + SRPM).
Known wrinkle: openpnp-capture's CMake runs `git_describe` — from a tarball this yields a NOTFOUND version string but must not fail the build. If it *does* fail configure, extract Source1 with `git init && git add -A && git commit -qm pkg` shims **not** — instead pass `-DGITVERSION=pkg` if their CMake respects a preset, or as last resort patch their `CMakeLists.txt` via a `Patch0` in this spec. Record whichever was needed.

- [ ] **Step 4: Validate the artifact — layout, requires, lint**

```bash
cd ~/biopass/.worktrees/pr-108
RPM=$(toolbox run -c dev bash -c 'ls ~/rpmbuild/RPMS/x86_64/biopass-0^git*.rpm | head -1')
toolbox run -c dev rpm -qlp "$RPM"
toolbox run -c dev bash -c "rpm -qp --requires '$RPM' | grep -E 'libonnxruntime|libturbojpeg|libyaml-cpp' "
toolbox run -c dev rpmlint "$RPM"
```
Expected layout: `/usr/bin/biopass-helper`, `/usr/lib64/security/pam_biopass.so`, `/usr/share/biopass/models/{edgeface_s_gamma_05,edgeface_xs_gamma_06,mobilenetv3_antispoof,yolov8n-face}.onnx`, license+docs — nothing else.
Expected requires: `libonnxruntime.so.1…`, `libturbojpeg.so.0…`, `libyaml-cpp.so.0.8…` present (these are what pull the 6-package runtime set on the host; spdlog is header-only so no libspdlog dependency — design's table said 7, note the improvement).
Expected rpmlint: no errors; warnings triaged (`no-manual-page` acceptable; any `binary-or-shlib-defines-rpath` must be fixed in Task 3's CMake, not waived).

- [ ] **Step 5: Smoke-run the packaged helper (toolbox, no host install)**

```bash
toolbox run -c dev bash -c 'cd $(mktemp -d) && rpm2cpio ~/rpmbuild/RPMS/x86_64/biopass-0^git*.rpm | cpio -idm --quiet && ./usr/bin/biopass-helper --help'
```
Expected: helper prints its CLI help (auth/enroll/enroll-ir subcommands) — proving the packaged binary runs against pure system libs.

- [ ] **Step 6: Commit**

```bash
cd ~/biopass/.worktrees/pr-108
git add packaging/fedora/biopass.spec
git commit -m "packaging: Fedora spec — system deps, static openpnp, pam_biopass.so, models in /usr/share"
```

---

## Self-review notes

- Spec coverage vs design doc: system deps (Task 2), static internal libs + install fixes (Task 3), tarball with LFS (Task 4), spec/conventions/`%check`/bundled-Provides/rename/models-in-datadir (Task 5). Install/PAM/conformance are explicitly the next slice per the design.
- The design's runtime table lists spdlog as a runtime dep; header-only consumption means it drops out (validated in Task 5 Step 4). Favorable deviation — update the design's table when closing the slice.
- `BIOPASS_OPENCV_GREY_CAPTURE=OFF` is set everywhere: AUTO would silently link OpenCV if present in the toolbox and bloat Requires.
