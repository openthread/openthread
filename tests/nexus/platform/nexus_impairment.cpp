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

#include "nexus_impairment.hpp"

#include <algorithm>
#include <limits>
#include <utility>

#include "nexus_core.hpp"
#include "common/code_utils.hpp"

namespace ot {
namespace Nexus {

void PacketImpairment::InvokeInfraIfHook(const InfraIfPacketInfo &aInfo,
                                         std::vector<uint8_t>    &aPacket,
                                         PacketAction            &aAction) const
{
    Callback<InfraIfImpairmentHook> hook = mInfraIfHook;

    hook.InvokeIfSet(aInfo, aPacket, aAction);
}

void PacketImpairment::InvokeRadioHook(const RadioPacketInfo &aInfo,
                                       std::vector<uint8_t>  &aPsdu,
                                       PacketAction          &aAction) const
{
    Callback<RadioImpairmentHook> hook = mRadioHook;

    hook.InvokeIfSet(aInfo, aPsdu, aAction);
}

void PacketImpairment::InvokeThreadIp6Hook(const ThreadIp6PacketInfo &aInfo,
                                           std::vector<uint8_t>      &aPacket,
                                           PacketAction              &aAction) const
{
    Callback<ThreadIp6ImpairmentHook> hook = mThreadIp6Hook;

    hook.InvokeIfSet(aInfo, aPacket, aAction);
}

uint64_t PacketImpairment::AddDelayUs(uint64_t aBaseUs, uint64_t aDelayUs)
{
    uint64_t maxVal = std::numeric_limits<uint64_t>::max();

    return (aDelayUs > (maxVal - aBaseUs)) ? maxVal : (aBaseUs + aDelayUs);
}

void PacketImpairment::ScheduleInfraIfDelivery(Scheduler           &aScheduler,
                                               uint64_t             aDeliveryTimeUs,
                                               uint32_t             aSrcNodeId,
                                               uint32_t             aDstNodeId,
                                               bool                 aLinkSecurityEnabled,
                                               std::vector<uint8_t> aPacket)
{
    std::unique_ptr<PendingInfraIfEvent> event(new PendingInfraIfEvent());
    PendingInfraIfEvent                 *eventPtr = event.get();

    event->mOwner                         = this;
    event->mDelivery.mSrcNodeId           = aSrcNodeId;
    event->mDelivery.mDstNodeId           = aDstNodeId;
    event->mDelivery.mLinkSecurityEnabled = aLinkSecurityEnabled;
    event->mDelivery.mPacket              = std::move(aPacket);
    event->mEventId                       = aScheduler.ScheduleAt(aDeliveryTimeUs, HandleInfraIfEvent, eventPtr);

    VerifyOrQuit(event->mEventId != Scheduler::kInvalidEventId);
    mPendingInfraIfEvents.emplace(eventPtr, std::move(event));
}

void PacketImpairment::ScheduleRadioRxDelivery(Scheduler      &aScheduler,
                                               uint64_t        aDeliveryTimeUs,
                                               RadioRxDelivery aDelivery)
{
    std::unique_ptr<PendingRadioRxEvent> event(new PendingRadioRxEvent());
    PendingRadioRxEvent                 *eventPtr = event.get();

    event->mOwner    = this;
    event->mDelivery = std::move(aDelivery);
    event->mEventId  = aScheduler.ScheduleAt(aDeliveryTimeUs, HandleRadioRxEvent, eventPtr);

    VerifyOrQuit(event->mEventId != Scheduler::kInvalidEventId);
    mPendingRadioRxEvents.emplace(eventPtr, std::move(event));
}

void PacketImpairment::ScheduleThreadIp6Delivery(Scheduler        &aScheduler,
                                                 uint64_t          aDeliveryTimeUs,
                                                 ThreadIp6Delivery aDelivery)
{
    std::unique_ptr<PendingThreadIp6Event> event(new PendingThreadIp6Event());
    PendingThreadIp6Event                 *eventPtr = event.get();

    event->mOwner    = this;
    event->mDelivery = std::move(aDelivery);
    event->mEventId  = aScheduler.ScheduleAt(aDeliveryTimeUs, HandleThreadIp6Event, eventPtr);

    VerifyOrQuit(event->mEventId != Scheduler::kInvalidEventId);
    mPendingThreadIp6Events.emplace(eventPtr, std::move(event));
}

void PacketImpairment::CancelInfraIfForNode(Scheduler &aScheduler, uint32_t aNodeId)
{
    for (auto it = mPendingInfraIfEvents.begin(); it != mPendingInfraIfEvents.end();)
    {
        PendingInfraIfEvent &event = *it->second;

        if (event.mDelivery.mDstNodeId == aNodeId)
        {
            aScheduler.Cancel(event.mEventId);
            it = mPendingInfraIfEvents.erase(it);
        }
        else
        {
            if (event.mDelivery.mDstNodeId == kBroadcastNodeId)
            {
                std::vector<uint32_t> &excluded = event.mDelivery.mExcludedDstNodeIds;

                if (std::find(excluded.begin(), excluded.end(), aNodeId) == excluded.end())
                {
                    excluded.push_back(aNodeId);
                }
            }

            ++it;
        }
    }
}

void PacketImpairment::CancelForNode(Scheduler &aScheduler, uint32_t aNodeId)
{
    CancelInfraIfForNode(aScheduler, aNodeId);

    for (auto it = mPendingRadioRxEvents.begin(); it != mPendingRadioRxEvents.end();)
    {
        PendingRadioRxEvent &event = *it->second;

        if (event.mDelivery.mRxNodeId == aNodeId)
        {
            aScheduler.Cancel(event.mEventId);
            it = mPendingRadioRxEvents.erase(it);
        }
        else
        {
            ++it;
        }
    }

    for (auto it = mPendingThreadIp6Events.begin(); it != mPendingThreadIp6Events.end();)
    {
        PendingThreadIp6Event &event = *it->second;

        if (event.mDelivery.mRxNodeId == aNodeId)
        {
            aScheduler.Cancel(event.mEventId);
            it = mPendingThreadIp6Events.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

void PacketImpairment::CancelAll(Scheduler &aScheduler)
{
    for (const auto &entry : mPendingInfraIfEvents)
    {
        aScheduler.Cancel(entry.second->mEventId);
    }

    mPendingInfraIfEvents.clear();

    for (const auto &entry : mPendingRadioRxEvents)
    {
        aScheduler.Cancel(entry.second->mEventId);
    }

    mPendingRadioRxEvents.clear();

    for (const auto &entry : mPendingThreadIp6Events)
    {
        aScheduler.Cancel(entry.second->mEventId);
    }

    mPendingThreadIp6Events.clear();
}

void PacketImpairment::Reset(Scheduler &aScheduler)
{
    mInfraIfHook.Set(nullptr, nullptr);
    mRadioHook.Set(nullptr, nullptr);
    mThreadIp6Hook.Set(nullptr, nullptr);
    CancelAll(aScheduler);
}

void PacketImpairment::HandleInfraIfEvent(void *aContext)
{
    PendingInfraIfEvent *event = static_cast<PendingInfraIfEvent *>(aContext);

    event->mOwner->HandleInfraIfEvent(event);
}

void PacketImpairment::HandleInfraIfEvent(PendingInfraIfEvent *aEvent)
{
    std::unique_ptr<PendingInfraIfEvent> ownedEvent;
    auto                                 it = mPendingInfraIfEvents.find(aEvent);

    VerifyOrExit(it != mPendingInfraIfEvents.end());

    ownedEvent = std::move(it->second);
    mPendingInfraIfEvents.erase(it);

    Core::Get().DeliverInfraIfPacket(ownedEvent->mDelivery);

exit:
    return;
}

void PacketImpairment::HandleRadioRxEvent(void *aContext)
{
    PendingRadioRxEvent *event = static_cast<PendingRadioRxEvent *>(aContext);

    event->mOwner->HandleRadioRxEvent(event);
}

void PacketImpairment::HandleRadioRxEvent(PendingRadioRxEvent *aEvent)
{
    std::unique_ptr<PendingRadioRxEvent> ownedEvent;
    auto                                 it = mPendingRadioRxEvents.find(aEvent);

    VerifyOrExit(it != mPendingRadioRxEvents.end());

    ownedEvent = std::move(it->second);
    mPendingRadioRxEvents.erase(it);

    Core::Get().DeliverDeferredRadioRx(ownedEvent->mDelivery);

exit:
    return;
}

void PacketImpairment::HandleThreadIp6Event(void *aContext)
{
    PendingThreadIp6Event *event = static_cast<PendingThreadIp6Event *>(aContext);

    event->mOwner->HandleThreadIp6Event(event);
}

void PacketImpairment::HandleThreadIp6Event(PendingThreadIp6Event *aEvent)
{
    std::unique_ptr<PendingThreadIp6Event> ownedEvent;
    auto                                   it = mPendingThreadIp6Events.find(aEvent);

    VerifyOrExit(it != mPendingThreadIp6Events.end());

    ownedEvent = std::move(it->second);
    mPendingThreadIp6Events.erase(it);

    Core::Get().DeliverThreadIp6Packet(ownedEvent->mDelivery);

exit:
    return;
}

} // namespace Nexus
} // namespace ot
