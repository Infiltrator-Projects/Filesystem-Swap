cmake_minimum_required(VERSION 3.20)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" SWAP_PACKAGE_VERSION LIMIT_COUNT 1)
project(FilesystemSwap VERSION ${SWAP_PACKAGE_VERSION} LANGUAGES C)
include(CTest)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
include(FetchContent)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(INFILTRATR_COMMON_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(INFILTRATR_COMMON_BUILD_SHARED OFF CACHE BOOL "" FORCE)
FetchContent_Declare(infiltratr_common
    GIT_REPOSITORY https://github.com/Infiltrator-Projects/Libraries.git
    GIT_TAG 223c4a7338d540c86e90c3992a0e1c5064dab7d6)
FetchContent_MakeAvailable(infiltratr_common)
# SWAP.so links Common; Common's development files must not be installed.
set_property(DIRECTORY "${infiltratr_common_SOURCE_DIR}" PROPERTY EXCLUDE_FROM_ALL TRUE)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/version.h" "#define LD_VERSION \"${PROJECT_VERSION}\"\n")
add_library(swap-driver SHARED module/swap_module.c module/swap_header.c module/swap_media.c module/swap_transaction.c module/swap_lease.c)
set_target_properties(swap-driver PROPERTIES PREFIX "" OUTPUT_NAME "SWAP" SUFFIX ".so"
    C_VISIBILITY_PRESET hidden)
target_compile_definitions(swap-driver PRIVATE _GNU_SOURCE _FILE_OFFSET_BITS=64)
target_include_directories(swap-driver PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/native"
    "${CMAKE_CURRENT_SOURCE_DIR}/compat"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(swap-driver PRIVATE InfiltratrCommon::Common)
if(BUILD_TESTING)
    find_package(Threads REQUIRED)
    add_executable(swap-media-test tests/test_swap_media.c)
    target_link_libraries(swap-media-test PRIVATE InfiltratrCommon::Common Threads::Threads ${CMAKE_DL_LIBS})
    add_test(NAME swap-offline-maintenance-and-recovery
             COMMAND swap-media-test $<TARGET_FILE:swap-driver>)
    add_test(NAME swap-util-linux-interoperability
             COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/tests/foreign-swap.sh"
                     $<TARGET_FILE:swap-media-test> $<TARGET_FILE:swap-driver>)
    add_executable(swap-native-test tests/test_swap_native.c native/swap_native.c)
    target_compile_definitions(swap-native-test PRIVATE _GNU_SOURCE _FILE_OFFSET_BITS=64)
    target_include_directories(swap-native-test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/native" "${CMAKE_CURRENT_SOURCE_DIR}/compat")
    target_link_libraries(swap-native-test PRIVATE InfiltratrCommon::Common)
    add_test(NAME swap-native-parsing COMMAND swap-native-test)
    add_executable(swap-module-test tests/test_swap_module.c)
    target_compile_definitions(swap-module-test PRIVATE _GNU_SOURCE _FILE_OFFSET_BITS=64)
    target_include_directories(swap-module-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_link_libraries(swap-module-test PRIVATE swap-driver InfiltratrCommon::Common)
    add_test(NAME swap-so-interface-and-format COMMAND swap-module-test "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/util-linux-2.12r-v0.header")
endif()
# Generate the same versioned PDF as the standalone native source installer.
set(SWAP_GENERATED_PDF "${CMAKE_CURRENT_BINARY_DIR}/Filesystem-Swap.pdf")
add_custom_command(
 OUTPUT "${SWAP_GENERATED_PDF}"
 COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/standalone/generate_manual.py"
         "${CMAKE_CURRENT_SOURCE_DIR}/VERSION"
         "${CMAKE_CURRENT_SOURCE_DIR}/docs/Swap.pdfstreams"
         "${SWAP_GENERATED_PDF}"
 DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION"
         "${CMAKE_CURRENT_SOURCE_DIR}/docs/Swap.pdfstreams"
         "${CMAKE_CURRENT_SOURCE_DIR}/standalone/manual.py"
         "${CMAKE_CURRENT_SOURCE_DIR}/standalone/generate_manual.py"
 VERBATIM)
add_custom_target(swap-manual ALL DEPENDS "${SWAP_GENERATED_PDF}")
install(TARGETS swap-driver LIBRARY DESTINATION /System/Filesystems)
install(FILES "${SWAP_GENERATED_PDF}"
        DESTINATION /System/Resources/Documentation)
