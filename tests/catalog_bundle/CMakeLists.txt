# Private T11 catalog bundle runner until the integration owner registers the
# module and its test in the repository's shared CMakeLists.txt.
cmake_minimum_required(VERSION 3.20)
project(pv_catalog_bundle_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(PV_ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")
set(PV_RESOURCE_TREE "${PV_ROOT}" CACHE PATH "Checkout containing T04's ResourceService")
find_package(Threads REQUIRED)
enable_testing()
add_executable(pv_catalog_bundle_test catalog_bundle_tests.cpp
    ${PV_ROOT}/src/resources/catalog_bundle.cpp
    ${PV_ROOT}/src/storage/library_store.cpp
    ${PV_RESOURCE_TREE}/src/json.cpp
    ${PV_RESOURCE_TREE}/src/resources/resource_registry.cpp
    ${PV_RESOURCE_TREE}/src/resources/resource_service.cpp
    ${PV_RESOURCE_TREE}/src/resources/resource_validation.cpp)
target_include_directories(pv_catalog_bundle_test PRIVATE ${PV_RESOURCE_TREE}/src ${PV_ROOT}/src)
# The index commit is a native storage boundary; the web build has no store.
target_compile_definitions(pv_catalog_bundle_test PRIVATE PV_NATIVE_STORAGE=1)
target_link_libraries(pv_catalog_bundle_test PRIVATE Threads::Threads)
if(MSVC)
    target_compile_options(pv_catalog_bundle_test PRIVATE /W4 /utf-8)
else()
    target_compile_options(pv_catalog_bundle_test PRIVATE -Wall -Wextra -Wpedantic)
endif()
add_test(NAME pv_catalog_bundle COMMAND pv_catalog_bundle_test "${PV_ROOT}/docs/contracts/examples")
set_tests_properties(pv_catalog_bundle PROPERTIES TIMEOUT 120)
