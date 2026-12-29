# SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.16)

# The version is in VERSION. Nix passes the full one of a development build.
if(NOT DEFINED PROJECT_VERSION_FULL)
  file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" PROJECT_VERSION_FULL LIMIT_COUNT 1)
endif()
string(REGEX MATCH "^[0-9]+(\\.[0-9]+)*" _version "${PROJECT_VERSION_FULL}")

project(papyrus-legends VERSION ${_version} LANGUAGES C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
include(GNUInstallDirs)

if(EMSCRIPTEN)
  set(_web ON)
else()
  set(_web OFF)
endif()
option(PAPYRUS_GLES "Use OpenGL ES 3.0 instead of OpenGL 3.3" ${_web})
# Unicorn is GPL-2.0-only in parts, so programs with it must not be passed on.
option(PAPYRUS_INTERPRETER "Run the games with our own interpreter instead of Unicorn" ON)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR STREQUAL "aarch64")
  set(_jit ON)
else()
  set(_jit OFF)
endif()
option(PAPYRUS_JIT "Translate the games to the code of 64-bit ARM" ${_jit})
option(PAPYRUS_OPENXR "Support headsets through OpenXR" ON)
set(NUKED_OPL3_DIR "" CACHE PATH "Sources of Nuked-OPL3")
if(NOT EXISTS "${NUKED_OPL3_DIR}/opl3.c")
  message(FATAL_ERROR "Set NUKED_OPL3_DIR to the sources of Nuked-OPL3")
endif()

file(GLOB _sources CONFIGURE_DEPENDS src/*.c)
if(WIN32)
  enable_language(RC)
  list(APPEND _sources mk/windows/papyrus-legends.rc)
endif()
add_executable(papyrus-legends ${_sources} ${NUKED_OPL3_DIR}/opl3.c)
target_include_directories(papyrus-legends SYSTEM PRIVATE ${NUKED_OPL3_DIR})
target_compile_options(papyrus-legends PRIVATE $<$<COMPILE_LANGUAGE:C>:-Wall;-Wextra>)
target_compile_definitions(papyrus-legends PRIVATE PAPYRUS_VERSION="${PROJECT_VERSION_FULL}")
# The interpreter gains a third from it.
set_source_files_properties(src/interpreter.c PROPERTIES COMPILE_OPTIONS -O3)

# Cross builds without packages pass the include directories and libraries
# (nix/wasm.nix, nix/r36s.nix).
if(NOT SDL3_LIBRARIES)
  find_package(SDL3 REQUIRED CONFIG)
  set(SDL3_LIBRARIES SDL3::SDL3)
endif()
if(NOT ZLIB_LIBRARIES)
  find_package(ZLIB REQUIRED)
  set(ZLIB_LIBRARIES ZLIB::ZLIB)
endif()
target_include_directories(papyrus-legends PRIVATE ${SDL3_INCLUDE_DIRS} ${ZLIB_INCLUDE_DIRS})
target_link_libraries(papyrus-legends PRIVATE ${SDL3_LIBRARIES} ${ZLIB_LIBRARIES} m)

if(PAPYRUS_INTERPRETER)
  target_compile_definitions(papyrus-legends PRIVATE PAPYRUS_INTERPRETER)
  if(PAPYRUS_JIT)
    target_compile_definitions(papyrus-legends PRIVATE PAPYRUS_JIT)
  endif()
elseif(UNICORN_LIBRARIES)
  target_include_directories(papyrus-legends PRIVATE ${UNICORN_INCLUDE_DIRS})
  target_link_libraries(papyrus-legends PRIVATE ${UNICORN_LIBRARIES})
else()
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(UNICORN REQUIRED IMPORTED_TARGET unicorn)
  target_link_libraries(papyrus-legends PRIVATE PkgConfig::UNICORN)
endif()
if(PAPYRUS_GLES)
  target_compile_definitions(papyrus-legends PRIVATE PAPYRUS_GLES)
endif()
if(PAPYRUS_OPENXR AND NOT EMSCRIPTEN)
  find_package(OpenXR REQUIRED CONFIG)
  target_compile_definitions(papyrus-legends PRIVATE PAPYRUS_OPENXR)
  target_link_libraries(papyrus-legends PRIVATE OpenXR::openxr_loader ${CMAKE_DL_LIBS})
endif()

if(WIN32)
  target_compile_definitions(papyrus-legends PRIVATE _WIN32_WINNT=0x0601 __USE_MINGW_ANSI_STDIO=1)
  # Messages have to be readable in a terminal.
  target_link_options(papyrus-legends PRIVATE -static-libgcc -mconsole)
endif()

if(EMSCRIPTEN)
  # The emulator has a thread of its own, as everywhere.
  target_compile_options(papyrus-legends PRIVATE -pthread)
  set_target_properties(papyrus-legends PROPERTIES SUFFIX ".html"
    LINK_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/mk/wasm/shell.html)
  target_link_options(papyrus-legends PRIVATE
    --shell-file ${CMAKE_CURRENT_SOURCE_DIR}/mk/wasm/shell.html
    -pthread
    -sPTHREAD_POOL_SIZE=3
    -sINITIAL_MEMORY=268435456
    -sALLOW_MEMORY_GROWTH=1
    # A resizable buffer, which TextDecoder rejects, is the default.
    -sGROWABLE_ARRAYBUFFERS=0
    -sFORCE_FILESYSTEM=1
    -lidbfs.js
    -sMIN_WEBGL_VERSION=2
    -sMAX_WEBGL_VERSION=2
    -sSTACK_SIZE=1048576
    -sDEFAULT_PTHREAD_STACK_SIZE=1048576
    -sINVOKE_RUN=0
    "-sEXPORTED_RUNTIME_METHODS=FS,ENV,callMain,addRunDependency,removeRunDependency"
    -sENVIRONMENT=web,worker)
  set(_page ${CMAKE_CURRENT_BINARY_DIR}/papyrus-legends)
  install(FILES ${_page}.js ${_page}.wasm mk/wasm/coi-sw.js DESTINATION .)
  install(FILES ${_page}.html DESTINATION . RENAME index.html)
else()
  install(TARGETS papyrus-legends DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
