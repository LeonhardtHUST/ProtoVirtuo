cmake_minimum_required(VERSION 3.20)
project(pv_connectivity_test LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
find_package(SDL3 REQUIRED CONFIG)
find_package(SDL3_ttf REQUIRED CONFIG)
find_package(Threads REQUIRED)
if(NOT DE_SOURCE_ROOT)
  get_filename_component(DE_SOURCE_ROOT ../.. ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
endif()
# Standalone Linux/WSL domain test. It compiles the production document model and
# the shared graph from the checked-out source tree, so the oracle compares the
# real Connectivity::build with the real extractor (not copies of them). No product
# source-list or CMake lease is needed.
set(src "${DE_SOURCE_ROOT}/src")

# Compiled-in parts and translations belong to the model (same pattern as
# tests/document_v4).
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

# Exact set of translation units needed to link the production document model.
set(files doc anno json image history partlib partdata packages catalog i18n colorcode toml partmodels
  resources/resource_validation resources/resource_registry)
list(TRANSFORM files PREPEND "${src}/")
list(TRANSFORM files APPEND ".cpp")
add_executable(pv_connectivity_test connectivity_oracle.cpp ${files} ${parts_blob} ${i18n_blob})
target_include_directories(pv_connectivity_test PRIVATE "${src}"
  "${DE_SOURCE_ROOT}/third_party/stb" "${DE_SOURCE_ROOT}/third_party/nanosvg")
target_link_libraries(pv_connectivity_test PRIVATE SDL3::SDL3 SDL3_ttf::SDL3_ttf Threads::Threads)
target_compile_options(pv_connectivity_test PRIVATE -ffunction-sections -fdata-sections)
target_link_options(pv_connectivity_test PRIVATE -Wl,--gc-sections)
