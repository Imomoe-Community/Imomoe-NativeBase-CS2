# SPDX-License-Identifier: AGPL-3.0-or-later
cmake_minimum_required(VERSION 3.24)
project(imomoe_native_base_loader_fixture LANGUAGES CXX)

if(NOT DEFINED FUNROUNDS_NATIVE_GENERATED_INCLUDE_DIR)
    message(FATAL_ERROR "FUNROUNDS_NATIVE_GENERATED_INCLUDE_DIR must be set for the standalone loader fixture")
endif()

set(FUNROUNDS_NATIVE_LIFECYCLE_PROBE ON CACHE BOOL "Exercise native self-detour cleanup in the host fixture" FORCE)
set(FUNROUNDS_NATIVE_BUILD_TESTS OFF CACHE BOOL "Build native boundary tests separately" FORCE)
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../.."
                 "${CMAKE_BINARY_DIR}/imomoe-native-base")

set(FIXTURE_EXTENSIONS_DIR "${CMAKE_BINARY_DIR}/extensions")
foreach(extension_name IN ITEMS s2sdk imomoe_native_base imomoe_native_base_test_driver)
    file(MAKE_DIRECTORY "${FIXTURE_EXTENSIONS_DIR}/${extension_name}/bin")
endforeach()
file(MAKE_DIRECTORY "${FIXTURE_EXTENSIONS_DIR}/imomoe_native_base/gamedata")

configure_file("${CMAKE_CURRENT_SOURCE_DIR}/s2sdk-provider.pplugin"
               "${FIXTURE_EXTENSIONS_DIR}/s2sdk/s2sdk.pplugin" COPYONLY)
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/test-driver.pplugin"
               "${FIXTURE_EXTENSIONS_DIR}/imomoe_native_base_test_driver/test-driver.pplugin" COPYONLY)
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/../../imomoe_native_base.pplugin"
               "${FIXTURE_EXTENSIONS_DIR}/imomoe_native_base/imomoe_native_base.pplugin" COPYONLY)
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/../../gamedata/imomoe-native-base.jsonc"
               "${FIXTURE_EXTENSIONS_DIR}/imomoe_native_base/gamedata/imomoe-native-base.jsonc" COPYONLY)
if(WIN32)
    configure_file("${FUNROUNDS_S2SDK_SOURCE_DIR}/external/sourcesdk/lib/win64/tier0.dll"
                   "${FIXTURE_EXTENSIONS_DIR}/imomoe_native_base/bin/tier0.dll" COPYONLY)
endif()
add_custom_target(stage_imomoe_native_base
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "$<TARGET_FILE:imomoe-native-base>"
        "${FIXTURE_EXTENSIONS_DIR}/imomoe_native_base/bin/$<TARGET_FILE_NAME:imomoe-native-base>")
add_dependencies(stage_imomoe_native_base imomoe-native-base)

function(configure_fixture_plugin target output_name extension_name)
    set_target_properties(${target} PROPERTIES
        CXX_STANDARD 23
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        PREFIX "${CMAKE_SHARED_LIBRARY_PREFIX}"
        OUTPUT_NAME "${output_name}"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
    target_link_libraries(${target} PRIVATE sourcesdk)
    target_include_directories(${target} SYSTEM PRIVATE
        $<TARGET_PROPERTY:sourcesdk,INTERFACE_INCLUDE_DIRECTORIES>)
    target_include_directories(${target} PRIVATE
        "${FUNROUNDS_PLUGIFY_INCLUDE_DIR}"
        "${CMAKE_CURRENT_BINARY_DIR}/${target}-exports")
    include(GenerateExportHeader)
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/${target}-exports")
    generate_export_header(${target}
        EXPORT_MACRO_NAME PLUGIN_API
        EXPORT_FILE_NAME "${CMAKE_CURRENT_BINARY_DIR}/${target}-exports/plugin_export.h")
    target_compile_definitions(${target} PRIVATE
        PLUGIFY_IS_DEBUG=$<CONFIG:Debug>
        PLUGIFY_IS_RELEASE=$<CONFIG:Release>
        PLUGIFY_ARCH_BITS=$<IF:$<EQUAL:${CMAKE_SIZEOF_VOID_P},8>,64,32>
        PLUGIFY_MODULE="${extension_name}")
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /WX /Zc:preprocessor)
        set_target_properties(${target} PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wshadow -Wconversion -Werror)
    endif()
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "$<TARGET_FILE:${target}>"
            "${FIXTURE_EXTENSIONS_DIR}/${extension_name}/bin/$<TARGET_FILE_NAME:${target}>")
endfunction()

add_library(s2sdk_test_provider SHARED
    "${CMAKE_CURRENT_SOURCE_DIR}/s2sdk_provider.cpp"
    "${FUNROUNDS_PLUGIFY_INCLUDE_DIR}/polyhook/polyhook.cpp")
target_include_directories(s2sdk_test_provider SYSTEM PRIVATE "${FUNROUNDS_S2SDK_GENERATED_INCLUDE_DIR}")
configure_fixture_plugin(s2sdk_test_provider "s2sdk" "s2sdk")

add_library(imomoe_native_base_test_driver SHARED
    "${CMAKE_CURRENT_SOURCE_DIR}/test_driver.cpp"
    "${FUNROUNDS_PLUGIFY_INCLUDE_DIR}/polyhook/polyhook.cpp"
    "${FUNROUNDS_S2SDK_GENERATED_INCLUDE_DIR}/s2sdk/s2sdk.cpp"
    "${FUNROUNDS_NATIVE_GENERATED_INCLUDE_DIR}/imomoe_native_base/imomoe_native_base.cpp")
target_include_directories(imomoe_native_base_test_driver PRIVATE
    "${FUNROUNDS_S2SDK_GENERATED_INCLUDE_DIR}"
    "${FUNROUNDS_NATIVE_GENERATED_INCLUDE_DIR}")
configure_fixture_plugin(imomoe_native_base_test_driver "imomoe-native-base-test-driver"
                         "imomoe_native_base_test_driver")
