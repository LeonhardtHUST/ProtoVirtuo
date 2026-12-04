# Private native storage runner until the integration owner registers the
# sources and tests in the repository's shared CMakeLists.txt.
cmake_minimum_required(VERSION 3.20)
project(pv_storage_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(PV_ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")
set(PV_RESOURCE_TREE "${PV_ROOT}" CACHE PATH "Checkout containing T04's ResourceService")
find_package(Threads REQUIRED)
enable_testing()
add_executable(pv_storage_test storage.cpp
    ${PV_ROOT}/src/storage/app_paths.cpp
    ${PV_ROOT}/src/storage/library_store.cpp
    ${PV_ROOT}/src/storage/migration.cpp
    ${PV_RESOURCE_TREE}/src/json.cpp
    ${PV_RESOURCE_TREE}/src/resources/resource_registry.cpp
    ${PV_RESOURCE_TREE}/src/resources/resource_service.cpp
    ${PV_RESOURCE_TREE}/src/resources/resource_validation.cpp)
target_include_directories(pv_storage_test PRIVATE ${PV_RESOURCE_TREE}/src ${PV_ROOT}/src)
target_link_libraries(pv_storage_test PRIVATE Threads::Threads)
if(MSVC)
    target_compile_options(pv_storage_test PRIVATE /W4)
else()
    target_compile_options(pv_storage_test PRIVATE -Wall -Wextra -Wpedantic)
endif()
add_test(NAME pv_storage COMMAND pv_storage_test "${PV_ROOT}/docs/contracts/examples")
set_tests_properties(pv_storage PROPERTIES TIMEOUT 60)
