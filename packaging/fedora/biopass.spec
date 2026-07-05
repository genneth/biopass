# Rebuild for a new snapshot: run packaging/fedora/make-tarball.sh (dev toolbox),
# paste its two %%global lines below, add a changelog entry.
%global commit      a7bfa6650697c3c321b25c9d5c781336a29d7fe5
%global shortcommit %(c=%{commit}; echo ${c:0:7})
%global commitdate  20260705
# Camera-capture pin — keep in sync with auth/Dependencies.cmake
%global openpnp_commit 32a9bdd3e8e3a31b12cb6573e7c6076208421651

# CMake source tree is the auth/ subdirectory
%global _vpath_srcdir auth

# PAM modules are private: never export library Provides for them
%global __provides_exclude_from ^%{_libdir}/security/.*\\.so$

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
# openpnp-capture's linux backend links gio/gobject for device enumeration
BuildRequires:  glib2-devel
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
administrator — see the shipped PAM setup documentation.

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
# ONNX models (arch-independent data)
install -Dm0644 auth/face/models/*.onnx -t %{buildroot}%{_datadir}/%{name}/models/
# openpnp-capture is linked statically; drop its exported devel artifacts
rm -rf %{buildroot}%{_includedir}/openpnp-capture.h \
       %{buildroot}%{_libdir}/cmake/openpnp-capture \
       %{buildroot}%{_libdir}/libopenpnp-capture.a

%check
%ctest

# rpmlint: E pam-unauthorized-module is expected (whitelist-based check;
# fine for a locally-built module), W no-manual-page accepted.
%files
%license LICENSE
%doc README.md docs/PAM.md
%{_bindir}/biopass-helper
%{_libdir}/security/pam_biopass.so
%dir %{_datadir}/%{name}
%dir %{_datadir}/%{name}/models
%{_datadir}/%{name}/models/*.onnx

%changelog
* Sun Jul 05 2026 Gen Zhang <genneth@gmail.com> - 0^git20260705.a7bfa66-1
- Final-review fixes: PAM module named at source (no %%install mv), fix
  GNUInstallDirs include ordering, exclude PAM module from Provides
* Sun Jul 05 2026 Gen Zhang <genneth@gmail.com> - 0^git20260705.59a9732-1
- Initial package: molly-ir snapshot (IR unlock, pulse_only liveness)
- System onnxruntime/yaml-cpp/spdlog/stb; static openpnp-capture (bundled)
