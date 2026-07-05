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
