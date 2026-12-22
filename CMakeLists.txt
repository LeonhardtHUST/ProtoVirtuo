cmake_minimum_required(VERSION 3.20)
# Preserve the original Apple bundle identifier for upgrades and preferences.
project(ProtoVirtuo VERSION 1.4.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# SDL3 + SDL3_ttf: use installed packages, or vendor them with
#   cmake -DDE_VENDOR_SDL=ON   (expects external/SDL and external/SDL_ttf checkouts)
option(DE_VENDOR_SDL "Build SDL3/SDL3_ttf from external/ sources" OFF)
if(DE_VENDOR_SDL OR ANDROID OR IOS OR EMSCRIPTEN)
  set(SDL_SHARED OFF CACHE BOOL "" FORCE)
  set(SDL_STATIC ON CACHE BOOL "" FORCE)
  add_subdirectory(external/SDL EXCLUDE_FROM_ALL)
  set(SDLTTF_VENDORED ON CACHE BOOL "" FORCE)
  set(BUILD_SHARED_LIBS OFF)
  add_subdirectory(external/SDL_ttf EXCLUDE_FROM_ALL)
else()
  find_package(SDL3 REQUIRED CONFIG)
  find_package(SDL3_ttf REQUIRED CONFIG)
endif()

set(DE_PV_RESOURCE_SOURCES
  src/resources/resource_validation.cpp
  src/resources/resource_registry.cpp
  src/resources/resource_service.cpp)

set(DE_PV_GEOMETRY_SOURCES
  src/geometry/placement.cpp
  src/resources/template_model.cpp)

# Store-facing T11 catalog layer; its storage APIs compile out unless the native
# backend is built, so the Web/Android targets keep linking unchanged.
set(DE_PV_CATALOG_SOURCES src/resources/catalog_bundle.cpp)
set(DE_PV_ASSEMBLY_SOURCES
  src/resources/assembly_bundle.cpp
  src/commands/assembly_commands.cpp)

set(DE_SOURCES
  ${DE_PV_RESOURCE_SOURCES}
  ${DE_PV_GEOMETRY_SOURCES}
  ${DE_PV_CATALOG_SOURCES}
  ${DE_PV_ASSEMBLY_SOURCES}
  src/resources/builtin_templates.cpp
  src/main.cpp
  src/appdata.cpp
  src/app.cpp
  src/canvas.cpp
  src/canvas_anno.cpp
  src/panels.cpp
  src/bench_scope.cpp
  src/bench_supply.cpp
  src/bench_generator.cpp
  src/ui.cpp
  src/gfx.cpp
  src/json.cpp
  src/i18n.cpp
  src/settings.cpp
  src/keys.cpp
  src/panels_settings.cpp
  src/toml.cpp
  src/partlib.cpp
  src/catalog.cpp
  src/packages.cpp
  src/doc.cpp
  src/anno.cpp
  src/router.cpp
  src/tidy.cpp
  src/nets.cpp
  src/bbrouter.cpp
  src/returnpath.cpp
  src/drc.cpp
  src/sim.cpp
  src/probe.cpp
  src/fritzing.cpp
  src/fritzing_import.cpp
  src/arduino.cpp
  src/export.cpp
  src/spice_tests.cpp
  src/examples.cpp
  src/mcp.cpp
  src/logo.cpp
  src/history.cpp
  src/app_history.cpp
  src/panels_layers.cpp
  src/panels_tools.cpp
  src/colorcode.cpp
  src/web.cpp
  src/code_editor.cpp
  src/panels_code.cpp
  src/upload.cpp
  src/video.cpp
  src/panels_video.cpp
  src/codec_h264.c
  src/codec_mp4.c
  src/net.cpp
  src/live.cpp
  src/agent.cpp
  src/agent_launch.cpp
  src/panels_ai.cpp
  src/panels_specs.cpp
  src/partdata.cpp
  src/partmodels.cpp
  src/app_fritzing.cpp
  src/resources/resource_types.h
  src/commands/command_types.h
  src/image.cpp
  src/image_impl.cpp
)
if(NOT EMSCRIPTEN AND NOT ANDROID AND NOT IOS AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
  list(APPEND DE_SOURCES src/ngspice_backend.cpp src/ngspice_tests.cpp src/spice_xcheck.cpp)
endif()

# Parts library data (parts/*.txt), compiled in.
file(GLOB DE_PART_DATA CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/parts/*.txt)
list(SORT DE_PART_DATA)
set(DE_PART_BLOB ${CMAKE_CURRENT_BINARY_DIR}/partdata_blob.c)
add_custom_command(
  OUTPUT ${DE_PART_BLOB}
  COMMAND ${CMAKE_COMMAND} "-DOUT=${DE_PART_BLOB}" "-DIN=${DE_PART_DATA}" -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_parts.cmake
  DEPENDS ${DE_PART_DATA} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_parts.cmake
  COMMENT "Embedding parts library"
  VERBATIM)

# Translation packs (i18n/*.json), compiled in for the same reason: the web and
# mobile builds then carry every language without extra packaging. A copy in
# i18n/ next to the executable can still override a pack at runtime.
file(GLOB DE_I18N CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/i18n/*.json)
list(SORT DE_I18N)
set(DE_I18N_BLOB ${CMAKE_CURRENT_BINARY_DIR}/i18n_blob.c)
add_custom_command(
  OUTPUT ${DE_I18N_BLOB}
  COMMAND ${CMAKE_COMMAND} "-DOUT=${DE_I18N_BLOB}" "-DIN=${DE_I18N}" "-DSYMBOL=de_i18n"
          -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_parts.cmake
  DEPENDS ${DE_I18N} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_parts.cmake
  COMMENT "Embedding translations"
  VERBATIM)
# The manifest is immutable application data, not a source of user aliases.
set(DE_TEMPLATE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/resources/templates")
set(DE_TEMPLATE_DATA
  "${DE_TEMPLATE_DIR}/manifest.json"
  "${DE_TEMPLATE_DIR}/mini.pvtemplate"
  "${DE_TEMPLATE_DIR}/half-plus.pvtemplate"
  "${DE_TEMPLATE_DIR}/full-plus.pvtemplate"
  "${DE_TEMPLATE_DIR}/syb-500.pvtemplate")
set(DE_TEMPLATE_BLOB "${CMAKE_CURRENT_BINARY_DIR}/template_blob.c")
add_custom_command(
  OUTPUT ${DE_TEMPLATE_BLOB}
  COMMAND ${CMAKE_COMMAND} "-DOUT=${DE_TEMPLATE_BLOB}" "-DIN=${DE_TEMPLATE_DATA}" "-DSYMBOL=pv_templates"
          -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_parts.cmake
  DEPENDS ${DE_TEMPLATE_DATA} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_parts.cmake
  COMMENT "Embedding builtin board templates"
  VERBATIM)
# Share one set of generated tables between the product and model tests.
add_library(de_model_blobs OBJECT ${DE_PART_BLOB} ${DE_I18N_BLOB} ${DE_TEMPLATE_BLOB})
set_target_properties(de_model_blobs PROPERTIES POSITION_INDEPENDENT_CODE ON)

set(DE_NOTICE_FILES
  ${CMAKE_CURRENT_SOURCE_DIR}/LICENSE
  ${CMAKE_CURRENT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md
  ${CMAKE_CURRENT_SOURCE_DIR}/CREDITS.md)
set(DE_LICENSE_BLOB ${CMAKE_CURRENT_BINARY_DIR}/licenses_blob.c)
add_custom_command(
  OUTPUT ${DE_LICENSE_BLOB}
  COMMAND ${CMAKE_COMMAND} "-DOUT=${DE_LICENSE_BLOB}" "-DIN=${DE_NOTICE_FILES}" "-DSYMBOL=de_licenses"
          -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_parts.cmake
  DEPENDS ${DE_NOTICE_FILES} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_parts.cmake
  COMMENT "Embedding open-source license notices"
  VERBATIM)
list(APPEND DE_SOURCES src/licenses.cpp ${DE_LICENSE_BLOB})

# ---------------------------------------------------------------------------
# WebP decoding. The vendored libwebp (1.5.0, BSD, see third_party/libwebp/COPYING)
# ships as a small static library holding only the decoder. The SSE2/SSE4.1 and NEON
# sources are plain C intrinsics guarded by WEBP_USE_*: each compiles to nothing on the
# other architectures (and on Emscripten), and arm64 (Apple silicon, Android) needs the
# NEON ones because libwebp omits the plain C versions there. The other picture
# formats come from stb_image (PNG/JPEG/GIF/BMP/PSD, third_party/stb) and nanosvg
# (SVG, third_party/nanosvg), both expanded in src/image_impl.cpp.
# ---------------------------------------------------------------------------
set(DE_WEBP_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/libwebp)
set(DE_WEBP_SOURCES
  ${DE_WEBP_DIR}/src/dec/alpha_dec.c
  ${DE_WEBP_DIR}/src/dec/buffer_dec.c
  ${DE_WEBP_DIR}/src/dec/frame_dec.c
  ${DE_WEBP_DIR}/src/dec/idec_dec.c
  ${DE_WEBP_DIR}/src/dec/io_dec.c
  ${DE_WEBP_DIR}/src/dec/quant_dec.c
  ${DE_WEBP_DIR}/src/dec/tree_dec.c
  ${DE_WEBP_DIR}/src/dec/vp8_dec.c
  ${DE_WEBP_DIR}/src/dec/vp8l_dec.c
  ${DE_WEBP_DIR}/src/dec/webp_dec.c
  ${DE_WEBP_DIR}/src/dsp/alpha_processing.c
  ${DE_WEBP_DIR}/src/dsp/alpha_processing_neon.c
  ${DE_WEBP_DIR}/src/dsp/alpha_processing_sse2.c
  ${DE_WEBP_DIR}/src/dsp/alpha_processing_sse41.c
  ${DE_WEBP_DIR}/src/dsp/cpu.c
  ${DE_WEBP_DIR}/src/dsp/dec.c
  ${DE_WEBP_DIR}/src/dsp/dec_neon.c
  ${DE_WEBP_DIR}/src/dsp/dec_clip_tables.c
  ${DE_WEBP_DIR}/src/dsp/dec_sse2.c
  ${DE_WEBP_DIR}/src/dsp/dec_sse41.c
  ${DE_WEBP_DIR}/src/dsp/filters.c
  ${DE_WEBP_DIR}/src/dsp/filters_neon.c
  ${DE_WEBP_DIR}/src/dsp/filters_sse2.c
  ${DE_WEBP_DIR}/src/dsp/lossless.c
  ${DE_WEBP_DIR}/src/dsp/lossless_neon.c
  ${DE_WEBP_DIR}/src/dsp/lossless_sse2.c
  ${DE_WEBP_DIR}/src/dsp/lossless_sse41.c
  ${DE_WEBP_DIR}/src/dsp/rescaler.c
  ${DE_WEBP_DIR}/src/dsp/rescaler_neon.c
  ${DE_WEBP_DIR}/src/dsp/rescaler_sse2.c
  ${DE_WEBP_DIR}/src/dsp/upsampling.c
  ${DE_WEBP_DIR}/src/dsp/upsampling_neon.c
  ${DE_WEBP_DIR}/src/dsp/upsampling_sse2.c
  ${DE_WEBP_DIR}/src/dsp/upsampling_sse41.c
  ${DE_WEBP_DIR}/src/dsp/yuv.c
  ${DE_WEBP_DIR}/src/dsp/yuv_neon.c
  ${DE_WEBP_DIR}/src/dsp/yuv_sse2.c
  ${DE_WEBP_DIR}/src/dsp/yuv_sse41.c
  ${DE_WEBP_DIR}/src/utils/bit_reader_utils.c
  ${DE_WEBP_DIR}/src/utils/color_cache_utils.c
  ${DE_WEBP_DIR}/src/utils/filters_utils.c
  ${DE_WEBP_DIR}/src/utils/huffman_utils.c
  ${DE_WEBP_DIR}/src/utils/palette.c
  ${DE_WEBP_DIR}/src/utils/quant_levels_dec_utils.c
  ${DE_WEBP_DIR}/src/utils/random_utils.c
  ${DE_WEBP_DIR}/src/utils/rescaler_utils.c
  ${DE_WEBP_DIR}/src/utils/thread_utils.c
  ${DE_WEBP_DIR}/src/utils/utils.c)
add_library(de_webp STATIC ${DE_WEBP_SOURCES})
target_include_directories(de_webp PUBLIC ${DE_WEBP_DIR} ${DE_WEBP_DIR}/src)
if(MSVC)
  target_compile_options(de_webp PRIVATE /W0)
else()
  target_compile_options(de_webp PRIVATE -w)
endif()

if(ANDROID)
  add_library(main SHARED ${DE_SOURCES})
  set(DE_TARGET main)
else()
  add_executable(ProtoVirtuo MACOSX_BUNDLE WIN32 ${DE_SOURCES})
  set(DE_TARGET ProtoVirtuo)
endif()

include(cmake/AgentSkills.cmake)

target_include_directories(${DE_TARGET} PRIVATE src
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party/nanosvg)

# The vendored single-header libraries are third-party code: their warnings are
# not ours to chase.
if(MSVC)
  set_source_files_properties(src/image_impl.cpp PROPERTIES COMPILE_OPTIONS "/W0")
endif()

# HTTPS for GitHub sync (desktop). Without it, local version history still works.
if(NOT ANDROID AND NOT IOS AND NOT EMSCRIPTEN)
  find_package(CURL QUIET)
  if(CURL_FOUND)
    target_link_libraries(${DE_TARGET} PRIVATE CURL::libcurl)
    target_compile_definitions(${DE_TARGET} PRIVATE DE_HAVE_CURL=1)
  else()
    message(STATUS "libcurl not found: GitHub sync disabled (local history still works)")
  endif()
endif()
target_link_libraries(${DE_TARGET} PRIVATE SDL3_ttf::SDL3_ttf SDL3::SDL3 de_webp de_model_blobs)
if(NOT EMSCRIPTEN AND NOT ANDROID AND NOT IOS AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
  target_compile_definitions(${DE_TARGET} PRIVATE PV_NATIVE_STORAGE=1)
  find_package(Threads REQUIRED)
  add_library(pv_native_storage OBJECT
    src/storage/app_paths.cpp
    src/storage/library_store.cpp
    src/storage/migration.cpp)
  target_include_directories(pv_native_storage PRIVATE src)
  target_link_libraries(pv_native_storage PUBLIC Threads::Threads)
  if(MSVC)
    target_compile_options(pv_native_storage PRIVATE /W3 /utf-8)
  else()
    target_compile_options(pv_native_storage PRIVATE -Wall -Wextra)
  endif()
  target_link_libraries(${DE_TARGET} PRIVATE ${CMAKE_DL_LIBS} pv_native_storage)
endif()

# Native contract and isolated MCP regression tests.
if(NOT CMAKE_CROSSCOMPILING)
  include(CTest)
  if(BUILD_TESTING)
    add_executable(pv_contract_types_test tests/contracts/types.cpp)
    target_include_directories(pv_contract_types_test PRIVATE src)
    add_test(NAME pv_contract_types COMMAND pv_contract_types_test)

    add_executable(pv_fritzing_parser_test tests/fritzing/main.cpp src/fritzing.cpp)
    target_include_directories(pv_fritzing_parser_test PRIVATE src)
    add_test(NAME pv_fritzing_parser COMMAND pv_fritzing_parser_test)
    set_tests_properties(pv_fritzing_parser PROPERTIES TIMEOUT 60)
    find_package(Python3 QUIET COMPONENTS Interpreter)  # the CLI end-to-end test needs it
    if(Python3_Interpreter_FOUND)
      add_test(NAME pv_fritzing_import_cli
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/fritzing/import_cli_test.py"
                $<TARGET_FILE:${DE_TARGET}> "${CMAKE_CURRENT_SOURCE_DIR}")
      set_tests_properties(pv_fritzing_import_cli PROPERTIES TIMEOUT 180)
    endif()

    # Data-root migration from the pre-1.0 designElectronics root (src/appdata.*).
    add_executable(pv_appdata_migration_test tests/appdata/migration.cpp src/appdata.cpp)
    target_include_directories(pv_appdata_migration_test PRIVATE src)
    target_link_libraries(pv_appdata_migration_test PRIVATE SDL3::SDL3)
    add_test(NAME pv_appdata_migration COMMAND pv_appdata_migration_test)
    set_tests_properties(pv_appdata_migration PROPERTIES TIMEOUT 60)

    add_executable(pv_json_roundtrip_test tests/json/roundtrip.cpp src/json.cpp)
    target_include_directories(pv_json_roundtrip_test PRIVATE src)
    add_test(NAME pv_json_roundtrip COMMAND pv_json_roundtrip_test)

    add_executable(pv_agent_launch_test tests/agent/launch.cpp src/agent_launch.cpp)
    target_include_directories(pv_agent_launch_test PRIVATE src)
    if(MSVC)
      target_compile_options(pv_agent_launch_test PRIVATE /utf-8)
    endif()
    add_test(NAME pv_agent_launch COMMAND pv_agent_launch_test)
    set_tests_properties(pv_agent_launch PROPERTIES TIMEOUT 30)

    find_package(Threads REQUIRED)
    add_executable(pv_resource_test tests/resources/resources.cpp src/json.cpp ${DE_PV_RESOURCE_SOURCES})
    target_include_directories(pv_resource_test PRIVATE src)
    target_link_libraries(pv_resource_test PRIVATE Threads::Threads)
    add_test(NAME pv_resource_unit COMMAND "${CMAKE_COMMAND}"
      "-DTEST_EXE=$<TARGET_FILE:pv_resource_test>"
      "-DTEST_FIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/docs/contracts/examples"
      "-DSCRATCH_ROOT=${CMAKE_CURRENT_BINARY_DIR}/Testing/pv-resource"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/run_resource_test.cmake")

    add_executable(pv_resource_adapter_test
      tests/resources/classic_adapter.cpp tests/resources/classic_adapter_no_io.cpp
      src/partmodels.cpp src/partlib.cpp src/partdata.cpp src/catalog.cpp src/packages.cpp
      src/i18n.cpp src/colorcode.cpp src/toml.cpp src/json.cpp src/resources/resource_validation.cpp
      src/appdata.cpp)
    target_include_directories(pv_resource_adapter_test PRIVATE src)
    # partmodels.cpp reaches gfx.h, which includes SDL3_ttf; with a vendored SDL
    # build that header is not on the SDL3 include path.
    target_link_libraries(pv_resource_adapter_test PRIVATE SDL3::SDL3 SDL3_ttf::SDL3_ttf
      Threads::Threads de_model_blobs)
    if(MSVC)
      target_compile_options(pv_resource_test PRIVATE /utf-8)
      target_compile_options(pv_resource_adapter_test PRIVATE /utf-8)
      target_compile_definitions(pv_resource_adapter_test PRIVATE _USE_MATH_DEFINES)
    endif()
    add_test(NAME pv_resource_classic_adapter COMMAND pv_resource_adapter_test)
    set_tests_properties(pv_resource_unit pv_resource_classic_adapter PROPERTIES TIMEOUT 40)

    add_executable(pv_template_test tests/geometry/template_model.cpp src/json.cpp
      ${DE_PV_RESOURCE_SOURCES} src/resources/template_model.cpp)
    add_executable(pv_placement_test tests/geometry/placement.cpp src/json.cpp src/geometry/placement.cpp)
    target_include_directories(pv_template_test PRIVATE src)
    target_include_directories(pv_placement_test PRIVATE src)
    target_link_libraries(pv_template_test PRIVATE Threads::Threads)
    if(MSVC)
      target_compile_options(pv_template_test PRIVATE /utf-8)
      target_compile_options(pv_placement_test PRIVATE /utf-8)
    endif()
    add_test(NAME pv_template COMMAND pv_template_test
      "${CMAKE_CURRENT_SOURCE_DIR}/docs/contracts/examples/template-normalization.json"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/baseline/templates")
    add_test(NAME pv_placement COMMAND pv_placement_test "${CMAKE_CURRENT_SOURCE_DIR}/tests/baseline/templates")
    set_tests_properties(pv_template pv_placement PROPERTIES TIMEOUT 30)

    add_executable(pv_builtin_templates_test tests/resources/builtin_templates.cpp src/json.cpp
      ${DE_PV_RESOURCE_SOURCES} src/resources/template_model.cpp src/resources/builtin_templates.cpp)
    target_include_directories(pv_builtin_templates_test PRIVATE src)
    target_link_libraries(pv_builtin_templates_test PRIVATE Threads::Threads de_model_blobs)
    if(MSVC)
      target_compile_options(pv_builtin_templates_test PRIVATE /utf-8)
    endif()
    add_test(NAME pv_builtin_templates COMMAND pv_builtin_templates_test)
    set_tests_properties(pv_builtin_templates PROPERTIES TIMEOUT 30)

    if(TARGET pv_native_storage)
      add_executable(pv_storage_test tests/storage/storage.cpp src/json.cpp ${DE_PV_RESOURCE_SOURCES})
      target_include_directories(pv_storage_test PRIVATE src)
      target_link_libraries(pv_storage_test PRIVATE pv_native_storage)
      if(MSVC)
        target_compile_options(pv_storage_test PRIVATE /utf-8)
      endif()
      add_test(NAME pv_storage COMMAND pv_storage_test "${CMAKE_CURRENT_SOURCE_DIR}/docs/contracts/examples")
      set_tests_properties(pv_storage PROPERTIES TIMEOUT 60)
    endif()

    find_package(Python3 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
      add_test(NAME pv_contract_examples
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/contracts/check_examples.py")
      add_test(NAME pv_mcp_standalone_regression
        COMMAND "${Python3_EXECUTABLE}" -B
          "${CMAKE_CURRENT_SOURCE_DIR}/tests/mcp_regression_cases/standalone.py" "$<TARGET_FILE:${DE_TARGET}>")
      set_tests_properties(pv_mcp_standalone_regression PROPERTIES TIMEOUT 45 LABELS e2e)
      add_test(NAME pv_mcp_vep
        COMMAND "${Python3_EXECUTABLE}" -B
          "${CMAKE_CURRENT_SOURCE_DIR}/tests/mcp_contract/vep.py" "$<TARGET_FILE:${DE_TARGET}>")
      set_tests_properties(pv_mcp_vep PROPERTIES TIMEOUT 120 LABELS e2e)
      if(Python3_VERSION VERSION_GREATER_EQUAL "3.10")
        add_test(NAME pv_vep_transport
          COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/sdk/vep/test_vep.py" "$<TARGET_FILE:${DE_TARGET}>")
        set_tests_properties(pv_vep_transport PROPERTIES TIMEOUT 180 LABELS "e2e;loopback")
      endif()
      add_test(NAME pv_mcp_bench_e2e
        COMMAND "${Python3_EXECUTABLE}" -B
          "${CMAKE_CURRENT_SOURCE_DIR}/tests/mcp_contract/bench.py" "$<TARGET_FILE:${DE_TARGET}>")
      set_tests_properties(pv_mcp_bench_e2e PROPERTIES TIMEOUT 180 LABELS e2e)
      add_test(NAME pv_mcp_contract
        COMMAND "${Python3_EXECUTABLE}" -B
          "${CMAKE_CURRENT_SOURCE_DIR}/tests/mcp_contract/contract.py" "$<TARGET_FILE:${DE_TARGET}>")
      set_tests_properties(pv_mcp_contract PROPERTIES TIMEOUT 180 LABELS e2e)
      add_test(NAME pv_spec_tolerances
        COMMAND "${Python3_EXECUTABLE}" -B
          "${CMAKE_CURRENT_SOURCE_DIR}/tests/mcp_contract/spec_tolerances.py" "$<TARGET_FILE:${DE_TARGET}>")
      set_tests_properties(pv_spec_tolerances PROPERTIES TIMEOUT 180 LABELS e2e)
      add_test(NAME pv_mcp_discovery
        COMMAND "${Python3_EXECUTABLE}" -B
          "${CMAKE_CURRENT_SOURCE_DIR}/tests/mcp_contract/discovery.py" "$<TARGET_FILE:${DE_TARGET}>")
      set_tests_properties(pv_mcp_discovery PROPERTIES TIMEOUT 180)
      add_test(NAME pv_mcp_token_budget
        COMMAND "${Python3_EXECUTABLE}" -B
          "${CMAKE_CURRENT_SOURCE_DIR}/tests/mcp_contract/token_budget.py" "$<TARGET_FILE:${DE_TARGET}>")
      set_tests_properties(pv_mcp_token_budget PROPERTIES TIMEOUT 180)
      # T09 standalone electrical regression; it needs an SDL prefix to build the
      # isolated probe, so register it only for a configured prefix build.
      add_test(NAME pv_assembly
        COMMAND "${CMAKE_COMMAND}" -E env "PV_TEST_SDL_PREFIX=${CMAKE_PREFIX_PATH}"
          bash "${CMAKE_CURRENT_SOURCE_DIR}/tests/assembly/run.sh")
      set_tests_properties(pv_assembly PROPERTIES TIMEOUT 420)
      if(TARGET pv_native_storage)
        add_test(NAME pv_catalog_bundle
          COMMAND "${CMAKE_COMMAND}" -E env "PV_TEST_SDL_PREFIX=${CMAKE_PREFIX_PATH}"
            "PV_NATIVE_STORAGE=1"
            bash "${CMAKE_CURRENT_SOURCE_DIR}/tests/catalog_bundle/run.sh")
        set_tests_properties(pv_catalog_bundle PROPERTIES TIMEOUT 300)
      endif()
      if(CMAKE_PREFIX_PATH)
        add_test(NAME pv_electrical
          COMMAND "${CMAKE_COMMAND}" -E env "PV_TEST_SDL_PREFIX=${CMAKE_PREFIX_PATH}"
            bash "${CMAKE_CURRENT_SOURCE_DIR}/tests/electrical/run.sh")
        set_tests_properties(pv_electrical PROPERTIES TIMEOUT 420)
      endif()
    endif()
  endif()
endif()

# Windows: SDL is linked as a DLL, so copy the runtime next to the executable.
if(WIN32 AND NOT DE_VENDOR_SDL)
  add_custom_command(TARGET ${DE_TARGET} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      $<TARGET_FILE:SDL3::SDL3>
      $<TARGET_FILE:SDL3_ttf::SDL3_ttf>
      $<TARGET_FILE_DIR:${DE_TARGET}>
    COMMENT "Copying SDL3 runtime DLLs")
endif()

if(MSVC)
  target_compile_options(${DE_TARGET} PRIVATE /W3 /utf-8 /D_USE_MATH_DEFINES)
else()
  target_compile_options(${DE_TARGET} PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

# Copy fonts next to the binary (desktop) / into the bundle (macOS, iOS).
set(DE_FONTS
  ${CMAKE_SOURCE_DIR}/assets/fonts/SarasaGothicSC-Regular.ttf
  ${CMAKE_SOURCE_DIR}/assets/fonts/JetBrainsMapleMono-Regular.ttf
  ${CMAKE_SOURCE_DIR}/assets/fonts/OFL-SarasaGothic.txt
  ${CMAKE_SOURCE_DIR}/assets/fonts/OFL-JetBrainsMapleMono.txt)

if(APPLE)
  target_sources(${DE_TARGET} PRIVATE ${DE_FONTS})
  set_source_files_properties(${DE_FONTS} PROPERTIES MACOSX_PACKAGE_LOCATION Resources/assets/fonts)
  target_sources(${DE_TARGET} PRIVATE ${DE_NOTICE_FILES})
  set_source_files_properties(${DE_NOTICE_FILES} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  # App icon (regenerate with --export-logo + iconutil, see docs/BUILDING.md)
  target_sources(${DE_TARGET} PRIVATE ${CMAKE_SOURCE_DIR}/platform/apple/AppIcon.icns)
  set_source_files_properties(${CMAKE_SOURCE_DIR}/platform/apple/AppIcon.icns PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  set_target_properties(${DE_TARGET} PROPERTIES
    MACOSX_BUNDLE_ICON_FILE AppIcon
    MACOSX_BUNDLE_INFO_PLIST ${CMAKE_SOURCE_DIR}/platform/apple/Info.plist.in
    # Bundle id frozen for update/preference continuity (docs/BRAND_RENAME.md).
    MACOSX_BUNDLE_GUI_IDENTIFIER org.designelectronics.app
    MACOSX_BUNDLE_BUNDLE_NAME ProtoVirtuo
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION}
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION})
elseif(EMSCRIPTEN)
  # Web build: ProtoVirtuo.js/.wasm/.data, started by docs/app and docs/embed pages.
  # INVOKE_RUN=0: the page writes the design into the virtual FS first, then calls callMain(args).
  target_link_options(${DE_TARGET} PRIVATE
    -sALLOW_MEMORY_GROWTH=1 -sFORCE_FILESYSTEM=1 -sINVOKE_RUN=0 -sEXIT_RUNTIME=0
    "-sEXPORTED_RUNTIME_METHODS=['FS','ccall','callMain']"
    "-sEXPORTED_FUNCTIONS=['_main','_de_web_opened','_de_web_opened_image']"
    "--preload-file=${CMAKE_SOURCE_DIR}/assets/fonts@/assets/fonts")
elseif(NOT ANDROID)
  add_custom_command(TARGET ${DE_TARGET} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:${DE_TARGET}>/assets/fonts
    COMMAND ${CMAKE_COMMAND} -E copy ${DE_FONTS} $<TARGET_FILE_DIR:${DE_TARGET}>/assets/fonts/)
  install(TARGETS ${DE_TARGET} RUNTIME DESTINATION bin)
  install(FILES ${DE_FONTS} DESTINATION bin/assets/fonts)
  add_custom_command(TARGET ${DE_TARGET} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${DE_NOTICE_FILES} $<TARGET_FILE_DIR:${DE_TARGET}>/)
  install(FILES ${DE_NOTICE_FILES} DESTINATION bin)
  if(UNIX)
    install(FILES platform/linux/protovirtuo.desktop DESTINATION share/applications)
    install(FILES platform/linux/protovirtuo-mime.xml DESTINATION share/mime/packages)
    install(FILES assets/icon/icon_256.png DESTINATION share/icons/hicolor/256x256/apps RENAME protovirtuo.png)
    install(FILES assets/icon/logo.svg DESTINATION share/icons/hicolor/scalable/apps RENAME protovirtuo.svg)
  endif()
endif()
