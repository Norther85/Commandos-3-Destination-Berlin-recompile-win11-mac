# =============================================================================
# Commandos 3: Destination Berlin - static recompilation host (32-bit, MSVC x86)
#
#   py -3 tools/rebase.py && py -3 tools/catalog.py && py -3 run_lift.py
#   build.cmd                # vcvarsall amd64_x86 + CMake + Ninja -> build/commandos3.exe
#   build\commandos3.exe --run
# =============================================================================
cmake_minimum_required(VERSION 3.20)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
project(commandos3 C)

if(NOT WIN32)
  # macOS (Apple silicon or Intel) and Linux: the same lifted C on pcrecomp's
  # win32hle, no Windows and no Wine. mac/port.c and mac/wide.c are the whole host
  # (pcrecomp/docs/MACOS.md):
  #   python3 -I ../pcrecomp/tools/macport/macport.py build .
  set(PCRECOMP "${CMAKE_SOURCE_DIR}/../pcrecomp" CACHE PATH "pcrecomp checkout")
  if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
  endif()
  # Optimised: slower to compile, less of the processor in the game.
  # -DPCRECOMP_GEN_OPT=OFF for a quick build after a new lift.
  option(PCRECOMP_GEN_OPT "optimise the generated C" ON)
  # Each sum rounded on its own, as the original's: every player's game computes the
  # whole mission itself, so a Mac has to get a PC's results to the last bit.
  add_compile_options(-ffp-contract=off)
  include(${PCRECOMP}/cmake/pcrecomp_hle.cmake)
  pcrecomp_hle_executable(commandos3 SOURCES mac/port.c mac/wide.c
    ${PCRECOMP}/runtime/dplay4/dp4.c                 # DirectPlay 4 of our own
    ${PCRECOMP}/runtime/dplay4/dp4hle.c
    ${PCRECOMP}/runtime/recomp32/x87math.c
    DEFINES RECOMP_X87_MATH                          # sin, cos, atan2: a PC's to the last bit, too
            # The x87 stack as a pointer, and what a function pushes in registers: the same numbers
            # sooner. The game unpacks a second of music at once, 41 ms of a picture's 40 before.
            RECOMP_X87_RING RECOMP_X87_LOCAL)
  return()
endif()

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR "the host must be 32-bit: use build.cmd (vcvarsall amd64_x86)")
endif()
if(NOT MSVC)
  message(FATAL_ERROR "runtime/native32 is MSVC x86 inline assembly")
endif()
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

set(PCRECOMP "${CMAKE_SOURCE_DIR}/../pcrecomp" CACHE PATH "pcrecomp checkout")
# Optimised, as EarthSiege 2 does. -DPCRECOMP_GEN_OPT=OFF for a quick build after a new lift.
option(PCRECOMP_GEN_OPT "optimise the generated C" ON)
include(${PCRECOMP}/cmake/pcrecomp_gen.cmake)

add_executable(commandos3 WIN32
  src/runtime/host.c
  src/runtime/d3d8hook.c                             # the picture: Direct3D 8 in a window
  src/runtime/d3d8census.c                           # --d3d8-census
  ${PCRECOMP}/runtime/native32/native32.c
  ${PCRECOMP}/runtime/recomp32/image_loader.c
  ${PCRECOMP}/runtime/recomp32/recomp_trace.c
  ${PCRECOMP}/runtime/dplay4/dp4.c
  ${PCRECOMP}/runtime/dplay4/dp4com.c              # DirectPlay 4 of our own
  ${PCRECOMP}/runtime/dplay4/tests/dp4test.c       # --dptest: it against Microsoft's
  ${PCRECOMP}/runtime/dplay4/tests/dp4tap.c
  ${PCRECOMP}/runtime/recomp32/x87math.c
)
include(${PCRECOMP}/cmake/pcrecomp_present.cmake)
pcrecomp_present(commandos3)            # the window: 4:3, F11, the ini
pcrecomp_gen_sources(commandos3)        # /O2, see above
target_include_directories(commandos3 PRIVATE
  src/runtime src/recomp/gen ${PCRECOMP}/runtime ${PCRECOMP}/runtime/native32 ${PCRECOMP}/runtime/recomp32)
target_compile_definitions(commandos3 PRIVATE RECOMP_RETADDR=0u _CRT_SECURE_NO_WARNINGS
                             RECOMP_FLAT_MEMORY RECOMP_LOCAL_REGS)
# sin, cos, atan2 and the like of our own, near the processor's to the last bit and the same as a Mac's: with Microsoft's
# a mission with a player on a Mac could drift apart one day. OFF: Microsoft's, as before 2026-12-29.
option(COMM3_X87_MATH "the lifted code's sin, cos, atan2 from pcrecomp's x87math.c" ON)
if(COMM3_X87_MATH)
  target_compile_definitions(commandos3 PRIVATE RECOMP_X87_MATH)
endif()
# Linked high and not relocatable, so the guest's 0x00400000 is free.
# /NXCOMPAT is load-bearing: a native call into guest code faults, and that
# fault is the callback trampoline.
# The Windows subsystem with main(): no console window when GOG or Explorer
# starts the installed game (host.c's log_setup finds somewhere to write).
target_link_options(commandos3 PRIVATE /BASE:0x60000000 /FIXED:NO /DYNAMICBASE:NO
                         /NXCOMPAT /LARGEADDRESSAWARE /STACK:0x40000
                         /MANIFESTUAC:NO /MAP /ENTRY:mainCRTStartup)
set_source_files_properties(src/runtime/host.c PROPERTIES COMPILE_OPTIONS "/W3")
target_link_libraries(commandos3 PRIVATE user32 gdi32 kernel32 winmm advapi32 ole32 dxguid dbghelp ws2_32)

# The game's icon and version, from the original exe's resources (made by
# tools/resources.py), so the installed exe looks like the game's.
if(EXISTS "${CMAKE_SOURCE_DIR}/work/commandos3.rc")
  target_sources(commandos3 PRIVATE "${CMAKE_SOURCE_DIR}/work/commandos3.rc")
endif()

option(COMM3_TRACE "record a ring buffer of lifted function entries" OFF)
if(COMM3_TRACE)
  target_compile_definitions(commandos3 PRIVATE RECOMP_TRACE=1)
endif()
