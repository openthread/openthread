/*
 *  Copyright (c) 2026, The OpenThread Authors.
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
 *   This file implements the Thread Direct APIs.
 */

#include "openthread-core-config.h"

#if OT_CONFIG_THREAD_DIRECT_ENABLE

#include <openthread/thread_direct.h>

#include "common/as_core_type.hpp"
#include "instance/instance.hpp"

using namespace ot;

otThreadDirectKey *otThreadDirectRegisterKey(otInstance                      *aInstance,
                                             const otThreadDirectKeyMaterial *aKeyMaterial,
                                             const otThreadDirectKeyId       *aKeyId)
{
    return AsCoreType(aInstance).Get<ThreadDirect::KeyManager>().RegisterKey(AsCoreType(aKeyMaterial),
                                                                             AsCoreType(aKeyId));
}

otThreadDirectKey *otThreadDirectFindKey(otInstance                      *aInstance,
                                         const otThreadDirectKeyMaterial *aKeyMaterial,
                                         const otThreadDirectKeyId       *aKeyId)
{
    return AsCoreType(aInstance).Get<ThreadDirect::KeyManager>().FindKey(AsCoreType(aKeyMaterial), AsCoreType(aKeyId));
}

void otThreadDirectUnregisterKey(otInstance *aInstance, otThreadDirectKey *aKey)
{
    AsCoreType(aInstance).Get<ThreadDirect::KeyManager>().UnregisterKey(AsCoreType(aKey));
}

void otThreadDirectUnregisterAllKeys(otInstance *aInstance)
{
    AsCoreType(aInstance).Get<ThreadDirect::KeyManager>().UnregisterAllKeys();
}

void otThreadDirectInitKeyIterator(otInstance *aInstance, otThreadDirectKeyIterator *aIterator)
{
    AsCoreType(aIterator).Init(AsCoreType(aInstance));
}

otThreadDirectKey *otThreadDirectGetNextKey(otThreadDirectKeyIterator *aIterator)
{
    return AsCoreType(aIterator).GetNext();
}

const otThreadDirectKeyMaterial *otThreadDirectKeyGetMaterial(otThreadDirectKey *aKey)
{
    return &AsCoreType(aKey).GetKeyMaterial();
}

const otThreadDirectKeyId *otThreadDirectKeyGetId(otThreadDirectKey *aKey) { return &AsCoreType(aKey).GetId(); }

uint32_t otThreadDirectKeyGetFrameCounter(otThreadDirectKey *aKey) { return AsCoreType(aKey).GetFrameCounter(); }

void otThreadDirectKeyInitPeerIterator(otThreadDirectKey *aKey, otThreadDirectKeyPeerIterator *aIterator)
{
    AsCoreType(aIterator).Init(AsCoreType(aKey).GetPeers());
}

otError otThreadDirectKeyGetNextPeerInfo(otThreadDirectKeyPeerIterator *aIterator, otThreadDirectKeyPeerInfo *aPeerInfo)
{
    AssertPointerIsNotNull(aPeerInfo);

    return AsCoreType(aIterator).GetNextPeerInfo(*aPeerInfo);
}

#endif // OT_CONFIG_THREAD_DIRECT_ENABLE
