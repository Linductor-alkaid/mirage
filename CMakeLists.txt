cmake_minimum_required(VERSION 3.25)

project(Mirage
    VERSION 0.1.0
    DESCRIPTION "Mirage: Linux/Windows desktop host for the Mira agent runtime"
    LANGUAGES CXX)

include(GNUInstallDirs)
include(CTest)

option(MIRAGE_BUILD_TESTS "Build Mirage tests" ${BUILD_TESTING})
option(MIRAGE_WARNINGS_AS_ERRORS "Treat Mirage warnings as errors" ON)
option(MIRAGE_ENABLE_PACKAGING
    "Configure CPack DEB package generation (M5-11, DEC-031)" OFF)
option(MIRAGE_ENABLE_CLANG_TIDY "Run clang-tidy while compiling Mirage targets" OFF)
option(MIRAGE_VERIFY_DEPENDENCIES
    "Verify pinned third_party commits against dependencies.lock.json" ON)
option(MIRAGE_FETCH_DEPENDENCIES
    "Sync missing pinned submodules at configure time (OFF: verify-only)" ON)
option(MIRAGE_WITH_MIRA_MBEDTLS
    "Build Mira's pinned Mbed TLS channel adapter (needs third_party/mira/third_party/mbedtls)" OFF)
set(MIRAGE_MIRA_PNG_DEFAULT OFF)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(MIRAGE_MIRA_PNG_DEFAULT ON)
endif()
option(MIRAGE_WITH_MIRA_PNG "Use Mira's system-libpng desktop encoder" ${MIRAGE_MIRA_PNG_DEFAULT})
option(MIRAGE_WITH_PPOCR "Build pinned Mirador PP-OCR/ncnn backend" ${MIRAGE_ENABLE_NATIVE_FRONTEND})

option(MIRAGE_WITH_YOLO "Build optional verified YOLO detector for visual marks" ${MIRAGE_WITH_PPOCR})
if(MIRAGE_WITH_YOLO AND NOT MIRAGE_WITH_PPOCR)
    message(FATAL_ERROR "MIRAGE_WITH_YOLO requires MIRAGE_WITH_PPOCR for the product visual pipeline")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Every source in this tree — Mirage's own and the pinned dependencies built
# from source — is UTF-8. Declaring the charset globally keeps MSVC from
# reading them in the system code page, where a cp936 host fails C4819 under
# -Werror that a cp1252 CI runner never sees (DEC-017's encoding discipline,
# now also enforced for the toolchain entry point; M4-06 full-tree MSVC gate).
if(MSVC)
    add_compile_options(/utf-8)
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(MirageDependencies)
include(MirageWarnings)
include(MirageTests)

if(MIRAGE_ENABLE_CLANG_TIDY)
    find_program(MIRAGE_CLANG_TIDY_EXECUTABLE NAMES clang-tidy REQUIRED)
    set(CMAKE_CXX_CLANG_TIDY "${MIRAGE_CLANG_TIDY_EXECUTABLE}")
endif()

# Pinned dependencies are resolved and verified before any target is defined:
# a drifted checkout must fail configure, not the build (DEC-001).
mirage_resolve_pinned_dependencies()

# ---- pinned third_party consumption -----------------------------------------
# Keep dependency tests/benchmarks/examples out of the Mirage build; Mirage
# tests its own contracts in tests/. TLS channel adapters stay out until a
# milestone needs real model-gateway transport (DEC-002).
set(MIRA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(MIRA_WITH_MBEDTLS "${MIRAGE_WITH_MIRA_MBEDTLS}" CACHE BOOL "" FORCE)
set(MIRA_WITH_PNG "${MIRAGE_WITH_MIRA_PNG}" CACHE BOOL "" FORCE)
set(MIRADOR_BUILD_INTEGRATIONS "${MIRAGE_WITH_PPOCR}" CACHE BOOL "" FORCE)
add_subdirectory(third_party/mira EXCLUDE_FROM_ALL)
include(MirageKairoConsumer)

# ---- Mirage targets ----------------------------------------------------------
add_subdirectory(desktop)
add_subdirectory(runtime)
add_subdirectory(integration)
add_subdirectory(platform)
include(MirageVisionBundle)
add_subdirectory(apps)

if(MIRAGE_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# ---- packaging (M5-11, DEC-031) ----------------------------------------------
# The .deb ships the binaries this build tree produced. Off by default: the
# packaging configuration is release-engineering, not a build prerequisite.
if(MIRAGE_ENABLE_PACKAGING)
    include("${CMAKE_CURRENT_SOURCE_DIR}/packaging/linux/packaging-deb.cmake")
endif()

# ---- developer conveniences --------------------------------------------------
# The -D arguments carry no manual shell quoting: through the Ninja +
# shell layers, escaped quotes would end up inside the value itself and
# silently reduce the script globs to zero files.
add_custom_target(mirage-format-check
    COMMAND ${CMAKE_COMMAND}
            -DROOT_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckFormat.cmake
    COMMENT "Checking Mirage C++ formatting"
    VERBATIM)
add_custom_target(mirage-boundary-check
    COMMAND ${CMAKE_COMMAND}
            -DROOT_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/BoundaryCheck.cmake
    COMMENT "Checking Mirage public headers for pinned third-party includes"
    VERBATIM)
