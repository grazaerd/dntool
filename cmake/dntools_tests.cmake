# Standalone C++20 test executables registered with CTest.
#
# Included from the root CMakeLists.txt when DNTOOLS_BUILD_TESTS is ON (default).
# Test targets are EXCLUDE_FROM_ALL so the default `ninja` build only produces
# dntools.exe / dntools-cli.exe. Each test has a CTest setup-fixture build step,
# so `ctest --test-dir build-release --output-on-failure` builds and runs tests
# on demand (and `ctest -R <name>` builds only that test's target).
#
# Test sources intentionally compile with plain -O2 (no LTO, no CodeView/PDB,
# no -static). Link flags still allow -flto=full because libdeflate_static and
# imgui are built as LLVM bitcode objects in Release builds.

# Assumes include(CTest) was called by the root CMakeLists.txt.

set(DNT_TESTS_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/test")
set(DNT_TESTS_SRC "${CMAKE_CURRENT_SOURCE_DIR}/src")

# Shared source groups (link libdeflate_static rather than recompiling its sources).
set(DNT_TEST_PAK_SOURCES
    ${DNT_TESTS_SRC}/pak/pak_io.cpp
    ${DNT_TESTS_SRC}/pak/aes256.cpp
    ${DNT_TESTS_SRC}/pak/ewaf256.cpp
    ${DNT_TESTS_SRC}/pak/zlib_codec.cpp
)
set(DNT_TEST_PAK_ALL_SOURCES
    ${DNT_TESTS_SRC}/pak/aes256.cpp
    ${DNT_TESTS_SRC}/pak/ewaf256.cpp
    ${DNT_TESTS_SRC}/pak/zlib_codec.cpp
    ${DNT_TESTS_SRC}/pak/pak_io.cpp
    ${DNT_TESTS_SRC}/pak/pak_writer.cpp
    ${DNT_TESTS_SRC}/pak/pak_repacker.cpp
    ${DNT_TESTS_SRC}/pak/pak_tool.cpp
    ${DNT_TESTS_SRC}/pak/shader_pack.cpp
)
set(DNT_TEST_MESH_SOURCES
    ${DNT_TESTS_SRC}/viewers/msh.cpp
    ${DNT_TESTS_SRC}/viewers/skn.cpp
    ${DNT_TESTS_SRC}/viewers/ani.cpp
    ${DNT_TESTS_SRC}/viewers/skeleton.cpp
    ${DNT_TESTS_SRC}/viewers/material.cpp
)

# Create an EXCLUDE_FROM_ALL test executable with plain -O2 C++20 options.
function(dnt_add_test_target target)
    cmake_parse_arguments(DNT "" "" "SOURCES;INCLUDES;LIBS;DEFINES" ${ARGN})

    add_executable(${target} EXCLUDE_FROM_ALL ${DNT_SOURCES})
    target_include_directories(${target} PRIVATE
        ${DNT_TESTS_SRC}
        ${CMAKE_CURRENT_SOURCE_DIR}/lib/libdeflate
        ${CMAKE_CURRENT_SOURCE_DIR}/lib/ImWindow
        ${DNT_INCLUDES}
    )
    target_compile_options(${target} PRIVATE -O2 -fno-lto)
    if(DNT_DEFINES)
        target_compile_definitions(${target} PRIVATE ${DNT_DEFINES})
    endif()
    if(DNT_LIBS)
        target_link_libraries(${target} PRIVATE ${DNT_LIBS})
    endif()
endfunction()

# Register a CTest entry with a per-test build setup fixture so `ctest` builds
# only the requested test targets on demand.
function(dnt_register_test target)
    cmake_parse_arguments(DNT "" "" "LABELS;ARGS;TIMEOUT" ${ARGN})

    set(_build_name "dnt_build_${target}")
    set(_fixture "dnt_fixture_${target}")
    add_test(NAME ${_build_name}
        COMMAND "${CMAKE_COMMAND}" --build "${CMAKE_BINARY_DIR}"
                --target ${target} --config $<CONFIGURATION>)
    set_tests_properties(${_build_name} PROPERTIES
        FIXTURES_SETUP ${_fixture}
        LABELS "test_build"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        TIMEOUT 600)

    add_test(NAME ${target} COMMAND $<TARGET_FILE:${target}> ${DNT_ARGS})
    set_tests_properties(${target} PROPERTIES
        FIXTURES_REQUIRED ${_fixture}
        LABELS "${DNT_LABELS}"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        TIMEOUT ${DNT_TIMEOUT})
endfunction()

# Convenience wrapper: create target and register it.
function(dnt_add_test target)
    cmake_parse_arguments(DNT "" "" "SOURCES;INCLUDES;LIBS;DEFINES;LABELS;ARGS;TIMEOUT" ${ARGN})
    dnt_add_test_target(${target}
        SOURCES ${DNT_SOURCES} INCLUDES ${DNT_INCLUDES}
        LIBS ${DNT_LIBS} DEFINES ${DNT_DEFINES})
    dnt_register_test(${target}
        LABELS ${DNT_LABELS} ARGS ${DNT_ARGS} TIMEOUT ${DNT_TIMEOUT})
endfunction()

# ---------------------------------------------------------------------------
# Data-free tests (always registered when BUILD_TESTING is ON)
# ---------------------------------------------------------------------------
dnt_add_test(dds_test
    SOURCES ${DNT_TESTS_ROOT}/dds_test.cpp ${DNT_TESTS_SRC}/viewers/dds.cpp
    LABELS "core;fast"
    TIMEOUT 120
)

dnt_add_test(image_formats_test
    SOURCES ${DNT_TESTS_ROOT}/image_formats_test.cpp ${DNT_TESTS_SRC}/viewers/image_formats.cpp
    LIBS libdeflate_static
    LABELS "core;fast"
    TIMEOUT 120
)

dnt_add_test(persist_test_core
    SOURCES ${DNT_TESTS_ROOT}/persist_test.cpp ${DNT_TESTS_SRC}/ui/persist.cpp
    DEFINES DNTUI_PERSIST_NO_IMWINDOW
    INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/lib/ImWindow/Externals/imgui
    LABELS "core;fast"
    TIMEOUT 120
)
target_compile_options(persist_test_core PRIVATE -Wall -Wextra)

dnt_add_test(log_wrap_test
    SOURCES
        ${DNT_TESTS_ROOT}/log_wrap_test.cpp
        ${DNT_TESTS_SRC}/ui/theme.cpp
        ${DNT_TESTS_SRC}/ui/log_view.cpp
        ${DNT_TESTS_SRC}/ui/platform_win32.cpp
        ${DNT_TESTS_SRC}/ui/precise_sleep.cpp
    LIBS imgui winmm user32
    LABELS "ui;fast"
    TIMEOUT 180
)

dnt_add_test(ui_smoke
    SOURCES
        ${DNT_TESTS_ROOT}/ui_smoke.cpp
        ${DNT_TESTS_SRC}/ui/theme.cpp
        ${DNT_TESTS_SRC}/ui/text_view.cpp
        ${DNT_TESTS_SRC}/ui/dnt_grid.cpp
        ${DNT_TESTS_SRC}/ui/log_view.cpp
        ${DNT_TESTS_SRC}/ui/platform_win32.cpp
        ${DNT_TESTS_SRC}/ui/precise_sleep.cpp
    LIBS imgui winmm user32
    LABELS "ui;fast"
    TIMEOUT 180
)

# Existing .bat compiles every src/ui component with -Wall -Wextra -Wpedantic.
add_test(NAME ui_syntax_check
    COMMAND "${DNT_TESTS_ROOT}/ui_syntax_check.bat"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
set_tests_properties(ui_syntax_check PROPERTIES LABELS "ui;fast" TIMEOUT 180)

# ImWindow integration persistence test (creates a real ImwWindowManagerDX11;
# no client PAK data needed, but requires a working D3D11 device).
dnt_add_test(persist_test_imw
    SOURCES ${DNT_TESTS_ROOT}/persist_test.cpp ${DNT_TESTS_SRC}/ui/persist.cpp
    DEFINES DNTUI_PERSIST_TEST_IMWINDOW
    LIBS ImWindow imgui d3d11 dxgi dcomp d3dcompiler ole32 dwmapi gdi32 user32 shell32 advapi32
    LABELS "ui;dx11"
    TIMEOUT 180
)
target_compile_options(persist_test_imw PRIVATE -Wall -Wextra)

# ---------------------------------------------------------------------------
# Client-data-dependent tests: registered only when L:\DragonNest (or
# DN_PAK_DIR) contains Resource00.pak. They are labelled `client_data`.
# ---------------------------------------------------------------------------
if(DEFINED ENV{DN_PAK_DIR})
    set(DNT_CLIENT_PAK_DIR "$ENV{DN_PAK_DIR}")
else()
    set(DNT_CLIENT_PAK_DIR "L:/DragonNest")
endif()
if(EXISTS "${DNT_CLIENT_PAK_DIR}/Resource00.pak")
    set(DNT_HAS_CLIENT_DATA TRUE)
else()
    set(DNT_HAS_CLIENT_DATA FALSE)
    message(STATUS "dntools tests: ${DNT_CLIENT_PAK_DIR}/Resource00.pak not found; client_data tests will not be registered")
endif()

# dnt_core_test needs an extracted DNT corpus and uistring.xml, not just the PAKs.
set(DNT_CORE_CORPUS "J:/Temp/opencode/dn_fixtures/dnt_current_all")
set(DNT_CORE_UISTRING "J:/Temp/opencode/dn_fixtures/uistring27/resource/uistring/uistring.xml")
if(EXISTS "${DNT_CORE_CORPUS}" AND EXISTS "${DNT_CORE_UISTRING}")
    set(DNT_HAS_DNT_CORPUS TRUE)
else()
    set(DNT_HAS_DNT_CORPUS FALSE)
    message(STATUS "dntools tests: extracted DNT corpus not found; dnt_core_test will not be registered")
endif()

# Targets are always defined (so `cmake --build build-release --target <name>`
# works manually); CTest entries are registered only when their data exists.
dnt_add_test_target(pak_core_test
    SOURCES ${DNT_TESTS_ROOT}/pak_core_test.cpp ${DNT_TEST_PAK_ALL_SOURCES}
    LIBS libdeflate_static
)
dnt_add_test_target(mesh_test
    SOURCES ${DNT_TESTS_ROOT}/mesh_test.cpp ${DNT_TEST_MESH_SOURCES} ${DNT_TEST_PAK_SOURCES}
    LIBS libdeflate_static
)
dnt_add_test_target(act_test
    SOURCES
        ${DNT_TESTS_ROOT}/act_test.cpp
        ${DNT_TESTS_SRC}/viewers/act.cpp
        ${DNT_TESTS_SRC}/viewers/act_library.cpp
        ${DNT_TEST_PAK_SOURCES}
    LIBS libdeflate_static
)
dnt_add_test_target(effect_test
    SOURCES ${DNT_TESTS_ROOT}/effect_test.cpp ${DNT_TESTS_SRC}/viewers/effect.cpp ${DNT_TEST_PAK_SOURCES}
    LIBS libdeflate_static
)
dnt_add_test_target(mesh_renderer_test
    SOURCES
        ${DNT_TESTS_ROOT}/mesh_renderer_test.cpp
        ${DNT_TESTS_SRC}/viewers/mesh_renderer.cpp
        ${DNT_TESTS_SRC}/viewers/effect_system.cpp
        ${DNT_TESTS_SRC}/viewers/effect.cpp
        ${DNT_TESTS_SRC}/viewers/act.cpp
        ${DNT_TESTS_SRC}/viewers/act_library.cpp
        ${DNT_TESTS_SRC}/viewers/dds.cpp
        ${DNT_TEST_MESH_SOURCES}
        ${DNT_TEST_PAK_SOURCES}
        ${DNT_TESTS_SRC}/pak/shader_pack.cpp
    LIBS libdeflate_static d3d11 dxgi d3dcompiler uuid
)
dnt_add_test_target(fx_test
    SOURCES
        ${DNT_TESTS_ROOT}/fx_test.cpp
        ${DNT_TESTS_SRC}/viewers/effect_system.cpp
        ${DNT_TESTS_SRC}/viewers/effect.cpp
        ${DNT_TESTS_SRC}/viewers/act.cpp
        ${DNT_TESTS_SRC}/viewers/act_library.cpp
        ${DNT_TESTS_SRC}/viewers/mesh_renderer.cpp
        ${DNT_TESTS_SRC}/viewers/dds.cpp
        ${DNT_TEST_MESH_SOURCES}
        ${DNT_TEST_PAK_SOURCES}
        ${DNT_TESTS_SRC}/pak/shader_pack.cpp
    LIBS libdeflate_static d3d11 dxgi d3dcompiler uuid
)
dnt_add_test_target(audio_test
    SOURCES
        ${DNT_TESTS_ROOT}/audio_test.cpp
        ${DNT_TESTS_SRC}/audio/audio_decode.cpp
        ${DNT_TESTS_SRC}/audio/audio_player.cpp
        ${DNT_TESTS_SRC}/audio/act_audio.cpp
        ${DNT_TESTS_SRC}/viewers/act.cpp
        ${DNT_TESTS_SRC}/viewers/act_library.cpp
        ${DNT_TEST_PAK_SOURCES}
        ${DNT_TESTS_SRC}/ui/precise_sleep.cpp
    LIBS libdeflate_static winmm
)
dnt_add_test_target(shader_pack_test
    SOURCES
        ${DNT_TESTS_ROOT}/shader_pack_test.cpp
        ${DNT_TESTS_SRC}/pak/shader_pack.cpp
        ${DNT_TEST_PAK_SOURCES}
    LIBS libdeflate_static
)
dnt_add_test_target(ui_layout_test
    SOURCES
        ${DNT_TESTS_ROOT}/ui_layout_test.cpp
        ${DNT_TESTS_SRC}/viewers/ui_layout.cpp
        ${DNT_TESTS_SRC}/dnt/uistring.cpp
        ${DNT_TEST_PAK_SOURCES}
    LIBS libdeflate_static
)
dnt_add_test_target(etworld_test
    SOURCES
        ${DNT_TESTS_ROOT}/etworld_test.cpp
        ${DNT_TESTS_SRC}/viewers/etworld.cpp
        ${DNT_TESTS_SRC}/viewers/etworld_scene.cpp
        ${DNT_TESTS_SRC}/viewers/prop_table.cpp
        ${DNT_TESTS_SRC}/dnt/dnt_table.cpp
        ${DNT_TESTS_SRC}/viewers/act.cpp
        ${DNT_TESTS_SRC}/viewers/act_library.cpp
        ${DNT_TESTS_SRC}/viewers/ani.cpp
        ${DNT_TESTS_SRC}/viewers/msh.cpp
        ${DNT_TESTS_SRC}/viewers/skn.cpp
        ${DNT_TESTS_SRC}/viewers/material.cpp
        ${DNT_TESTS_SRC}/viewers/skeleton.cpp
        ${DNT_TEST_PAK_SOURCES}
    LIBS libdeflate_static
)
dnt_add_test_target(prop_table_test
    SOURCES
        ${DNT_TESTS_ROOT}/prop_table_test.cpp
        ${DNT_TESTS_SRC}/viewers/prop_table.cpp
        ${DNT_TESTS_SRC}/dnt/dnt_table.cpp
        ${DNT_TEST_PAK_SOURCES}
    LIBS libdeflate_static
)
dnt_add_test_target(stage_ini_test
    SOURCES
        ${DNT_TESTS_ROOT}/stage_ini_test.cpp
        ${DNT_TESTS_SRC}/viewers/stage_ini.cpp
        ${DNT_TESTS_SRC}/viewers/etworld.cpp
        ${DNT_TEST_PAK_SOURCES}
    LIBS libdeflate_static
)
dnt_add_test_target(dnt_core_test
    SOURCES
        ${DNT_TESTS_ROOT}/dnt_core_test.cpp
        ${DNT_TESTS_SRC}/dnt/dnt_table.cpp
        ${DNT_TESTS_SRC}/dnt/uistring.cpp
        ${DNT_TESTS_SRC}/dnt/dnt_relations.cpp
        ${DNT_TESTS_SRC}/dnt/dnt_view.cpp
        ${DNT_TESTS_SRC}/dnt/dnt_export.cpp
)

if(DNT_HAS_CLIENT_DATA)
    dnt_register_test(pak_core_test LABELS "client_data;pak" TIMEOUT 900)
    dnt_register_test(mesh_test LABELS "client_data;viewers" TIMEOUT 600)
    dnt_register_test(act_test LABELS "client_data;viewers" TIMEOUT 600)
    dnt_register_test(effect_test LABELS "client_data;viewers" TIMEOUT 600)
    dnt_register_test(mesh_renderer_test LABELS "client_data;dx11;viewers" TIMEOUT 600)
    dnt_register_test(fx_test LABELS "client_data;dx11;viewers" TIMEOUT 600)
    dnt_register_test(audio_test LABELS "client_data;audio" TIMEOUT 600)
    dnt_register_test(shader_pack_test LABELS "client_data;pak" TIMEOUT 600)
    dnt_register_test(ui_layout_test LABELS "client_data;viewers" TIMEOUT 600)
    dnt_register_test(etworld_test LABELS "client_data;viewers" TIMEOUT 600)
    dnt_register_test(prop_table_test LABELS "client_data;viewers" TIMEOUT 600)
    dnt_register_test(stage_ini_test LABELS "client_data;viewers" TIMEOUT 600)
endif()

if(DNT_HAS_DNT_CORPUS)
    dnt_register_test(dnt_core_test
        ARGS "${DNT_CORE_CORPUS}" "${DNT_CORE_UISTRING}"
        LABELS "fixture_data;dnt"
        TIMEOUT 600)
endif()
