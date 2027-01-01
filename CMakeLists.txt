# =============================================================================
# CriptoGualet - root CMake configuration
# =============================================================================
# Standard CMake file ordering (kept deliberately):
#   1. cmake_minimum_required()  - MUST be the first command
#   2. toolchain setup           - only what must exist before project()
#   3. project()
#   4. includes / options / flags
#   5. find_package() dependencies
#   6. RPATH settings            - BEFORE add_subdirectory() so targets
#                                   actually receive the properties
#   7. add_subdirectory() / tests
#   8. CPack                     - include(CPack) always last
#
# Compiler/toolset selection on Windows is handled by CMakePresets.json
# ("toolset": "ClangCL", VS generator) or by the environment - NOT by
# pinning CMAKE_CXX_COMPILER here. Hand-picking cl.exe paths conflicts
# with the VS generator and breaks on toolset updates.
# =============================================================================

cmake_minimum_required(VERSION 3.25)

# -----------------------------------------------------------------------------
# vcpkg toolchain fallback (must be before project())
# -----------------------------------------------------------------------------
# Preferred: pass CMAKE_TOOLCHAIN_FILE via a preset or -D on the command line
# (this is what CMakePresets.json and CI do). The fallbacks below only engage
# when nothing was provided AND the vcpkg toolchain file actually exists,
# so a stale/broken VCPKG_ROOT cannot abort the configure.
if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  if(DEFINED ENV{VCPKG_ROOT} AND EXISTS "$ENV{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake")
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake"
        CACHE FILEPATH "Path to vcpkg toolchain file")
  elseif(EXISTS "$ENV{HOME}/vcpkg/scripts/buildsystems/vcpkg.cmake")
    set(CMAKE_TOOLCHAIN_FILE "$ENV{HOME}/vcpkg/scripts/buildsystems/vcpkg.cmake"
        CACHE FILEPATH "Path to vcpkg toolchain file")
    message(STATUS "VCPKG_ROOT not usable; using fallback toolchain: $ENV{HOME}/vcpkg")
  endif()
endif()

# With the 3.25 policy baseline, CMP0091 is NEW: CMake manages the MSVC
# runtime itself and the default is already the desired
#   "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL"   (/MD release, /MDd debug)
# for every generator. Only the fuzzing section below overrides it (it needs
# the static runtime to match libFuzzer's MT build).

project(CriptoGualet
  VERSION 1.0.0
  DESCRIPTION "Secure Non-Custodial Cryptocurrency Wallet"
  HOMEPAGE_URL "https://github.com/erickherrera/CriptoGualet"
  LANGUAGES CXX)

include(CheckCXXCompilerFlag)

# Flat "lib" layout: keeps $ORIGIN/../lib RPATH and qt.conf plugin paths
# valid on multiarch distros where GNUInstallDirs would otherwise pick
# lib/x86_64-linux-gnu.
set(CMAKE_INSTALL_LIBDIR "lib" CACHE PATH "Library install directory (flat)")
include(GNUInstallDirs)

# -----------------------------------------------------------------------------
# Compiler information
# -----------------------------------------------------------------------------
message(STATUS "CMake Generator: ${CMAKE_GENERATOR}")
message(STATUS "C++ Compiler ID: ${CMAKE_CXX_COMPILER_ID}")
message(STATUS "C++ Compiler: ${CMAKE_CXX_COMPILER}")

# -----------------------------------------------------------------------------
# Build options
# Declared unconditionally at top level so cmake-gui / -D sees them for every
# build type and generator (multi-config generators never set CMAKE_BUILD_TYPE,
# so options hidden inside build-type if()s silently never exist there).
# -----------------------------------------------------------------------------
option(BUILD_GUI_QT "Build the Qt GUI wallet app" ON)
option(ENABLE_UNITY_BUILD "Enable CMake unity build for faster compiles" OFF)
option(ENABLE_FUZZING "Enable fuzzing targets (requires Clang with libFuzzer)" OFF)
option(ENABLE_ASAN "Enable AddressSanitizer for Debug configs (Clang/GCC)" OFF)
option(ENABLE_UBSAN "Enable UndefinedBehaviorSanitizer for Debug configs (Clang/GCC)" OFF)
option(ENABLE_LTO "Enable Link-Time Optimization for Release configs" OFF)
option(CRIPTOGUALET_DEV_DATABASE
  "Store the wallet database in an isolated developer directory instead of the installed app directory"
  OFF)

# Isolate developer builds from the installed application's user database.
# Any non-Release configuration (Debug, RelWithDebInfo, etc.) or any build with
# -DCRIPTOGUALET_DEV_DATABASE=ON (including all local CMakePresets.json presets)
# uses a separate developer directory, filename, and encryption key salt.
if(CRIPTOGUALET_DEV_DATABASE)
  add_compile_definitions(CRIPTOGUALET_USE_DEV_DATABASE=1)
else()
  add_compile_definitions("$<$<NOT:$<CONFIG:Release>>:CRIPTOGUALET_USE_DEV_DATABASE=1>")
endif()

set(CRYPTOGUWALET_VS_STARTUP_TARGET "" CACHE STRING
    "Default Visual Studio startup target (leave empty to select in IDE)")

# Predictable output location: <build>/bin (launch.vs.json relies on this)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

# C++ standard (presets may override; default C++20)
if(NOT DEFINED CMAKE_CXX_STANDARD)
  set(CMAKE_CXX_STANDARD 20)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
endif()

# -----------------------------------------------------------------------------
# Development helper: reset the local application database
# -----------------------------------------------------------------------------
# The build system must never delete user data as a side effect of configuring.
# Run this explicitly when you want a clean wallet database:
#   cmake --build <build-dir> --target reset-db
add_custom_target(reset-db
  COMMAND "${CMAKE_COMMAND}"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/ResetDatabase.cmake"
  COMMENT "Deleting the local CriptoGualet development database"
  VERBATIM
)

# -----------------------------------------------------------------------------
# Compiler flags
# Added via add_compile_options()/add_compile_definitions() - never by
# mutating CMAKE_CXX_FLAGS (cache mutation leaks across reconfigures).
# -----------------------------------------------------------------------------
if(WIN32 AND (MSVC OR CMAKE_CXX_COMPILER_ID MATCHES "Clang"))
  add_compile_options(/Zc:__cplusplus /MP)
  # Parallel compilation is worth having on every MSVC/clang-cl build, so /MP
  # is unconditional (previously an opt-in that defaulted off).
  add_compile_definitions(CRYPTO_NO_ASAN)

  # Suppress easily-swappable-parameters warnings (C26456) fired from
  # third-party headers (cpr etc.) and silence all warnings from external
  # includes marked SYSTEM by CMake/imported targets.
  add_compile_options(/wd26456 /external:W0)
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  # Enhanced warning set for a crypto wallet
  add_compile_options(
    -Wall
    -Wextra
    -Werror=return-type
    -Werror=uninitialized
    -Werror=delete-non-virtual-dtor
    -Wunused-result
    -Wformat-security
    -Wnull-dereference
    -Wdangling
    -Wshadow
    -Wold-style-cast
    -Wcast-align
    -Woverloaded-virtual
    -Wno-c++98-compat
    -Wno-c++98-compat-pedantic
  )

  # Suppress bugprone warning for third-party libs (e.g. cpr)
  check_cxx_compiler_flag("-Wno-bugprone-easily-swappable-parameters"
    CLANG_SUPPORTS_BUGPRONE_EASILY_SWAPPABLE_PARAMS)
  if(CLANG_SUPPORTS_BUGPRONE_EASILY_SWAPPABLE_PARAMS)
    add_compile_options(-Wno-bugprone-easily-swappable-parameters)
  endif()

  if(CMAKE_CXX_COMPILER MATCHES "clang-cl")
    message(STATUS "ClangCL mode detected - using MSVC compatibility")
    # Core MSVC ABI compatibility for Qt integration. clang-cl derives the
    # MSVC compatibility version from the toolchain automatically, so it is
    # deliberately NOT pinned here anymore.
    add_compile_options(-fms-extensions)
    add_compile_definitions(_ENABLE_EXTENDED_ALIGNED_STORAGE _CRT_SECURE_NO_WARNINGS)
    add_compile_options(
      -Wno-nonportable-system-include-path
      -Wno-gnu-zero-variadic-macro-arguments
    )
  else()
    message(STATUS "Pure Clang mode detected")
  endif()
endif()

# Sanitizers (Debug configurations only; works for single- AND multi-config
# generators via the $<CONFIG:Debug> generator expression)
if(ENABLE_ASAN AND NOT MSVC)
  add_compile_options(
    "$<$<CONFIG:Debug>:-fsanitize=address;-fno-omit-frame-pointer;-fno-optimize-sibling-calls>")
  add_link_options("$<$<CONFIG:Debug>:-fsanitize=address;-fno-omit-frame-pointer>")
  message(STATUS "AddressSanitizer enabled for Debug configurations")
endif()

if(ENABLE_UBSAN AND NOT MSVC)
  add_compile_options("$<$<CONFIG:Debug>:-fsanitize=undefined>")
  add_link_options("$<$<CONFIG:Debug>:-fsanitize=undefined>")
  message(STATUS "UndefinedBehaviorSanitizer enabled for Debug configurations")
endif()

# Link-Time Optimization via CMake's IPO support (not raw -flto flags)
if(ENABLE_LTO)
  include(CheckIPOSupported)
  check_ipo_supported(RESULT CG_IPO_SUPPORTED OUTPUT CG_IPO_OUTPUT LANGUAGES CXX)
  if(CG_IPO_SUPPORTED)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
    message(STATUS "Link-Time Optimization enabled for Release configurations")
  else()
    message(WARNING "Link-Time Optimization not supported: ${CG_IPO_OUTPUT}")
  endif()
  unset(CG_IPO_SUPPORTED)
  unset(CG_IPO_OUTPUT)
endif()

if(ENABLE_UNITY_BUILD)
  set(CMAKE_UNITY_BUILD ON)
  set(CMAKE_UNITY_BUILD_BATCH_SIZE 8)
endif()

# -----------------------------------------------------------------------------
# Qt6 GUI
# -----------------------------------------------------------------------------
if(BUILD_GUI_QT)
  if(WIN32)
    # Optional fallback locations for system (non-vcpkg) Qt installations.
    # The canonical way to point CMake at Qt is -DCMAKE_PREFIX_PATH=<Qt>/<kit>
    # or -DQt6_DIR=..., typically from a preset - no version-pinned paths and
    # no forced overrides here.
    file(GLOB CG_QT_KITS "C:/Program Files/Qt/6.*" "C:/Qt/6.*")
    foreach(CG_QT_KIT ${CG_QT_KITS})
      list(APPEND CMAKE_PREFIX_PATH
        "${CG_QT_KIT}/msvc2022_64"
        "${CG_QT_KIT}/msvc2019_64"
        "${CG_QT_KIT}/clang_64"
        "${CG_QT_KIT}/llvm-mingw_64"
        "${CG_QT_KIT}/mingw_64")
    endforeach()
    unset(CG_QT_KIT)
    unset(CG_QT_KITS)
  endif()

  find_package(Qt6 QUIET COMPONENTS Core Widgets Gui Svg Network Concurrent)

  if(Qt6_FOUND)
    qt6_standard_project_setup()
    message(STATUS "Qt6 found at ${Qt6_DIR}")
    message(STATUS "Qt GUI will be built with ${CMAKE_CXX_COMPILER_ID}")
    if(CMAKE_CXX_COMPILER MATCHES "clang-cl")
      message(STATUS "ClangCL+Qt6: Using MSVC-built Qt for ABI compatibility")
    endif()
  else()
    message(WARNING "Qt6 not found (${Qt6_NOT_FOUND_MESSAGE}) - Qt GUI will not be built")
    if(WIN32)
      message(STATUS "Install Qt6 MSVC 2022 64-bit for best ClangCL compatibility")
    else()
      message(STATUS "Linux: apt install qt6-base-dev, or use a vcpkg preset")
    endif()
    set(BUILD_GUI_QT OFF)
  endif()
endif()

# Add cmake modules/scripts directory
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

# -----------------------------------------------------------------------------
# libqrencode (vcpkg CONFIG first, then a manual vcpkg-layout search)
# -----------------------------------------------------------------------------
find_package(libqrencode CONFIG QUIET)
if(libqrencode_FOUND)
  set(LIBQRENCODE_FOUND TRUE CACHE BOOL "libqrencode found" FORCE)
  set(QRENCODE_LIBRARIES qrencode CACHE STRING "libqrencode libraries" FORCE)
  # include directories come from the imported target
  message(STATUS "libqrencode found via vcpkg CONFIG")
else()
  find_path(QRENCODE_INCLUDE_DIR NAMES qrencode.h
    PATHS
      "${VCPKG_INSTALLED_DIR}/x64-windows/include"
      "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/include"
    NO_DEFAULT_PATH
  )
  find_library(QRENCODE_LIBRARY_RELEASE NAMES qrencode
    PATHS
      "${VCPKG_INSTALLED_DIR}/x64-windows/lib"
      "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/lib"
    NO_DEFAULT_PATH
  )
  find_library(QRENCODE_LIBRARY_DEBUG NAMES qrencoded
    PATHS
      "${VCPKG_INSTALLED_DIR}/x64-windows/debug/lib"
      "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/debug/lib"
    NO_DEFAULT_PATH
  )
  if(QRENCODE_INCLUDE_DIR AND QRENCODE_LIBRARY_RELEASE)
    set(LIBQRENCODE_FOUND TRUE CACHE BOOL "libqrencode found" FORCE)
    if(QRENCODE_LIBRARY_DEBUG)
      set(QRENCODE_LIBRARIES
        optimized ${QRENCODE_LIBRARY_RELEASE} debug ${QRENCODE_LIBRARY_DEBUG}
        CACHE STRING "libqrencode libraries" FORCE)
    else()
      set(QRENCODE_LIBRARIES ${QRENCODE_LIBRARY_RELEASE}
        CACHE STRING "libqrencode libraries" FORCE)
    endif()
    set(QRENCODE_INCLUDE_DIR ${QRENCODE_INCLUDE_DIR}
        CACHE PATH "libqrencode include dir" FORCE)
    message(STATUS "libqrencode found via manual vcpkg search")
  endif()
endif()

if(LIBQRENCODE_FOUND)
  message(STATUS "libqrencode found - QR code functionality enabled")
else()
  message(WARNING "libqrencode not found - QR code functionality will use fallback")
endif()

# -----------------------------------------------------------------------------
# BlockCypher dependencies
# -----------------------------------------------------------------------------
if(EXISTS "${VCPKG_INSTALLED_DIR}")
  if(WIN32)
    list(APPEND CMAKE_PREFIX_PATH "${VCPKG_INSTALLED_DIR}/x64-windows")
  elseif(DEFINED VCPKG_TARGET_TRIPLET AND EXISTS "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
    list(APPEND CMAKE_PREFIX_PATH "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
  elseif(APPLE)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64")
      list(APPEND CMAKE_PREFIX_PATH "${VCPKG_INSTALLED_DIR}/arm64-osx")
    else()
      list(APPEND CMAKE_PREFIX_PATH "${VCPKG_INSTALLED_DIR}/x64-osx")
    endif()
  else()
    list(APPEND CMAKE_PREFIX_PATH "${VCPKG_INSTALLED_DIR}/x64-linux")
  endif()
endif()

find_package(cpr CONFIG QUIET)
find_package(nlohmann_json CONFIG QUIET)
find_package(unofficial-sodium CONFIG QUIET)
find_package(OpenSSL QUIET)

if(cpr_FOUND AND nlohmann_json_FOUND)
  set(BLOCKCYPHER_AVAILABLE TRUE CACHE BOOL "BlockCypher API dependencies found" FORCE)
  message(STATUS "BlockCypher API dependencies found")
else()
  set(BLOCKCYPHER_AVAILABLE FALSE CACHE BOOL "BlockCypher API dependencies found" FORCE)
  message(STATUS "BlockCypher API dependencies not found - run 'vcpkg install' "
                 "to install cpr and nlohmann-json")
endif()

# -----------------------------------------------------------------------------
# Fuzzing Support - must be configured BEFORE adding backend components
# -----------------------------------------------------------------------------
if(ENABLE_FUZZING)
  message(STATUS "Fuzzing support enabled - configuring sanitizer flags")

  # Sanitizer flags must be applied globally BEFORE any targets are defined:
  # all linked libraries must be compiled with the same instrumentation.
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    set(FUZZER_FLAGS "-fsanitize=fuzzer,address,undefined")
    add_compile_options(${FUZZER_FLAGS})

    # On Windows with MSVC-style builds the fuzzer libraries are built with the
    # static runtime (MT), so everything must match MT_StaticRelease.
    if(WIN32 AND CMAKE_GENERATOR MATCHES "Visual Studio")
      set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
      message(STATUS "Set MSVC runtime library to MultiThreaded (MT) for fuzzing compatibility")
    else()
      # On non-Windows platforms, standard linker flags work.
      add_link_options(${FUZZER_FLAGS})
    endif()

    # On Windows + Visual Studio generator, lld-link does not automatically
    # include the sanitizer runtime libraries the way the clang driver does,
    # so locate and link them explicitly.
    if(WIN32 AND CMAKE_GENERATOR MATCHES "Visual Studio")
      get_filename_component(CLANG_DIR "${CMAKE_CXX_COMPILER}" DIRECTORY)
      set(CLANG_LIB_DIR "${CLANG_DIR}/../lib/clang")
      file(GLOB CLANG_VERSION_DIRS "${CLANG_LIB_DIR}/*")
      # GLOB sorts lexicographically: take the LAST (newest) clang version.
      list(SORT CLANG_VERSION_DIRS)
      list(REVERSE CLANG_VERSION_DIRS)
      if(CLANG_VERSION_DIRS)
        list(GET CLANG_VERSION_DIRS 0 CLANG_VERSION_DIR)
        set(CLANG_RT_DIR "${CLANG_VERSION_DIR}/lib/windows")

        if(EXISTS "${CLANG_RT_DIR}")
          set(FUZZER_SANITIZER_LIBS
            "${CLANG_RT_DIR}/clang_rt.fuzzer-x86_64.lib"
            "${CLANG_RT_DIR}/clang_rt.asan_dynamic-x86_64.lib"
            "${CLANG_RT_DIR}/clang_rt.asan_dynamic_runtime_thunk-x86_64.lib"
            "${CLANG_RT_DIR}/clang_rt.ubsan_standalone-x86_64.lib"
            "${CLANG_RT_DIR}/clang_rt.ubsan_standalone_cxx-x86_64.lib"
            CACHE STRING "Fuzzer sanitizer libraries" FORCE)
          message(STATUS "Found clang runtime libraries at: ${CLANG_RT_DIR}")
          message(STATUS "Sanitizer libraries will be linked to fuzzing targets")
        else()
          message(WARNING "Could not find clang runtime directory: ${CLANG_RT_DIR}")
        endif()
      else()
        message(WARNING "Could not find clang version directory in: ${CLANG_LIB_DIR}")
      endif()
    endif()

    message(STATUS "Applied sanitizer flags globally for fuzzing build: ${FUZZER_FLAGS}")
  else()
    message(FATAL_ERROR "Fuzzing requires Clang compiler with libFuzzer support. "
                        "Current compiler: ${CMAKE_CXX_COMPILER_ID}. "
                        "Please use Clang or disable fuzzing with -DENABLE_FUZZING=OFF")
  endif()
else()
  message(STATUS "Fuzzing support disabled (use -DENABLE_FUZZING=ON to enable)")
endif()

# -----------------------------------------------------------------------------
# RPATH Configuration for Relocatable Binaries
# -----------------------------------------------------------------------------
# These initialize target properties when targets are CREATED, so they must be
# set BEFORE add_subdirectory() calls. Placing them after subdirectories (as
# this file previously did) made the whole section a silent no-op.

# Use RPATH in the build tree (allows running from the build directory)
set(CMAKE_SKIP_BUILD_RPATH FALSE)

# Don't use the install RPATH during build (use build tree paths)
set(CMAKE_BUILD_WITH_INSTALL_RPATH FALSE)

# Installed binaries find libraries relative to the executable:
#   $ORIGIN (Linux) / @executable_path (macOS)
if(APPLE)
  set(CMAKE_INSTALL_RPATH
    "@executable_path;@executable_path/../lib;@executable_path/../Frameworks")
  set(CMAKE_MACOSX_RPATH ON)
else()
  set(CMAKE_INSTALL_RPATH "$ORIGIN;$ORIGIN/../lib")
endif()

# Add automatically determined parts of the RPATH (libraries in build tree)
set(CMAKE_INSTALL_RPATH_USE_LINK_PATH TRUE)

# -----------------------------------------------------------------------------
# Components
# -----------------------------------------------------------------------------
add_subdirectory(backend/utils)
add_subdirectory(backend/blockchain)
add_subdirectory(backend/database)
add_subdirectory(backend/repository)
add_subdirectory(backend/core)

add_subdirectory(frontend/qt)

# Test suite
enable_testing()
add_subdirectory(Tests)

# Visual Studio startup target (must come after add_subdirectory)
if(CRYPTOGUWALET_VS_STARTUP_TARGET)
  if(TARGET ${CRYPTOGUWALET_VS_STARTUP_TARGET})
    set_property(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} PROPERTY
      VS_STARTUP_PROJECT ${CRYPTOGUWALET_VS_STARTUP_TARGET})
    message(STATUS "Visual Studio startup target: ${CRYPTOGUWALET_VS_STARTUP_TARGET}")
  else()
    message(WARNING "Requested VS startup target '${CRYPTOGUWALET_VS_STARTUP_TARGET}' does not exist")
  endif()
elseif(TARGET CriptoGualetQt)
  set_property(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT CriptoGualetQt)
  message(STATUS "Visual Studio startup target automatically set to: CriptoGualetQt")
endif()

# -----------------------------------------------------------------------------
# CPack Packaging Configuration
# -----------------------------------------------------------------------------

# Common CPack settings (cross-platform)
set(CPACK_PACKAGE_NAME "CriptoGualet")
set(CPACK_PACKAGE_VENDOR "CriptoGualet Team")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Secure Non-Custodial Cryptocurrency Wallet")
set(CPACK_PACKAGE_VERSION_MAJOR "${PROJECT_VERSION_MAJOR}")
set(CPACK_PACKAGE_VERSION_MINOR "${PROJECT_VERSION_MINOR}")
set(CPACK_PACKAGE_VERSION_PATCH "${PROJECT_VERSION_PATCH}")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_HOMEPAGE_URL "${PROJECT_HOMEPAGE_URL}")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "CriptoGualet")

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
  set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
endif()

# Component-based installation
set(CPACK_COMPONENTS_ALL Runtime)
set(CPACK_COMPONENT_RUNTIME_DISPLAY_NAME "CriptoGualet Application")
set(CPACK_COMPONENT_RUNTIME_DESCRIPTION
  "The CriptoGualet cryptocurrency wallet application and all required dependencies")
set(CPACK_COMPONENT_RUNTIME_REQUIRED TRUE)

if(WIN32)
  set(CPACK_GENERATOR "NSIS;ZIP")

  # Installer icons: .ico is the correct format for MUI_ICON/MUI_UNIICON.
  # (The NSIS *header* image is a different setting - CPACK_NSIS_MUI_HEADERIMAGE -
  # and must be a 150x57 .bmp; it is only set if such a file exists.)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/logo_criptogualet.ico")
    set(CPACK_NSIS_MUI_ICON "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/logo_criptogualet.ico")
    set(CPACK_NSIS_MUI_UNIICON "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/logo_criptogualet.ico")
  endif()
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/logo_criptogualet.bmp")
    set(CPACK_NSIS_MUI_HEADERIMAGE "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/logo_criptogualet.bmp")
  endif()

  # NSIS Installer Configuration
  set(CPACK_NSIS_DISPLAY_NAME "CriptoGualet Wallet")
  set(CPACK_NSIS_PACKAGE_NAME "CriptoGualet")
  set(CPACK_NSIS_INSTALLED_ICON_NAME "bin/CriptoGualetQt.exe")
  set(CPACK_NSIS_HELP_LINK "https://github.com/erickherrera/CriptoGualet")
  set(CPACK_NSIS_URL_INFO_ABOUT "https://github.com/erickherrera/CriptoGualet")
  set(CPACK_NSIS_CONTACT "support@criptogualet.com")
  set(CPACK_NSIS_MODIFY_PATH OFF)
  set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)
  set(CPACK_NSIS_EXECUTABLES_DIRECTORY "bin")

  # Start Menu + Desktop shortcuts
  # Use \\\\ so CPackConfig.cmake retains \\ and emits single \ for NSIS.
  set(CPACK_NSIS_CREATE_ICONS_EXTRA
    "CreateShortCut '$SMPROGRAMS\\\\$STARTMENU_FOLDER\\\\CriptoGualet.lnk' '$INSTDIR\\\\bin\\\\CriptoGualetQt.exe' '' '$INSTDIR\\\\bin\\\\CriptoGualetQt.exe' 0\n  CreateShortCut '$DESKTOP\\\\CriptoGualet.lnk' '$INSTDIR\\\\bin\\\\CriptoGualetQt.exe' '' '$INSTDIR\\\\bin\\\\CriptoGualetQt.exe' 0")

  set(CPACK_NSIS_DELETE_ICONS_EXTRA
    "Delete '$SMPROGRAMS\\\\$STARTMENU_FOLDER\\\\CriptoGualet.lnk'\n  Delete '$DESKTOP\\\\CriptoGualet.lnk'")

  # Install the icon file explicitly so it can be referenced if needed
  install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/logo_criptogualet.ico"
          DESTINATION ${CMAKE_INSTALL_BINDIR}/resources/icons
          COMPONENT Runtime)

  # Add/Remove Programs registry entries (\\\\ becomes \\ in CPackConfig.cmake,
  # which parses to a single \ for NSIS).
  set(CPACK_NSIS_EXTRA_INSTALL_COMMANDS "
    WriteRegStr HKLM 'Software\\\\Microsoft\\\\Windows\\\\CurrentVersion\\\\Uninstall\\\\CriptoGualet' 'DisplayIcon' '$INSTDIR\\\\bin\\\\CriptoGualetQt.exe'
    WriteRegStr HKLM 'Software\\\\Microsoft\\\\Windows\\\\CurrentVersion\\\\Uninstall\\\\CriptoGualet' 'Publisher' 'CriptoGualet Team'
    WriteRegStr HKLM 'Software\\\\Microsoft\\\\Windows\\\\CurrentVersion\\\\Uninstall\\\\CriptoGualet' 'URLInfoAbout' 'https://github.com/erickherrera/CriptoGualet'
    WriteRegStr HKLM 'Software\\\\Microsoft\\\\Windows\\\\CurrentVersion\\\\Uninstall\\\\CriptoGualet' 'DisplayVersion' '${CPACK_PACKAGE_VERSION}'
  ")

  set(CPACK_NSIS_EXTRA_UNINSTALL_COMMANDS "
    DeleteRegKey HKLM 'Software\\\\Microsoft\\\\Windows\\\\CurrentVersion\\\\Uninstall\\\\CriptoGualet'
  ")

  # ---------------------------------------------------------------------------
  # Visual C++ Redistributable Handling
  # ---------------------------------------------------------------------------
  # Bundling the vc_redist installer is more reliable than merge modules: it
  # handles updates and shared components properly, and skips itself if the
  # runtime is already present.
  set(CG_VCREDIST_CANDIDATES)
  if(DEFINED ENV{VCToolsRedistDir})
    file(TO_CMAKE_PATH "$ENV{VCToolsRedistDir}" CG_VCTOOLS_REDIST_DIR)
    list(APPEND CG_VCREDIST_CANDIDATES "${CG_VCTOOLS_REDIST_DIR}/vc_redist.x64.exe")
    unset(CG_VCTOOLS_REDIST_DIR)
  endif()
  file(GLOB CG_VCREDIST_GLOB
    "C:/Program Files/Microsoft Visual Studio/*/*/VC/Redist/MSVC/*/vc_redist.x64.exe")
  list(APPEND CG_VCREDIST_CANDIDATES ${CG_VCREDIST_GLOB})
  list(SORT CG_VCREDIST_CANDIDATES)
  list(REVERSE CG_VCREDIST_CANDIDATES)

  set(VCREDIST_EXECUTABLE "")
  foreach(CG_VCREDIST ${CG_VCREDIST_CANDIDATES})
    if(NOT VCREDIST_EXECUTABLE AND EXISTS "${CG_VCREDIST}")
      set(VCREDIST_EXECUTABLE "${CG_VCREDIST}")
    endif()
  endforeach()
  unset(CG_VCREDIST_GLOB)
  unset(CG_VCREDIST_CANDIDATES)
  unset(CG_VCREDIST)

  if(VCREDIST_EXECUTABLE)
    message(STATUS "Found VC++ Redistributable: ${VCREDIST_EXECUTABLE}")

    install(FILES "${VCREDIST_EXECUTABLE}"
            DESTINATION "redist"
            COMPONENT Runtime)

    set(CPACK_NSIS_EXTRA_INSTALL_COMMANDS "${CPACK_NSIS_EXTRA_INSTALL_COMMANDS}
      ; Install Visual C++ Redistributable
      DetailPrint 'Installing Visual C++ Redistributable...'
      nsExec::ExecToLog '$INSTDIR\\\\redist\\\\vc_redist.x64.exe /install /quiet /norestart'
      Pop $0
      DetailPrint 'VC++ Redistributable installation returned: $0'
    ")
  else()
    message(WARNING "VC++ Redistributable not found. Users may need to install it manually.")
    message(STATUS "Download from: https://aka.ms/vs/17/release/vc_redist.x64.exe")
  endif()

elseif(APPLE)
  set(CPACK_GENERATOR "DragNDrop;ZIP")
  set(CPACK_DMG_VOLUME_NAME "CriptoGualet")
  set(CPACK_DMG_FORMAT "UDZO")
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/resources/macos/dmg-background.tiff")
    set(CPACK_DMG_BACKGROUND_IMAGE
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/macos/dmg-background.tiff")
  endif()
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/resources/macos/dmg-setup.applescript")
    set(CPACK_DMG_DS_STORE_SETUP_SCRIPT
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/macos/dmg-setup.applescript")
  endif()
  # The .app bundle itself is produced by frontend/qt (MACOSX_BUNDLE on the
  # executable, BUNDLE DESTINATION ".") and staged by CPack from the install
  # tree. CI builds the release .dmg with dmgbuild for headless Finder-free
  # .DS_Store generation; local `cpack -G DragNDrop` uses the script above.

elseif(UNIX AND NOT APPLE)
  set(CPACK_GENERATOR "TGZ;DEB;RPM")

  # Desktop integration. Qt plugins are found at runtime via qt.conf installed
  # next to the executable (see frontend/qt), so the Exec line stays simple
  # and no wrapper script or QT_PLUGIN_PATH environment hack is needed.
  set(LINUX_DESKTOP_FILE "${CMAKE_CURRENT_BINARY_DIR}/criptogualet.desktop")
  file(WRITE "${LINUX_DESKTOP_FILE}"
    "[Desktop Entry]\n"
    "Version=1.0\n"
    "Type=Application\n"
    "Name=CriptoGualet\n"
    "Comment=Secure Non-Custodial Cryptocurrency Wallet\n"
    "Exec=CriptoGualetQt\n"
    "Icon=criptogualet\n"
    "Terminal=false\n"
    "Categories=Office;Finance;Qt;\n"
    "Keywords=crypto;wallet;bitcoin;ethereum;blockchain;\n"
  )
  install(FILES "${LINUX_DESKTOP_FILE}"
          DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/applications
          COMPONENT Runtime)

  # Install App Icon (standard path)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/resources/logo_criptogualet.png")
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/resources/logo_criptogualet.png"
            RENAME criptogualet.png
            DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/icons/hicolor/256x256/apps
            COMPONENT Runtime)
  endif()

  # Debian package settings
  set(CPACK_DEBIAN_PACKAGE_MAINTAINER "CriptoGualet Team <support@criptogualet.com>")
  set(CPACK_DEBIAN_PACKAGE_SECTION "finance")
  set(CPACK_DEBIAN_PACKAGE_PRIORITY "optional")
  set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
  # Fallback dependencies (used only when shlibdeps cannot resolve deps)
  set(CPACK_DEBIAN_PACKAGE_DEPENDS
    "libqt6core6, libqt6gui6, libqt6widgets6, libqt6svg6, libqt6network6, libssl3")
  set(CPACK_DEBIAN_PACKAGE_HOMEPAGE "https://github.com/erickherrera/CriptoGualet")

  # RPM package settings
  set(CPACK_RPM_PACKAGE_LICENSE "MIT")
  set(CPACK_RPM_PACKAGE_GROUP "Applications/Finance")
  set(CPACK_RPM_PACKAGE_AUTOREQ ON)
  set(CPACK_RPM_PACKAGE_REQUIRES "qt6-qtbase, qt6-qtsvg, openssl")
  set(CPACK_RPM_PACKAGE_URL "https://github.com/erickherrera/CriptoGualet")

  # Packaging prefix for standard Linux distributions. This affects the
  # install() destination paths (e.g., /usr/bin, /usr/lib) and the package
  # metadata for DEB/RPM packages. CI overrides this via -DCMAKE_INSTALL_PREFIX
  # for staging.
  set(CPACK_PACKAGING_INSTALL_PREFIX "/usr" CACHE PATH
      "Installation prefix for Linux packages")
endif()

include(CPack)
