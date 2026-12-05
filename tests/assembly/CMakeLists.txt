cmake_minimum_required(VERSION 3.20)
project(pv_assembly_test LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
find_package(SDL3 REQUIRED CONFIG)
find_package(SDL3_ttf REQUIRED CONFIG)
find_package(Threads REQUIRED)
if(NOT DE_SOURCE_ROOT)
  get_filename_component(DE_SOURCE_ROOT ../.. ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
endif()
# Standalone Linux/WSL domain regression (T12 checkpoint A capture and
# checkpoint B insertion). It compiles the production document model, the shared
# conductive graph (T10), the assembly capture/insertion module and the assembly
# command module from the checked-out source tree, so every assertion exercises
# the real code. No product source list or CMake lease is needed (same pattern as
# tests/connectivity and tests/electrical).
set(src "${DE_SOURCE_ROOT}/src")

# Compiled-in parts and translations belong to the model (same pattern as
# tests/connectivity). Both executables share one object library so the embedded
# blobs are generated exactly once and the two targets cannot race on them.
file(GLOB part_inputs CONFIGURE_DEPENDS "${DE_SOURCE_ROOT}/parts/*.txt")
list(SORT part_inputs)
set(parts_blob "${CMAKE_CURRENT_BINARY_DIR}/parts_blob.c")
add_custom_command(OUTPUT "${parts_blob}" COMMAND ${CMAKE_COMMAND}
  "-DOUT=${parts_blob}" "-DIN=${part_inputs}" -P "${DE_SOURCE_ROOT}/cmake/embed_parts.cmake"
  DEPENDS ${part_inputs} VERBATIM)
file(GLOB i18n_inputs CONFIGURE_DEPENDS "${DE_SOURCE_ROOT}/i18n/*.json")
list(SORT i18n_inputs)
set(i18n_blob "${CMAKE_CURRENT_BINARY_DIR}/i18n_blob.c")
add_custom_command(OUTPUT "${i18n_blob}" COMMAND ${CMAKE_COMMAND}
  "-DOUT=${i18n_blob}" "-DIN=${i18n_inputs}" "-DSYMBOL=de_i18n"
  -P "${DE_SOURCE_ROOT}/cmake/embed_parts.cmake" DEPENDS ${i18n_inputs} VERBATIM)

add_library(pv_assembly_embedded OBJECT ${parts_blob} ${i18n_blob})

# Exact set of translation units needed to link the document model, the shared
# graph and the assembly capture/command modules.
set(files doc anno json image history partlib partdata packages catalog i18n colorcode toml partmodels
  resources/resource_validation resources/resource_registry resources/template_model
  resources/assembly_bundle commands/assembly_commands)
list(TRANSFORM files PREPEND "${src}/")
list(TRANSFORM files APPEND ".cpp")
add_executable(pv_assembly_test assembly_capture_tests.cpp ${files})
target_include_directories(pv_assembly_test PRIVATE "${src}"
  "${DE_SOURCE_ROOT}/third_party/stb" "${DE_SOURCE_ROOT}/third_party/nanosvg")
target_link_libraries(pv_assembly_test PRIVATE pv_assembly_embedded
  SDL3::SDL3 SDL3_ttf::SDL3_ttf Threads::Threads)
target_compile_options(pv_assembly_test PRIVATE -Wall -Wextra -Wno-unused-parameter
  -ffunction-sections -fdata-sections)
target_link_options(pv_assembly_test PRIVATE -Wl,--gc-sections)

# Checkpoint B insertion regression: the same production modules plus the
# document command service (header-only) prove the single-transaction/undo path.
add_executable(pv_assembly_insert_test assembly_insert_tests.cpp ${files})
target_include_directories(pv_assembly_insert_test PRIVATE "${src}"
  "${DE_SOURCE_ROOT}/third_party/stb" "${DE_SOURCE_ROOT}/third_party/nanosvg")
target_link_libraries(pv_assembly_insert_test PRIVATE pv_assembly_embedded
  SDL3::SDL3 SDL3_ttf::SDL3_ttf Threads::Threads)
target_compile_options(pv_assembly_insert_test PRIVATE -Wall -Wextra -Wno-unused-parameter
  -ffunction-sections -fdata-sections)
target_link_options(pv_assembly_insert_test PRIVATE -Wl,--gc-sections)
