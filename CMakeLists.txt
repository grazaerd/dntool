cmake_minimum_required(VERSION 3.13)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_C_STANDARD 11)

project(dntools LANGUAGES C CXX RC)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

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
set(libdeflate "${CMAKE_CURRENT_SOURCE_DIR}/lib/libdeflate")

add_subdirectory(${imwindow})
add_subdirectory(${libdeflate})

foreach(target dntools dntools_cli)
    target_include_directories(${target} PRIVATE ${imwindow})
    target_include_directories(${target} PRIVATE ${libdeflate})
    target_include_directories(${target} PRIVATE ${CMAKE_SOURCE_DIR}/src)

    target_link_libraries(${target} PRIVATE ImWindow)
    target_link_libraries(${target} PRIVATE d3d11)
    target_link_libraries(${target} PRIVATE dxgi)
    target_link_libraries(${target} PRIVATE dcomp)
    target_link_libraries(${target} PRIVATE winmm)
    target_link_libraries(${target} PRIVATE d3dcompiler)
    target_link_libraries(${target} PRIVATE libdeflate_static)
    target_link_libraries(${target} PRIVATE ole32)
    target_link_options(${target} PRIVATE ${DNTOOLS_STATIC_LINK_FLAGS})
endforeach()
