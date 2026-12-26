# SPDX-License-Identifier: AGPL-3.0-or-later
cmake_minimum_required(VERSION 3.24)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(imomoe_native_base VERSION 0.9.5 LANGUAGES CXX)
endif()

option(FUNROUNDS_NATIVE_BUILD_TESTS "Build native boundary tests" OFF)
option(FUNROUNDS_NATIVE_BOUNDARY_TESTS_ONLY "Build only the SDK-independent native boundary tests" OFF)

if(WIN32)
    if(NOT MSVC)
        message(FATAL_ERROR "The reviewed Windows player Ignite ABI requires the MSVC MASM thunk")
    endif()
    enable_language(ASM_MASM)
endif()

function(register_native_test name)
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES LABELS nativebase)
endfunction()

if(FUNROUNDS_NATIVE_BOUNDARY_TESTS_ONLY OR FUNROUNDS_NATIVE_BUILD_TESTS)
    enable_testing()
    foreach(test IN ITEMS funrounds_native_boundary_test airmove_test recoil_impulse_policy_test
                          team_flash_policy_test reload_sync_policy_test attack_input_filter_test
                          ghost_visibility_policy_test ghost_radar_policy_test bighead_policy_test
                          detour_slot_test standard_grenade_policy_test hud_lease_test custom_hud_menu_test
                          silhouette_glow_policy_test assist_command_policy_test player_convar_policy_test
                          weapon_vdata_policy_test player_faction_policy_test c4_access_policy_test
                          world_item_policy_test)
        add_executable(${test} "${CMAKE_CURRENT_SOURCE_DIR}/tests/${test}.cpp")
        target_include_directories(${test} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_compile_features(${test} PRIVATE cxx_std_23)
        if(MSVC)
            target_compile_options(${test} PRIVATE /W4 /WX)
        else()
            target_compile_options(${test} PRIVATE -Wall -Wextra -Wshadow -Wconversion -Werror)
        endif()
        register_native_test(${test})
    endforeach()
    target_include_directories(airmove_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests/airmove_sdk")
    target_include_directories(detour_slot_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests/airmove_sdk")
endif()

if(FUNROUNDS_NATIVE_BOUNDARY_TESTS_ONLY)
    return()
endif()

if(NOT DEFINED FUNROUNDS_PLUGIFY_INCLUDE_DIR)
    message(FATAL_ERROR "FUNROUNDS_PLUGIFY_INCLUDE_DIR must point to the SDK's generated Plugify headers")
endif()
if(NOT DEFINED FUNROUNDS_S2SDK_SOURCE_DIR)
    message(FATAL_ERROR "FUNROUNDS_S2SDK_SOURCE_DIR must point to the pinned S2SDK source tree")
endif()
if(NOT DEFINED FUNROUNDS_S2SDK_GENERATED_INCLUDE_DIR)
    message(FATAL_ERROR "FUNROUNDS_S2SDK_GENERATED_INCLUDE_DIR must contain generated s2sdk C++ imports")
endif()
# An explicit path is an input contract: reject it rather than silently selecting
# a different protobuf build.
if(DEFINED FUNROUNDS_PROTOBUF_LIBRARY)
    if(NOT EXISTS "${FUNROUNDS_PROTOBUF_LIBRARY}" OR IS_DIRECTORY "${FUNROUNDS_PROTOBUF_LIBRARY}")
        message(FATAL_ERROR "FUNROUNDS_PROTOBUF_LIBRARY must name an existing library file paired with the selected SourceSDK: ${FUNROUNDS_PROTOBUF_LIBRARY}")
    endif()
    set(FUNROUNDS_PROTOBUF_TARGET "${FUNROUNDS_PROTOBUF_LIBRARY}")
elseif(TARGET libprotobuf)
    set(FUNROUNDS_PROTOBUF_TARGET libprotobuf)
endif()

# Reuse the exact SourceSDK header and compile-definition contract selected by S2SDK.
if(WIN32 AND DEFINED FUNROUNDS_TIER0_IMPORT_LIBRARY AND NOT "${FUNROUNDS_TIER0_IMPORT_LIBRARY}" STREQUAL "")
    if(NOT EXISTS "${FUNROUNDS_TIER0_IMPORT_LIBRARY}" OR IS_DIRECTORY "${FUNROUNDS_TIER0_IMPORT_LIBRARY}")
        message(FATAL_ERROR "FUNROUNDS_TIER0_IMPORT_LIBRARY must name an existing import library: ${FUNROUNDS_TIER0_IMPORT_LIBRARY}")
    endif()
    if(TARGET sourcesdk)
        message(FATAL_ERROR "FUNROUNDS_TIER0_IMPORT_LIBRARY must be applied before the sourcesdk target is configured")
    endif()
    file(TO_CMAKE_PATH "${FUNROUNDS_TIER0_IMPORT_LIBRARY}" _imomoe_tier0_implib)
    set(_imomoe_tier0_override "${CMAKE_CURRENT_BINARY_DIR}/imomoe_tier0_override.cmake")
    file(WRITE "${_imomoe_tier0_override}"
        "function(_imomoe_override_tier0_implib)\n"
        "    if(NOT TARGET tier0)\n"
        "        message(FATAL_ERROR \"Expected sourcesdk tier0 target when overriding IMPORTED_IMPLIB\")\n"
        "    endif()\n"
        "    set_target_properties(tier0 PROPERTIES IMPORTED_IMPLIB \"${_imomoe_tier0_implib}\")\n"
        "    message(STATUS \"Overriding sourcesdk tier0 IMPORTED_IMPLIB: ${_imomoe_tier0_implib}\")\n"
        "endfunction()\n"
        "cmake_language(DEFER CALL _imomoe_override_tier0_implib)\n"
    )
    set(CMAKE_PROJECT_sourcesdk_INCLUDE "${_imomoe_tier0_override}")
endif()
if(NOT TARGET sourcesdk)
    set(SOURCESDK_GAME_TARGET "cs2" CACHE STRING "SourceSDK header target" FORCE)
    if(DEFINED FUNROUNDS_PROTOBUF_LIBRARY OR TARGET libprotobuf)
        set(SOURCESDK_COMPILE_PROTOBUF OFF CACHE BOOL "Reuse the selected protobuf library" FORCE)
    else()
        set(SOURCESDK_COMPILE_PROTOBUF ON CACHE BOOL "Build protobuf for the standalone native plugin" FORCE)
        set(protobuf_WITH_ZLIB OFF CACHE BOOL "Match the SDK protobuf build without zlib" FORCE)
    endif()
    # When SourceSDK is not compiling its full proto set, add the command and
    # CustomHud types (and their imports) to the default or caller's selection.
    set(native_protos usercmd cs_usercmd cstrike15_usermessages cstrike15_gcmessages
        steammessages engine_gcmessages gcsdk_gcmessages)
    if(NOT (SOURCESDK_COMPILE_PROTOBUF AND DEFINED SOURCESDK_USE_MINIMAL_PROTOS AND
            NOT SOURCESDK_USE_MINIMAL_PROTOS AND NOT SOURCESDK_PROTOS))
        if(NOT SOURCESDK_PROTOS)
            set(SOURCESDK_PROTOS
                netmessages
                network_connection
                networkbasetypes
                networksystem_protomessages
                gameevents
                usermessages
                source2_steam_stats
                valveextensions
                ${native_protos}
                CACHE STRING "SourceSDK protos required by the native plugin" FORCE
            )
        else()
            list(APPEND SOURCESDK_PROTOS ${native_protos})
            list(REMOVE_DUPLICATES SOURCESDK_PROTOS)
            set(SOURCESDK_PROTOS "${SOURCESDK_PROTOS}" CACHE STRING "SourceSDK protos required by the native plugin" FORCE)
        endif()
    endif()
    set(SOURCESDK_ENABLE_TESTS OFF CACHE BOOL "Do not build SourceSDK tests for the native plugin" FORCE)
    set(SOURCESDK_CONFIGURE_EXPORT_MAP OFF CACHE BOOL "Keep Plugify entrypoints visible in the native plugin" FORCE)
    add_subdirectory("${FUNROUNDS_S2SDK_SOURCE_DIR}/external/sourcesdk" "${CMAKE_BINARY_DIR}/sourcesdk")
endif()

# A parent may add SourceSDK without compiling protobuf; in that case it must
# provide the paired library explicitly rather than causing a duplicate SDK build.
if(NOT FUNROUNDS_PROTOBUF_TARGET AND TARGET libprotobuf)
    set(FUNROUNDS_PROTOBUF_TARGET libprotobuf)
endif()
if(NOT FUNROUNDS_PROTOBUF_TARGET)
    message(FATAL_ERROR "No paired libprotobuf is available. Set FUNROUNDS_PROTOBUF_LIBRARY or configure the parent SourceSDK with SOURCESDK_COMPILE_PROTOBUF=ON.")
endif()
if(TARGET protos)
    target_link_libraries(protos PUBLIC "${FUNROUNDS_PROTOBUF_TARGET}")
endif()

get_target_property(FUNROUNDS_S2SDK_INCLUDE_DIRS sourcesdk INTERFACE_INCLUDE_DIRECTORIES)
get_target_property(FUNROUNDS_S2SDK_COMPILE_DEFINITIONS sourcesdk INTERFACE_COMPILE_DEFINITIONS)
set(FUNROUNDS_S2SDK_INCLUDE_DIRS
    ${FUNROUNDS_S2SDK_INCLUDE_DIRS}
    "${FUNROUNDS_S2SDK_SOURCE_DIR}/external/plugify/include"
    "${FUNROUNDS_S2SDK_GENERATED_INCLUDE_DIR}"
)

# RunCommand filters original engine commands; CustomHud reads the stock click message.
set(native_proto_sources)
if(NOT TARGET sourcesdk::protos)
    get_target_property(sourcesdk_binary_dir sourcesdk BINARY_DIR)
    foreach(proto IN ITEMS network_connection networkbasetypes valveextensions usercmd cs_usercmd
                           cstrike15_usermessages cstrike15_gcmessages steammessages engine_gcmessages gcsdk_gcmessages)
        list(APPEND native_proto_sources "${sourcesdk_binary_dir}/protos/${proto}.pb.cc")
    endforeach()
    set_source_files_properties(${native_proto_sources} PROPERTIES COMPILE_OPTIONS "$<IF:$<CXX_COMPILER_ID:MSVC>,/W0,-w>")
endif()

add_library(imomoe-native-base SHARED
    ${native_proto_sources}
    src/plugin.cpp
    src/c4_access.cpp
    src/chrono_attack.cpp
    src/recoil_impulse.cpp
    src/weapon_vdata.cpp
    src/team_flash.cpp
    src/team_flash.hpp
    src/team_flash_policy.hpp
    src/target_attack.cpp
    src/round_score.cpp
    src/engine.cpp
    src/userid.cpp
    src/respawn.cpp
    src/view_angles.cpp
    src/bighead.cpp
    src/burn.cpp
    src/fire_rain.cpp
    src/grenade_factory.cpp
    src/damage.cpp
    src/player_faction.cpp
    src/touch.cpp
    src/suicide.cpp
    src/collision.cpp
    src/ground_reverse.cpp
    src/airmove.cpp
    src/pose_move.cpp
    src/player_movement_policy.cpp
    src/pose_anim.cpp
    src/third_person.cpp
    src/ghost_visibility.cpp
    src/ghost_radar.cpp
    src/ghost_passive_noise.cpp
    src/ghost_radar_state.cpp
    src/private_volume.cpp
    src/custom_hud.cpp
    src/custom_hud_menu.cpp
    src/silhouette_glow.cpp
    src/interactions.cpp
    src/random_spawn.cpp
    src/reload_sync.cpp
    src/reload_sync_policy.hpp
    src/standard_grenade.cpp
    src/world_item.cpp
    src/movement_trace.cpp
    src/assist_trace.cpp
    "${FUNROUNDS_PLUGIFY_INCLUDE_DIR}/polyhook/polyhook.cpp"
    "${FUNROUNDS_S2SDK_GENERATED_INCLUDE_DIR}/s2sdk/s2sdk.cpp"
)
if(WIN32)
    add_library(imomoe-native-base-ignite-win OBJECT src/burn_ignite_win.asm)
    target_sources(imomoe-native-base PRIVATE $<TARGET_OBJECTS:imomoe-native-base-ignite-win>)
endif()

option(FUNROUNDS_NATIVE_LIFECYCLE_PROBE "Run a self-detour lifecycle probe from plugin callbacks" OFF)
if(FUNROUNDS_NATIVE_LIFECYCLE_PROBE)
    target_sources(imomoe-native-base PRIVATE src/lifecycle_probe.cpp)
    target_compile_definitions(imomoe-native-base PRIVATE FUNROUNDS_NATIVE_LIFECYCLE_PROBE)
endif()

set_target_properties(imomoe-native-base PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    PREFIX "${CMAKE_SHARED_LIBRARY_PREFIX}"
    OUTPUT_NAME "imomoe-native-base"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

target_include_directories(imomoe-native-base PRIVATE
    "${FUNROUNDS_PLUGIFY_INCLUDE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_BINARY_DIR}/exports"
)
target_include_directories(imomoe-native-base SYSTEM PRIVATE ${FUNROUNDS_S2SDK_INCLUDE_DIRS})
target_link_libraries(imomoe-native-base PRIVATE sourcesdk "${FUNROUNDS_PROTOBUF_TARGET}" ${CMAKE_DL_LIBS})
target_compile_definitions(imomoe-native-base PRIVATE
    PLUGIFY_IS_DEBUG=$<CONFIG:Debug>
    PLUGIFY_IS_RELEASE=$<CONFIG:Release>
    PLUGIFY_ARCH_BITS=$<IF:$<EQUAL:${CMAKE_SIZEOF_VOID_P},8>,64,32>
    PLUGIFY_MODULE="imomoe_native_base"
    S2SDK_LIBRARY_PREFIX="${CMAKE_SHARED_LIBRARY_PREFIX}"
    S2SDK_LIBRARY_SUFFIX="${CMAKE_SHARED_LIBRARY_SUFFIX}"
    S2SDK_GAME_NAME="csgo"
)
target_compile_definitions(imomoe-native-base PRIVATE ${FUNROUNDS_S2SDK_COMPILE_DEFINITIONS})

file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/gamedata")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/gamedata/imomoe-native-base.jsonc"
    "${CMAKE_BINARY_DIR}/gamedata/imomoe-native-base.jsonc"
    COPYONLY
)
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/imomoe_native_base.pplugin"
    "${CMAKE_BINARY_DIR}/imomoe_native_base.pplugin"
    COPYONLY
)

include(GenerateExportHeader)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/exports")
generate_export_header(imomoe-native-base
    EXPORT_MACRO_NAME PLUGIN_API
    EXPORT_FILE_NAME "${CMAKE_CURRENT_BINARY_DIR}/exports/plugin_export.h"
)

if(MSVC)
    target_compile_options(imomoe-native-base PRIVATE /W4 /WX /Zc:preprocessor)
    set_target_properties(imomoe-native-base PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
else()
    target_compile_options(imomoe-native-base PRIVATE -Wall -Wextra -Wshadow -Wconversion -Werror)
endif()

if(FUNROUNDS_NATIVE_BUILD_TESTS)
    foreach(test IN ITEMS interaction_owner_test private_volume_test custom_hud_menu_backend_test
                          ground_reverse_hook_test touch_hook_test command_assist_hook_test world_item_test
                          world_shot_contact_test)
        add_executable(${test}
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/${test}.cpp"
            "${FUNROUNDS_PLUGIFY_INCLUDE_DIR}/polyhook/polyhook.cpp"
            "${FUNROUNDS_S2SDK_GENERATED_INCLUDE_DIR}/s2sdk/s2sdk.cpp"
        )
        target_include_directories(${test} PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src"
            "${CMAKE_CURRENT_BINARY_DIR}/exports"
            "${FUNROUNDS_PLUGIFY_INCLUDE_DIR}"
        )
        target_include_directories(${test} SYSTEM PRIVATE ${FUNROUNDS_S2SDK_INCLUDE_DIRS})
        target_link_libraries(${test} PRIVATE sourcesdk "${FUNROUNDS_PROTOBUF_TARGET}")
        target_compile_definitions(${test} PRIVATE IMOMOE_NATIVE_BASE_STATIC_DEFINE ${FUNROUNDS_S2SDK_COMPILE_DEFINITIONS})
        target_compile_features(${test} PRIVATE cxx_std_23)
        if(MSVC)
            target_compile_options(${test} PRIVATE /W4 /WX /Zc:preprocessor)
        else()
            target_compile_options(${test} PRIVATE -Wall -Wextra -Wshadow -Wconversion -Werror)
        endif()
        register_native_test(${test})
    endforeach()
    target_sources(custom_hud_menu_backend_test PRIVATE src/custom_hud_menu.cpp)
    target_sources(command_assist_hook_test PRIVATE ${native_proto_sources})
    if(WIN32)
        set_tests_properties(ground_reverse_hook_test private_volume_test world_shot_contact_test PROPERTIES ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:${FUNROUNDS_S2SDK_SOURCE_DIR}/external/sourcesdk/lib/win64")
    endif()
endif()
