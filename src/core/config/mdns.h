/*
 *  Copyright (c) 2024, The OpenThread Authors.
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
 *   This file includes compile-time configurations for the Multicast DNS (mDNS).
 */

#ifndef OT_CORE_CONFIG_MDNS_H_
#define OT_CORE_CONFIG_MDNS_H_

/**
 * @addtogroup config-mdns
 *
 * @brief
 *   This module includes configuration variables for the Multicast DNS (mDNS).
 *
 * @{
 */

/**
 * @def OPENTHREAD_CONFIG_MULTICAST_DNS_ENABLE
 *
 * Define to 1 to enable Multicast DNS (mDNS) support.
 */
#ifndef OPENTHREAD_CONFIG_MULTICAST_DNS_ENABLE
#define OPENTHREAD_CONFIG_MULTICAST_DNS_ENABLE 0
#endif

/**
 * @def OPENTHREAD_CONFIG_MULTICAST_DNS_PUBLIC_API_ENABLE
 *
 * Define to 1 to allow public OpenThread APIs to be defined for Multicast DNS (mDNS) module.
 *
 * The OpenThread mDNS module is mainly intended for use by other OT core modules, so the public APIs are by default
 * not provided.
 */
#ifndef OPENTHREAD_CONFIG_MULTICAST_DNS_PUBLIC_API_ENABLE
#define OPENTHREAD_CONFIG_MULTICAST_DNS_PUBLIC_API_ENABLE 0
#endif

/**
 * @def OPENTHREAD_CONFIG_MULTICAST_DNS_ENTRY_ITERATION_API_ENABLE
 *
 * Define to 1 for mDNS module to provide mechanisms and public APIs to iterate over registered host, service, and
 * key entries, as well as browsers and resolvers.
 */
#ifndef OPENTHREAD_CONFIG_MULTICAST_DNS_ENTRY_ITERATION_API_ENABLE
#define OPENTHREAD_CONFIG_MULTICAST_DNS_ENTRY_ITERATION_API_ENABLE OPENTHREAD_CONFIG_MULTICAST_DNS_PUBLIC_API_ENABLE
#endif

/**
 * @def OPENTHREAD_CONFIG_MULTICAST_DNS_AUTO_ENABLE_ON_INFRA_IF
 *
 * Define to 1 for mDNS module to be automatically enabled/disabled on the same infra-if used for border routing
 * based on infra-if state.
 */
#ifndef OPENTHREAD_CONFIG_MULTICAST_DNS_AUTO_ENABLE_ON_INFRA_IF
#define OPENTHREAD_CONFIG_MULTICAST_DNS_AUTO_ENABLE_ON_INFRA_IF OPENTHREAD_CONFIG_BORDER_ROUTING_ENABLE
#endif

/**
 * @def OPENTHREAD_CONFIG_MULTICAST_DNS_DEFAULT_QUESTION_UNICAST_ALLOWED
 *
 * Specified the default value for `otMdnsIsQuestionUnicastAllowed()` which indicates whether mDNS core is allowed to
 * send "QU" questions (questions requesting unicast response). When allowed, the first probe will be sent as "QU"
 * question. The `otMdnsSetQuestionUnicastAllowed()` can be used to change the default value at run-time.
 */
#ifndef OPENTHREAD_CONFIG_MULTICAST_DNS_DEFAULT_QUESTION_UNICAST_ALLOWED
#define OPENTHREAD_CONFIG_MULTICAST_DNS_DEFAULT_QUESTION_UNICAST_ALLOWED 1
#endif

/**
 * @def OPENTHREAD_CONFIG_MULTICAST_DNS_PERSIST_STATE_ON_POST_PROBE_CONFLICT
 *
 * Specifies the behavior of the mDNS module when a late conflict is detected. A late conflict occurs after a name has
 * been successfully probed and claimed (post-probe). When enabled, the mDNS module will continue advertising/answering
 * for the claimed name. The device essentially prioritizes the stability of the established advertisement. When
 * disabled the mDNS module will transition the entry to the "conflict" state and stop answering/advertising for the
 * name. Regardless of this configuration, the conflict callback is still invoked, informing other modules (such as the
 * module that requested the registration) so they can decide on a higher-level resolution action. The local host is the
 * exception when `OPENTHREAD_CONFIG_MULTICAST_DNS_LOCAL_HOST_AUTO_RENAME_ENABLE` is enabled.
 *
 * This configuration is enabled by default, especially in Thread use cases like the SRP Advertising Proxy. This is
 * because post-probe conflicts are often transient or benign in these environments. Since the device (acting as
 * the SRP Server) has already accepted an SRP registration from a remote Thread Node (SRP client), it is desirable for
 * the mDNS advertisement to mirror the SRP registered service and maintain its discoverability.
 */
#ifndef OPENTHREAD_CONFIG_MULTICAST_DNS_PERSIST_STATE_ON_POST_PROBE_CONFLICT
#define OPENTHREAD_CONFIG_MULTICAST_DNS_PERSIST_STATE_ON_POST_PROBE_CONFLICT 1
#endif

/**
 * @def OPENTHREAD_CONFIG_MULTICAST_DNS_LOCAL_HOST_AUTO_RENAME_ENABLE
 *
 * Define as 1 for the mDNS module to resolve conflicts on the local host name itself (RFC 6762 sections 8 and 9).
 *
 * When another host defends the local host name against a probe, the mDNS module renames the local host by appending
 * "-2" to the first label of the name, or by incrementing a number appended that way, and probes for the new name.
 * Services on the local host, registered without a host name or with the local host name, move to the new name. A
 * conflict detected after the name is claimed puts the local host back into probing, and simultaneous probes for the
 * name are tiebroken. The conflict callback is not invoked for the local host.
 *
 * From the rename until the new name is claimed, the SRV records of these services are withdrawn. The services cannot
 * be resolved during this time, typically under a second but longer if new names conflict as well. This is a trade-off
 * to avoid directing clients to the other host, which owns the old name.
 *
 * Only the local host is renamed. Hosts and services registered through `otMdnsRegisterHost()` and
 * `otMdnsRegisterService()`, such as those of the SRP Advertising Proxy, keep their names, and conflicts on them are
 * reported as before.
 */
#ifndef OPENTHREAD_CONFIG_MULTICAST_DNS_LOCAL_HOST_AUTO_RENAME_ENABLE
#define OPENTHREAD_CONFIG_MULTICAST_DNS_LOCAL_HOST_AUTO_RENAME_ENABLE 1
#endif

/**
 * @def OPENTHREAD_CONFIG_MULTICAST_DNS_VERBOSE_LOGGING_ENABLE
 *
 * Define as 1 to enable the multicast DNS (mDNS) verbose logging feature at build-time.
 *
 * When this feature is enabled, verbose logging can be dynamically turned on or off at run-time using
 * `otMdnsSetVerboseLoggingEnabled()`.
 *
 * When disabled, the verbose logging code is not included in the build, which reduces code size.
 */
#ifndef OPENTHREAD_CONFIG_MULTICAST_DNS_VERBOSE_LOGGING_ENABLE
#define OPENTHREAD_CONFIG_MULTICAST_DNS_VERBOSE_LOGGING_ENABLE 0
#endif

/**
 * @def OPENTHREAD_CONFIG_MULTICAST_DEFAULT_DNS_VERBOSE_LOGGING_STATE
 *
 * Defines the default run-time state of mDNS verbose logging (turned on/off) on startup.
 *
 * This applies only when `OPENTHREAD_CONFIG_MULTICAST_DNS_VERBOSE_LOGGING_ENABLE` is enabled. Set to 1 to turn on
 * verbose logging by default on startup, or 0 to turn it off.
 */
#ifndef OPENTHREAD_CONFIG_MULTICAST_DEFAULT_DNS_VERBOSE_LOGGING_STATE
#define OPENTHREAD_CONFIG_MULTICAST_DEFAULT_DNS_VERBOSE_LOGGING_STATE 0
#endif

/**
 * @def OPENTHREAD_CONFIG_MULTICAST_DNS_MOCK_PLAT_APIS_ENABLE
 *
 * Define to 1 to add mock (empty) implementation of mDNS platform APIs.
 *
 * This is intended for generating code size report only and should not be used otherwise.
 */
#ifndef OPENTHREAD_CONFIG_MULTICAST_DNS_MOCK_PLAT_APIS_ENABLE
#define OPENTHREAD_CONFIG_MULTICAST_DNS_MOCK_PLAT_APIS_ENABLE 0
#endif

/**
 * @}
 */

#endif // OT_CORE_CONFIG_MDNS_H_
