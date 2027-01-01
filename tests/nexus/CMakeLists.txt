#
#  Copyright (c) 2024, The OpenThread Authors.
#  All rights reserved.
#
#  Redistribution and use in source and binary forms, with or without
#  modification, are permitted provided that the following conditions are met:
#  1. Redistributions of source code must retain the above copyright
#     notice, this list of conditions and the following disclaimer.
#  2. Redistributions in binary form must reproduce the above copyright
#     notice, this list of conditions and the following disclaimer in the
#     documentation and/or other materials provided with the distribution.
#  3. Neither the name of the copyright holder nor the
#     names of its contributors may be used to endorse or promote products
#     derived from this software without specific prior written permission.
#
#  THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
#  AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
#  IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
#  ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
#  LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
#  CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
#  SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
#  INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
#  CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
#  ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
#  POSSIBILITY OF SUCH DAMAGE.
#

if(NOT OT_FTD)
    message(FATAL_ERROR "OT_FTD must be enabled with nexus simulation platform")
endif()

option(OT_NEXUS_BUILD_TESTS "Build Nexus test executables" ON)
option(OT_NEXUS_GRPC "Enable Nexus gRPC" OFF)
set(OT_NEXUS_NUM_MESSAGE_BUFFERS "" CACHE STRING "Override OPENTHREAD_CONFIG_NUM_MESSAGE_BUFFERS for Nexus")

message(STATUS "OT_NEXUS_BUILD_TESTS=\"${OT_NEXUS_BUILD_TESTS}\"")
message(STATUS "OT_NEXUS_GRPC=\"${OT_NEXUS_GRPC}\"")

if(OT_NEXUS_GRPC AND EMSCRIPTEN)
    message(FATAL_ERROR "OT_NEXUS_GRPC is not supported with Emscripten")
endif()

if(OT_NEXUS_NUM_MESSAGE_BUFFERS STREQUAL "")
    message(STATUS "OT_NEXUS_NUM_MESSAGE_BUFFERS=\"\"")
elseif(NOT OT_NEXUS_NUM_MESSAGE_BUFFERS MATCHES "^[1-9][0-9]*$")
    message(FATAL_ERROR "OT_NEXUS_NUM_MESSAGE_BUFFERS=\"${OT_NEXUS_NUM_MESSAGE_BUFFERS}\" - invalid value, must be a positive integer")
else()
    string(LENGTH "${OT_NEXUS_NUM_MESSAGE_BUFFERS}" _ot_nexus_num_message_buffers_len)
    if(_ot_nexus_num_message_buffers_len GREATER 5 OR OT_NEXUS_NUM_MESSAGE_BUFFERS GREATER_EQUAL 16384)
        message(FATAL_ERROR "OT_NEXUS_NUM_MESSAGE_BUFFERS=\"${OT_NEXUS_NUM_MESSAGE_BUFFERS}\" - invalid value, must be less than 16384")
    endif()
    message(STATUS "OT_NEXUS_NUM_MESSAGE_BUFFERS=\"${OT_NEXUS_NUM_MESSAGE_BUFFERS}\" --> OPENTHREAD_CONFIG_NUM_MESSAGE_BUFFERS=${OT_NEXUS_NUM_MESSAGE_BUFFERS}")
    target_compile_definitions(ot-config INTERFACE "OPENTHREAD_CONFIG_NUM_MESSAGE_BUFFERS=${OT_NEXUS_NUM_MESSAGE_BUFFERS}")
endif()

if(OT_NEXUS_GRPC)
    find_package(gRPC CONFIG REQUIRED)
    find_package(Protobuf REQUIRED)

    # Find gRPC C++ plugin
    find_program(GRPC_CPP_PLUGIN grpc_cpp_plugin)
    if(NOT GRPC_CPP_PLUGIN)
        message(FATAL_ERROR "grpc_cpp_plugin not found! Please install protobuf-compiler-grpc")
    endif()

    # Generate simulation.pb.cc/h and simulation.grpc.pb.cc/h
    set(PROTO_FILE platform/simulation.proto)
    get_filename_component(PROTO_ABS_FILE ${PROTO_FILE} ABSOLUTE)
    get_filename_component(PROTO_PATH ${PROTO_ABS_FILE} PATH)

    set(SIMULATION_PROTO_SRCS
        ${CMAKE_CURRENT_BINARY_DIR}/simulation.pb.cc
        ${CMAKE_CURRENT_BINARY_DIR}/simulation.grpc.pb.cc
    )
    set(SIMULATION_PROTO_HDRS
        ${CMAKE_CURRENT_BINARY_DIR}/simulation.pb.h
        ${CMAKE_CURRENT_BINARY_DIR}/simulation.grpc.pb.h
    )

    add_custom_command(
        OUTPUT ${SIMULATION_PROTO_SRCS} ${SIMULATION_PROTO_HDRS}
        COMMAND ${Protobuf_PROTOC_EXECUTABLE}
        ARGS --cpp_out ${CMAKE_CURRENT_BINARY_DIR}
             --grpc_out ${CMAKE_CURRENT_BINARY_DIR}
             --plugin=protoc-gen-grpc=${GRPC_CPP_PLUGIN}
             -I ${PROTO_PATH}
             ${PROTO_ABS_FILE}
        DEPENDS ${PROTO_ABS_FILE}
        COMMENT "Generating simulation.pb.cc/h and simulation.grpc.pb.cc/h from ${PROTO_FILE}"
        VERBATIM
    )
endif()

set(NEXUS_PLATFORM_SOURCES
    platform/nexus_alarm.cpp
    platform/nexus_core.cpp
    platform/nexus_dns.cpp
    platform/nexus_external_node.cpp
    platform/nexus_impairment.cpp
    platform/nexus_infra_if.cpp
    platform/nexus_infra_if_link.cpp
    platform/nexus_kpi.cpp
    platform/nexus_logging.cpp
    platform/nexus_mdns.cpp
    platform/nexus_misc.cpp
    platform/nexus_node.cpp
    platform/nexus_pcap.cpp
    platform/nexus_prng.cpp
    platform/nexus_radio.cpp
    platform/nexus_radio_model.cpp
    platform/nexus_replay.cpp
    platform/nexus_rf_ber.cpp
    platform/nexus_rf_fading.cpp
    platform/nexus_scheduler.cpp
    platform/nexus_settings.cpp
    platform/nexus_sim.cpp
    platform/nexus_spatial_index.cpp
    platform/nexus_tcp.cpp
    platform/nexus_tcp_utils.cpp
    platform/nexus_trel.cpp
    platform/nexus_udp.cpp
    ../../examples/platforms/utils/mac_frame.cpp
)

if(OT_NEXUS_GRPC)
    list(APPEND NEXUS_PLATFORM_SOURCES ${SIMULATION_PROTO_SRCS} platform/nexus_grpc.cpp)
endif()

add_library(ot-nexus-platform
    ${NEXUS_PLATFORM_SOURCES}
)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|(Apple)?[Cc]lang")
    set(NEXUS_RTTI_COMPILE_OPTION "-frtti")
else()
    set(NEXUS_RTTI_COMPILE_OPTION "")
endif()

if(OT_NEXUS_GRPC)
    set_property(SOURCE ${SIMULATION_PROTO_SRCS}
        APPEND PROPERTY COMPILE_OPTIONS -Wno-pedantic -Wno-error
    )
    if(NEXUS_RTTI_COMPILE_OPTION)
        set_property(SOURCE ${SIMULATION_PROTO_SRCS} platform/nexus_grpc.cpp
            APPEND PROPERTY COMPILE_OPTIONS ${NEXUS_RTTI_COMPILE_OPTION}
        )
    endif()
endif()

target_include_directories(ot-nexus-platform
    PUBLIC
        ${PROJECT_SOURCE_DIR}/include
        ${PROJECT_SOURCE_DIR}/src
        ${PROJECT_SOURCE_DIR}/src/core
        ${PROJECT_SOURCE_DIR}/tests/nexus
        ${PROJECT_SOURCE_DIR}/tests/nexus/platform
        ${PROJECT_SOURCE_DIR}/examples/platforms/utils
)

target_compile_definitions(ot-nexus-platform
    PUBLIC
        OPENTHREAD_FTD=1
        OPENTHREAD_MTD=0
        OPENTHREAD_RADIO=0
        OPENTHREAD_CONFIG_USE_STD_NEW=1
)

target_compile_options(ot-nexus-platform
    PRIVATE
        ${OT_CFLAGS}
)

if(EMSCRIPTEN)
    target_link_options(ot-nexus-platform PRIVATE "--bind")
endif()

target_link_libraries(ot-nexus-platform
    PUBLIC
        openthread-cli-ftd
        openthread-ftd
        openthread-pcapng
        ot-config-ftd
        ot-config
        ${OT_MBEDTLS}
)

# `openthread-ftd` calls `otPlat*` symbols implemented in `ot-nexus-platform`.
# Record the link-only back-edge via `set_property` (compatible with CMake 3.10)
# so CMake repeats the cyclic static libraries for single-pass linkers.
set_property(TARGET openthread-ftd
    APPEND PROPERTY INTERFACE_LINK_LIBRARIES
        "$<LINK_ONLY:ot-nexus-platform>"
)

if(TARGET openthread-native-its-ram)
    # PSA key slots and RAM ITS entries are shared by all nodes in the process.
    target_compile_definitions(openthread-native-its-ram PRIVATE RAM_ITS_MAX_ENTRIES=1024)

    if(TARGET mbedcrypto)
        # `mbedcrypto` calls the `psa_its_*` functions implemented in `openthread-native-its-ram`.
        set_property(TARGET mbedcrypto
            APPEND PROPERTY INTERFACE_LINK_LIBRARIES
                "$<LINK_ONLY:openthread-native-its-ram>"
        )
        target_compile_definitions(mbedcrypto PRIVATE MBEDTLS_PSA_KEY_SLOT_COUNT=2048)
    endif()
endif()

if(OT_NEXUS_GRPC)
    target_include_directories(ot-nexus-platform
        PUBLIC
            ${CMAKE_CURRENT_BINARY_DIR}
    )
    target_compile_definitions(ot-nexus-platform
        PUBLIC
            OPENTHREAD_NEXUS_CONFIG_GRPC_ENABLE=1
    )
    target_link_libraries(ot-nexus-platform
        PUBLIC
            protobuf::libprotobuf
            gRPC::grpc++
    )
endif()

#----------------------------------------------------------------------------------------------------------------------

macro(ot_nexus_test name labels)

    # Macro to add an OpenThread nexus test.
    #
    # The test target will be named `nexus_{name}` and compiled from the source
    # file `test_{name}.cpp`. The `labels` argument assigns categories to the
    # test, allowing us to run specific subsets using `ctest -L {label}`.

    if(OT_NEXUS_BUILD_TESTS)

        add_executable(nexus_${name}
            test_${name}.cpp ${ARGN}
        )

        target_link_libraries(nexus_${name}
        PRIVATE
            ot-nexus-platform
        )

        target_compile_options(nexus_${name}
        PRIVATE
            ${OT_CFLAGS}
        )

        add_test(NAME nexus_${name} COMMAND nexus_${name})

        set_tests_properties(nexus_${name} PROPERTIES LABELS "${labels}")

    endif()

endmacro()


#----------------------------------------------------------------------------------------------------------------------

# Cert tests
ot_nexus_test(1_1_5_1_1 "cert;nexus")
ot_nexus_test(1_1_5_1_2 "cert;nexus")
ot_nexus_test(1_1_5_1_3 "cert;nexus")
ot_nexus_test(1_1_5_1_4 "cert;nexus")
ot_nexus_test(1_1_5_1_5 "cert;nexus")
ot_nexus_test(1_1_5_1_6 "cert;nexus")
ot_nexus_test(1_1_5_1_7 "cert;nexus")
ot_nexus_test(1_1_5_1_8 "cert;nexus")
ot_nexus_test(1_1_5_1_9 "cert;nexus")
ot_nexus_test(1_1_5_1_10 "cert;nexus")
ot_nexus_test(1_1_5_1_11 "cert;nexus")
ot_nexus_test(1_1_5_1_12 "cert;nexus")
ot_nexus_test(1_1_5_1_13 "cert;nexus")
ot_nexus_test(1_1_5_2_1 "cert;nexus")
ot_nexus_test(1_1_5_2_3 "cert;nexus")
ot_nexus_test(1_1_5_2_4 "cert;nexus")
ot_nexus_test(1_1_5_2_5 "cert;nexus")
ot_nexus_test(1_1_5_2_6 "cert;nexus")
ot_nexus_test(1_1_5_2_7 "cert;nexus")
ot_nexus_test(1_1_5_3_1 "cert;nexus")
ot_nexus_test(1_1_5_3_2 "cert;nexus")
ot_nexus_test(1_1_5_3_3 "cert;nexus")
ot_nexus_test(1_1_5_3_4 "cert;nexus")
ot_nexus_test(1_1_5_3_5 "cert;nexus")
ot_nexus_test(1_1_5_3_6 "cert;nexus")
ot_nexus_test(1_1_5_3_7 "cert;nexus")
ot_nexus_test(1_1_5_3_8 "cert;nexus")
ot_nexus_test(1_1_5_3_9 "cert;nexus")
ot_nexus_test(1_1_5_3_10 "cert;nexus")
ot_nexus_test(1_1_5_3_11 "cert;nexus")
ot_nexus_test(1_1_5_5_1 "cert;nexus")
ot_nexus_test(1_1_5_5_2 "cert;nexus")
ot_nexus_test(1_1_5_5_3 "cert;nexus")
ot_nexus_test(1_1_5_5_4_1 "cert;nexus")
ot_nexus_test(1_1_5_5_4_2 "cert;nexus")
ot_nexus_test(1_1_5_5_5 "cert;nexus")
ot_nexus_test(1_1_5_5_7 "cert;nexus")
ot_nexus_test(1_1_5_6_1 "cert;nexus")
ot_nexus_test(1_1_5_6_2 "cert;nexus")
ot_nexus_test(1_1_5_6_3 "cert;nexus")
ot_nexus_test(1_1_5_6_4 "cert;nexus")
ot_nexus_test(1_1_5_6_5 "cert;nexus")
ot_nexus_test(1_1_5_6_6 "cert;nexus")
ot_nexus_test(1_1_5_6_7 "cert;nexus")
ot_nexus_test(1_1_5_6_9 "cert;nexus")
ot_nexus_test(1_1_5_7_1 "cert;nexus")
ot_nexus_test(1_1_5_7_2 "cert;nexus")
ot_nexus_test(1_1_5_7_3 "cert;nexus")
ot_nexus_test(1_1_5_8_2 "cert;nexus")
ot_nexus_test(1_1_5_8_3 "cert;nexus")
ot_nexus_test(1_1_5_8_4 "cert;nexus")
ot_nexus_test(1_1_6_1_1 "cert;nexus")
ot_nexus_test(1_1_6_1_2 "cert;nexus")
ot_nexus_test(1_1_6_1_3 "cert;nexus")
ot_nexus_test(1_1_6_1_4 "cert;nexus")
ot_nexus_test(1_1_6_1_5 "cert;nexus")
ot_nexus_test(1_1_6_1_6 "cert;nexus")
ot_nexus_test(1_1_6_1_7 "cert;nexus")
ot_nexus_test(1_1_6_2_1 "cert;nexus")
ot_nexus_test(1_1_6_2_2 "cert;nexus")
ot_nexus_test(1_1_6_3_1 "cert;nexus")
ot_nexus_test(1_1_6_3_2 "cert;nexus")
ot_nexus_test(1_1_6_4_1 "cert;nexus")
ot_nexus_test(1_1_6_4_2 "cert;nexus")
ot_nexus_test(1_1_6_5_1 "cert;nexus")
ot_nexus_test(1_1_6_5_2 "cert;nexus")
ot_nexus_test(1_1_6_5_3 "cert;nexus")
ot_nexus_test(1_1_6_6_1 "cert;nexus")
ot_nexus_test(1_1_6_6_2 "cert;nexus")
ot_nexus_test(1_1_7_1_1 "cert;nexus")
ot_nexus_test(1_1_7_1_2 "cert;nexus")
ot_nexus_test(1_1_7_1_3 "cert;nexus")
ot_nexus_test(1_1_7_1_4 "cert;nexus")
ot_nexus_test(1_1_7_1_5 "cert;nexus")
ot_nexus_test(1_1_7_1_6 "cert;nexus")
ot_nexus_test(1_1_7_1_7 "cert;nexus")
ot_nexus_test(1_1_7_1_8 "cert;nexus")
ot_nexus_test(1_1_8_1_1 "cert;nexus")
ot_nexus_test(1_1_8_1_2 "cert;nexus")
ot_nexus_test(1_1_8_1_6 "cert;nexus")
ot_nexus_test(1_1_8_2_1 "cert;nexus")
ot_nexus_test(1_1_8_2_2 "cert;nexus")
ot_nexus_test(1_1_8_3_1 "cert;nexus")
ot_nexus_test(1_1_9_2_1 "cert;nexus")
ot_nexus_test(1_1_9_2_2 "cert;nexus")
ot_nexus_test(1_1_9_2_3 "cert;nexus")
ot_nexus_test(1_1_9_2_4 "cert;nexus")
ot_nexus_test(1_1_9_2_5 "cert;nexus")
ot_nexus_test(1_1_9_2_6 "cert;nexus")
ot_nexus_test(1_1_9_2_7 "cert;nexus")
ot_nexus_test(1_1_9_2_8 "cert;nexus")
ot_nexus_test(1_1_9_2_9 "cert;nexus")
ot_nexus_test(1_1_9_2_10 "cert;nexus")
ot_nexus_test(1_1_9_2_11 "cert;nexus")
ot_nexus_test(1_1_9_2_12 "cert;nexus")
ot_nexus_test(1_1_9_2_13 "cert;nexus")
ot_nexus_test(1_1_9_2_14 "cert;nexus")
ot_nexus_test(1_1_9_2_15 "cert;nexus")
ot_nexus_test(1_1_9_2_16 "cert;nexus")
ot_nexus_test(1_1_9_2_17 "cert;nexus")
ot_nexus_test(1_1_9_2_18 "cert;nexus")
ot_nexus_test(1_1_9_2_19 "cert;nexus")
ot_nexus_test(1_2_LP_5_2_1 "cert;nexus")
ot_nexus_test(1_2_LP_5_3_1 "cert;nexus")
ot_nexus_test(1_2_LP_5_3_2 "cert;nexus")
ot_nexus_test(1_2_LP_5_3_3 "cert;nexus")
ot_nexus_test(1_2_LP_5_3_4 "cert;nexus")
ot_nexus_test(1_2_LP_5_3_5 "cert;nexus")
ot_nexus_test(1_2_LP_5_3_6 "cert;nexus")
ot_nexus_test(1_2_LP_5_3_7 "cert;nexus")
ot_nexus_test(1_2_LP_5_3_8 "cert;nexus")
ot_nexus_test(1_2_LP_7_1_1 "cert;nexus")
ot_nexus_test(1_2_LP_7_1_2 "cert;nexus")
ot_nexus_test(1_2_LP_7_2_1 "cert;nexus")
ot_nexus_test(1_2_LP_7_2_2 "cert;nexus")
ot_nexus_test(1_2_MATN_TC_1 "cert;nexus")
ot_nexus_test(1_2_MATN_TC_2 "cert;nexus")
ot_nexus_test(1_2_MATN_TC_3 "cert;nexus")
ot_nexus_test(1_2_MATN_TC_4 "cert;nexus")
ot_nexus_test(1_2_MATN_TC_5 "cert;nexus")
ot_nexus_test(1_2_MATN_TC_7 "cert;nexus")
ot_nexus_test(1_2_MATN_TC_9 "cert;nexus")
ot_nexus_test(1_2_MATN_TC_10 "cert;nexus")
ot_nexus_test(1_2_MATN_TC_12 "cert;nexus")
ot_nexus_test(1_2_MATN_TC_15 "cert;nexus")
ot_nexus_test(1_2_MATN_TC_16 "cert;nexus")
ot_nexus_test(1_2_MATN_TC_19 "cert;nexus")
ot_nexus_test(1_2_MATN_TC_20 "cert;nexus")
ot_nexus_test(1_2_MATN_TC_21 "cert;nexus")
ot_nexus_test(1_2_MATN_TC_22 "cert;nexus")
ot_nexus_test(1_2_MATN_TC_23 "cert;nexus")
ot_nexus_test(1_2_MATN_TC_26 "cert;nexus")
ot_nexus_test(1_2_BBR_TC_1 "cert;nexus")
ot_nexus_test(1_2_BBR_TC_2 "cert;nexus")
ot_nexus_test(1_2_BBR_TC_3 "cert;nexus")
ot_nexus_test(1_3_DBR_TC_1 "cert;nexus")
ot_nexus_test(1_3_DBR_TC_2 "cert;nexus")
ot_nexus_test(1_3_DBR_TC_3 "cert;nexus")
ot_nexus_test(1_3_DBR_TC_6 "cert;nexus")
ot_nexus_test(1_3_DBR_TC_7A "cert;nexus")
ot_nexus_test(1_3_DBR_TC_7B "cert;nexus")
ot_nexus_test(1_3_DBR_TC_7C "cert;nexus")
ot_nexus_test(1_3_DBR_TC_8 "cert;nexus")
ot_nexus_test(1_3_DBR_TC_10 "cert;nexus")
ot_nexus_test(1_3_DPR_TC_1 "cert;nexus")
ot_nexus_test(1_3_DPR_TC_2 "cert;nexus")
ot_nexus_test(1_3_SRP_TC_1 "cert;nexus")
ot_nexus_test(1_3_SRP_TC_2 "cert;nexus")
ot_nexus_test(1_3_SRP_TC_3 "cert;nexus")
ot_nexus_test(1_3_SRP_TC_4 "cert;nexus")
ot_nexus_test(1_3_SRP_TC_5 "cert;nexus")
ot_nexus_test(1_3_SRP_TC_6 "cert;nexus")
ot_nexus_test(1_3_SRP_TC_8 "cert;nexus")
ot_nexus_test(1_3_SRP_TC_11 "cert;nexus")
ot_nexus_test(1_3_SRP_TC_12 "cert;nexus")
ot_nexus_test(1_3_SRP_TC_13 "cert;nexus")
ot_nexus_test(1_3_SRP_TC_15 "cert;nexus")
ot_nexus_test(1_3_SRPC_TC_1 "cert;nexus")
ot_nexus_test(1_3_SRPC_TC_4 "cert;nexus")
ot_nexus_test(1_3_SRPC_TC_5 "cert;nexus")
ot_nexus_test(1_3_SRPC_TC_7 "cert;nexus")
ot_nexus_test(1_3_GEN_TC_1 "cert;nexus")
ot_nexus_test(1_3_GEN_TC_2 "cert;nexus")
ot_nexus_test(1_3_DIAG_TC_1 "cert;nexus")
ot_nexus_test(1_3_DIAG_TC_2 "cert;nexus")
ot_nexus_test(1_4_TREL_TC_1 "cert;nexus")
ot_nexus_test(1_4_TREL_TC_2 "cert;nexus")
ot_nexus_test(1_4_TREL_TC_3 "cert;nexus")
ot_nexus_test(1_4_TREL_TC_4 "cert;nexus")
ot_nexus_test(1_4_TREL_TC_5 "cert;nexus")
ot_nexus_test(1_4_TREL_TC_6 "cert;nexus")
ot_nexus_test(1_4_DNS_TC_1 "cert;nexus")
ot_nexus_test(1_4_DNS_TC_3 "cert;nexus")
ot_nexus_test(1_4_DNS_TC_5 "cert;nexus")
ot_nexus_test(1_4_PIC_TC_1 "cert;nexus")
ot_nexus_test(1_4_PIC_TC_3 "cert;nexus")
ot_nexus_test(1_4_PIC_TC_4 "cert;nexus")
ot_nexus_test(1_4_CS_TC_3 "cert;nexus")

# Misc tests
ot_nexus_test(address_error_filter "core;nexus")
ot_nexus_test(address_resolver_icmp "core;nexus")
ot_nexus_test(announce_begin_zero_count "core;nexus")
ot_nexus_test(announce_no_flap_on_unmergeable_partitions "core;nexus")
ot_nexus_test(anycast "core;nexus")
ot_nexus_test(anycast_locator "core;nexus")
ot_nexus_test(bbr_seq_num "core;nexus")
ot_nexus_test(br_upgrade_router_role "core;nexus")
ot_nexus_test(border_admitter "core;nexus")
ot_nexus_test(border_agent "core;nexus")
ot_nexus_test(border_agent_tracker "core;nexus")
ot_nexus_test(child_reattach_as_ftd "core;nexus")
ot_nexus_test(child_supervision "core;nexus")
ot_nexus_test(coap_block "core;nexus")
ot_nexus_test(coap_observe "core;nexus")
ot_nexus_test(coap_observe_cancel "core;nexus")
ot_nexus_test(coaps "core;nexus")
ot_nexus_test(compact_route_tlv "core;nexus")
ot_nexus_test(csl_enh_ack_without_csl_ie "core;nexus")
ot_nexus_test(csl_tx_window_reschedule "core;nexus")
ot_nexus_test(data_poll_fast_polls "core;nexus")
ot_nexus_test(data_poll_pending_expiry "core;nexus")
ot_nexus_test(dataset_updater "core;nexus")
ot_nexus_test(determinism "core;nexus")
ot_nexus_test(dhcp6_client_prefix_withdrawal "core;nexus")
ot_nexus_test(discover_scan "core;nexus")
ot_nexus_test(dnssd "core;nexus")
ot_nexus_test(dns_client_config_auto_start "core;nexus")
ot_nexus_test(dnssd_name_with_special_chars "core;nexus")
ot_nexus_test(dtls "core;nexus")
ot_nexus_test(dtls_kek_auth "core;nexus")
ot_nexus_test(duplicate_short_addr "core;nexus")
ot_nexus_test(external_node "core;nexus")
ot_nexus_test(fed_inform_previous_parent_on_reattach "core;nexus")
ot_nexus_test(fed_rx_only_link_establishment "core;nexus")
ot_nexus_test(form_join "core;nexus")
ot_nexus_test(history_tracker "core;nexus")
ot_nexus_test(indirect_tx_attempts_reset "core;nexus")
ot_nexus_test(indirect_tx_direct_fairness "core;nexus")
ot_nexus_test(inform_previous_parent_on_reattach "core;nexus")
ot_nexus_test(infra_if_link_model "core;nexus")
ot_nexus_test(ip6_frag_reassembly "core;nexus")
ot_nexus_test(ipv6_forward_ext_headers "core;nexus")
ot_nexus_test(ipv6_fragmentation "core;nexus")
ot_nexus_test(ipv6_recursion "core;nexus")
ot_nexus_test(ipv6_source_selection "core;nexus")
ot_nexus_test(key_rotation_guard_time "core;nexus")
ot_nexus_test(kpi "core;nexus")
ot_nexus_test(leader_reboot_multiple_link_request "core;nexus")
ot_nexus_test(link_metrics_series_router_upgrade "core;nexus")
ot_nexus_test(link_probe_payload "core;nexus")
ot_nexus_test(log_override "core;nexus")
ot_nexus_test(lowpan_fragment_source "core;nexus")
ot_nexus_test(mac_enable_disable "core;nexus")
ot_nexus_test(mac_frame_tx_security "core;nexus")
ot_nexus_test(mac_scan "core;nexus")
ot_nexus_test(mesh_diag "core;nexus")
ot_nexus_test(message_pool "core;nexus")
ot_nexus_test(mle_router_role_allowed "core;nexus")
ot_nexus_test(mle_blocking_downgrade "core;nexus")
ot_nexus_test(mle_data_request_fast_polls "core;nexus")
ot_nexus_test(mle_msg_key_seq_jump "core;nexus")
ot_nexus_test(mle_retrieve_new_netdata "core;nexus")
ot_nexus_test(mle_rloc16_validation "core;nexus")
ot_nexus_test(mle_sync_child_netdata "core;nexus")
ot_nexus_test(mlr_manager "core;nexus")
ot_nexus_test(mpl_max_mtu "core;nexus")
ot_nexus_test(nat64_translator "core;nexus")
ot_nexus_test(neighbor_info_by_rloc16 "core;nexus")
ot_nexus_test(netdata_aloc_reattach "core;nexus")
ot_nexus_test(netdata_publisher "core;nexus")
ot_nexus_test(network_key_change_frame_counters "core;nexus")
ot_nexus_test(node_lifecycle "core;nexus")
ot_nexus_test(node_lookup "core;nexus")
ot_nexus_test(on_mesh_prefix "core;nexus")
ot_nexus_test(packet_impairment "core;nexus")
ot_nexus_test(panid_query "core;nexus")
ot_nexus_test(pbbr_aloc "core;nexus")
ot_nexus_test(pcap "core;nexus")
ot_nexus_test(ping_lla_src "core;nexus")
ot_nexus_test(plat_tcp "core;nexus")
ot_nexus_test(radio_filter "core;nexus")
ot_nexus_test(radio_model "core;nexus")
ot_nexus_test(radio_tx_power "core;nexus")
ot_nexus_test(reed_address_solicit_rejected "core;nexus")
ot_nexus_test(replay "core;nexus")
ot_nexus_test(reset "core;nexus")
ot_nexus_test(retransmission_security "core;nexus")
ot_nexus_test(router_downgrade_on_sec_policy_change "core;nexus")
ot_nexus_test(router_id_dealloc_reattach "core;nexus")
ot_nexus_test(router_multicast_link_request "core;nexus")
ot_nexus_test(router_reattach "core;nexus")
ot_nexus_test(router_reboot_multiple_link_request "core;nexus")
ot_nexus_test(scan_servers "core;nexus")
ot_nexus_test(scheduled_tx "core;nexus")
ot_nexus_test(scheduler "core;nexus")
ot_nexus_test(service "core;nexus")
ot_nexus_test(sntp_client "core;nexus")
ot_nexus_test(spatial_index "core;nexus")
ot_nexus_test(srp_auto_start "core;nexus")
ot_nexus_test(srp_client_change_lease "core;nexus")
ot_nexus_test(srp_client_counters "core;nexus")
ot_nexus_test(srp_client_fast_polls "core;nexus")
ot_nexus_test(srp_client_remove_host "core;nexus")
ot_nexus_test(srp_client_save_server_info "core;nexus")
ot_nexus_test(srp_lease "core;nexus")
ot_nexus_test(srp_many_services_mtu_check "core;nexus")
ot_nexus_test(srp_register_services_diff_lease "core;nexus")
ot_nexus_test(srp_scale "core;nexus")
ot_nexus_test(srp_server_anycast_mode "core;nexus")
ot_nexus_test(srp_server_reboot_port "core;nexus")
ot_nexus_test(srp_ttl "core;nexus")
ot_nexus_test(tcp_benchmark "core;nexus")
ot_nexus_test(tcp_keepalive "core;nexus")
if(UNIX AND NOT EMSCRIPTEN)
    ot_nexus_test(tcp_send_done_reentrancy "core;nexus")
endif()
ot_nexus_test(tcp_service "core;nexus")
ot_nexus_test(thread_direct_key_manager "core;nexus")
ot_nexus_test(tmf_origin "core;nexus")
ot_nexus_test(zero_len_external_route "core;nexus")

# CLI tests
ot_nexus_test(cli_basic "core;cli;nexus")

# Trel
ot_nexus_test(trel "trel;nexus")

# Long-routes
ot_nexus_test(long_routes "long_routes;nexus")

# Grpc
if(OT_NEXUS_GRPC)
    ot_nexus_test(grpc "core;nexus")
    if(TARGET nexus_grpc AND NEXUS_RTTI_COMPILE_OPTION)
        target_compile_options(nexus_grpc PRIVATE $<$<COMPILE_LANGUAGE:CXX>:${NEXUS_RTTI_COMPILE_OPTION}>)
    endif()
endif()

# Large network
ot_nexus_test(full_network_reset "core;large_network;nexus")
ot_nexus_test(large_network "core;large_network;nexus")

# Live Demo Persistent Server
if(EMSCRIPTEN)
    set(NEXUS_WASM_LINK_OPTIONS
        "--bind"
        "-sEXPORT_ES6=1"
        "-sMODULARIZE=1"
        "-sEXPORTED_RUNTIME_METHODS=['ccall','cwrap']"
        "-sSTACK_SIZE=4194304"
        "-sALLOW_MEMORY_GROWTH=1"
    )

    add_executable(nexus_live_demo
        platform/nexus_wasm.cpp
    )
    target_link_options(nexus_live_demo PRIVATE ${NEXUS_WASM_LINK_OPTIONS})
elseif(OT_NEXUS_GRPC)
    add_executable(nexus_live_demo
        platform/nexus_native.cpp
    )
endif()

if(TARGET nexus_live_demo)
    target_link_libraries(nexus_live_demo PRIVATE ot-nexus-platform)
    target_compile_options(nexus_live_demo PRIVATE ${OT_CFLAGS})
    if(NEXUS_RTTI_COMPILE_OPTION)
        target_compile_options(nexus_live_demo PRIVATE $<$<COMPILE_LANGUAGE:CXX>:${NEXUS_RTTI_COMPILE_OPTION}>)
    endif()
    if(EMSCRIPTEN)
        add_test(NAME nexus_wasm_bindings COMMAND node ${CMAKE_CURRENT_SOURCE_DIR}/test_wasm_bindings.mjs ${CMAKE_CURRENT_BINARY_DIR}/nexus_live_demo.js)
    endif()
endif()

ot_nexus_test(joiner_entrust_kek "nexus")
ot_nexus_test(joiner_finalize_reject "nexus")
