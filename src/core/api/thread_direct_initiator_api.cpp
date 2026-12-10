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
 *   This file implements the Thread Direct Wake Initiator APIs.
 */

#include "openthread-core-config.h"

#if OPENTHREAD_CONFIG_TD_WAKE_INITIATOR_ENABLE

#include <openthread/thread_direct_initiator.h>

#include "common/as_core_type.hpp"
#include "instance/instance.hpp"

using namespace ot;

otThreadDirectInitiator *otThreadDirectInitiatorStart(otInstance                          *aInstance,
                                                      const otThreadDirectInitiatorConfig *aConfig)
{
    return AsCoreType(aInstance).Get<ThreadDirect::InitiatorManager>().Start(AsCoreType(aConfig));
}

void otThreadDirectInitiatorStop(otThreadDirectInitiator *aInitiator) { AsCoreType(aInitiator).Stop(); }

otInstance *otThreadDirectInitiatorGetInstance(otThreadDirectInitiator *aInitiator)
{
    return &AsCoreType(aInitiator).GetInstance();
}

otError otThreadDirectInitiatorGetRequestInfo(const otThreadDirectInitiator      *aInitiator,
                                              otThreadDirectInitiatorRequestInfo *aRequestInfo)
{
    AssertPointerIsNotNull(aRequestInfo);

    return AsCoreType(aInitiator).GetRequestInfo(*aRequestInfo);
}

otThreadDirectLink *otThreadDirectInitiatorEstablishLink(otThreadDirectInitiator        *aInitiator,
                                                         const otThreadDirectLinkConfig *aLinkConfig)
{
    OT_UNUSED_VARIABLE(aInitiator);
    OT_UNUSED_VARIABLE(aLinkConfig);

    return nullptr;
}

void otThreadDirectInitiatorInitIterator(otInstance *aInstance, otThreadDirectInitiatorIterator *aIterator)
{
    AsCoreType(aIterator).Init(AsCoreType(aInstance));
}

otThreadDirectInitiator *otThreadDirectInitiatorGetNext(otThreadDirectInitiatorIterator *aIterator)
{
    return AsCoreType(aIterator).GetNext();
}

#endif // OPENTHREAD_CONFIG_TD_WAKE_INITIATOR_ENABLE
