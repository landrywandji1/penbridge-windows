cmake_minimum_required(VERSION 3.20)

# ---------------------------------------------------------------------------
# Version: derived from the git commit count so CI and local builds agree.
#   versionCode = N  (git rev-list --count HEAD)
#   versionName = 1.0.N
# A build outside a git checkout falls back to N = 0.
# ---------------------------------------------------------------------------
set(PENBRIDGE_VERSION_CODE 0)
find_package(Git QUIET)
if(GIT_FOUND AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.git")
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" rev-list --count HEAD
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        OUTPUT_VARIABLE PENBRIDGE_VERSION_CODE
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET)
endif()
if(NOT PENBRIDGE_VERSION_CODE MATCHES "^[0-9]+$")
    set(PENBRIDGE_VERSION_CODE 0)
endif()
# Allow CI to override explicitly (e.g. shallow clones).
if(DEFINED ENV{PENBRIDGE_VERSION_CODE} AND NOT "$ENV{PENBRIDGE_VERSION_CODE}" STREQUAL "")
    set(PENBRIDGE_VERSION_CODE "$ENV{PENBRIDGE_VERSION_CODE}")
endif()
set(PENBRIDGE_VERSION_NAME "1.0.${PENBRIDGE_VERSION_CODE}")

project(PenBridge VERSION 1.0.${PENBRIDGE_VERSION_CODE} LANGUAGES CXX)

message(STATUS "PenBridge version: ${PENBRIDGE_VERSION_NAME} (code ${PENBRIDGE_VERSION_CODE})")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_options(/W3 /EHsc /utf-8 /permissive-)
    add_compile_definitions(UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
                            _CRT_SECURE_NO_WARNINGS _WIN32_WINNT=0x0A00)
endif()

# Generate the version header.
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/version.h.in"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/version.h"
    @ONLY)

add_executable(PenBridge WIN32
    src/main.cpp
    src/AppState.cpp
    src/Protocol.cpp
    src/Server.cpp
    src/Whiteboard.cpp
    src/Video.cpp
    src/PenInject.cpp
    src/Monitors.cpp
    src/Updater.cpp
    src/Config.cpp
    src/StatusWindow.cpp
    src/Qr.cpp
    src/Log.cpp
    third_party/qrcodegen.cpp
    src/app.rc
)

target_include_directories(PenBridge PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party"
    "${CMAKE_CURRENT_BINARY_DIR}/generated"
)

# Windows system libraries used across the app.
target_link_libraries(PenBridge PRIVATE
    ws2_32        # Winsock2 (TCP server)
    iphlpapi      # GetAdaptersAddresses (LAN IPv4)
    d2d1          # Direct2D (whiteboard)
    dwrite        # DirectWrite (text on whiteboard)
    winhttp       # Updater HTTP GET
    shlwapi       # path helpers
    comctl32      # common controls
    user32 gdi32 ole32 shell32
)

# Static runtime so the shipped exe needs no VC++ redistributable.
set_property(TARGET PenBridge PROPERTY
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# We embed our own manifest via app.rc, so disable the linker's auto-generated
# one (otherwise CVT1100: duplicate MANIFEST resource).
if(MSVC)
    target_link_options(PenBridge PRIVATE /MANIFEST:NO)
endif()
