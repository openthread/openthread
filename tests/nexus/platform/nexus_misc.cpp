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

#include <stdlib.h>

#include <openthread/platform/entropy.h>
#include <openthread/platform/misc.h>

#if OPENTHREAD_CONFIG_CRYPTO_LIB == OPENTHREAD_CONFIG_CRYPTO_LIB_PSA
#include <psa/crypto.h>
#endif

#include "nexus_core.hpp"
#include "nexus_node.hpp"

namespace ot {
namespace Nexus {

extern "C" {

//---------------------------------------------------------------------------------------------------------------------
// otTasklets

void otTaskletsSignalPending(otInstance *aInstance)
{
    Node &node = AsNode(aInstance);

    VerifyOrExit(node.IsPowered());

    node.mPendingTasklet = true;
    Core::Get().MarkPendingAction(node);

exit:
    return;
}

//---------------------------------------------------------------------------------------------------------------------
// Heap allocation APIs

void *otPlatCAlloc(size_t aNum, size_t aSize)
{
    void *ptr = calloc(aNum, aSize);
    return ptr;
}

void otPlatFree(void *aPtr) { free(aPtr); }

//---------------------------------------------------------------------------------------------------------------------
// Reset

void otPlatReset(otInstance *aInstance)
{
    Node &node = AsNode(aInstance);

    VerifyOrExit(node.IsPowered());

    // The caller is still running on the node's `Instance`, so the reboot is deferred to the next pending action.
    node.mPendingReset = true;
    Core::Get().MarkPendingAction(node);

exit:
    return;
}

//---------------------------------------------------------------------------------------------------------------------
// Entropy

otError otPlatEntropyGet(uint8_t *aOutput, uint16_t aOutputLength)
{
    Error error = kErrorNone;

    VerifyOrExit(aOutput != nullptr, error = kErrorInvalidArgs);

#ifndef FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION
    Core::Get().GetPrng().Fill(aOutput, aOutputLength);
#else
    for (uint16_t length = 0; length < aOutputLength; length++)
    {
        aOutput[length] = static_cast<uint8_t>(rand());
    }
#endif

exit:
    return error;
}

#if (OPENTHREAD_CONFIG_CRYPTO_LIB == OPENTHREAD_CONFIG_CRYPTO_LIB_PSA) && defined(MBEDTLS_PSA_CRYPTO_EXTERNAL_RNG)
psa_status_t mbedtls_psa_external_get_random(mbedtls_psa_external_random_context_t *aContext,
                                             uint8_t                               *aOutput,
                                             size_t                                 aOutputSize,
                                             size_t                                *aOutputLength)
{
    psa_status_t status = PSA_SUCCESS;

    OT_UNUSED_VARIABLE(aContext);

    for (size_t offset = 0; offset < aOutputSize;)
    {
        uint16_t chunk = static_cast<uint16_t>(Min<size_t>(aOutputSize - offset, NumericLimits<uint16_t>::kMax));

        VerifyOrExit(otPlatEntropyGet(aOutput + offset, chunk) == kErrorNone, status = PSA_ERROR_INSUFFICIENT_ENTROPY);
        offset += chunk;
    }

    *aOutputLength = aOutputSize;

exit:
    return status;
}
#endif

//---------------------------------------------------------------------------------------------------------------------
// Misc

otError           otPlatDiagProcess(otInstance *, uint8_t, char *[]) { return kErrorNotImplemented; }
void              otPlatDiagModeSet(bool) {}
bool              otPlatDiagModeGet() { return false; }
void              otPlatDiagChannelSet(uint8_t) {}
void              otPlatDiagTxPowerSet(int8_t) {}
void              otPlatDiagRadioReceived(otInstance *, otRadioFrame *, otError) {}
void              otPlatDiagAlarmCallback(otInstance *) {}
void              otPlatUartSendDone(void) {}
void              otPlatUartReceived(const uint8_t *, uint16_t) {}
otError           otPlatResetToBootloader(otInstance *) { return kErrorNotImplemented; }
otPlatResetReason otPlatGetResetReason(otInstance *) { return OT_PLAT_RESET_REASON_POWER_ON; }
void              otPlatWakeHost(void) {}

} // extern "C"

} // namespace Nexus
} // namespace ot
