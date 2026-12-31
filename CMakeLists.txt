cmake_minimum_required(VERSION 3.13)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_C_STANDARD 11)

project(dntools LANGUAGES C CXX RC)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Optional Tracy profiler instrumentation (https://github.com/wolfpld/tracy, vendored in
# lib/tracy). OFF by default: normal builds do not compile, include or link any Tracy code and
# the instrumentation macros in src/ui/tracy_profiler.hpp are no-ops. Configure with
# -DDNTOOLS_ENABLE_TRACY=ON to build TracyClient and enable zones/frame marks; capture with
# Tracy profiler or tracy-capture (default port 8086).
option(DNTOOLS_ENABLE_TRACY "Enable Tracy profiler instrumentation (TracyClient)" OFF)

# Generate CodeView debug info and .pdb symbol files next to dntools.exe / dntools-cli.exe
# (default ON). The PDBs work with Windows debuggers, Tracy call-stack sampling (DbgHelp)
# and other symbolizers. Disable with -DDNTOOLS_BUILD_PDB=OFF.
option(DNTOOLS_BUILD_PDB "Generate CodeView debug info and .pdb files next to the executables" ON)

# Standalone test executables + CTest entries (EXCLUDE_FROM_ALL; built on demand
# via CTest fixtures, so the default build still only produces the two app exes).
option(DNTOOLS_BUILD_TESTS "Register standalone tests as CTest targets" ON)

# Always build statically linked binaries with full LTO: libc++, libc++abi, libunwind and
# compiler-rt are linked into the executables (only Windows system DLLs remain imports).
set(CMAKE_C_FLAGS_RELEASE "${CMAKE_C_FLAGS_RELEASE} -flto=full")
set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -flto=full")
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -flto=full")
set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -flto=full")
set(DNTOOLS_STATIC_LINK_FLAGS -static -static-libgcc -static-libstdc++)

set(DNTOOLS_SOURCES
            src/main.cpp
            # UI app + reusable widgets
            src/ui/app.cpp
            src/ui/app_state.cpp
            src/ui/theme.cpp
            src/ui/file_dialog.cpp
            src/ui/text_view.cpp
            src/ui/dnt_grid.cpp
            src/ui/log_view.cpp
            src/ui/platform_win32.cpp
            src/ui/persist.cpp
            src/ui/precise_sleep.cpp
            # PAK / EwAF256 / libdeflate core
            src/pak/aes256.cpp
            src/pak/ewaf256.cpp
            src/pak/zlib_codec.cpp
            src/pak/pak_io.cpp
            src/pak/pak_writer.cpp
            src/pak/pak_repacker.cpp
            src/pak/pak_tool.cpp
            src/pak/shader_pack.cpp
            # DNT core (tables, uistring, Connect IDs, export)
            src/dnt/dnt_table.cpp
            src/dnt/uistring.cpp
            src/dnt/dnt_relations.cpp
            src/dnt/dnt_view.cpp
            src/dnt/dnt_export.cpp
            # Viewers / asset parsers
            src/viewers/dds.cpp
            src/viewers/image_formats.cpp
            src/viewers/stage_ini.cpp
            src/viewers/act.cpp
            src/viewers/act_library.cpp
            src/viewers/effect.cpp
            src/viewers/effect_system.cpp
            src/viewers/msh.cpp
            src/viewers/skn.cpp
            src/viewers/ani.cpp
            src/viewers/skeleton.cpp
            src/viewers/material.cpp
            src/viewers/mesh_renderer.cpp
            src/viewers/ui_layout.cpp
            src/viewers/etworld.cpp
            src/viewers/etworld_scene.cpp
            src/viewers/prop_table.cpp
            # Audio (MP3-in-WAV / OGG / WAV decoders, mixer, ACT signal-11 scheduler)
            src/audio/audio_decode.cpp
            src/audio/audio_player.cpp
            src/audio/act_audio.cpp
            )

# GUI executable: WIN32 subsystem so no console window opens when launched
# (double-click / shortcut / explorer). CLI mode still attaches to the parent console.
# resources/app.rc embeds the application icon (extracted from the Dragon Nest launcher).
add_executable(dntools WIN32 ${DNTOOLS_SOURCES} resources/app.rc)
# Console-subsystem twin for scripts/automation/CLI use (same code, output pipes cleanly).
add_executable(dntools_cli ${DNTOOLS_SOURCES} resources/app.rc)
set_target_properties(dntools_cli PROPERTIES OUTPUT_NAME "dntools-cli")

if(DNTOOLS_BUILD_PDB)
    # Clang MinGW + ld.lld: emit CodeView into COFF objects (-g -gcodeview) and ask the
    # linker to write a PDB. Works with the existing -flto=full and llvm-strip -s post-step
    # (the PE debug directory / RSDS record survives stripping; code addresses are unchanged).
    # CodeView is also applied to the static libraries linked into the executables (ImWindow,
    # ImGui, libdeflate) so their functions appear in the PDB / Tracy sampling. IMPORTANT:
    # do not pass plain `-g` on the command line for MinGW targets when building with PDBs —
    # plain `-g` emits DWARF and LTO with a mix of DWARF + CodeView crashes ld.lld
    # ("cannot debug circular reference to unnamed type"); use -gcodeview or let this option
    # add it.
    foreach(target dntools dntools_cli)
        target_compile_options(${target} PRIVATE
            "$<$<OR:$<COMPILE_LANGUAGE:C>,$<COMPILE_LANGUAGE:CXX>>:-g;-gcodeview>")
    endforeach()
    target_link_options(dntools PRIVATE "-Wl,--pdb=${CMAKE_CURRENT_BINARY_DIR}/dntools.pdb")
    target_link_options(dntools_cli PRIVATE "-Wl,--pdb=${CMAKE_CURRENT_BINARY_DIR}/dntools-cli.pdb")
endif()

# Post-build strip with llvm-strip -s so the shipped executables carry no symbol table.
if(CMAKE_STRIP AND EXISTS "${CMAKE_STRIP}")
    set(DNTOOLS_STRIP "${CMAKE_STRIP}")
else()
    find_program(DNTOOLS_STRIP NAMES llvm-strip strip)
endif()
if(DNTOOLS_STRIP)
    add_custom_command(TARGET dntools POST_BUILD COMMAND "${DNTOOLS_STRIP}" -s "$<TARGET_FILE:dntools>" VERBATIM)
    add_custom_command(TARGET dntools_cli POST_BUILD COMMAND "${DNTOOLS_STRIP}" -s "$<TARGET_FILE:dntools_cli>" VERBATIM)
else()
    message(WARNING "llvm-strip/strip not found: executables will not be stripped")
endif()

set(imwindow "${CMAKE_CURRENT_SOURCE_DIR}/lib/ImWindow")
set(zlib_turbo "${CMAKE_CURRENT_SOURCE_DIR}/lib/zlib-turbo")

add_subdirectory(${imwindow})
# zlib-turbo 1.4: zlib API/ABI-compatible codec with levels 0-12; replace libdeflate in all PAK
# compression/decompression paths. Keep plain-C default build (SIMD option requires unconditional
# AVX2 + PCLMULQDQ without runtime dispatch).
set(ZLIB_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(ZLIB_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(ZLIB_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory(${zlib_turbo})

if(DNTOOLS_BUILD_PDB)
    foreach(target ImWindow imgui zlibstatic)
        if(TARGET ${target})
            target_compile_options(${target} PRIVATE
                "$<$<OR:$<COMPILE_LANGUAGE:C>,$<COMPILE_LANGUAGE:CXX>>:-g;-gcodeview>")
        endif()
    endforeach()
endif()

if(DNTOOLS_ENABLE_TRACY)
    set(TRACY_ENABLE ON CACHE BOOL "Enable Tracy profiler client" FORCE)
    set(TRACY_STATIC ON CACHE BOOL "Build Tracy as a static library" FORCE)
    set(TRACY_ON_DEMAND ON CACHE BOOL "Only collect Tracy data after a server connects" FORCE)
    set(TRACY_NO_FRAME_IMAGE ON CACHE BOOL "Disable Tracy frame image thread (not used)" FORCE)
    add_subdirectory(lib/tracy)
endif()

foreach(target dntools dntools_cli)
    target_include_directories(${target} PRIVATE ${imwindow})
    target_include_directories(${target} PRIVATE ${zlib_turbo})
    target_include_directories(${target} PRIVATE ${CMAKE_SOURCE_DIR}/src)

    if(DNTOOLS_ENABLE_TRACY)
        target_compile_definitions(${target} PRIVATE DNTOOLS_ENABLE_TRACY=1)
        target_link_libraries(${target} PRIVATE Tracy::TracyClient)
    endif()

    target_link_libraries(${target} PRIVATE ImWindow)
    target_link_libraries(${target} PRIVATE d3d11)
    target_link_libraries(${target} PRIVATE dxgi)
    target_link_libraries(${target} PRIVATE dcomp)
    target_link_libraries(${target} PRIVATE winmm)
    target_link_libraries(${target} PRIVATE d3dcompiler)
    target_link_libraries(${target} PRIVATE zlibstatic)
    target_link_libraries(${target} PRIVATE ole32)
    target_link_options(${target} PRIVATE ${DNTOOLS_STATIC_LINK_FLAGS})
endforeach()

include(CTest) # defines BUILD_TESTING (default ON) and calls enable_testing()
if(DNTOOLS_BUILD_TESTS AND BUILD_TESTING)
    include(cmake/dntools_tests.cmake)
endif()
