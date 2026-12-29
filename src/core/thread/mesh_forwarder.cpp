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

/**
 * @file
 *   This file implements mesh forwarding of IPv6/6LoWPAN messages.
 */

#include "mesh_forwarder.hpp"

#include "instance/instance.hpp"
#if OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE
#include "net/ip6_fragments.hpp"
#endif
#include "utils/static_counter.hpp"

namespace ot {

RegisterLogModule("MeshForwarder");

void MeshForwarder::Counters::UpdateOnTxDone(const Message &aMessage, bool aTxSuccess)
{
    if (aMessage.GetType() == Message::kTypeIp6 && aMessage.GetSubType() != Message::kSubTypeIp6Fragment)
    {
        aTxSuccess ? mTxSuccess++ : mTxFailure++;
    }
}

void MeshForwarder::Counters::UpdateOnRx(const Message &aMessage)
{
    if (aMessage.GetType() == Message::kTypeIp6)
    {
        mRxSuccess++;
    }
}

void MeshForwarder::Counters::UpdateOnDrop(const Message &aMessage)
{
    if (aMessage.GetType() == Message::kTypeIp6)
    {
        mRxFailure++;
    }
}

MeshForwarder::MeshForwarder(Instance &aInstance)
    : InstanceLocator(aInstance)
    , mMessageNextOffset(0)
    , mSendMessage(nullptr)
    , mMeshSource()
    , mMeshDest()
    , mSleepMode(kNonSleepy)
    , mSleepSuspendRequesters(0)
    , mAddMeshHeader(false)
    , mEnabled(false)
    , mTxPaused(false)
    , mSendBusy(false)
#if OPENTHREAD_FTD && OPENTHREAD_CONFIG_MAC_COLLISION_AVOIDANCE_DELAY_ENABLE
    , mDelayNextTx(false)
    , mTxDelayTimer(aInstance)
#endif
    , mScheduleTransmissionTask(aInstance)
#if OPENTHREAD_FTD || OPENTHREAD_CONFIG_MAC_CSL_TRANSMITTER_ENABLE
    , mIndirectSender(aInstance)
#endif
    , mDataPollSender(aInstance)
{
#if OPENTHREAD_CONFIG_TX_QUEUE_STATISTICS_ENABLE
    mTxQueueStats.Clear();
#endif
}

void MeshForwarder::Start(void)
{
    if (!mEnabled)
    {
        mSleepMode = kNonSleepy;
        ClearAllSleepSuspendRequesters();

        Get<Mac::Mac>().SetRxOnWhenIdle(true);
#if OPENTHREAD_FTD
        mIndirectSender.Start();
#endif

        mEnabled = true;
    }
}

void MeshForwarder::Stop(void)
{
    VerifyOrExit(mEnabled);

    mEnabled = false;

    mDataPollSender.StopPolling();
    Get<SupervisionListener>().Stop();
    mSleepMode = kNonSleepy;
    ClearAllSleepSuspendRequesters();

    Get<TimeTicker>().UnregisterReceiver(TimeTicker::kMeshForwarder);
    Get<Mle::DiscoverScanner>().Stop();

#if OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE
    // `mSendQueue.DequeueAndFreeAll()` below frees each message directly (bypassing
    // `FinalizeMessageDirectTx()`). An IPv6 fragment message never carries its own `TxCallback`
    // (only its `mFragmentParent` does), so we must explicitly abort the fragmentation chain here,
    // otherwise the parent datagram (which is intentionally kept off `mSendQueue`) would never be
    // freed nor have its `TxCallback` invoked.
    for (Message &message : mSendQueue)
    {
        if (message.GetSubType() == Message::kSubTypeIp6Fragment)
        {
            message.SetTxSuccess(false);
            Get<Ip6::Fragments>().HandleIpFragmentTxDone(message, kErrorDrop);
        }
    }
#endif

    mSendQueue.DequeueAndFreeAll();
    mReassemblyList.DequeueAndFreeAll();

#if OPENTHREAD_FTD
    mIndirectSender.Stop();
    mFwdFrameInfoArray.Clear();
#endif

#if OPENTHREAD_FTD && OPENTHREAD_CONFIG_MAC_COLLISION_AVOIDANCE_DELAY_ENABLE
    mTxDelayTimer.Stop();
    mDelayNextTx = false;
#endif

    mSendMessage = nullptr;
    Get<Mac::Mac>().SetRxOnWhenIdle(false);

exit:
    return;
}

void MeshForwarder::SendMessage(OwnedPtr<Message> aMessagePtr)
{
    Message &message = *aMessagePtr.Release();

    message.SetOffset(0);
    message.SetDatagramTag(0);
    message.SetTimestampToNow();

    mSendQueue.Enqueue(message);

#if OPENTHREAD_FTD
    if (Get<Mle::Mle>().IsFullThreadDevice())
    {
        DetermineDirectOrIndirectTx(message);
    }
    else
#endif
    {
        message.SetDirectTransmission();
    }

#if (OPENTHREAD_CONFIG_MAX_FRAMES_IN_DIRECT_TX_QUEUE > 0)
    SuccessOrExit(ApplyDirectTxQueueLimit(message));
#endif

    if (message.IsDirectTransmission())
    {
        mScheduleTransmissionTask.Post();
        ExitNow();
    }

    RemoveMessageIfNoPendingTx(message);

exit:
    return;
}

void MeshForwarder::ResumeMessageTransmissions(void)
{
    if (mTxPaused)
    {
        mTxPaused = false;
        mScheduleTransmissionTask.Post();
    }
}

#if OPENTHREAD_FTD && OPENTHREAD_CONFIG_MAC_COLLISION_AVOIDANCE_DELAY_ENABLE
void MeshForwarder::HandleTxDelayTimer(void)
{
    mDelayNextTx = false;
    mScheduleTransmissionTask.Post();
    LogDebg("Tx delay timer expired");
}
#endif

Error MeshForwarder::EvictMessage(Message::Priority aPriority)
{
    Message *evict = nullptr;
    Error    error;

    error = RemoveUnsecureReassemblyMessage();
    VerifyOrExit(error == kErrorNotFound);

#if OPENTHREAD_CONFIG_DELAY_AWARE_QUEUE_MANAGEMENT_ENABLE
    error = RemoveAgedMessages();
    VerifyOrExit(error == kErrorNotFound);
#endif

#if OPENTHREAD_MTD
    evict = FindMessageToEvict(aPriority);
#elif OPENTHREAD_FTD
    evict = FindMessageToEvict(kLowerPriorityThan, aPriority, Message::AcceptAny);

    if (evict == nullptr)
    {
        evict = FindMessageToEvict(kEqualOrHigherPriorityThan, aPriority, Message::AcceptIndirectTx);
    }
#endif

    VerifyOrExit(evict != nullptr);

#if OPENTHREAD_MTD
    FinalizeDirectTxAndRemoveMessageIfNoPendingTx(*evict, kErrorNoBufs, kMessageEvict);
#elif OPENTHREAD_FTD
    FinalizeAndRemoveMessage(*evict, kErrorNoBufs, kMessageEvict);
#endif

    error = kErrorNone;

exit:
    return error;
}

#if OPENTHREAD_MTD
Message *MeshForwarder::FindMessageToEvict(Message::Priority aPriority)
#elif OPENTHREAD_FTD
Message *MeshForwarder::FindMessageToEvict(PriorityGuard aGuard, Message::Priority aPriority, Message::Checker aChecker)
#endif
{
    enum MsgSelectionPolicy : uint8_t
    {
        kDisregardPartiallySentMsgs,
        kAllowAllMsgs,
    };

    static constexpr MsgSelectionPolicy kMsgSelectionPolicies[] = {kDisregardPartiallySentMsgs, kAllowAllMsgs};

    Message *evict            = nullptr;
    uint8_t  startPriority    = Message::kPriorityLow;
    uint8_t  afterEndPriority = aPriority;

#if OPENTHREAD_FTD
    switch (aGuard)
    {
    case kLowerPriorityThan:
        break;
    case kEqualOrHigherPriorityThan:
        startPriority    = aPriority;
        afterEndPriority = Message::kNumPriorities;
        break;
    }
#endif

    for (uint8_t priority = startPriority; priority < afterEndPriority; priority++)
    {
        for (MsgSelectionPolicy selectionPolicy : kMsgSelectionPolicies)
        {
            for (Message *message            = mSendQueue.GetHeadForPriority(static_cast<Message::Priority>(priority));
                 message != nullptr; message = message->GetNext())
            {
                if (message->GetPriority() != priority)
                {
                    break;
                }

                if (message->GetDoNotEvict())
                {
                    continue;
                }

#if OPENTHREAD_FTD
                if (!aChecker(*message))
                {
                    continue;
                }
#endif

                if ((selectionPolicy == kDisregardPartiallySentMsgs) && IsPartiallySent(*message))
                {
                    continue;
                }

                evict = message;
                ExitNow();
            }
        }
    }

exit:
    return evict;
}

bool MeshForwarder::IsPartiallySent(const Message &aMessage) const
{
    bool isPartiallySent = true;

    VerifyOrExit(&aMessage != mSendMessage);

    if (aMessage.IsDirectTransmission())
    {
        VerifyOrExit(aMessage.GetOffset() == 0);
    }

#if OPENTHREAD_FTD
    if (aMessage.IsIndirectTransmission())
    {
        for (const Child &child : Get<ChildTable>().Iterate(Child::kInStateAnyExceptInvalid))
        {
            VerifyOrExit(!child.IsSendingIndirectMsg(aMessage));
        }
    }
#endif

    isPartiallySent = false;

exit:
    return isPartiallySent;
}

#if OPENTHREAD_CONFIG_DELAY_AWARE_QUEUE_MANAGEMENT_ENABLE

Error MeshForwarder::UpdateEcnOrDrop(Message &aMessage, bool aPreparingToSend)
{
    // This method performs delay-aware active queue management for
    // direct message transmission. It parses the IPv6 header from
    // `aMessage` to determine if message is  ECN-capable. This is
    // then used along with the message's time-in-queue to decide
    // whether to keep the message as is, change the ECN field to
    // mark congestion, or drop the message. If the message is to be
    // dropped, this method clears the direct tx flag on `aMessage`
    // and removes it from the send queue (if no pending indirect tx)
    // and returns `kErrorDrop`. This method returns `kErrorNone`
    // when the message is kept as is or ECN field is updated.

    Error    error         = kErrorNone;
    uint32_t timeInQueue   = TimerMilli::GetNow() - aMessage.GetTimestamp();
    bool     shouldMarkEcn = (timeInQueue >= kTimeInQueueMarkEcn);
    bool     isEcnCapable  = false;

    VerifyOrExit(aMessage.IsDirectTransmission() && (aMessage.GetOffset() == 0));

    if (aMessage.GetType() == Message::kTypeIp6)
    {
        Ip6::Header ip6Header;

        IgnoreError(aMessage.Read(0, ip6Header));

        VerifyOrExit(!Get<ThreadNetif>().HasUnicastAddress(ip6Header.GetSource()));

        isEcnCapable = (ip6Header.GetEcn() != Ip6::kEcnNotCapable);

        if ((shouldMarkEcn && !isEcnCapable) || (timeInQueue >= kTimeInQueueDropMsg))
        {
            ExitNow(error = kErrorDrop);
        }

        if (shouldMarkEcn)
        {
            switch (ip6Header.GetEcn())
            {
            case Ip6::kEcnCapable0:
            case Ip6::kEcnCapable1:
                ip6Header.SetEcn(Ip6::kEcnMarked);
                aMessage.Write(0, ip6Header);
                LogMessage(kMessageMarkEcn, aMessage);
                break;

            case Ip6::kEcnMarked:
            case Ip6::kEcnNotCapable:
                break;
            }
        }
    }
#if OPENTHREAD_FTD
    else if (aMessage.GetType() == Message::kType6lowpan)
    {
        uint16_t               headerLength = 0;
        uint16_t               offset;
        bool                   hasFragmentHeader = false;
        Lowpan::FragmentHeader fragmentHeader;
        Lowpan::MeshHeader     meshHeader;

        IgnoreError(meshHeader.ParseFrom(aMessage, headerLength));

        offset = headerLength;

        if (fragmentHeader.ParseFrom(aMessage, offset, headerLength) == kErrorNone)
        {
            hasFragmentHeader = true;
            offset += headerLength;
        }

        if (!hasFragmentHeader || (fragmentHeader.GetDatagramOffset() == 0))
        {
            Ip6::Ecn ecn = Lowpan::Lowpan::DecompressEcn(aMessage, offset);

            isEcnCapable = (ecn != Ip6::kEcnNotCapable);

            if ((shouldMarkEcn && !isEcnCapable) || (timeInQueue >= kTimeInQueueDropMsg))
            {
                FwdFrameInfo *entry = FindFwdFrameInfoEntry(meshHeader.GetSource(), fragmentHeader.GetDatagramTag());

                if (entry != nullptr)
                {
                    entry->MarkToDrop();
                    entry->ResetLifetime();
                }

                ExitNow(error = kErrorDrop);
            }

            if (shouldMarkEcn)
            {
                switch (ecn)
                {
                case Ip6::kEcnCapable0:
                case Ip6::kEcnCapable1:
                    Lowpan::Lowpan::MarkCompressedEcn(aMessage, offset);
                    LogMessage(kMessageMarkEcn, aMessage);
                    break;

                case Ip6::kEcnMarked:
                case Ip6::kEcnNotCapable:
                    break;
                }
            }
        }
        else if (hasFragmentHeader)
        {
            FwdFrameInfo *entry = FindFwdFrameInfoEntry(meshHeader.GetSource(), fragmentHeader.GetDatagramTag());

            VerifyOrExit(entry != nullptr);

            if (entry->ShouldDrop())
            {
                error = kErrorDrop;
            }

            // We can remove the entry if it is the last fragment and
            // only if the message is being prepared to be sent out.
            if (aPreparingToSend && (fragmentHeader.GetDatagramOffset() + aMessage.GetLength() - offset >=
                                     fragmentHeader.GetDatagramSize()))
            {
                mFwdFrameInfoArray.Remove(*entry);
            }
        }
    }
#else
    OT_UNUSED_VARIABLE(aPreparingToSend);
#endif // OPENTHREAD_FTD

exit:
    if (error == kErrorDrop)
    {
#if OPENTHREAD_CONFIG_TX_QUEUE_STATISTICS_ENABLE
        mTxQueueStats.UpdateFor(aMessage);
#endif
        FinalizeDirectTxAndRemoveMessageIfNoPendingTx(aMessage, kErrorDrop, kMessageQueueMgmtDrop);
    }

    return error;
}

Error MeshForwarder::RemoveAgedMessages(void)
{
    // This method goes through all messages in the send queue and
    // removes all aged messages determined based on the delay-aware
    // active queue management rules. It may also mark ECN on some
    // messages. It returns `kErrorNone` if at least one message was
    // removed, or `kErrorNotFound` if none was removed.

    Error    error = kErrorNotFound;
    Message *nextMessage;

    for (Message *message = mSendQueue.GetHead(); message != nullptr; message = nextMessage)
    {
        nextMessage = message->GetNext();

        // Exclude the current message being sent `mSendMessage`.
        if ((message == mSendMessage) || !message->IsDirectTransmission() || message->GetDoNotEvict())
        {
            continue;
        }

        if (UpdateEcnOrDrop(*message, /* aPreparingToSend */ false) == kErrorDrop)
        {
            error = kErrorNone;
        }
    }

    return error;
}

#endif // OPENTHREAD_CONFIG_DELAY_AWARE_QUEUE_MANAGEMENT_ENABLE

#if (OPENTHREAD_CONFIG_MAX_FRAMES_IN_DIRECT_TX_QUEUE > 0)

bool MeshForwarder::IsDirectTxQueueOverMaxFrameThreshold(void) const
{
    uint16_t frameCount = 0;

    for (const Message &message : mSendQueue)
    {
        if (!message.IsDirectTransmission() || (&message == mSendMessage))
        {
            continue;
        }

        switch (message.GetType())
        {
        case Message::kTypeIp6:
        {
            // If it is an IPv6 message, we estimate the number of
            // fragment frames assuming typical header sizes and lowpan
            // compression. Since this estimate is only used for queue
            // management, we lean towards an under estimate in sense
            // that we may allow few more frames in the tx queue over
            // threshold in some rare cases.
            //
            // The constants below are derived as follows: Typical MAC
            // header (15 bytes) and MAC footer (6 bytes) leave 106
            // bytes for MAC payload. Next fragment header is 5 bytes
            // leaving 96 for next fragment payload. Lowpan compression
            // on average compresses 40 bytes IPv6 header into about 19
            // bytes leaving 87 bytes for the IPv6 payload, so the first
            // fragment can fit 87 + 40 = 127 bytes.

            static constexpr uint16_t kFirstFragmentMaxLength = 127;
            static constexpr uint16_t kNextFragmentSize       = 96;

            uint16_t length = message.GetLength();

            frameCount++;

            if (length > kFirstFragmentMaxLength)
            {
                frameCount += (length - kFirstFragmentMaxLength) / kNextFragmentSize;
            }

            break;
        }

        case Message::kType6lowpan:
        case Message::kTypeMacEmptyData:
            frameCount++;
            break;

        case Message::kTypeSupervision:
        default:
            break;
        }
    }

    return (frameCount > OPENTHREAD_CONFIG_MAX_FRAMES_IN_DIRECT_TX_QUEUE);
}

Error MeshForwarder::ApplyDirectTxQueueLimit(Message &aMessage)
{
    Error error = kErrorNone;
    bool  shouldUpdateSendMsgEvictFlag;

    VerifyOrExit(aMessage.IsDirectTransmission());
    VerifyOrExit(IsDirectTxQueueOverMaxFrameThreshold());

#if OPENTHREAD_CONFIG_DELAY_AWARE_QUEUE_MANAGEMENT_ENABLE
    {
        // We mark the "do not evict" flag on the new `aMessage` so
        // that it will not be removed in `RemoveAgedMessages()` call.
        // This protects against the unlikely case where the newly
        // queued `aMessage` may already be aged due to execution
        // being interrupted for a long time between the queuing of
        // the message and the `ApplyDirectTxQueueLimit()` call. We
        // do not want the message to be potentially removed and
        // freed twice.

        bool originalEvictFlag = aMessage.GetDoNotEvict();
        bool didRemove;

        aMessage.SetDoNotEvict(true);
        didRemove = (RemoveAgedMessages() == kErrorNone);
        aMessage.SetDoNotEvict(originalEvictFlag);

        if (didRemove)
        {
            VerifyOrExit(IsDirectTxQueueOverMaxFrameThreshold());
        }
    }
#endif

    // Exclude `mSendMessage` when evicting due to the direct TX
    // queue limit, as `IsDirectTxQueueOverMaxFrameThreshold()`
    // does not count `mSendMessage` toward the frame threshold,
    // and evicting it would abort an in-flight transmission
    // without reducing the counted frames in the queue.

    shouldUpdateSendMsgEvictFlag = ((mSendMessage != nullptr) && !mSendMessage->GetDoNotEvict());

    if (shouldUpdateSendMsgEvictFlag)
    {
        mSendMessage->SetDoNotEvict(true);
    }

    do
    {
        Message *evict;

#if OPENTHREAD_MTD
        evict = FindMessageToEvict(aMessage.GetPriority());
#elif OPENTHREAD_FTD
        evict = FindMessageToEvict(kLowerPriorityThan, aMessage.GetPriority(), Message::AcceptDirectTx);
#endif

        if (evict == nullptr)
        {
            // If no lower-priority message can be evicted, drop the
            // newly queued `aMessage` itself.

            evict = &aMessage;
            error = kErrorDrop;
        }

        FinalizeDirectTxAndRemoveMessageIfNoPendingTx(
            *evict, kErrorDrop, (error == kErrorDrop) ? kMessageFullQueueDrop : kMessageFullQueueEvict);

    } while ((error == kErrorNone) && IsDirectTxQueueOverMaxFrameThreshold());

    if (shouldUpdateSendMsgEvictFlag && (mSendMessage != nullptr))
    {
        mSendMessage->SetDoNotEvict(false);
    }

exit:
    return error;
}

#endif // (OPENTHREAD_CONFIG_MAX_FRAMES_IN_DIRECT_TX_QUEUE > 0)

#if OPENTHREAD_CONFIG_TX_QUEUE_STATISTICS_ENABLE
const uint32_t *MeshForwarder::TxQueueStats::GetHistogram(uint16_t &aNumBins, uint32_t &aBinInterval) const
{
    aNumBins     = kNumHistBins;
    aBinInterval = kHistBinInterval;
    return mHistogram;
}

void MeshForwarder::TxQueueStats::UpdateFor(const Message &aMessage)
{
    uint32_t timeInQueue = TimerMilli::GetNow() - aMessage.GetTimestamp();

    mHistogram[Min<uint32_t>(timeInQueue / kHistBinInterval, kNumHistBins - 1)]++;
    mMaxInterval = Max(mMaxInterval, timeInQueue);
}
#endif

void MeshForwarder::ScheduleTransmissionTask(void)
{
    VerifyOrExit(!mSendBusy && !mTxPaused);

#if OPENTHREAD_FTD && OPENTHREAD_CONFIG_MAC_COLLISION_AVOIDANCE_DELAY_ENABLE
    VerifyOrExit(!mDelayNextTx);
#endif

    mSendMessage = PrepareNextDirectTransmission();
    VerifyOrExit(mSendMessage != nullptr);

    if (mSendMessage->GetOffset() == 0)
    {
        mSendMessage->SetTxSuccess(true);
    }

    Get<Mac::Mac>().RequestDirectFrameTransmission();

exit:
    return;
}

Message *MeshForwarder::PrepareNextDirectTransmission(void)
{
    Message *curMessage, *nextMessage;
    Error    error = kErrorNone;

    for (curMessage = mSendQueue.GetHead(); curMessage; curMessage = nextMessage)
    {
        // We set the `nextMessage` here but it can be updated again
        // after the `switch(message.GetType())` since it may be
        // evicted during message processing (e.g., from the call to
        // `UpdateIp6Route()` due to Address Solicit).

        nextMessage = curMessage->GetNext();

        if (!curMessage->IsDirectTransmission() || curMessage->IsResolvingAddress())
        {
            continue;
        }

#if OPENTHREAD_CONFIG_DELAY_AWARE_QUEUE_MANAGEMENT_ENABLE
        if (UpdateEcnOrDrop(*curMessage, /* aPreparingToSend */ true) == kErrorDrop)
        {
            continue;
        }
#endif
        curMessage->SetDoNotEvict(true);

        switch (curMessage->GetType())
        {
        case Message::kTypeIp6:
            error = UpdateIp6Route(*curMessage);
            break;

#if OPENTHREAD_FTD

        case Message::kType6lowpan:
            error = UpdateMeshRoute(*curMessage);
            break;

#endif

#if OPENTHREAD_CONFIG_REFERENCE_DEVICE_ENABLE
        case Message::kTypeMacEmptyData:
            error = kErrorNone;
            break;
#endif

        default:
            error = kErrorDrop;
            break;
        }

        curMessage->SetDoNotEvict(false);

        // the next message may have been evicted during processing (e.g. due to Address Solicit)
        nextMessage = curMessage->GetNext();

        switch (error)
        {
        case kErrorNone:
            if (!curMessage->IsDirectTransmission())
            {
                // Skip if message is no longer marked for direct transmission.
                // For example, `UpdateIp6Route()` may determine the destination
                // is an ALOC associated with an SED child of this device and
                // mark it for indirect tx to the SED child.
                continue;
            }

#if OPENTHREAD_CONFIG_TX_QUEUE_STATISTICS_ENABLE
            mTxQueueStats.UpdateFor(*curMessage);
#endif
            ExitNow();

#if OPENTHREAD_FTD
        case kErrorAddressQuery:
            curMessage->SetResolvingAddress(true);
            continue;
#endif

        default:
#if OPENTHREAD_CONFIG_TX_QUEUE_STATISTICS_ENABLE
            mTxQueueStats.UpdateFor(*curMessage);
#endif
            FinalizeDirectTxAndRemoveMessageIfNoPendingTx(*curMessage, error, kMessageDrop);
            continue;
        }
    }

exit:
    return curMessage;
}

Error MeshForwarder::UpdateIp6Route(Message &aMessage)
{
    Error       error = kErrorNone;
    Ip6::Header ip6Header;

    mAddMeshHeader = false;

    if (aMessage.GetSubType() == Message::kSubTypeJoinerEntrust)
    {
        VerifyOrExit(Get<KeyManager>().IsKekSet(), error = kErrorDrop);
    }

    IgnoreError(aMessage.Read(0, ip6Header));

    VerifyOrExit(!ip6Header.GetSource().IsMulticast(), error = kErrorDrop);

    Get<MessageFramer>().DetermineMacSourceAddress(ip6Header.GetSource(), mMacAddrs);

    if (Get<Mle::Mle>().IsDisabled() || Get<Mle::Mle>().IsDetached())
    {
        if (ip6Header.GetDestination().IsLinkLocalMulticast())
        {
            mMacAddrs.mDestination.SetShort(Mac::kShortAddrBroadcast);
        }
        else if (ip6Header.GetDestination().IsLinkLocalUnicast())
        {
            mMacAddrs.mDestination.SetExtendedFromIid(ip6Header.GetDestination().GetIid());
        }
        else
        {
            error = kErrorDrop;
        }

        ExitNow();
    }

    if (ip6Header.GetDestination().IsMulticast())
    {
        // With the exception of MLE multicasts and any other message
        // with link security disabled, an End Device transmits
        // multicasts, as IEEE 802.15.4 unicasts to its parent.

        if (Get<Mle::Mle>().IsChild() && aMessage.IsLinkSecurityEnabled() && !aMessage.IsSubTypeMle())
        {
            mMacAddrs.mDestination.SetShort(Get<Mle::Mle>().GetParentRloc16());
        }
        else
        {
            mMacAddrs.mDestination.SetShort(Mac::kShortAddrBroadcast);
        }
    }
    else if (ip6Header.GetDestination().IsLinkLocalUnicast())
    {
        mMacAddrs.mDestination.SetExtendedFromIid(ip6Header.GetDestination().GetIid());
    }
#if OPENTHREAD_FTD
    else if (Get<Mle::Mle>().IsFullThreadDevice())
    {
        error = UpdateIp6RouteFtd(ip6Header, aMessage);
    }
#endif
    else
    {
        mMacAddrs.mDestination.SetShort(Get<Mle::Mle>().GetParentRloc16());
    }

exit:
    return error;
}

bool MeshForwarder::GetRxOnWhenIdle(void) const { return Get<Mac::Mac>().GetRxOnWhenIdle(); }

void MeshForwarder::SetSleepMode(SleepMode aMode)
{
    VerifyOrExit(mSleepMode != aMode);

    mSleepMode = aMode;
    UpdateSleepState();

exit:
    return;
}

void MeshForwarder::SuspendSleepyOperation(SuspendRequester aRequester)
{
    VerifyOrExit(!IsSleepModeSuspendedBy(aRequester));

    AddSleepSuspendRequester(aRequester);
    UpdateSleepState();

exit:
    return;
}

void MeshForwarder::ResumeSleepyOperation(SuspendRequester aRequester)
{
    VerifyOrExit(IsSleepModeSuspendedBy(aRequester));

    RemoveSleepSuspendRequester(aRequester);
    UpdateSleepState();

exit:
    return;
}

void MeshForwarder::UpdateSleepState(void)
{
    VerifyOrExit(mEnabled);

    switch (mSleepMode)
    {
    case kNonSleepy:
        Get<Mac::Mac>().SetRxOnWhenIdle(true);
        mDataPollSender.StopPolling();
        Get<SupervisionListener>().Stop();
        break;

    case kDetachedSleepy:
        Get<Mac::Mac>().SetRxOnWhenIdle(IsSleepModeSuspended());
        mDataPollSender.StopPolling();
        Get<SupervisionListener>().Stop();
        break;

    case kSleepy:
        Get<Mac::Mac>().SetRxOnWhenIdle(IsSleepModeSuspended());
        Get<SupervisionListener>().Start();

        if (IsSleepModeSuspended())
        {
            mDataPollSender.StopPolling();
            Get<SupervisionListener>().Pause();
        }
        else
        {
            mDataPollSender.StartPolling();
            Get<SupervisionListener>().Resume();
        }

        break;
    }

exit:
    return;
}

Mac::TxFrame *MeshForwarder::PrepareFrame(Mac::TxFrames &aTxFrames)
{
    Mac::TxFrame *frame         = nullptr;
    bool          addFragHeader = false;

    VerifyOrExit(mEnabled && (mSendMessage != nullptr));

#if OPENTHREAD_CONFIG_MULTI_RADIO
    frame = &Get<RadioSelector>().SelectRadio(*mSendMessage, mMacAddrs.mDestination, aTxFrames);

    // If multi-radio link is supported, when sending frame with link
    // security enabled, Fragment Header is always included (even if
    // the message is small and does not require 6LoWPAN fragmentation).
    // This allows the Fragment Header's tag to be used to detect and
    // suppress duplicate received frames over different radio links.

    if (mSendMessage->IsLinkSecurityEnabled())
    {
        addFragHeader = true;
    }
#else
    frame = &aTxFrames.GetTxFrame();
#endif

    mSendBusy = true;

    switch (mSendMessage->GetType())
    {
    case Message::kTypeIp6:
        if (mSendMessage->IsMleCommand(Mle::kCommandDiscoveryRequest))
        {
            frame = Get<Mle::DiscoverScanner>().PrepareDiscoveryRequestFrame(*frame);
            VerifyOrExit(frame != nullptr);
        }
#if OPENTHREAD_CONFIG_MAC_CSL_RECEIVER_ENABLE
        else if (Get<Mac::Mac>().IsCslEnabled() && mSendMessage->IsSubTypeMle())
        {
            mSendMessage->SetLinkSecurityEnabled(true);
        }
#endif
        if ((mSendMessage->GetSubType() == Message::kSubTypeJoinerEntrust) && !Get<KeyManager>().IsKekSet())
        {
            mMessageNextOffset = mSendMessage->GetLength();
            ExitNow(frame = nullptr);
        }

        mMessageNextOffset = Get<MessageFramer>().PrepareFrame(*frame, *mSendMessage, mMacAddrs, mAddMeshHeader,
                                                               mMeshSource, mMeshDest, addFragHeader);

        if (mSendMessage->IsMleCommand(Mle::kCommandChildIdRequest) && mSendMessage->IsLinkSecurityEnabled())
        {
            LogNote("Child ID Request requires fragmentation, aborting tx");
            mMessageNextOffset = mSendMessage->GetLength();
            ExitNow(frame = nullptr);
        }
        break;

#if OPENTHREAD_CONFIG_REFERENCE_DEVICE_ENABLE
    case Message::kTypeMacEmptyData:
    {
        Mac::Address macDestAddr;

        macDestAddr.SetShort(Get<Mle::Mle>().GetParent().GetRloc16());
        Get<MessageFramer>().PrepareEmptyFrame(*frame, macDestAddr, /* aAckRequest */ true);
    }
    break;
#endif

#if OPENTHREAD_FTD

    case Message::kType6lowpan:
        mMessageNextOffset = mSendMessage->GetLength();
        VerifyOrExit(Get<MessageFramer>().PrepareMeshFrame(*frame, *mSendMessage, mMacAddrs) == kErrorNone,
                     frame = nullptr);
        break;

    case Message::kTypeSupervision:
        // A direct supervision message is possible in the case where
        // a sleepy child switches its mode (becomes non-sleepy) while
        // there is a pending indirect supervision message in the send
        // queue for it. The message would be then converted to a
        // direct tx.

        [[fallthrough]];
#endif

    default:
        mMessageNextOffset = mSendMessage->GetLength();
        ExitNow(frame = nullptr);
    }

    frame->SetIsARetransmission(false);

exit:
    return frame;
}

Neighbor *MeshForwarder::UpdateNeighborOnFrameTxDone(Mac::TxFrame::ParseInfo &aFrameInfo,
                                                     Error                    aError,
                                                     const Mac::Address      &aMacDest,
                                                     bool                     aIsDataPoll)
{
    OT_UNUSED_VARIABLE(aIsDataPoll);

    Neighbor *neighbor  = nullptr;
    uint8_t   failLimit = kFailedRouterTransmissions;

    VerifyOrExit(mEnabled);

    neighbor = Get<NeighborTable>().FindNeighbor(aMacDest);
    VerifyOrExit(neighbor != nullptr);

    VerifyOrExit(aFrameInfo.mIsAckRequest);

#if OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
    // TREL radio link uses deferred ack model. We ignore
    // `SendDone` event from `Mac` layer with success status and
    // wait for deferred ack callback instead.
#if OPENTHREAD_CONFIG_MULTI_RADIO
    if (aFrameInfo.GetRadioType() == Radio::kTypeTrel)
#endif
    {
        VerifyOrExit(aError != kErrorNone);
    }
#endif // OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE

#if OPENTHREAD_CONFIG_MAC_CSL_RECEIVER_ENABLE
    if (aFrameInfo.Has<Mac::CslIe>() && aIsDataPoll)
    {
        failLimit = kFailedCslDataPollTransmissions;
    }
#endif

    UpdateNeighborLinkFailures(*neighbor, aError, /* aAllowNeighborRemove */ true, failLimit);

exit:
    return neighbor;
}

void MeshForwarder::UpdateNeighborLinkFailures(Neighbor &aNeighbor,
                                               Error     aError,
                                               bool      aAllowNeighborRemove,
                                               uint8_t   aFailLimit)
{
    // Update neighbor `LinkFailures` counter on ack error.

    if (aError == kErrorNone)
    {
        aNeighbor.ResetLinkFailures();
    }
    else if (aError == kErrorNoAck)
    {
        aNeighbor.IncrementLinkFailures();

        if (aAllowNeighborRemove && (Mle::IsRouterRloc16(aNeighbor.GetRloc16())) &&
            (aNeighbor.GetLinkFailures() >= aFailLimit))
        {
#if OPENTHREAD_FTD
            Get<Mle::Mle>().RemoveRouterLink(static_cast<Router &>(aNeighbor));
#else
            IgnoreError(Get<Mle::Mle>().BecomeDetached());
#endif
        }
    }
}

#if OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
void MeshForwarder::HandleDeferredAck(Neighbor &aNeighbor, Error aError)
{
    bool allowNeighborRemove = true;

    VerifyOrExit(mEnabled);

    if (aError == kErrorNoAck)
    {
        LogInfo("Deferred ack timeout on trel for neighbor %s rloc16:0x%04x",
                aNeighbor.GetExtAddress().ToString().AsCString(), aNeighbor.GetRloc16());
    }

#if OPENTHREAD_CONFIG_MULTI_RADIO
    // In multi radio mode, `RadioSelector` will update the neighbor's
    // link failure counter and removes the neighbor if required.
    Get<RadioSelector>().UpdateOnDeferredAck(aNeighbor, aError, allowNeighborRemove);
#else
    UpdateNeighborLinkFailures(aNeighbor, aError, allowNeighborRemove, kFailedRouterTransmissions);
#endif

exit:
    return;
}
#endif // #if OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE

void MeshForwarder::HandleFrameTxDone(Mac::TxFrame::ParseInfo &aFrameInfo, Error aError)
{
    Neighbor *neighbor = nullptr;

    OT_ASSERT((aError == kErrorNone) || (aError == kErrorChannelAccessFailure) || (aError == kErrorAbort) ||
              (aError == kErrorNoAck));

    mSendBusy = false;

    VerifyOrExit(mEnabled);

#if OPENTHREAD_FTD && OPENTHREAD_CONFIG_MAC_COLLISION_AVOIDANCE_DELAY_ENABLE
    if (mDelayNextTx && (aError == kErrorNone))
    {
        mTxDelayTimer.Start(kTxDelayInterval);
        LogDebg("Start tx delay timer for %lu msec", ToUlong(kTxDelayInterval));
    }
    else
    {
        mDelayNextTx = false;
    }
#endif

    if (!aFrameInfo.IsEmpty())
    {
        neighbor =
            UpdateNeighborOnFrameTxDone(aFrameInfo, aError, aFrameInfo.mAddrs.mDestination, /* aIsDataPoll */ false);
    }

    UpdateSendMessage(aError, aFrameInfo.mAddrs.mDestination, neighbor);

exit:
    return;
}

void MeshForwarder::UpdateSendMessage(Error aFrameTxError, Mac::Address &aMacDest, Neighbor *aNeighbor)
{
    Error txError = aFrameTxError;

    VerifyOrExit(mSendMessage != nullptr);

    OT_ASSERT(mSendMessage->IsDirectTransmission());

    if (aFrameTxError != kErrorNone)
    {
        // If the transmission of any fragment frame fails,
        // the overall message transmission is considered
        // as failed

        mSendMessage->SetTxSuccess(false);

#if OPENTHREAD_CONFIG_DROP_MESSAGE_ON_FRAGMENT_TX_FAILURE

        // We set the NextOffset to end of message to avoid sending
        // any remaining fragments in the message.

        mMessageNextOffset = mSendMessage->GetLength();
#endif
    }

    if (mMessageNextOffset < mSendMessage->GetLength())
    {
        mSendMessage->SetOffset(mMessageNextOffset);
        ExitNow();
    }

    txError = aFrameTxError;

    if (aNeighbor != nullptr)
    {
        aNeighbor->GetLinkInfo().AddMessageTxStatus(mSendMessage->GetTxSuccess());
    }

#if !OPENTHREAD_CONFIG_DROP_MESSAGE_ON_FRAGMENT_TX_FAILURE

    // When `CONFIG_DROP_MESSAGE_ON_FRAGMENT_TX_FAILURE` is
    // disabled, all fragment frames of a larger message are
    // sent even if the transmission of an earlier fragment fail.
    // Note that `GetTxSuccess() tracks the tx success of the
    // entire message, while `aFrameTxError` represents the error
    // status of the last fragment frame transmission.

    if (!mSendMessage->GetTxSuccess() && (txError == kErrorNone))
    {
        txError = kErrorFailed;
    }
#endif

#if OPENTHREAD_CONFIG_HISTORY_TRACKER_ENABLE
    Get<HistoryTracker::Local>().RecordTxMessage(*mSendMessage, aMacDest, mSendMessage->GetTxSuccess());
#endif

    FinalizeDirectTxAndRemoveMessageIfNoPendingTx(*mSendMessage, txError, kMessageTransmit, &aMacDest);

exit:
    mScheduleTransmissionTask.Post();
}

void MeshForwarder::FinalizeDirectTxAndRemoveMessageIfNoPendingTx(Message      &aMessage,
                                                                  Error         aError,
                                                                  MessageAction aAction)
{
    FinalizeDirectTxAndRemoveMessageIfNoPendingTx(aMessage, aError, aAction, nullptr);
}

void MeshForwarder::FinalizeDirectTxAndRemoveMessageIfNoPendingTx(Message            &aMessage,
                                                                  Error               aError,
                                                                  MessageAction       aAction,
                                                                  const Mac::Address *aMacDest)
{
    // Finalizes the direct transmission of `aMessage` and removes it
    // from the send queue if it has no remaining pending transmissions
    // (direct or indirect). This can be triggered by successful
    // delivery (all fragments reaching the destination), failure of
    // any fragment, queue management dropping the message, or eviction
    // of the message to accommodate higher priority messages.

    VerifyOrExit(aMessage.IsDirectTransmission());

    aMessage.ClearDirectTransmission();

#if OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE
    // Clones of an IPv6 fragment (e.g. MPL buffered copies) keep the sub-type but have no
    // parent, so they are finalized like any other message.
    if ((aMessage.GetSubType() == Message::kSubTypeIp6Fragment) && (aMessage.GetFragmentParent() != nullptr))
    {
        if (aError != kErrorNone)
        {
            aMessage.SetTxSuccess(false);
        }

#if OPENTHREAD_FTD
        // If this fragment is also pending indirect transmission to sleepy children, wait for all of
        // those transmissions to finish before advancing the parent fragmentation chain.
        if ((aError != kErrorNone) || aMessage.GetIndirectTxChildMask().IsEmpty())
#endif
        {
            Get<Ip6::Fragments>().HandleIpFragmentTxDone(aMessage, aError);
        }

        ExitNow();
    }
#endif

    aMessage.SetOffset(0);

    if (aError != kErrorNone)
    {
        aMessage.SetTxSuccess(false);
    }

    mCounters.UpdateOnTxDone(aMessage, aMessage.GetTxSuccess());

    if (mSendMessage == &aMessage)
    {
        mSendMessage       = nullptr;
        mMessageNextOffset = 0;
    }

    LogMessage(aAction, aMessage, aError, aMacDest);

    aMessage.InvokeTxCallback(aError);

exit:
    RemoveMessageIfNoPendingTx(aMessage);
}

void MeshForwarder::RemoveMessageIfNoPendingTx(Message &aMessage)
{
#if OPENTHREAD_FTD
    VerifyOrExit(!aMessage.IsDirectTransmission() && !aMessage.IsIndirectTransmission());
#else
    VerifyOrExit(!aMessage.IsDirectTransmission());
#endif

    mSendQueue.DequeueAndFree(aMessage);

exit:
    return;
}

Error MeshForwarder::RxInfo::ParseIp6Headers(void)
{
    Error error = kErrorNone;

    VerifyOrExit(!mParsedIp6Headers);
    SuccessOrExit(error = mIp6Headers.DecompressFrom(mFrameData, mMacAddrs, GetInstance()));
    mParsedIp6Headers = true;

exit:
    return error;
}

void MeshForwarder::HandleReceivedFrame(Mac::RxFrame::ParseInfo &aFrameInfo)
{
    Error  error = kErrorNone;
    RxInfo rxInfo(GetInstance());

    VerifyOrExit(mEnabled, error = kErrorInvalidState);

    rxInfo.mFrameData = aFrameInfo.mPayload;
    rxInfo.mMacAddrs  = aFrameInfo.mAddrs;

    rxInfo.mLinkInfo.SetFrom(aFrameInfo);

    Get<SupervisionListener>().UpdateOnReceive(rxInfo.mMacAddrs.mSource, rxInfo.IsLinkSecurityEnabled());

    if (Lowpan::MeshHeader::IsMeshHeader(rxInfo.mFrameData))
    {
#if OPENTHREAD_FTD
        HandleMesh(rxInfo);
#endif
    }
    else if (Lowpan::FragmentHeader::IsFragmentHeader(rxInfo.mFrameData))
    {
        HandleFragment(rxInfo);
    }
    else if (Lowpan::Lowpan::IsLowpanHc(rxInfo.mFrameData))
    {
        HandleLowpanHc(rxInfo);
    }
    else
    {
        VerifyOrExit(rxInfo.mFrameData.GetLength() == 0, error = kErrorNotLowpanDataFrame);

        LogFrame("Received empty payload frame", aFrameInfo, kErrorNone);
    }

exit:

    if (error != kErrorNone)
    {
        LogFrame("Dropping rx frame", aFrameInfo, error);
    }
}

bool MeshForwarder::ReassemblySourcesMatch(const Mac::Address &aFirstSource, const Mac::Address &aSource) const
{
    bool                matches = false;
    const Mac::Address *shortSource;
    const Mac::Address *extendedSource;
    const Neighbor     *neighbor = nullptr;

    VerifyOrExit(!aFirstSource.IsNone() && !aSource.IsNone());

    if (aFirstSource == aSource)
    {
        ExitNow(matches = true);
    }

    VerifyOrExit(aFirstSource.GetType() != aSource.GetType());

    // A direct neighbor can legitimately switch between extended and short source addressing during attach.
    // Treat the two forms as the same identity only when the short address resolves to the extended address.
    shortSource    = aFirstSource.IsShort() ? &aFirstSource : &aSource;
    extendedSource = aFirstSource.IsExtended() ? &aFirstSource : &aSource;
    neighbor       = Get<NeighborTable>().FindNeighbor(shortSource->GetShort(), Neighbor::kInStateAnyExceptInvalid);

    VerifyOrExit(neighbor != nullptr);
    matches = (neighbor->GetExtAddress() == extendedSource->GetExtended());

exit:
    return matches;
}

void MeshForwarder::RemoveReassemblyMetadata(Message &aMessage)
{
    ReassemblyMetadata metadata;

    metadata.RemoveFrom(aMessage);
}

void MeshForwarder::HandleFragment(RxInfo &aRxInfo)
{
    Error                  error = kErrorNone;
    Lowpan::FragmentHeader fragmentHeader;
    Message               *message = nullptr;
    ReassemblyMetadata     metadata;

    VerifyOrExit(!aRxInfo.GetSrcAddr().IsNone(), error = kErrorDrop);
    SuccessOrExit(error = fragmentHeader.ParseFrom(aRxInfo.mFrameData));

#if OPENTHREAD_CONFIG_MULTI_RADIO

    if (aRxInfo.IsLinkSecurityEnabled())
    {
        Neighbor *neighbor =
            Get<NeighborTable>().FindNeighbor(aRxInfo.GetSrcAddr(), Neighbor::kInStateAnyExceptInvalid);

        if ((neighbor != nullptr) && (fragmentHeader.GetDatagramOffset() == 0))
        {
            VerifyOrExit(!neighbor->IsRxFragmentTagDuplicate(fragmentHeader.GetDatagramTag()),
                         error = kErrorDuplicated);
        }

        // Duplication suppression for a "next fragment" is handled
        // by the code below where the datagram offset is
        // checked against the offset of the corresponding message
        // (same datagram tag and size) in Reassembly List. Note
        // that if there is no matching message in the Reassembly
        // List (e.g., in case the message is already fully
        // assembled) the received "next fragment" frame would be
        // dropped.
    }

#endif // OPENTHREAD_CONFIG_MULTI_RADIO

    if (fragmentHeader.GetDatagramOffset() == 0)
    {
        uint16_t          datagramSize = fragmentHeader.GetDatagramSize();
        OwnedPtr<Message> newMessage;

#if OPENTHREAD_FTD
        UpdateEidRlocCacheAndStaleChild(aRxInfo);
#endif

        SuccessOrExit(error = FrameToMessage(aRxInfo, datagramSize, newMessage));

        VerifyOrExit(datagramSize >= newMessage->GetLength(), error = kErrorParse);
        SuccessOrExit(error = newMessage->SetLength(datagramSize));

        newMessage->SetDatagramTag(fragmentHeader.GetDatagramTag());
        newMessage->SetTimestampToNow();
        newMessage->UpdateLinkInfoFrom(aRxInfo.mLinkInfo);

        SuccessOrExit(error = Get<Ip6::Filter>().Apply(*newMessage));

#if OPENTHREAD_FTD
        CheckReachabilityToSendIcmpError(*newMessage, aRxInfo.mMacAddrs);
#endif

        // Allow re-assembly of only one message at a time on a SED by clearing
        // any remaining fragments in reassembly list upon receiving of a new
        // (secure) first fragment.

        if (!GetRxOnWhenIdle() && newMessage->IsLinkSecurityEnabled())
        {
            ClearReassemblyList();
        }

        metadata.mDatagramSize = datagramSize;
        metadata.mSource       = aRxInfo.GetSrcAddr();

        SuccessOrExit(error = metadata.AppendTo(*newMessage));

        message = newMessage.Release();
        mReassemblyList.Enqueue(*message);

        Get<TimeTicker>().RegisterReceiver(TimeTicker::kMeshForwarder);
    }
    else // Received frame is a "next fragment".
    {
        for (Message &msg : mReassemblyList)
        {
            metadata.ReadFrom(msg);

            // Security Check: only consider reassembly buffers that had the same Security Enabled setting.
            if (metadata.mDatagramSize == fragmentHeader.GetDatagramSize() &&
                msg.GetDatagramTag() == fragmentHeader.GetDatagramTag() &&
                ReassemblySourcesMatch(metadata.mSource, aRxInfo.GetSrcAddr()) &&
                msg.GetOffset() == fragmentHeader.GetDatagramOffset() &&
                msg.GetOffset() + aRxInfo.mFrameData.GetLength() <= metadata.mDatagramSize &&
                msg.IsLinkSecurityEnabled() == aRxInfo.IsLinkSecurityEnabled())
            {
                message = &msg;
                break;
            }
        }

        // For a sleepy-end-device, if we receive a new (secure) next fragment
        // with a non-matching fragmentation offset or tag, it indicates that
        // we have either missed a fragment, or the parent has moved to a new
        // message with a new tag. In either case, we can safely clear any
        // remaining fragments stored in the reassembly list.

        if (!GetRxOnWhenIdle() && (message == nullptr) && aRxInfo.IsLinkSecurityEnabled())
        {
            ClearReassemblyList();
        }

        VerifyOrExit(message != nullptr, error = kErrorDrop);

        message->WriteData(message->GetOffset(), aRxInfo.mFrameData);
        message->MoveOffset(aRxInfo.mFrameData.GetLength());
        message->AddRss(aRxInfo.mLinkInfo.GetRss());
        message->AddLqi(aRxInfo.mLinkInfo.GetLqi());
        message->SetTimestampToNow();
    }

exit:

    if (error == kErrorNone)
    {
        if (message->GetOffset() == metadata.mDatagramSize)
        {
            RemoveReassemblyMetadata(*message);
            mReassemblyList.Dequeue(*message);
            IgnoreError(HandleDatagram(OwnedPtr<Message>(message), aRxInfo.GetSrcAddr()));
        }
    }
    else
    {
        LogFragmentFrameDrop(error, aRxInfo, fragmentHeader);
    }
}

void MeshForwarder::ClearReassemblyList(void)
{
    for (Message &message : mReassemblyList)
    {
        RemoveReassemblyMetadata(message);
        LogMessage(kMessageReassemblyDrop, message, kErrorNoFrameReceived);
        mCounters.UpdateOnDrop(message);
        mReassemblyList.DequeueAndFree(message);
    }
}

Error MeshForwarder::RemoveUnsecureReassemblyMessage(void)
{
    Error error = kErrorNotFound;

    for (Message &message : mReassemblyList)
    {
        if (!message.IsLinkSecurityEnabled())
        {
            RemoveReassemblyMetadata(message);
            LogMessage(kMessageReassemblyDrop, message, kErrorNoBufs);
            mCounters.UpdateOnDrop(message);
            mReassemblyList.DequeueAndFree(message);
            ExitNow(error = kErrorNone);
        }
    }

exit:
    return error;
}

void MeshForwarder::HandleTimeTick(void)
{
    bool continueRxingTicks = false;

#if OPENTHREAD_FTD
    continueRxingTicks = UpdateFwdFrameInfoArrayOnTimeTick();
#endif

    continueRxingTicks = UpdateReassemblyList() || continueRxingTicks;

    if (!continueRxingTicks)
    {
        Get<TimeTicker>().UnregisterReceiver(TimeTicker::kMeshForwarder);
    }
}

bool MeshForwarder::UpdateReassemblyList(void)
{
    TimeMilli now = TimerMilli::GetNow();

    for (Message &message : mReassemblyList)
    {
        if (now - message.GetTimestamp() >= TimeMilli::SecToMsec(kReassemblyTimeout))
        {
            RemoveReassemblyMetadata(message);
            LogMessage(kMessageReassemblyDrop, message, kErrorReassemblyTimeout);
            mCounters.UpdateOnDrop(message);
            mReassemblyList.DequeueAndFree(message);
        }
    }

    return mReassemblyList.GetHead() != nullptr;
}

Error MeshForwarder::FrameToMessage(RxInfo &aRxInfo, uint16_t aDatagramSize, OwnedPtr<Message> &aMessage)
{
    Error             error     = kErrorNone;
    FrameData         frameData = aRxInfo.mFrameData;
    Message::Priority priority;
    OwnedPtr<Message> message;

    SuccessOrExit(error = GetFramePriority(aRxInfo, priority));

    SuccessOrExit(error = Get<MessagePool>().Allocate(Message::kTypeIp6, /* aReserveHeader */ 0,
                                                      Message::Settings(priority), message));

    SuccessOrExit(error = Get<Lowpan::Lowpan>().Decompress(*message, aRxInfo.mMacAddrs, frameData, aDatagramSize));

    SuccessOrExit(error = message->AppendData(frameData));
    message->MoveOffset(frameData.GetLength());

    aMessage = message.PassOwnership();

exit:
    return error;
}

void MeshForwarder::HandleLowpanHc(RxInfo &aRxInfo)
{
    Error             error = kErrorNone;
    OwnedPtr<Message> message;

#if OPENTHREAD_FTD
    UpdateEidRlocCacheAndStaleChild(aRxInfo);
#endif

    SuccessOrExit(error = FrameToMessage(aRxInfo, 0, message));

    message->UpdateLinkInfoFrom(aRxInfo.mLinkInfo);

    SuccessOrExit(error = Get<Ip6::Filter>().Apply(*message));

#if OPENTHREAD_FTD
    CheckReachabilityToSendIcmpError(*message, aRxInfo.mMacAddrs);
#endif

exit:

    if (error == kErrorNone)
    {
        IgnoreError(HandleDatagram(message.PassOwnership(), aRxInfo.GetSrcAddr()));
    }
    else
    {
        LogLowpanHcFrameDrop(error, aRxInfo);
    }
}

Error MeshForwarder::HandleDatagram(OwnedPtr<Message> aMessage, const Mac::Address &aMacSource)
{
#if OPENTHREAD_CONFIG_HISTORY_TRACKER_ENABLE
    Get<HistoryTracker::Local>().RecordRxMessage(*aMessage, aMacSource);
#endif

    LogMessage(kMessageReceive, *aMessage, kErrorNone, &aMacSource);

    mCounters.UpdateOnRx(*aMessage);

    aMessage->SetOrigin(Message::kOriginThreadNetif);

    return Get<Ip6::Ip6>().HandleDatagram(aMessage.PassOwnership());
}

Error MeshForwarder::GetFramePriority(RxInfo &aRxInfo, Message::Priority &aPriority)
{
    Error error = kErrorNone;

    SuccessOrExit(error = aRxInfo.ParseIp6Headers());

    aPriority = Ip6::Ip6::DscpToPriority(aRxInfo.mIp6Headers.GetIp6Header().GetDscp());

    // Only ICMPv6 error messages are prioritized.
    if (aRxInfo.mIp6Headers.IsIcmp6() && aRxInfo.mIp6Headers.GetIcmpHeader().IsError())
    {
        aPriority = Message::kPriorityNet;
    }

    if (aRxInfo.mIp6Headers.IsUdp())
    {
        uint16_t destPort = aRxInfo.mIp6Headers.GetUdpHeader().GetDestinationPort();

        if (destPort == Mle::kUdpPort)
        {
            aPriority = Message::kPriorityNet;
        }
        else if (Get<Tmf::Agent>().IsTmfMessage(aRxInfo.mIp6Headers.GetSourceAddress(),
                                                aRxInfo.mIp6Headers.GetDestinationAddress(), destPort))
        {
            aPriority = Tmf::Agent::DscpToPriority(aRxInfo.mIp6Headers.GetIp6Header().GetDscp());
        }
    }

exit:
    return error;
}

#if OPENTHREAD_CONFIG_REFERENCE_DEVICE_ENABLE
Error MeshForwarder::SendEmptyMessage(void)
{
    Error             error = kErrorNone;
    OwnedPtr<Message> messagePtr;

    VerifyOrExit(mEnabled && !Get<Mac::Mac>().GetRxOnWhenIdle() &&
                     Get<Mle::Mle>().GetParent().IsStateValidOrRestoring(),
                 error = kErrorInvalidState);

    SuccessOrExit(error = Get<MessagePool>().Allocate(Message::kTypeMacEmptyData, messagePtr));

    SendMessage(messagePtr.PassOwnership());

exit:
    LogDebg("Send empty message, error:%s", ErrorToString(error));
    return error;
}
#endif

//- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
// Log methods

// LCOV_EXCL_START

#if OT_SHOULD_LOG_AT(OT_LOG_LEVEL_NOTE)

const char *MeshForwarder::MessageActionToString(MessageAction aAction, Error aError)
{
#define MessageActionMapList(_)                              \
    _(kMessageReceive, "Received")                           \
    _(kMessageTransmit, "Sent")                              \
    _(kMessagePrepareIndirect, "Prepping indir tx")          \
    _(kMessageDrop, "Dropping")                              \
    _(kMessageReassemblyDrop, "Dropping (reassembly queue)") \
    _(kMessageEvict, "Evicting (no msg buff)")               \
    _(kMessageFullQueueEvict, "Evicting (dir queue full)")   \
    _(kMessageFullQueueDrop, "Dropping (dir queue full)")    \
    QueueMgmntMessageActionMapList(_)

#if OPENTHREAD_CONFIG_DELAY_AWARE_QUEUE_MANAGEMENT_ENABLE
#define QueueMgmntMessageActionMapList(_) \
    _(kMessageMarkEcn, "Marked ECN")      \
    _(kMessageQueueMgmtDrop, "Dropping (queue mgmt)")
#else
#define QueueMgmntMessageActionMapList(_)
#endif

    DefineEnumStringArray(MessageActionMapList);

    const char *string = kStrings[aAction];

    if ((aAction == kMessageTransmit) && (aError != kErrorNone))
    {
        string = "Failed to send";
    }

    return string;
}

const char *MeshForwarder::MessagePriorityToString(const Message &aMessage)
{
    return Message::PriorityToString(aMessage.GetPriority());
}

#if OPENTHREAD_CONFIG_LOG_SRC_DST_IP_ADDRESSES

void MeshForwarder::LogIp6SourceDestAddresses(const Ip6::Headers &aHeaders, LogLevel aLogLevel)
{
    LogIp6AddressAndPort("src", aHeaders.GetSourceAddress(), aHeaders.GetSourcePort(), aLogLevel);
    LogIp6AddressAndPort("dst", aHeaders.GetDestinationAddress(), aHeaders.GetDestinationPort(), aLogLevel);
}

void MeshForwarder::LogIp6AddressAndPort(const char         *aLabel,
                                         const Ip6::Address &aAddress,
                                         uint16_t            aPort,
                                         LogLevel            aLogLevel)
{
    Ip6::SockAddr::InfoString string;

    string.Append("[%s]", aAddress.ToString().AsCString());

    if (aPort != 0)
    {
        string.Append(":%u", aPort);
    }

    LogAt(aLogLevel, "    %s:%s", aLabel, string.AsCString());
}

#else

void MeshForwarder::LogIp6SourceDestAddresses(const Ip6::Headers &, LogLevel) {}

#endif // #if OPENTHREAD_CONFIG_LOG_SRC_DST_IP_ADDRESSES

void MeshForwarder::LogIp6Message(MessageAction       aAction,
                                  const Message      &aMessage,
                                  const Mac::Address *aMacAddress,
                                  Error               aError,
                                  LogLevel            aLogLevel)
{
    Ip6::Headers              headers;
    String<kMaxLogStringSize> string;

    SuccessOrExit(headers.ParseFrom(aMessage));

    string.Append("%s IPv6 %s msg, len:%u, chksum:%04x, ecn:%s, ", MessageActionToString(aAction, aError),
                  Ip6::Ip6::IpProtoToString(headers.GetIpProto()), aMessage.GetLength(), headers.GetChecksum(),
                  Ip6::Ip6::EcnToString(headers.GetEcn()));

    AppendMacAddrToLogString(string, aAction, aMacAddress);
    AppendSecErrorPrioRssRadioLabelsToLogString(string, aAction, aMessage, aError);

    LogAt(aLogLevel, "%s", string.AsCString());

    if (aAction != kMessagePrepareIndirect)
    {
        LogIp6SourceDestAddresses(headers, aLogLevel);
    }

exit:
    return;
}

void MeshForwarder::AppendMacAddrToLogString(StringWriter       &aString,
                                             MessageAction       aAction,
                                             const Mac::Address *aMacAddress)
{
    VerifyOrExit(aMacAddress != nullptr);

    if (aAction == kMessageReceive)
    {
        aString.Append("from:");
    }
    else
    {
        aString.Append("to:");
    }

    aString.Append("%s, ", aMacAddress->ToString().AsCString());

exit:
    return;
}

void MeshForwarder::AppendSecErrorPrioRssRadioLabelsToLogString(StringWriter  &aString,
                                                                MessageAction  aAction,
                                                                const Message &aMessage,
                                                                Error          aError)
{
    aString.Append("sec:%s, ", ToYesNo(aMessage.IsLinkSecurityEnabled()));

    if (aError != kErrorNone)
    {
        aString.Append("error:%s, ", ErrorToString(aError));
    }

    aString.Append("prio:%s", MessagePriorityToString(aMessage));

    if ((aAction == kMessageReceive) || (aAction == kMessageReassemblyDrop))
    {
        aString.Append(", rss:%s", aMessage.GetRssAverager().ToString().AsCString());
    }

#if OPENTHREAD_CONFIG_MULTI_RADIO
    aString.Append(", radio:%s", aMessage.IsRadioTypeSet() ? Radio::TypeToString(aMessage.GetRadioType()) : "all");
#endif
}

void MeshForwarder::LogMessage(MessageAction aAction, const Message &aMessage)
{
    LogMessage(aAction, aMessage, kErrorNone);
}

void MeshForwarder::LogMessage(MessageAction aAction, const Message &aMessage, Error aError)
{
    LogMessage(aAction, aMessage, aError, nullptr);
}

void MeshForwarder::LogMessage(MessageAction       aAction,
                               const Message      &aMessage,
                               Error               aError,
                               const Mac::Address *aMacAddress)

{
    LogLevel logLevel = kLogLevelInfo;

    switch (aAction)
    {
    case kMessageReceive:
    case kMessageTransmit:
    case kMessagePrepareIndirect:
#if OPENTHREAD_CONFIG_DELAY_AWARE_QUEUE_MANAGEMENT_ENABLE
    case kMessageMarkEcn:
#endif
        logLevel = (aError == kErrorNone) ? kLogLevelInfo : kLogLevelNote;
        break;

    case kMessageDrop:
    case kMessageReassemblyDrop:
    case kMessageFullQueueDrop:
    case kMessageEvict:
    case kMessageFullQueueEvict:
#if OPENTHREAD_CONFIG_DELAY_AWARE_QUEUE_MANAGEMENT_ENABLE
    case kMessageQueueMgmtDrop:
#endif
        // default kLogLevelInfo for dropped message
        break;
    }

    VerifyOrExit(GetInstance().GetLogLevel() >= logLevel);

    switch (aMessage.GetType())
    {
    case Message::kTypeIp6:
        LogIp6Message(aAction, aMessage, aMacAddress, aError, logLevel);
        break;

#if OPENTHREAD_FTD
    case Message::kType6lowpan:
        LogMeshMessage(aAction, aMessage, aMacAddress, aError, logLevel);
        break;
#endif

    default:
        break;
    }

exit:
    return;
}

#else // #if OT_SHOULD_LOG_AT(OT_LOG_LEVEL_NOTE)

void MeshForwarder::LogMessage(MessageAction, const Message &) {}

void MeshForwarder::LogMessage(MessageAction, const Message &, Error) {}

void MeshForwarder::LogMessage(MessageAction, const Message &, Error, const Mac::Address *) {}

#endif // #if OT_SHOULD_LOG_AT(OT_LOG_LEVEL_NOTE)

#if OT_SHOULD_LOG_AT(OT_LOG_LEVEL_INFO)

void MeshForwarder::LogFrame(const char *aActionText, const Mac::Frame::ParseInfo &aFrameInfo, Error aError)
{
    if (aError != kErrorNone)
    {
        LogInfo("%s, aError:%s, %s", aActionText, ErrorToString(aError), aFrameInfo.ToInfoString().AsCString());
    }
    else
    {
        LogInfo("%s, %s", aActionText, aFrameInfo.ToInfoString().AsCString());
    }
}

void MeshForwarder::LogFragmentFrameDrop(Error                         aError,
                                         const RxInfo                 &aRxInfo,
                                         const Lowpan::FragmentHeader &aFragmentHeader)
{
    LogInfo("Dropping rx frag frame, error:%s, %s, tag:%d, offset:%d, dglen:%d", ErrorToString(aError),
            aRxInfo.ToString().AsCString(), aFragmentHeader.GetDatagramTag(), aFragmentHeader.GetDatagramOffset(),
            aFragmentHeader.GetDatagramSize());
}

void MeshForwarder::LogLowpanHcFrameDrop(Error aError, const RxInfo &aRxInfo)
{
    LogInfo("Dropping rx lowpan HC frame, error:%s, %s", ErrorToString(aError), aRxInfo.ToString().AsCString());
}

MeshForwarder::RxInfo::InfoString MeshForwarder::RxInfo::ToString(void) const
{
    InfoString string;

    string.Append("len:%d, src:%s, dst:%s, sec:%s", mFrameData.GetLength(), GetSrcAddr().ToString().AsCString(),
                  GetDstAddr().ToString().AsCString(), ToYesNo(IsLinkSecurityEnabled()));

    return string;
}

#else // #if OT_SHOULD_LOG_AT(OT_LOG_LEVEL_INFO)

void MeshForwarder::LogFrame(const char *, const Mac::Frame::ParseInfo &, Error) {}

void MeshForwarder::LogFragmentFrameDrop(Error, const RxInfo &, const Lowpan::FragmentHeader &) {}

void MeshForwarder::LogLowpanHcFrameDrop(Error, const RxInfo &) {}

#endif // #if OT_SHOULD_LOG_AT(OT_LOG_LEVEL_INFO)

// LCOV_EXCL_STOP

} // namespace ot
