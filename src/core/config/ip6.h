/*
 *  Copyright (c) 2019, The OpenThread Authors.
 *  All rights reserved.
 *
 *  Redistribution and use in source and binary forms, with or without
 *  modification, are permitted provided that the following conditions are met:
 *  1. Redistributions of source code must retain the above copyright
 *     notice, this list of conditions and the following disclaimer.
 *  2. Redistributions in binary form must reproduce the above copyright
 *     notice, this list of conditions and the following disclaimer in the
 *     documentation and/or other materials provided with the distribution.
 *  3. Neither the name of the copyright holder nor the
 *     names of its contributors may be used to endorse or promote products
 *     derived from this software without specific prior written permission.
 *
 *  THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 *  AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 *  IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 *  ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
 *  LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 *  CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 *  SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 *  INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 *  CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 *  ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 *  POSSIBILITY OF SUCH DAMAGE.
 */

/**
 * @file
 *   This file includes compile-time configurations for the IP6 service.
 */

#ifndef OT_CORE_CONFIG_IP6_H_
#define OT_CORE_CONFIG_IP6_H_

/**
 * @addtogroup config-ip6
 *
 * @brief
 *   This module includes configuration variables for the IP6 service.
 *
 * @{
 */

#include "config/border_routing.h"
#include "config/misc.h"

/**
 * @def OPENTHREAD_CONFIG_IP6_INIT_EXT_ADDR_POOL_ENABLE
 *
 * Define as 1 to enable feature to require Thread Network interface initialization which allows configuring
 * the external unicast/multicast address pool used by the OpenThread stack.
 *
 * This feature allows the OpenThread stack to be compiled as a library without specifying the address pool sizes.
 * It delegates the configuration of the pools to the next layer, making it run-time configurable after OpenThread
 * instance initialization. This allows the OpenThread stack to be integrated into various projects without requiring a
 * new OpenThread stack configuration to be built.
 *
 * When this feature is enabled, the configs `OPENTHREAD_CONFIG_IP6_MAX_EXT_UCAST_ADDRS` and
 * `OPENTHREAD_CONFIG_IP6_MAX_EXT_MCAST_ADDRS` are no longer applicable or used.
 */
#ifndef OPENTHREAD_CONFIG_IP6_INIT_EXT_ADDR_POOL_ENABLE
#define OPENTHREAD_CONFIG_IP6_INIT_EXT_ADDR_POOL_ENABLE 0
#endif

/**
 * @def OPENTHREAD_CONFIG_IP6_MAX_EXT_UCAST_ADDRS
 *
 * The maximum number of supported IPv6 addresses allows to be externally added.
 *
 * If `OPENTHREAD_CONFIG_IP6_INIT_EXT_ADDR_POOL_ENABLE` is enabled, this config is not used.
 */
#ifndef OPENTHREAD_CONFIG_IP6_MAX_EXT_UCAST_ADDRS
#define OPENTHREAD_CONFIG_IP6_MAX_EXT_UCAST_ADDRS 4
#endif

/**
 * @def OPENTHREAD_CONFIG_IP6_MAX_EXT_MCAST_ADDRS
 *
 * The maximum number of supported IPv6 multicast addresses allows to be externally added.
 *
 * If `OPENTHREAD_CONFIG_IP6_INIT_EXT_ADDR_POOL_ENABLE` is enabled, this config is not used.
 */
#ifndef OPENTHREAD_CONFIG_IP6_MAX_EXT_MCAST_ADDRS
#if OPENTHREAD_CONFIG_REFERENCE_DEVICE_ENABLE
#define OPENTHREAD_CONFIG_IP6_MAX_EXT_MCAST_ADDRS 8
#else
#define OPENTHREAD_CONFIG_IP6_MAX_EXT_MCAST_ADDRS 2
#endif
#endif

/**
 * @def OPENTHREAD_CONFIG_IP6_HOP_LIMIT_DEFAULT
 *
 * This setting configures the default hop limit of IPv6.
 */
#ifndef OPENTHREAD_CONFIG_IP6_HOP_LIMIT_DEFAULT
#define OPENTHREAD_CONFIG_IP6_HOP_LIMIT_DEFAULT 64
#endif

/**
 * @def OPENTHREAD_CONFIG_IP6_MAX_DATAGRAM_LENGTH
 *
 * This setting configures the max datagram length of IPv6.
 */
#ifndef OPENTHREAD_CONFIG_IP6_MAX_DATAGRAM_LENGTH
#define OPENTHREAD_CONFIG_IP6_MAX_DATAGRAM_LENGTH 1280
#endif

/**
 * @def OPENTHREAD_CONFIG_ENABLE_IP6_FRAGMENTATION
 *
 * Define as 1 to enable IPv6 Fragmentation support.
 */
#ifndef OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE
#define OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE 0
#endif

/**
 * @def OPENTHREAD_CONFIG_IP6_MAX_ASSEMBLED_DATAGRAM
 *
 * This setting configures the max datagram length of a unfragmented IPv6 packet.
 */
#ifndef OPENTHREAD_CONFIG_IP6_MAX_ASSEMBLED_DATAGRAM
#define OPENTHREAD_CONFIG_IP6_MAX_ASSEMBLED_DATAGRAM 2000
#endif

/**
 * @def OPENTHREAD_CONFIG_IP6_REASSEMBLY_TIMEOUT
 *
 * This setting configures the reassembly timeout for IPv6 in seconds.
 *
 * RFC 2460 \> 60 seconds
 */
#ifndef OPENTHREAD_CONFIG_IP6_REASSEMBLY_TIMEOUT
#define OPENTHREAD_CONFIG_IP6_REASSEMBLY_TIMEOUT 60
#endif

/**
 * @def OPENTHREAD_CONFIG_IP6_SLAAC_ENABLE
 *
 * Define as 1 to enable support for adding of auto-configured SLAAC addresses by OpenThread.
 */
#ifndef OPENTHREAD_CONFIG_IP6_SLAAC_ENABLE
#define OPENTHREAD_CONFIG_IP6_SLAAC_ENABLE 0
#endif

/**
 * @def OPENTHREAD_CONFIG_IP6_SLAAC_NUM_ADDRESSES
 *
 * The number of auto-configured SLAAC addresses. Applicable only if OPENTHREAD_CONFIG_IP6_SLAAC_ENABLE is enabled.
 */
#ifndef OPENTHREAD_CONFIG_IP6_SLAAC_NUM_ADDRESSES
#define OPENTHREAD_CONFIG_IP6_SLAAC_NUM_ADDRESSES 4
#endif

/**
 * @def OPENTHREAD_CONFIG_IP6_SLAAC_DEPRECATION_INTERVAL
 *
 * Specifies the deprecating time of SLAAC addresses in seconds.
 *
 * Applicable only if OPENTHREAD_CONFIG_IP6_SLAAC_ENABLE is enabled.
 *
 * Deprecating interval is used once an on-mesh prefix is removed from Network Data before removing the SLAAC address.
 */
#ifndef OPENTHREAD_CONFIG_IP6_SLAAC_DEPRECATION_INTERVAL
#define OPENTHREAD_CONFIG_IP6_SLAAC_DEPRECATION_INTERVAL 300
#endif

/**
 * @def OPENTHREAD_CONFIG_MPL_SEED_SET_ENTRIES
 *
 * The number of MPL Seed Set entries for duplicate detection.
 */
#ifndef OPENTHREAD_CONFIG_MPL_SEED_SET_ENTRIES
#define OPENTHREAD_CONFIG_MPL_SEED_SET_ENTRIES 35
#endif

/**
 * @def OPENTHREAD_CONFIG_MPL_SEED_SET_ENTRY_LIFETIME
 *
 * The MPL Seed Set entry lifetime in seconds.
 */
#ifndef OPENTHREAD_CONFIG_MPL_SEED_SET_ENTRY_LIFETIME
#define OPENTHREAD_CONFIG_MPL_SEED_SET_ENTRY_LIFETIME 5
#endif

/**
 * @def OPENTHREAD_CONFIG_MPL_DYNAMIC_INTERVAL_ENABLE
 *
 * Define as 1 to enable dynamic MPL interval feature.
 *
 * If this feature is enabled, the MPL forward interval will be adjusted dynamically according to
 * the network scale, which helps to reduce multicast latency.
 */
#ifndef OPENTHREAD_CONFIG_MPL_DYNAMIC_INTERVAL_ENABLE
#define OPENTHREAD_CONFIG_MPL_DYNAMIC_INTERVAL_ENABLE 0
#endif

/**
 * @def OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
 *
 * Define as 1 to enable TCP support via platform `otPlatTcp*` APIs and `Ip6::PlatTcp`.
 */
#ifndef OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
#define OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE 0
#endif

/**
 * @def OPENTHREAD_CONFIG_TCP_ENABLE
 *
 * Define as 1 to enable TCP.
 */
#ifndef OPENTHREAD_CONFIG_TCP_ENABLE
#define OPENTHREAD_CONFIG_TCP_ENABLE 1
#endif

/**
 * @def OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE
 *
 * Define as 1 to enable the native C++ TCP stack.
 */
#ifndef OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE
#define OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE 0
#endif

/**
 * @def OPENTHREAD_CONFIG_TCP_MAX_CONNECTIONS
 *
 * The maximum number of concurrent `Ip6::TcpService` connections.
 *
 * Defaults to 2 on MTD, 8 when `OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE` is enabled, and 4 on FTD otherwise.
 */
#ifndef OPENTHREAD_CONFIG_TCP_MAX_CONNECTIONS
#if OPENTHREAD_MTD
#define OPENTHREAD_CONFIG_TCP_MAX_CONNECTIONS 2
#elif OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
#define OPENTHREAD_CONFIG_TCP_MAX_CONNECTIONS 8
#else
#define OPENTHREAD_CONFIG_TCP_MAX_CONNECTIONS 4
#endif
#endif

/**
 * @def OPENTHREAD_CONFIG_TCP_MAX_SERVERS
 *
 * The maximum number of concurrent `Ip6::TcpService` servers (listeners).
 *
 * Defaults to 0 on MTD, 4 when `OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE` is enabled, and 2 on FTD otherwise.
 * Set to `0` to compile out TCP server (listener) support on client-only devices.
 */
#ifndef OPENTHREAD_CONFIG_TCP_MAX_SERVERS
#if OPENTHREAD_MTD
#define OPENTHREAD_CONFIG_TCP_MAX_SERVERS 0
#elif OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
#define OPENTHREAD_CONFIG_TCP_MAX_SERVERS 4
#else
#define OPENTHREAD_CONFIG_TCP_MAX_SERVERS 2
#endif
#endif

/**
 * @def OPENTHREAD_CONFIG_TCP_RESERVED_INTERNAL_CONNECTIONS
 *
 * The number of `Ip6::TcpService` connection slots reserved for internal OpenThread protocols.
 *
 * Defaults to 1 on MTD and 2 on FTD, clamped to `OPENTHREAD_CONFIG_TCP_MAX_CONNECTIONS`.
 * MUST be less than or equal to `OPENTHREAD_CONFIG_TCP_MAX_CONNECTIONS`.
 */
#ifndef OPENTHREAD_CONFIG_TCP_RESERVED_INTERNAL_CONNECTIONS
#if OPENTHREAD_MTD
#if OPENTHREAD_CONFIG_TCP_MAX_CONNECTIONS >= 1
#define OPENTHREAD_CONFIG_TCP_RESERVED_INTERNAL_CONNECTIONS 1
#else
#define OPENTHREAD_CONFIG_TCP_RESERVED_INTERNAL_CONNECTIONS OPENTHREAD_CONFIG_TCP_MAX_CONNECTIONS
#endif
#elif OPENTHREAD_CONFIG_TCP_MAX_CONNECTIONS >= 2
#define OPENTHREAD_CONFIG_TCP_RESERVED_INTERNAL_CONNECTIONS 2
#else
#define OPENTHREAD_CONFIG_TCP_RESERVED_INTERNAL_CONNECTIONS OPENTHREAD_CONFIG_TCP_MAX_CONNECTIONS
#endif
#endif

/**
 * @def OPENTHREAD_CONFIG_TCP_DEFAULT_MAX_RX_WINDOW
 *
 * The default maximum receive window in bytes for `Ip6::TcpService` connections.
 */
#ifndef OPENTHREAD_CONFIG_TCP_DEFAULT_MAX_RX_WINDOW
#define OPENTHREAD_CONFIG_TCP_DEFAULT_MAX_RX_WINDOW 2560
#endif

/**
 * @def OPENTHREAD_CONFIG_TCP_DEFAULT_MAX_TX_QUEUE
 *
 * The default maximum transmit queue cap in bytes for `Ip6::TcpService` connections.
 */
#ifndef OPENTHREAD_CONFIG_TCP_DEFAULT_MAX_TX_QUEUE
#define OPENTHREAD_CONFIG_TCP_DEFAULT_MAX_TX_QUEUE 2560
#endif

/**
 * @def OPENTHREAD_CONFIG_TCP_MAX_BUFFER_PERCENT
 *
 * Maximum percentage (0-100) of non-heap `MessagePool` buffers that TCP buffers may occupy globally across all
 * connections on an OpenThread instance.
 */
#ifndef OPENTHREAD_CONFIG_TCP_MAX_BUFFER_PERCENT
#define OPENTHREAD_CONFIG_TCP_MAX_BUFFER_PERCENT 35
#endif

/**
 * @def OPENTHREAD_CONFIG_TCP_MIN_RESERVED_BUFFERS
 *
 * Minimum number of free `MessagePool` buffers reserved for non-TCP control and stack traffic (such as MLE and TMF)
 * on non-heap builds.
 */
#ifndef OPENTHREAD_CONFIG_TCP_MIN_RESERVED_BUFFERS
#define OPENTHREAD_CONFIG_TCP_MIN_RESERVED_BUFFERS 20
#endif

/**
 * @def OPENTHREAD_CONFIG_TLS_ENABLE
 *
 * Define as 1 to enable support for TLS over TCP.
 */
#ifndef OPENTHREAD_CONFIG_TLS_ENABLE
#define OPENTHREAD_CONFIG_TLS_ENABLE (OPENTHREAD_CONFIG_TCP_ENABLE || OPENTHREAD_CONFIG_BLE_TCAT_ENABLE)
#endif

/**
 * @def OPENTHREAD_CONFIG_IP6_ALLOW_LOOP_BACK_HOST_DATAGRAMS
 *
 * Define as 1 to allow IPv6 datagrams from Host to be looped back to Host.
 */
#ifndef OPENTHREAD_CONFIG_IP6_ALLOW_LOOP_BACK_HOST_DATAGRAMS
#define OPENTHREAD_CONFIG_IP6_ALLOW_LOOP_BACK_HOST_DATAGRAMS 1
#endif

/**
 * @def OPENTHREAD_CONFIG_IP6_BR_COUNTERS_ENABLE
 *
 * Define as 1 to enable IPv6 Border Routing counters.
 */
#ifndef OPENTHREAD_CONFIG_IP6_BR_COUNTERS_ENABLE
#define OPENTHREAD_CONFIG_IP6_BR_COUNTERS_ENABLE OPENTHREAD_CONFIG_BORDER_ROUTING_ENABLE
#endif

/**
 * @def OPENTHREAD_CONFIG_IP6_RESTRICT_FORWARDING_LARGER_SCOPE_MCAST_WITH_LOCAL_SRC
 *
 * Define as 1 to restrict multicast forwarding to larger scope from local sources.
 */
#ifndef OPENTHREAD_CONFIG_IP6_RESTRICT_FORWARDING_LARGER_SCOPE_MCAST_WITH_LOCAL_SRC
#define OPENTHREAD_CONFIG_IP6_RESTRICT_FORWARDING_LARGER_SCOPE_MCAST_WITH_LOCAL_SRC 0
#endif

/**
 * @def OPENTHREAD_CONFIG_IP6_TESTING_API_ENABLE
 *
 * Define as 1 to enable testing related APIs to be provided by `Ip6::Ip6`.
 *
 * This is intended for testing only. Production devices SHOULD set this to zero.
 */
#ifndef OPENTHREAD_CONFIG_IP6_TESTING_API_ENABLE
#define OPENTHREAD_CONFIG_IP6_TESTING_API_ENABLE 0
#endif

/**
 * @}
 */

#endif // OT_CORE_CONFIG_IP6_H_
