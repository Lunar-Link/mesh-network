cmake_minimum_required(VERSION 3.16)
project(lunar_mesh C)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# LMESH_PROFILE builds the library, simulator and tests with the settings one kind of board ships with:
#   default  the values in lmesh_config.h
#   radio    the radio environments' mesh timers, full tables (F446, L476)
#   f103     the same timers with the Blue Pill tables
#   u073     the same timers with the STM32U073 node board tables
#   cmac     the same timers with AES-CMAC frame tags
# The timers and the Blue Pill tables are read from platformio.ini, so the tests follow the firmware.
set(LMESH_PROFILE default CACHE STRING "default, radio, f103, u073 or cmac")
set_property(CACHE LMESH_PROFILE PROPERTY STRINGS default radio f103 u073 cmac)
function(lmesh_ini_defines out key)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/platformio.ini)
    file(READ ${CMAKE_CURRENT_SOURCE_DIR}/platformio.ini ini)
    string(REGEX MATCH "\n${key} = -D[^\n]*(\n  [^\n]*)*" entry "${ini}")
    string(REGEX MATCHALL "LMESH_[A-Z0-9_]+=[0-9]+" defines "${entry}")
    if(NOT defines)
        message(FATAL_ERROR "no LMESH_ settings found for '${key}' in platformio.ini")
    endif()
    set(${out} ${defines} PARENT_SCOPE)
endfunction()
if(NOT LMESH_PROFILE STREQUAL "default")
    lmesh_ini_defines(profile_defines timers)
    if(LMESH_PROFILE STREQUAL "f103")
        lmesh_ini_defines(tables custom_mcu_flags)
        list(APPEND profile_defines ${tables})
    elseif(LMESH_PROFILE STREQUAL "u073")
        # [mcu_u073] in platformio.ini on the pcb-firmware branch; read them from there once it is merged.
        list(APPEND profile_defines LMESH_STORE_SIZE=32 LMESH_MAX_NEIGHBORS=12 LMESH_FWD_CACHE=32)
    elseif(LMESH_PROFILE STREQUAL "cmac")
        # A made-up key for the radio driver tests, which include node_config.h. Host programs never reach the air. It goes
        # in a header because bash, which is /bin/sh on macOS, expands the braces in -DNETWORK_KEY={1,2,...}.
        list(APPEND profile_defines LMESH_TAG_CMAC=1)
        file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/test_key/network_key.h
             "#define NETWORK_KEY {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16}\n")
        include_directories(${CMAKE_CURRENT_BINARY_DIR}/test_key)
    elseif(NOT LMESH_PROFILE STREQUAL "radio")
        message(FATAL_ERROR "unknown LMESH_PROFILE '${LMESH_PROFILE}'")
    endif()
    add_compile_definitions(${profile_defines})
endif()
message(STATUS "lmesh profile ${LMESH_PROFILE}: ${profile_defines}")

add_library(lmesh STATIC
    lib/lmesh/src/aes.c
    lib/lmesh/src/frame.c
    lib/lmesh/src/link.c
    lib/lmesh/src/flood.c
    lib/lmesh/src/neighbor.c
    lib/lmesh/src/hello.c
    lib/lmesh/src/route.c
    lib/lmesh/src/store.c
    lib/lmesh/src/message.c
    lib/lmesh/src/dedup.c
    lib/lmesh/src/status.c
    lib/lmesh/src/host.c
    lib/lmesh/src/node.c
)
target_include_directories(lmesh PUBLIC lib/lmesh/include PRIVATE lib/lmesh/src)

function(lmesh_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /WX)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Werror -Wshadow -Wconversion)
    endif()
endfunction()
lmesh_warnings(lmesh)

# Host-only targets: simulator and unit tests. Skipped when this folder is pulled into a firmware build.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    enable_testing()

    add_executable(lmesh_sim sim/sim_net.c sim/sim_topo.c sim/sim_check.c sim/sim_msg.c sim/sim_terrain.c
                             sim/sim_scenarios.c sim/sim_main.c)
    target_link_libraries(lmesh_sim PRIVATE lmesh)
    if(NOT MSVC)
        target_link_libraries(lmesh_sim PRIVATE m)
    endif()
    lmesh_warnings(lmesh_sim)

    add_executable(lmesh_console sim/sim_net.c sim/sim_topo.c sim/sim_console.c)
    target_link_libraries(lmesh_console PRIVATE lmesh)
    lmesh_warnings(lmesh_console)

    function(lmesh_add_test name)
        add_executable(${name} ${ARGN})
        target_link_libraries(${name} PRIVATE lmesh)
        target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/lib/lmesh/src)
        lmesh_warnings(${name})
        add_test(NAME ${name} COMMAND ${name})
    endfunction()

    lmesh_add_test(test_smoke tests/unit/test_smoke.c)
    lmesh_add_test(test_frame tests/unit/test_frame.c)
    lmesh_add_test(test_link tests/unit/test_link.c)
    lmesh_add_test(test_flood tests/unit/test_flood.c)
    lmesh_add_test(test_neighbor tests/unit/test_neighbor.c)
    lmesh_add_test(test_hello tests/unit/test_hello.c)
    lmesh_add_test(test_route tests/unit/test_route.c)
    lmesh_add_test(test_store tests/unit/test_store.c)
    lmesh_add_test(test_message tests/unit/test_message.c)
    lmesh_add_test(test_dedup tests/unit/test_dedup.c)
    lmesh_add_test(test_status tests/unit/test_status.c)
    lmesh_add_test(test_host tests/unit/test_host.c)

    # The radio driver against a fake chip; the driver alone calls renamed library entry points the test can observe.
    set_source_files_properties(src/radio/lr1121/lr1121.c PROPERTIES COMPILE_DEFINITIONS
                                "lmesh_radio_rx=driver_radio_rx;lmesh_radio_tx_done=driver_radio_tx_done")
    function(lr1121_add_test name)
        add_executable(${name} tests/unit/test_lr1121.c src/radio/lr1121/lr1121.c src/base64url.c)
        target_link_libraries(${name} PRIVATE lmesh)
        target_include_directories(${name} BEFORE PRIVATE tests/unit/lr1121_fake include src/radio/lr1121 lib/lmesh/src)
        target_compile_definitions(${name} PRIVATE ${ARGN})
        lmesh_warnings(${name})
        add_test(NAME ${name} COMMAND ${name})
    endfunction()
    lr1121_add_test(test_lr1121 TEST_HF=0 LR1121_REYAX=0)
    lr1121_add_test(test_lr1121_hf TEST_HF=1 LR1121_HF=1 LR1121_REYAX=0)
    lr1121_add_test(test_lr1121_cw TEST_CW_MS=100 LR1121_TEST_CW_MS=100 LR1121_REYAX=0)
    lr1121_add_test(test_lr1121_reyax TEST_REYAX=1 NODE_ID=7)

    # The RYLR498 driver against a fake module behind the serial interface, renamed the same way.
    set_source_files_properties(src/radio/rylr498/rylr498.c PROPERTIES COMPILE_DEFINITIONS
                                "lmesh_radio_rx=driver_radio_rx;lmesh_radio_tx_done=driver_radio_tx_done")
    add_executable(test_rylr498 tests/unit/test_rylr498.c src/radio/rylr498/rylr498.c)
    target_link_libraries(test_rylr498 PRIVATE lmesh)
    target_include_directories(test_rylr498 BEFORE PRIVATE tests/unit/rylr498_fake include)
    lmesh_warnings(test_rylr498)
    add_test(NAME test_rylr498 COMMAND test_rylr498)

    # A CMAC firmware build must stop without a key, with the published key and with one of the wrong length, and go
    # through with a proper one. The headers are copied out of include/ so that a local network_key.h is not used.
    if(NOT MSVC)
        set(key_dir ${CMAKE_CURRENT_BINARY_DIR}/no_key)
        configure_file(include/node_config.h ${key_dir}/node_config.h COPYONLY)
        configure_file(include/key_check.h ${key_dir}/key_check.h COPYONLY)
        function(cmac_key_test name expect)
            file(WRITE ${key_dir}/${name}.c "${ARGN}\n#include \"key_check.h\"\nvoid f(void);\nvoid f(void) { check_network_key(); }\n")
            add_test(NAME ${name}
                     COMMAND ${CMAKE_C_COMPILER} -std=c11 -Os -DLMESH_TAG_CMAC=1 -I${key_dir}
                             -I${CMAKE_CURRENT_SOURCE_DIR}/lib/lmesh/include -c ${key_dir}/${name}.c
                             -o ${key_dir}/${name}.o)
            if(expect)
                set_tests_properties(${name} PROPERTIES PASS_REGULAR_EXPRESSION "${expect}")
            endif()
        endfunction()
        cmac_key_test(cmac_refuses_no_key "needs its own network key" "")
        cmac_key_test(cmac_refuses_published_key "NETWORK_KEY is the key published with the source"
                      "#define NETWORK_KEY {0x4c, 0x75, 0x6e, 0x61, 0x72, 0x2d, 0x4c, 0x69, 0x6e, 0x6b, 0x20, 0x62, 0x65, 0x6e, 0x63, 0x68}")
        cmac_key_test(cmac_refuses_short_key "NETWORK_KEY must have 16 bytes" "#define NETWORK_KEY {1}")
        cmac_key_test(cmac_accepts_own_key "" "#define NETWORK_KEY {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16}")
    endif()

    add_test(NAME sim_smoke COMMAND lmesh_sim smoke 1)
    foreach(scenario S1 S2 S3 S4 S5 S6 S13 S7 S8 S9 S10 S11 S12 S14 S15 S16 ignore)
        add_test(NAME sim_${scenario} COMMAND lmesh_sim ${scenario} 1)
    endforeach()
    foreach(scenario S3 S6 S9 S11 S15 S16)
        add_test(NAME sim_sweep_${scenario}
                 COMMAND lmesh_sim sweep ${scenario} 20 --known ${CMAKE_CURRENT_SOURCE_DIR}/sim/regression_seeds.txt)
    endforeach()

    # Terrain run on a committed link table (terrain-sims/models/linktable.py --plan 0), median and with model error.
    set(TERRAIN_TABLE ${CMAKE_CURRENT_SOURCE_DIR}/sim/terrain/plan0.txt)
    add_test(NAME sim_terrain_plan0 COMMAND lmesh_sim --terrain ${TERRAIN_TABLE} terrain 1)
    add_test(NAME sim_sweep_terrain_plan0 COMMAND lmesh_sim --terrain ${TERRAIN_TABLE} --sigma 8 --bias 6 sweep terrain 10)
endif()
