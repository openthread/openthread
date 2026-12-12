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

#include <openthread/platform/alarm-micro.h>
#include <openthread/platform/alarm-milli.h>
#include <openthread/platform/time.h>

#include "nexus_alarm.hpp"
#include "nexus_core.hpp"
#include "nexus_node.hpp"

namespace ot {
namespace Nexus {

void Alarm::Reset(void)
{
    if (mEventId != Scheduler::kInvalidEventId)
    {
        Core::Get().GetScheduler().Cancel(mEventId);
        mEventId = Scheduler::kInvalidEventId;
    }

    mScheduled = false;
}

//---------------------------------------------------------------------------------------------------------------------
// otPlatAlarm Milli and Micro APIs

extern "C" {

uint32_t otPlatAlarmMilliGetNow(void) { return Core::Get().GetNow().GetValue(); }

void otPlatAlarmMilliStartAt(otInstance *aInstance, uint32_t aT0, uint32_t aDt)
{
    Node &node = AsNode(aInstance);

    VerifyOrExit(node.IsPowered());

    node.mAlarmMilli.mScheduled = true;
    node.mAlarmMilli.mAlarmTime.SetValue(aT0 + aDt);

    Core::Get().ScheduleAlarmMilli(node);

exit:
    return;
}

void otPlatAlarmMilliStop(otInstance *aInstance) { AsNode(aInstance).mAlarmMilli.Reset(); }

uint32_t otPlatAlarmMicroGetNow(void) { return Core::Get().GetNowMicro().GetValue(); }

void otPlatAlarmMicroStartAt(otInstance *aInstance, uint32_t aT0, uint32_t aDt)
{
    Node &node = AsNode(aInstance);

    VerifyOrExit(node.IsPowered());

    node.mAlarmMicro.mScheduled = true;
    node.mAlarmMicro.mAlarmTime.SetValue(aT0 + aDt);

    Core::Get().ScheduleAlarmMicro(node);

exit:
    return;
}

void otPlatAlarmMicroStop(otInstance *aInstance) { AsNode(aInstance).mAlarmMicro.Reset(); }

uint64_t otPlatTimeGet(void) { return Core::Get().GetNowMicro64(); }

uint16_t otPlatTimeGetXtalAccuracy(void) { return 0; }

} // extern "C"

} // namespace Nexus
} // namespace ot
