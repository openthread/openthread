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
 *   This file implements IPv6 packet fragmentation and reassembly.
 */

#include "ip6_fragments.hpp"

#include "common/code_utils.hpp"
#include "common/log.hpp"
#include "common/owned_ptr.hpp"
#include "common/random.hpp"
#include "common/time_ticker.hpp"
#include "common/timer.hpp"
#include "instance/instance.hpp"
#include "net/ip6.hpp"
#include "net/ip6_headers.hpp"
#include "net/ip6_types.hpp"
#include "thread/mesh_forwarder.hpp"

namespace ot {
namespace Ip6 {

RegisterLogModule("Ip6Frags");

Fragments::Fragments(Instance &aInstance)
    : InstanceLocator(aInstance)
{
}

#if OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE

void Fragments::CompleteIp6FragTx(Message &aParent, Error aError)
{
    // Individual IP fragment messages are excluded from the IPv6 TX counters (see
    // `MeshForwarder::Counters::UpdateOnTxDone()`) to avoid multi-counting a single datagram. Account for the
    // fragmented datagram exactly once here, on the parent, mirroring what `MeshForwarder::FinalizeMessageDirectTx()`
    // does for a non-fragmented message.
    Get<MeshForwarder>().mCounters.UpdateOnTxDone(aParent, /* aTxSuccess */ aError == kErrorNone);

    aParent.ClearIp6FragTxState();
    aParent.InvokeTxCallback(aError);
    aParent.Free();
}

Error Fragments::SendIpFragment(Message &aParent)
{
    Error             error = kErrorNone;
    Header            header;
    FragmentHeader    fragmentHeader;
    OwnedPtr<Message> fragment;
    uint16_t          payloadFragment = 0;
    uint16_t          fragByteOffset  = 0;
    uint16_t          payloadLeft     = 0;
    uint16_t          maxPayloadFragment;

    // The unfragmentable part (the IPv6 header plus any extension headers already written before the
    // Fragment header) plus the `FragmentHeader` itself must fit within `kMinimalMtu`, otherwise the
    // subtraction below would underflow and the datagram cannot be fragmented.
    VerifyOrExit(aParent.GetOffset() + sizeof(fragmentHeader) < kMinimalMtu, error = kErrorNoBufs);

    maxPayloadFragment =
        FragmentHeader::MakeDivisibleByEight(kMinimalMtu - aParent.GetOffset() - sizeof(fragmentHeader));
    VerifyOrExit(maxPayloadFragment > 0, error = kErrorNoBufs);

    fragByteOffset = aParent.GetIp6FragNextOffset();
    payloadLeft    = aParent.GetLength() - aParent.GetOffset() - fragByteOffset;

    VerifyOrExit(payloadLeft != 0, error = kErrorInvalidState);

    SuccessOrExit(error = aParent.Read(0, header));

    // When the datagram has no unfragmentable extension header (the common case), the Fragment
    // Header is inserted directly after the fixed IPv6 header, so the header's own Next Header
    // must point to it. Otherwise, the header's Next Header must be left untouched: it already
    // correctly points to the first unfragmentable extension header (e.g. `kProtoHopOpts`), and
    // it is instead that extension header's own Next Header field which must be redirected to the
    // Fragment Header below (see the copy of the unfragmentable part further down).
    if (aParent.GetOffset() == sizeof(header))
    {
        header.SetNextHeader(kProtoFragment);
    }

    fragmentHeader.Init();
    fragmentHeader.SetIdentification(aParent.GetIp6FragIdentification());
    fragmentHeader.SetNextHeader(aParent.GetIp6FragIpProto());
    fragmentHeader.SetOffset(FragmentHeader::BytesToFragmentOffset(fragByteOffset));

    if (payloadLeft < maxPayloadFragment)
    {
        fragmentHeader.ClearMoreFlag();
        payloadFragment = payloadLeft;
    }
    else
    {
        fragmentHeader.SetMoreFlag();
        payloadFragment = maxPayloadFragment;
    }

    SuccessOrExit(error = Get<Ip6>().NewMessage(fragment));
    IgnoreError(fragment->SetPriority(aParent.GetPriority()));
    fragment->SetLoopbackToHostAllowed(aParent.IsLoopbackToHostAllowed());
    fragment->SetOrigin(aParent.GetOrigin());
    fragment->SetLinkSecurityEnabled(aParent.IsLinkSecurityEnabled());
    SuccessOrExit(error = fragment->SetLength(aParent.GetOffset() + sizeof(fragmentHeader) + payloadFragment));

    // The IPv6 Payload Length covers everything after the fixed 40-byte header, i.e., any
    // unfragmentable extension headers copied into this fragment (see below) in addition to the
    // Fragment Header and its payload.
    header.SetPayloadLength(static_cast<uint16_t>(aParent.GetOffset() - sizeof(header)) + sizeof(fragmentHeader) +
                            payloadFragment);
    fragment->Write(0, header);

    // The unfragmentable part of the datagram (any extension headers written before the Fragment
    // header) must be copied into every IP fragment, not just carried once by the parent. `header`
    // above only covers the fixed 40-byte IPv6 header, so copy the remaining unfragmentable bytes
    // (if any) from the parent as well.
    if (aParent.GetOffset() > sizeof(header))
    {
        ExtensionHeader lastExtHeader;

        fragment->WriteBytesFromMessage(
            /* aWriteOffset */ sizeof(header), aParent,
            /* aReadOffset */ sizeof(header),
            /* aLength */ aParent.GetOffset() - sizeof(header));

        // The copied bytes still carry the original chain's Next Header (e.g. pointing to the
        // upper-layer protocol). Redirect the last unfragmentable extension header's Next Header
        // to the Fragment Header being inserted below. At most a single Hop-by-Hop Options header
        // is placed in the unfragmentable part, so it is also the last (and only) one.
        IgnoreError(fragment->Read(sizeof(header), lastExtHeader));
        lastExtHeader.SetNextHeader(kProtoFragment);
        fragment->Write(sizeof(header), lastExtHeader);
    }

    fragment->SetOffset(aParent.GetOffset());
    fragment->Write(aParent.GetOffset(), fragmentHeader);

    fragment->WriteBytesFromMessage(
        /* aWriteOffset */ aParent.GetOffset() + sizeof(fragmentHeader), aParent,
        /* aReadOffset */ aParent.GetOffset() + fragByteOffset,
        /* aLength */ payloadFragment);

    // Each IP fragment of a multicast datagram carries its own MPL Option (with its own MPL
    // sequence number) or IP-in-IP encapsulation, so that every fragment can be forwarded
    // individually by MPL forwarders before reassembly at the final destinations.
    SuccessOrExit(error = Get<Ip6>().InsertMplOption(*fragment, header));
    fragment->SetMulticastLoop(aParent.GetMulticastLoop());

    // Link the fragment to its parent only after all fallible steps: freeing a linked fragment
    // aborts (and frees) the parent fragmentation chain (see `Message::Free()`).
    fragment->SetSubType(Message::kSubTypeIp6Fragment);
    fragment->SetFragmentParent(&aParent);
    fragment->SetTxSuccess(true);
    fragment->SetDoNotEvict(true);

    aParent.SetIp6FragNextOffset(fragByteOffset + payloadFragment);

    Get<Ip6>().EnqueueDatagram(*fragment.Release());

    LogInfo("IPv6 fragment %u bytes at offset %u enqueued", payloadFragment, fragByteOffset);

exit:
    return error;
}

Error Fragments::FragmentDatagram(Message &aMessage, uint8_t aIpProto)
{
    Error error = kErrorNone;

    VerifyOrExit(!aMessage.IsIp6FragTxActive(), error = kErrorInvalidState);

    aMessage.SetIp6FragTxActive(true);
    aMessage.SetDoNotEvict(true);
    aMessage.SetIp6FragIdentification(Random::NonCrypto::Generate<uint32_t>());
    aMessage.SetIp6FragIpProto(aIpProto);
    aMessage.SetIp6FragNextOffset(0);

    SuccessOrExit(error = SendIpFragment(aMessage));

exit:
    if (error != kErrorNone)
    {
        if (error == kErrorNoBufs)
        {
            LogWarn("No buffer for Ip6 fragmentation");
        }

        if (aMessage.IsIp6FragTxActive())
        {
            aMessage.ClearIp6FragTxState();
            aMessage.InvokeTxCallback(error);
        }
    }

    return error;
}

void Fragments::HandleIpFragmentTxDone(Message &aFragment, Error aError)
{
    Message *parent = aFragment.GetFragmentParent();

    // Clear the fragment's link to its parent right away: `parent` may be freed below (on completion
    // or failure), and `aFragment` itself is about to be freed by the caller. Clearing this now avoids
    // leaving a dangling pointer around in case this function is ever (mistakenly) invoked again for the
    // same fragment.
    aFragment.SetFragmentParent(nullptr);

    VerifyOrExit(parent != nullptr);
    VerifyOrExit(parent->IsIp6FragTxActive());

    if (aError == kErrorNone && !aFragment.GetTxSuccess())
    {
        aError = kErrorFailed;
    }

    if (aError != kErrorNone)
    {
        LogInfo("IPv6 fragment tx failed (%s)", ErrorToString(aError));
        CompleteIp6FragTx(*parent, aError);
        ExitNow();
    }

    // `GetIp6FragNextOffset()` was already advanced past the just transmitted fragment's payload
    // when it was built (see `SendIpFragment()`). The fragment's own length cannot be used to
    // derive this, as it may have grown by an MPL Option or IP-in-IP encapsulation.
    if (parent->GetIp6FragNextOffset() < parent->GetLength() - parent->GetOffset())
    {
        if (SendIpFragment(*parent) != kErrorNone)
        {
            CompleteIp6FragTx(*parent, kErrorNoBufs);
        }

        ExitNow();
    }

    LogDebg("IPv6 fragmentation complete");
    CompleteIp6FragTx(*parent, kErrorNone);

exit:
    return;
}

void Fragments::HandleInterfaceDown(void)
{
    Message *fragment;

    do
    {
        fragment = nullptr;

        for (Message &message : Get<Ip6>().mSendQueue)
        {
            if ((message.GetSubType() == Message::kSubTypeIp6Fragment) && (message.GetFragmentParent() != nullptr))
            {
                fragment = &message;
                break;
            }
        }

        if (fragment != nullptr)
        {
            Get<Ip6>().mSendQueue.Dequeue(*fragment);
            HandleIpFragmentTxDone(*fragment, kErrorDrop);
            fragment->Free();
        }
    } while (fragment != nullptr);
}

Error Fragments::HandleFragment(Message &aMessage, bool &aReceive, bool &aForwardHost)
{
    Error          error = kErrorNone;
    Header         header, headerBuffer;
    FragmentHeader fragmentHeader;
    ThreadLinkInfo linkInfo;
    Message       *message         = nullptr;
    uint16_t       offset          = 0;
    uint16_t       payloadFragment = 0;
    bool           isFragmented    = true;

    SuccessOrExit(error = aMessage.Read(0, header));
    SuccessOrExit(error = aMessage.Read(aMessage.GetOffset(), fragmentHeader));

    if (fragmentHeader.GetOffset() == 0 && !fragmentHeader.IsMoreFlagSet())
    {
        isFragmented = false;
        aMessage.MoveOffset(sizeof(fragmentHeader));
        ExitNow();
    }

    for (Message &msg : mReassemblyList)
    {
        SuccessOrExit(error = msg.Read(0, headerBuffer));

        if (msg.GetDatagramTag() == fragmentHeader.GetIdentification() &&
            headerBuffer.GetSource() == header.GetSource() &&
            headerBuffer.GetDestination() == header.GetDestination() && msg.GetOrigin() == aMessage.GetOrigin() &&
            msg.IsLinkSecurityEnabled() == aMessage.IsLinkSecurityEnabled())
        {
            message = &msg;
            break;
        }
    }

    offset          = FragmentHeader::FragmentOffsetToBytes(fragmentHeader.GetOffset());
    payloadFragment = aMessage.GetLength() - aMessage.GetOffset() - sizeof(fragmentHeader);

    LogInfo("Fragment with id %lu received > %u bytes, offset %u", ToUlong(fragmentHeader.GetIdentification()),
            payloadFragment, offset);

    if (offset + payloadFragment + sizeof(Header) > kMaxAssembledDatagramLength)
    {
        LogWarn("Packet too large for fragment buffer");
        ExitNow(error = kErrorNoBufs);
    }

    if (message == nullptr)
    {
        OwnedPtr<Message> newMessage;

        LogDebg("start reassembly");
        VerifyOrExit(offset == 0, error = kErrorDrop);
        SuccessOrExit(error = Get<Ip6>().NewMessage(newMessage));

        newMessage->SetTimestampToNow();
        newMessage->SetOffset(0);
        newMessage->SetDatagramTag(fragmentHeader.GetIdentification());
        newMessage->SetOrigin(aMessage.GetOrigin());
        newMessage->SetLinkSecurityEnabled(aMessage.IsLinkSecurityEnabled());
        newMessage->SetMulticastLoop(aMessage.GetMulticastLoop());

        // The link info (PAN ID, channel, RSS, radio type) of the first
        // fragment, when received over Thread radio, is copied to the
        // reassembled datagram.

        if (aMessage.GetLinkInfo(linkInfo) == kErrorNone)
        {
            newMessage->UpdateLinkInfoFrom(linkInfo);
        }

        header.SetNextHeader(fragmentHeader.GetNextHeader());
        SuccessOrExit(error = newMessage->Append(header));

        message = newMessage.Release();
        mReassemblyList.Enqueue(*message);

        Get<TimeTicker>().RegisterReceiver(TimeTicker::kIp6FragmentReassembler);
    }
    else if (offset < message->GetOffset())
    {
        ExitNow(error = kErrorDrop);
    }
    else if (offset > message->GetOffset())
    {
        // A fragment is missing, so the datagram can never be completed. Abort its reassembly
        // right away (freed under `exit`) instead of waiting for the reassembly timeout.
        LogWarn("Gap in IPv6 reassembly at offset %u (expected %u)", offset, message->GetOffset());
        ExitNow(error = kErrorFailed);
    }

    // increase message buffer if necessary
    if (message->GetLength() < offset + payloadFragment + sizeof(Header))
    {
        SuccessOrExit(error = message->SetLength(offset + payloadFragment + sizeof(Header)));
    }

    // copy the fragment payload into the message buffer
    message->WriteBytesFromMessage(
        /* aWriteOffset */ sizeof(Header) + offset, aMessage,
        /* aReadOffset */ aMessage.GetOffset() + sizeof(fragmentHeader), /* aLength */ payloadFragment);

    message->SetOffset(offset + payloadFragment);

    // check if it is the last frame
    if (!fragmentHeader.IsMoreFlagSet())
    {
        // use the offset value for the whole ip message length
        message->SetOffset(sizeof(Header) + offset + payloadFragment);

        // creates the header for the reassembled ipv6 package
        SuccessOrExit(error = message->Read(0, header));
        header.SetPayloadLength(message->GetLength() - sizeof(Header));
        message->Write(0, header);

        LogDebg("Reassembly complete.");

        mReassemblyList.Dequeue(*message);

        IgnoreError(Get<Ip6>().HandleDatagram(OwnedPtr<Message>(message), /* aIsReassembled */ true));
    }

exit:
    if (error != kErrorDrop && error != kErrorNone && isFragmented)
    {
        if (message != nullptr)
        {
            mReassemblyList.DequeueAndFree(*message);
        }

        LogWarnOnError(error, "reassemble");
    }

    if ((error == kErrorNone) && isFragmented)
    {
        // Payload is queued in the reassembly buffer; suppress local delivery
        // and duplicate host forwarding while letting `HandleDatagram()` still
        // forward multicast fragments when `forwardThread` is set.
        aReceive     = false;
        aForwardHost = false;
    }

    return error;
}

void Fragments::CleanupFragmentationBuffer(void) { mReassemblyList.DequeueAndFreeAll(); }

void Fragments::HandleTimeTick(void)
{
    UpdateReassemblyList();

    if (mReassemblyList.GetHead() == nullptr)
    {
        Get<TimeTicker>().UnregisterReceiver(TimeTicker::kIp6FragmentReassembler);
    }
}

void Fragments::UpdateReassemblyList(void)
{
    TimeMilli now = TimerMilli::GetNow();

    for (Message &message : mReassemblyList)
    {
        if (now - message.GetTimestamp() >= TimeMilli::SecToMsec(kIp6ReassemblyTimeout))
        {
            LogNote("Reassembly timeout.");
            SendIcmpError(message, Icmp6Header::kTypeTimeExceeded, Icmp6Header::kCodeFragmReasTimeEx);

            mReassemblyList.DequeueAndFree(message);
        }
    }
}

void Fragments::SendIcmpError(Message &aMessage, Icmp6Header::Type aIcmpType, Icmp6Header::Code aIcmpCode)
{
    Error       error = kErrorNone;
    Header      header;
    MessageInfo messageInfo;

    SuccessOrExit(error = aMessage.Read(0, header));

    messageInfo.SetPeerAddr(header.GetSource());
    messageInfo.SetSockAddr(header.GetDestination());
    messageInfo.SetHopLimit(header.GetHopLimit());

    error = Get<Icmp>().SendError(aIcmpType, aIcmpCode, messageInfo, aMessage);

exit:
    LogWarnOnError(error, "send ICMP");
    OT_UNUSED_VARIABLE(error);
}

#if OPENTHREAD_CONFIG_REFERENCE_DEVICE_ENABLE
const MessageQueue &Fragments::GetReassemblyQueue(void) const { return mReassemblyList; }
#endif

#else // OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE

Error Fragments::HandleFragment(Message &aMessage, bool &aReceive, bool &aForwardHost)
{
    Error          error;
    FragmentHeader fragmentHeader;

    SuccessOrExit(error = aMessage.Read(aMessage.GetOffset(), fragmentHeader));

    if ((fragmentHeader.GetOffset() == 0) && !fragmentHeader.IsMoreFlagSet())
    {
        aMessage.MoveOffset(sizeof(fragmentHeader));
    }
    else
    {
        aReceive     = false;
        aForwardHost = false;
    }

exit:
    return error;
}

#endif // OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE

} // namespace Ip6
} // namespace ot
