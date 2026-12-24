/*
 *  Copyright (c) 2016, The OpenThread Authors.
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

#ifndef OT_UNIT_TEST_PLATFORM_H_
#define OT_UNIT_TEST_PLATFORM_H_

#include <string.h>

#include <openthread/config.h>
#include <openthread/platform/alarm-milli.h>
#include <openthread/platform/diag.h>
#include <openthread/platform/dns.h>
#include <openthread/platform/dnssd.h>
#include <openthread/platform/dso_transport.h>
#include <openthread/platform/entropy.h>
#include <openthread/platform/logging.h>
#include <openthread/platform/mdns_socket.h>
#include <openthread/platform/misc.h>
#include <openthread/platform/multipan.h>
#include <openthread/platform/radio.h>
#include <openthread/platform/tcp.h>
#include <openthread/platform/trel.h>

#include "common/code_utils.hpp"
#include "instance/instance.hpp"

#include "test_util.h"

#define OT_TEST_USE_MOCK_KEY_STORAGE                     \
    (OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE && \
     (OPENTHREAD_CONFIG_CRYPTO_LIB != OPENTHREAD_CONFIG_CRYPTO_LIB_PSA))

#if OT_TEST_USE_MOCK_KEY_STORAGE
#include <map>
#include <vector>
#include <openthread/platform/crypto.h>

extern std::map<otCryptoKeyRef, std::vector<uint8_t>> gTestCryptoKeys;
extern unsigned int                                   gTestCryptoImports;
extern unsigned int                                   gTestCryptoDestroys;
extern otCryptoKeyRef                                 gTestCryptoFailExport;
extern void (*gTestCryptoChangeCallback)(void);
#endif

ot::Instance *testInitInstance(void);
ot::Instance *testResetInstance(ot::Instance *aInstance);
#if OPENTHREAD_CONFIG_MULTIPLE_INSTANCE_ENABLE && OPENTHREAD_CONFIG_MULTIPLE_STATIC_INSTANCE_ENABLE
ot::Instance *testInitAdditionalInstance(uint8_t id);
#endif
void testFreeInstance(otInstance *aInstance);

#if OPENTHREAD_CONFIG_BLE_TCAT_ENABLE && (OPENTHREAD_FTD || OPENTHREAD_MTD)
#include <openthread/tcat.h>
#ifdef __cplusplus
extern "C" {
#endif
extern uint8_t  sPlatBleLastAdvSetData[OT_TCAT_ADVERTISEMENT_MAX_LEN];
extern uint16_t sPlatBleLastAdvSetDataLen;
extern bool     sPlatBleAdvertising;
#ifdef __cplusplus
}
#endif
#endif // OPENTHREAD_CONFIG_BLE_TCAT_ENABLE && (OPENTHREAD_FTD || OPENTHREAD_MTD)

#endif // OT_UNIT_TEST_PLATFORM_H_
