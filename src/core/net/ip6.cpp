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
 *   This file implements IPv6 networking.
 */

#include "ip6.hpp"

#include "instance/instance.hpp"

namespace ot {
namespace Ip6 {

RegisterLogModule("Ip6");

Ip6::Ip6(Instance &aInstance)
    : InstanceLocator(aInstance)
    , mReceiveFilterEnabled(false)
#if OPENTHREAD_CONFIG_REFERENCE_DEVICE_ENABLE
    , mTmfOriginFilterEnabled(true)
#endif
    , mSendQueueTask(aInstance)
    , mIcmp(aInstance)
    , mUdp(aInstance)
    , mMpl(aInstance)
#if OPENTHREAD_CONFIG_TCP_ENABLE
    , mTcp(aInstance)
#endif
{
#if OPENTHREAD_CONFIG_IP6_BR_COUNTERS_ENABLE
    ResetBorderRoutingCounters();
#endif
}

OwnedPtr<Message> Ip6::NewMessageFromData(const uint8_t           *aData,
                                          uint16_t                 aDataLength,
                                          const Message::Settings &aSettings)
{
    OwnedPtr<Message> message;
    Message::Settings settings = aSettings;
    const Header     *header;

    VerifyOrExit((aData != nullptr) && (aDataLength >= sizeof(Header)));

    // Determine priority from IPv6 header
    header = reinterpret_cast<const Header *>(aData);
    VerifyOrExit(header->IsValid());
    VerifyOrExit(sizeof(Header) + header->GetPayloadLength() == aDataLength);
    settings.mPriority = DscpToPriority(header->GetDscp());

    SuccessOrExit(Get<MessagePool>().Allocate(Message::kTypeIp6, /* aReserveHeader */ 0, settings, message));

    VerifyOrExit(message->AppendBytes(aData, aDataLength) == kErrorNone, message.Free());

exit:
    return message;
}

Message::Priority Ip6::DscpToPriority(uint8_t aDscp)
{
    Message::Priority priority;
    uint8_t           cs = aDscp & kDscpCsMask;

    switch (cs)
    {
    case kDscpCs1:
    case kDscpCs2:
        priority = Message::kPriorityLow;
        break;

    case kDscpCs0:
    case kDscpCs3:
        priority = Message::kPriorityNormal;
        break;

    case kDscpCs4:
    case kDscpCs5:
    case kDscpCs6:
    case kDscpCs7:
        priority = Message::kPriorityHigh;
        break;

    default:
        priority = Message::kPriorityNormal;
        break;
    }

    return priority;
}

uint8_t Ip6::PriorityToDscp(Message::Priority aPriority)
{
    uint8_t dscp = kDscpCs0;

    switch (aPriority)
    {
    case Message::kPriorityLow:
        dscp = kDscpCs1;
        break;

    case Message::kPriorityNormal:
    case Message::kPriorityNet:
        dscp = kDscpCs0;
        break;

    case Message::kPriorityHigh:
        dscp = kDscpCs4;
        break;
    }

    return dscp;
}

Error Ip6::AddMplOption(Message &aMessage, Header &aHeader)
{
    Error          error = kErrorNone;
    HopByHopHeader hbhHeader;
    MplOption      mplOption;
    PadOption      padOption;

    hbhHeader.SetNextHeader(aHeader.GetNextHeader());
    hbhHeader.SetLength(0);
    mMpl.InitOption(mplOption, aHeader.GetSource());

    // Check if MPL option may require padding
    if (padOption.InitToPadHeaderWithSize(sizeof(HopByHopHeader) + mplOption.GetSize()) == kErrorNone)
    {
        SuccessOrExit(error = aMessage.PrependBytes(&padOption, padOption.GetSize()));
    }

    SuccessOrExit(error = aMessage.PrependBytes(&mplOption, mplOption.GetSize()));
    SuccessOrExit(error = aMessage.Prepend(hbhHeader));
    aHeader.SetPayloadLength(aHeader.GetPayloadLength() + sizeof(hbhHeader) + sizeof(mplOption));
    aHeader.SetNextHeader(kProtoHopOpts);

exit:
    return error;
}

Error Ip6::PrepareMulticastToLargerThanRealmLocal(Message &aMessage, const Header &aHeader)
{
    Error  error = kErrorNone;
    Header tunnelHeader;

#if OPENTHREAD_FTD
    if (aHeader.GetDestination().IsMulticastLargerThanRealmLocal() &&
        Get<ChildTable>().HasSleepyChildWithAddress(aHeader.GetDestination()))
    {
        OwnedPtr<Message> messageCopy;

        if (aMessage.Clone<kSameReservedHeader>(messageCopy) == kErrorNone)
        {
            EnqueueDatagram(*messageCopy.Release());
        }
        else
        {
            LogWarn("Failed to clone mcast message for indirect tx to sleepy children");
        }
    }
#endif

    // Use IP-in-IP encapsulation (RFC2473) and ALL_MPL_FORWARDERS address.
    tunnelHeader.InitVersionTrafficClassFlow();
    tunnelHeader.SetHopLimit(kDefaultHopLimit);
    tunnelHeader.SetPayloadLength(aHeader.GetPayloadLength() + sizeof(tunnelHeader));
    tunnelHeader.SetSource(Get<Mle::Mle>().GetMeshLocalRloc());
    tunnelHeader.SetDestination(Address::GetRealmLocalAllMplForwarders());
    tunnelHeader.SetNextHeader(kProtoIp6);

    SuccessOrExit(error = AddMplOption(aMessage, tunnelHeader));
    SuccessOrExit(error = aMessage.Prepend(tunnelHeader));

exit:
    return error;
}

Error Ip6::InsertMplOption(Message &aMessage, const Header &aHeader)
{
    Error  error = kErrorNone;
    Header header;

    if (aHeader.GetDestination().IsMulticastLargerThanRealmLocal())
    {
        error = PrepareMulticastToLargerThanRealmLocal(aMessage, aHeader);
        ExitNow();
    }

    VerifyOrExit(aHeader.GetDestination().IsRealmLocalMulticast());

    header = aHeader;
    aMessage.RemoveHeader(sizeof(header));

    if (header.GetNextHeader() == kProtoHopOpts)
    {
        HopByHopHeader hbh;
        uint16_t       hbhSize;
        MplOption      mplOption;
        PadOption      padOption;

        // Read existing hop-by-hop option header
        SuccessOrExit(error = aMessage.Read(0, hbh));
        hbhSize = hbh.GetSize();

        VerifyOrExit(hbhSize <= header.GetPayloadLength(), error = kErrorParse);

        // Increment hop-by-hop option header length by one which
        // increases its total size by 8 bytes.
        hbh.SetLength(hbh.GetLength() + 1);
        aMessage.Write(0, hbh);

        // Make space for MPL Option + padding (8 bytes) at the end
        // of hop-by-hop header
        SuccessOrExit(error = aMessage.InsertHeader(hbhSize, ExtensionHeader::kLengthUnitSize));

        // Insert MPL Option
        mMpl.InitOption(mplOption, header.GetSource());
        aMessage.WriteBytes(hbhSize, &mplOption, mplOption.GetSize());

        // Insert Pad Option (if needed)
        if (padOption.InitToPadHeaderWithSize(mplOption.GetSize()) == kErrorNone)
        {
            aMessage.WriteBytes(hbhSize + mplOption.GetSize(), &padOption, padOption.GetSize());
        }

        // Update IPv6 Payload Length
        header.SetPayloadLength(header.GetPayloadLength() + ExtensionHeader::kLengthUnitSize);
    }
    else
    {
        SuccessOrExit(error = AddMplOption(aMessage, header));
    }

    SuccessOrExit(error = aMessage.Prepend(header));

exit:
    return error;
}

Error Ip6::RemoveMplOption(Message &aMessage)
{
    enum Action : uint8_t
    {
        kNoMplOption,
        kShrinkHbh,
        kRemoveHbh,
        kReplaceMplWithPad,
    };

    Error          error  = kErrorNone;
    Action         action = kNoMplOption;
    Header         ip6Header;
    HopByHopHeader hbh;
    Option         option;
    OffsetRange    offsetRange;
    OffsetRange    mplOffsetRange;
    PadOption      padOption;

    offsetRange.InitFromMessageFullLength(aMessage);

    IgnoreError(aMessage.ReadAndAdvance(offsetRange, ip6Header));

    VerifyOrExit(ip6Header.GetNextHeader() == kProtoHopOpts);

    SuccessOrExit(error = ReadHopByHopHeader(aMessage, offsetRange, hbh));

    for (; !offsetRange.IsEmpty(); offsetRange.AdvanceOffset(option.GetSize()))
    {
        SuccessOrExit(error = option.ParseFrom(aMessage, offsetRange));

        if (option.IsPadding())
        {
            continue;
        }

        if (option.GetType() == MplOption::kType)
        {
            // If multiple MPL options exist, discard packet
            VerifyOrExit(action == kNoMplOption, error = kErrorParse);

            // `Option::ParseFrom()` already validated that the entire
            // option is present in the `offsetRange`.

            mplOffsetRange = offsetRange;
            mplOffsetRange.ShrinkLength(option.GetSize());

            VerifyOrExit(option.GetSize() <= sizeof(MplOption), error = kErrorParse);

            if (mplOffsetRange.GetOffset() == sizeof(ip6Header) + sizeof(hbh) && hbh.GetLength() == 0)
            {
                // First and only IPv6 Option, remove IPv6 HBH Option header
                action = kRemoveHbh;
            }
            else if (mplOffsetRange.GetOffset() + ExtensionHeader::kLengthUnitSize == offsetRange.GetEndOffset())
            {
                // Last IPv6 Option, shrink the last 8 bytes
                action = kShrinkHbh;
            }
        }
        else if (action != kNoMplOption)
        {
            // Encountered another option, now just replace
            // MPL Option with Pad Option
            action = kReplaceMplWithPad;
        }
    }

    switch (action)
    {
    case kNoMplOption:
        break;

    case kShrinkHbh:
    case kRemoveHbh:
        // Last IPv6 Option, shrink HBH Option header by
        // 8 bytes (`kLengthUnitSize`)
        aMessage.RemoveHeader(offsetRange.GetEndOffset() - ExtensionHeader::kLengthUnitSize,
                              ExtensionHeader::kLengthUnitSize);

        if (action == kRemoveHbh)
        {
            ip6Header.SetNextHeader(hbh.GetNextHeader());
        }
        else
        {
            // Update HBH header length, decrement by one
            // which decreases its total size by 8 bytes.

            hbh.SetLength(hbh.GetLength() - 1);
            aMessage.Write(sizeof(ip6Header), hbh);
        }

        ip6Header.SetPayloadLength(ip6Header.GetPayloadLength() - ExtensionHeader::kLengthUnitSize);
        aMessage.Write(0, ip6Header);
        break;

    case kReplaceMplWithPad:
        padOption.InitForPadSize(static_cast<uint8_t>(mplOffsetRange.GetLength()));
        aMessage.WriteBytes(mplOffsetRange.GetOffset(), &padOption, padOption.GetSize());
        break;
    }

exit:
    return error;
}

void Ip6::EnqueueDatagram(Message &aMessage)
{
    mSendQueue.Enqueue(aMessage);
    mSendQueueTask.Post();
}

Error Ip6::SendDatagram(Message &aMessage, MessageInfo &aMessageInfo, uint8_t aIpProto)
{
    Error    error = kErrorNone;
    Header   header;
    uint8_t  dscp;
    uint16_t payloadLength = aMessage.GetLength();

    SuccessOrExit(error = ApplyUpperLayerFilters(aMessage, aIpProto));

    if ((aIpProto == kProtoUdp) &&
        Get<Tmf::Agent>().IsTmfMessage(aMessageInfo.GetSockAddr(), aMessageInfo.GetPeerAddr(),
                                       aMessageInfo.GetPeerPort()))
    {
        dscp = Tmf::Agent::PriorityToDscp(aMessage.GetPriority());
    }
    else
    {
        dscp = PriorityToDscp(aMessage.GetPriority());
    }

    header.InitVersionTrafficClassFlow();
    header.SetDscp(dscp);
    header.SetEcn(aMessageInfo.GetEcn());
    header.SetPayloadLength(payloadLength);
    header.SetNextHeader(aIpProto);

    if (aMessageInfo.GetHopLimit() != 0 || aMessageInfo.ShouldAllowZeroHopLimit())
    {
        header.SetHopLimit(aMessageInfo.GetHopLimit());
    }
    else
    {
        header.SetHopLimit(kDefaultHopLimit);
    }

    if (aMessageInfo.GetSockAddr().IsUnspecified() || aMessageInfo.GetSockAddr().IsMulticast())
    {
        const Address *source = SelectSourceAddress(aMessageInfo.GetPeerAddr());

        VerifyOrExit(source != nullptr, error = kErrorInvalidSourceAddress);
        header.SetSource(*source);
    }
    else
    {
        header.SetSource(aMessageInfo.GetSockAddr());
    }

    header.SetDestination(aMessageInfo.GetPeerAddr());

#if !OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE
    VerifyOrExit(sizeof(Header) + payloadLength <= kMaxDatagramLength, aMessage.Free());
#endif

    SuccessOrExit(error = aMessage.Prepend(header));
    Checksum::UpdateMessageChecksum(aMessage, header.GetSource(), header.GetDestination(), aIpProto);
    aMessage.SetMulticastLoop(aMessageInfo.GetMulticastLoop());

#if OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE
    if (aMessage.GetLength() > kMaxDatagramLength)
    {
        error = FragmentDatagram(aMessage, aIpProto);
    }
    else
#endif
    {
        SuccessOrExit(error = InsertMplOption(aMessage, header));
        EnqueueDatagram(aMessage);
    }

exit:

    return error;
}

Error Ip6::SendDatagram(OwnedPtr<Message> &&aMessage, MessageInfo &aMessageInfo, uint8_t aIpProto)
{
    Error             error;
    OwnedPtr<Message> message(aMessage.PassOwnership());

    OT_ASSERT(message != nullptr);

    SuccessOrExit(error = SendDatagram(*message, aMessageInfo, aIpProto));
    message.Release();

exit:
    return error;
}

void Ip6::HandleSendQueue(void)
{
    Message *message;

    while ((message = mSendQueue.GetHead()) != nullptr)
    {
        mSendQueue.Dequeue(*message);
        IgnoreError(HandleDatagram(OwnedPtr<Message>(message)));
    }
}

Error Ip6::ReadHopByHopHeader(const Message &aMessage, OffsetRange &aOffsetRange, HopByHopHeader &aHbhHeader) const
{
    // Reads the HBH header from the message at the given offset range.
    // On success, updates `aOffsetRange` to indicate the location of
    // options within the HBH header.

    Error error;

    SuccessOrExit(error = aMessage.Read(aOffsetRange, aHbhHeader));
    VerifyOrExit(aOffsetRange.Contains(aHbhHeader.GetSize()), error = kErrorParse);
    aOffsetRange.ShrinkLength(aHbhHeader.GetSize());
    aOffsetRange.AdvanceOffset(sizeof(HopByHopHeader));

exit:
    return error;
}

bool Ip6::HasMplOption(const Message &aMessage, const Header &aHeader) const
{
    bool           hasMpl = false;
    HopByHopHeader hbhHeader;
    OffsetRange    offsetRange;
    Option         option;

    VerifyOrExit(aHeader.GetNextHeader() == kProtoHopOpts);

    offsetRange.InitFromRange(sizeof(Header), aMessage.GetLength());
    SuccessOrExit(ReadHopByHopHeader(aMessage, offsetRange, hbhHeader));

    for (; !offsetRange.IsEmpty(); offsetRange.AdvanceOffset(option.GetSize()))
    {
        SuccessOrExit(option.ParseFrom(aMessage, offsetRange));

        if (option.GetType() == MplOption::kType)
        {
            ExitNow(hasMpl = true);
        }
    }

exit:
    return hasMpl;
}

Error Ip6::HandleOptions(Message &aMessage, const Header &aHeader, bool &aReceive, bool aIsHopByHop)
{
    Error          error        = kErrorNone;
    bool           hasMplOption = false;
    HopByHopHeader hbhHeader;
    Option         option;
    OffsetRange    offsetRange;
    MplOption      mplOption;

    offsetRange.InitFromMessageOffsetToEnd(aMessage);

    SuccessOrExit(error = ReadHopByHopHeader(aMessage, offsetRange, hbhHeader));

    // `ReadHopByHopHeader()` updates `offsetRange` to refer to the
    // location of the options within the HBH header. We first
    // validate all options, ensuring there is at most one MPL
    // option, before processing it.

    for (; !offsetRange.IsEmpty(); offsetRange.AdvanceOffset(option.GetSize()))
    {
        SuccessOrExit(error = option.ParseFrom(aMessage, offsetRange));

        if (option.IsPadding())
        {
            continue;
        }

        if (aIsHopByHop && (option.GetType() == MplOption::kType))
        {
            VerifyOrExit(!hasMplOption, error = kErrorDrop);
            hasMplOption = true;

            SuccessOrExit(error = mMpl.ReadAndValidateOption(aMessage, offsetRange, aHeader.GetSource(), mplOption));

            continue;
        }

        VerifyOrExit(option.GetAction() == Option::kActionSkip, error = kErrorDrop);
    }

    if (hasMplOption)
    {
        SuccessOrExit(error = mMpl.ProcessOption(aMessage, mplOption, aReceive));
    }

    aMessage.SetOffset(offsetRange.GetEndOffset());

exit:
    return error;
}

#if OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE
Error Ip6::FragmentDatagram(Message &aMessage, uint8_t aIpProto)
{
    Error             error = kErrorNone;
    Header            header;
    FragmentHeader    fragmentHeader;
    OwnedPtr<Message> fragment;
    uint16_t          fragmentCnt     = 0;
    uint16_t          payloadFragment = 0;
    uint16_t          offset          = 0;

    uint16_t maxPayloadFragment =
        FragmentHeader::MakeDivisibleByEight(kMinimalMtu - aMessage.GetOffset() - sizeof(fragmentHeader));
    uint16_t payloadLeft = aMessage.DetermineLengthAfterOffset();

    SuccessOrExit(error = aMessage.Read(0, header));
    header.SetNextHeader(kProtoFragment);

    fragmentHeader.Init();
    fragmentHeader.SetIdentification(Random::NonCrypto::Generate<uint32_t>());
    fragmentHeader.SetNextHeader(aIpProto);
    fragmentHeader.SetMoreFlag();

    while (payloadLeft != 0)
    {
        if (payloadLeft < maxPayloadFragment)
        {
            fragmentHeader.ClearMoreFlag();

            payloadFragment = payloadLeft;
            payloadLeft     = 0;

            LogDebg("Last Fragment");
        }
        else
        {
            payloadLeft -= maxPayloadFragment;
            payloadFragment = maxPayloadFragment;
        }

        offset = fragmentCnt * FragmentHeader::BytesToFragmentOffset(maxPayloadFragment);
        fragmentHeader.SetOffset(offset);

        SuccessOrExit(error = NewMessage(fragment));
        IgnoreError(fragment->SetPriority(aMessage.GetPriority()));
        fragment->SetLoopbackToHostAllowed(aMessage.IsLoopbackToHostAllowed());
        fragment->SetOrigin(aMessage.GetOrigin());
        fragment->SetLinkSecurityEnabled(aMessage.IsLinkSecurityEnabled());
        SuccessOrExit(error = fragment->SetLength(aMessage.GetOffset() + sizeof(fragmentHeader) + payloadFragment));

        header.SetPayloadLength(payloadFragment + sizeof(fragmentHeader));
        fragment->Write(0, header);

        fragment->SetOffset(aMessage.GetOffset());
        fragment->Write(aMessage.GetOffset(), fragmentHeader);

        fragment->WriteBytesFromMessage(
            /* aWriteOffset */ aMessage.GetOffset() + sizeof(fragmentHeader), aMessage,
            /* aReadOffset */ aMessage.GetOffset() + FragmentHeader::FragmentOffsetToBytes(offset),
            /* aLength */ payloadFragment);

        SuccessOrExit(error = InsertMplOption(*fragment, header));
        fragment->SetMulticastLoop(aMessage.GetMulticastLoop());
        EnqueueDatagram(*fragment.Release());

        fragmentCnt++;

        LogInfo("Fragment %d with %d bytes sent", fragmentCnt, payloadFragment);
    }

    aMessage.Free();

exit:

    if (error == kErrorNoBufs)
    {
        LogWarn("No buffer for Ip6 fragmentation");
    }

    return error;
}

Error Ip6::HandleFragment(Message &aMessage, const FragmentHeader &aFragmentHeader)
{
    Error          error = kErrorNone;
    Header         header, headerBuffer;
    ThreadLinkInfo linkInfo;
    Message       *message         = nullptr;
    uint16_t       offset          = 0;
    uint16_t       payloadFragment = 0;

    SuccessOrExit(error = aMessage.Read(0, header));

    for (Message &msg : mReassemblyList)
    {
        SuccessOrExit(error = msg.Read(0, headerBuffer));

        if (msg.GetDatagramTag() == aFragmentHeader.GetIdentification() &&
            headerBuffer.GetSource() == header.GetSource() &&
            headerBuffer.GetDestination() == header.GetDestination() && msg.GetOrigin() == aMessage.GetOrigin() &&
            msg.IsLinkSecurityEnabled() == aMessage.IsLinkSecurityEnabled())
        {
            message = &msg;
            break;
        }
    }

    offset          = FragmentHeader::FragmentOffsetToBytes(aFragmentHeader.GetOffset());
    payloadFragment = aMessage.GetLength() - aMessage.GetOffset() - sizeof(aFragmentHeader);

    LogInfo("Fragment with id %lu received > %u bytes, offset %u", ToUlong(aFragmentHeader.GetIdentification()),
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
        SuccessOrExit(error = NewMessage(newMessage));

        newMessage->SetTimestampToNow();
        newMessage->SetOffset(0);
        newMessage->SetDatagramTag(aFragmentHeader.GetIdentification());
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

        header.SetNextHeader(aFragmentHeader.GetNextHeader());
        SuccessOrExit(error = newMessage->Append(header));

        message = newMessage.Get();
        mReassemblyList.Enqueue(newMessage.PassOwnership());

        Get<TimeTicker>().RegisterReceiver(TimeTicker::kIp6FragmentReassembler);
    }
    else
    {
        VerifyOrExit(offset == message->GetOffset(), error = kErrorDrop);
    }

    // increase message buffer if necessary
    if (message->GetLength() < offset + payloadFragment + sizeof(Header))
    {
        SuccessOrExit(error = message->SetLength(offset + payloadFragment + sizeof(Header)));
    }

    // copy the fragment payload into the message buffer
    message->WriteBytesFromMessage(
        /* aWriteOffset */ sizeof(Header) + offset, aMessage,
        /* aReadOffset */ aMessage.GetOffset() + sizeof(aFragmentHeader), /* aLength */ payloadFragment);

    message->SetOffset(offset + payloadFragment);

    // check if it is the last frame
    if (!aFragmentHeader.IsMoreFlagSet())
    {
        // use the offset value for the whole ip message length
        message->SetOffset(sizeof(Header) + offset + payloadFragment);

        // creates the header for the reassembled ipv6 package
        SuccessOrExit(error = message->Read(0, header));
        header.SetPayloadLength(message->GetLength() - sizeof(Header));
        message->Write(0, header);

        LogDebg("Reassembly complete.");

        mReassemblyList.Dequeue(*message);

        IgnoreError(HandleDatagram(OwnedPtr<Message>(message), /* aIsReassembled */ true));
    }

exit:
    if (error != kErrorDrop && error != kErrorNone)
    {
        if (message != nullptr)
        {
            mReassemblyList.DequeueAndFree(*message);
        }

        LogWarnOnError(error, "reassemble");
    }

    return error;
}

void Ip6::CleanupFragmentationBuffer(void) { mReassemblyList.DequeueAndFreeAll(); }

void Ip6::HandleTimeTick(void)
{
    UpdateReassemblyList();

    if (mReassemblyList.GetHead() == nullptr)
    {
        Get<TimeTicker>().UnregisterReceiver(TimeTicker::kIp6FragmentReassembler);
    }
}

void Ip6::UpdateReassemblyList(void)
{
    TimeMilli now = TimerMilli::GetNow();

    for (Message &message : mReassemblyList)
    {
        if (now - message.GetTimestamp() >= TimeMilli::SecToMsec(kReassemblyTimeout))
        {
            LogInfo("Reassembly timeout.");
            SendIcmpError(message, Icmp6Header::kTypeTimeExceeded, Icmp6Header::kCodeFragmReasTimeEx);

            mReassemblyList.DequeueAndFree(message);
        }
    }
}

void Ip6::SendIcmpError(Message &aMessage, Icmp6Header::Type aIcmpType, Icmp6Header::Code aIcmpCode)
{
    Error       error = kErrorNone;
    Header      header;
    MessageInfo messageInfo;

    SuccessOrExit(error = aMessage.Read(0, header));

    messageInfo.SetPeerAddr(header.GetSource());
    messageInfo.SetSockAddr(header.GetDestination());
    messageInfo.SetHopLimit(header.GetHopLimit());

    error = mIcmp.SendError(aIcmpType, aIcmpCode, messageInfo, aMessage);

exit:
    LogWarnOnError(error, "send ICMP");
    OT_UNUSED_VARIABLE(error);
}

#endif // OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE

Error Ip6::HandleExtensionHeaders(OwnedPtr<Message> &aMessagePtr,
                                  const Header      &aHeader,
                                  uint8_t           &aNextHeader,
                                  bool              &aReceive,
                                  bool              &aForwardHost)
{
    Error           error = kErrorNone;
    ExtensionHeader extHeader;
    bool            first        = true;
    bool            seenFragment = false;

    while (aReceive || aNextHeader == kProtoHopOpts)
    {
        SuccessOrExit(error = aMessagePtr->Read(aMessagePtr->GetOffset(), extHeader));

        switch (aNextHeader)
        {
        case kProtoHopOpts:
            VerifyOrExit(first, error = kErrorDrop);
            SuccessOrExit(error = HandleOptions(*aMessagePtr, aHeader, aReceive, /* aIsHopByHop */ true));
            break;

        case kProtoDstOpts:
            SuccessOrExit(error = HandleOptions(*aMessagePtr, aHeader, aReceive, /* aIsHopByHop */ false));
            break;

        case kProtoFragment:
        {
            FragmentHeader fragmentHeader;

            VerifyOrExit(!seenFragment, error = kErrorDrop);
            seenFragment = true;

            SuccessOrExit(error = aMessagePtr->Read(aMessagePtr->GetOffset(), fragmentHeader));

            if ((fragmentHeader.GetOffset() == 0) && !fragmentHeader.IsMoreFlagSet())
            {
                // Atomic fragments follow the normal host delivery path in `HandleDatagram()`.
                aMessagePtr->MoveOffset(sizeof(fragmentHeader));
            }
            else
            {
                IgnoreError(PassToHost(aMessagePtr, aHeader, aNextHeader, aReceive, kCopyMessageToUse));
#if OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE
                SuccessOrExit(error = HandleFragment(*aMessagePtr, fragmentHeader));
#endif
                // Suppress local delivery and duplicate host delivery, but allow multicast forwarding.
                aReceive     = false;
                aForwardHost = false;
                ExitNow();
            }

            break;
        }

        case kProtoIp6:
            ExitNow();

        case kProtoRouting:
        case kProtoNone:
            ExitNow(error = kErrorDrop);

        default:
            ExitNow();
        }

        aNextHeader = extHeader.GetNextHeader();
        first       = false;
    }

exit:
    return error;
}

Error Ip6::ResolveUpperLayerProtocol(const Message &aMessage, uint8_t &aNextHeader, OffsetRange &aOffsetRange) const
{
    // Walks the extension header chain starting at the beginning of
    // `aOffsetRange`, updating `aNextHeader` in place to the final
    // upper-layer protocol carried in `aMessage`, with `aOffsetRange`
    // starting at the corresponding upper-layer header.
    //
    // A continuation (non-first) fragment does not contain the
    // upper-layer header; in this case `aNextHeader` is left as
    // `kProtoFragment`.
    //
    // Returns `kErrorParse` if the chain is malformed (an extension
    // header does not fit within the message) or cannot be resolved
    // within `kMaxExtHeaderChain` headers.

    static constexpr uint8_t kMaxExtHeaderChain = 8;

    Error error = kErrorNone;

    for (uint8_t numHeaders = 0;; numHeaders++)
    {
        if ((aNextHeader == kProtoHopOpts) || (aNextHeader == kProtoDstOpts) || (aNextHeader == kProtoRouting))
        {
            ExtensionHeader extHeader;

            VerifyOrExit(numHeaders < kMaxExtHeaderChain, error = kErrorParse);
            SuccessOrExit(error = aMessage.Read(aOffsetRange, extHeader));
            VerifyOrExit(aOffsetRange.Contains(extHeader.GetSize()), error = kErrorParse);
            aOffsetRange.AdvanceOffset(extHeader.GetSize());
            aNextHeader = extHeader.GetNextHeader();
        }
        else if (aNextHeader == kProtoFragment)
        {
            FragmentHeader fragHeader;

            VerifyOrExit(numHeaders < kMaxExtHeaderChain, error = kErrorParse);
            SuccessOrExit(error = aMessage.ReadAndAdvance(aOffsetRange, fragHeader));

            // A continuation fragment does not contain the upper-layer
            // header; leave `aNextHeader` as `kProtoFragment`.
            VerifyOrExit(fragHeader.GetOffset() == 0);

            aNextHeader = fragHeader.GetNextHeader();
        }
        else
        {
            break;
        }
    }

exit:
    return error;
}

bool Ip6::HasIp6InIpTunnel(const Message &aMessage, uint8_t aNextHeader) const
{
    // Fails closed: a chain that cannot be resolved is treated the
    // same as a tunnel, since it cannot be verified not to contain
    // one. This filter is only applied to host-untrusted messages
    // (see `SendRaw()`).

    bool        hasTunnel = true;
    OffsetRange offsetRange;

    offsetRange.InitFromMessageOffsetToEnd(aMessage);
    SuccessOrExit(ResolveUpperLayerProtocol(aMessage, aNextHeader, offsetRange));
    hasTunnel = (aNextHeader == kProtoIp6);

exit:
    return hasTunnel;
}

Error Ip6::ApplyUpperLayerFilters(const Message &aMessage, uint8_t aNextHeader) const
{
    // Drops ICMPv6 messages whose type is not in `kAllowedIcmpTypes`
    // and mDNS messages (UDP datagrams with source or destination
    // port 5353) from any origin, and TMF messages (UDP datagrams to
    // the TMF port) from a host-untrusted origin. Returns `kErrorDrop`
    // for a dropped message, `kErrorParse` if its upper-layer header
    // cannot be resolved or read, and `kErrorNone` otherwise.
    //
    // The header at the message offset is the one `aNextHeader`
    // indicates: the one following the IPv6 header in
    // `HandleDatagram()`, or the upper-layer header in
    // `SendDatagram()`, before the IPv6 header is added.
    //
    // A multicast message to a scope larger than realm-local is
    // encapsulated in IP-in-IP by `PrepareMulticastToLargerThanRealmLocal()`
    // before `HandleDatagram()`, so the embedded message is checked.

    Error       error = kErrorNone;
    OffsetRange offsetRange;
    UdpHeader   udpHeader;
    uint8_t     icmpType;

    offsetRange.InitFromMessageOffsetToEnd(aMessage);
    SuccessOrExit(error = ResolveUpperLayerProtocol(aMessage, aNextHeader, offsetRange));

    for (uint8_t tunnelDepth = 0; aNextHeader == kProtoIp6; tunnelDepth++)
    {
        Header header;

        VerifyOrExit(tunnelDepth < kMaxRecursionDepth, error = kErrorDrop);
        SuccessOrExit(error = aMessage.ReadAndAdvance(offsetRange, header));
        aNextHeader = header.GetNextHeader();
        SuccessOrExit(error = ResolveUpperLayerProtocol(aMessage, aNextHeader, offsetRange));
    }

    if (aNextHeader == kProtoIcmp6)
    {
        Icmp6Header icmpHeader;

        SuccessOrExit(error = aMessage.Read(offsetRange, icmpHeader));
        icmpType = icmpHeader.GetType();

        if (!DoesArrayContain(kAllowedIcmpTypes, icmpType))
        {
            LogInfo("Dropping ICMPv6 message, type:%u", icmpType);
            error = kErrorDrop;
        }

        ExitNow();
    }

    VerifyOrExit(aNextHeader == kProtoUdp);
    SuccessOrExit(error = aMessage.Read(offsetRange, udpHeader));

    if ((udpHeader.GetDestinationPort() == Dns::kMdnsPort) || (udpHeader.GetSourcePort() == Dns::kMdnsPort))
    {
        LogInfo("Dropping mDNS message");
        ExitNow(error = kErrorDrop);
    }

#if OPENTHREAD_CONFIG_REFERENCE_DEVICE_ENABLE
    if (mTmfOriginFilterEnabled)
#endif
    {
        if (aMessage.IsOriginHostUntrusted() && (udpHeader.GetDestinationPort() == Tmf::kUdpPort))
        {
            LogInfo("Dropping TMF message from untrusted origin");
            ExitNow(error = kErrorDrop);
        }
    }

exit:
    return error;
}

OwnedPtr<Message> Ip6::TakeOrCopyMessagePtr(OwnedPtr<Message> &aMessagePtr, MessageOwnership aMessageOwnership)
{
    Message *message = nullptr;

    switch (aMessageOwnership)
    {
    case kTakeMessageCustody:
        message = aMessagePtr.Release();
        break;

    case kCopyMessageToUse:
    {
        OwnedPtr<Message> clone;

        IgnoreError(aMessagePtr->Clone<kNoReservedHeader>(clone));
        message = clone.Release();
        break;
    }
    }

    return OwnedPtr<Message>(message);
}

Error Ip6::Receive(Header            &aIp6Header,
                   OwnedPtr<Message> &aMessagePtr,
                   uint8_t            aIpProto,
                   MessageOwnership   aMessageOwnership)
{
    Error       error = kErrorNone;
    MessageInfo messageInfo;

    messageInfo.Clear();
    messageInfo.SetPeerAddr(aIp6Header.GetSource());
    messageInfo.SetSockAddr(aIp6Header.GetDestination());
    messageInfo.SetHopLimit(aIp6Header.GetHopLimit());
    messageInfo.SetEcn(aIp6Header.GetEcn());

    switch (aIpProto)
    {
    case kProtoUdp:
    case kProtoIcmp6:
        break;
#if OPENTHREAD_CONFIG_TCP_ENABLE
    case kProtoTcp:
        break;
#endif
    default:
        ExitNow();
    }

    {
        OwnedPtr<Message> messagePtr = TakeOrCopyMessagePtr(aMessagePtr, aMessageOwnership);

        VerifyOrExit(messagePtr != nullptr, error = kErrorNoBufs);

        switch (aIpProto)
        {
#if OPENTHREAD_CONFIG_TCP_ENABLE
        case kProtoTcp:
            error = mTcp.HandleMessage(aIp6Header, *messagePtr, messageInfo);
            break;
#endif
        case kProtoUdp:
            error = mUdp.HandleMessage(*messagePtr, messageInfo);
            break;

        case kProtoIcmp6:
            error = mIcmp.HandleMessage(*messagePtr, messageInfo);
            break;

        default:
            break;
        }
    }

exit:
    LogWarnOnError(error, "handle payload");
    return error;
}

Error Ip6::PassToHost(OwnedPtr<Message> &aMessagePtr,
                      const Header      &aHeader,
                      uint8_t            aIpProto,
                      bool               aReceive,
                      MessageOwnership   aMessageOwnership)
{
    // This method passes the message to host by invoking the
    // registered IPv6 receive callback. When NAT64 is enabled, it
    // may also perform translation and invoke IPv4 receive
    // callback.

    Error error = kErrorNone;

    switch (aMessagePtr->GetOrigin())
    {
    case Message::kOriginThreadNetif:
        break;
    case Message::kOriginHostTrusted:
    case Message::kOriginHostUntrusted:
        VerifyOrExit(aMessagePtr->IsLoopbackToHostAllowed());
        break;
    }

    VerifyOrExit(mReceiveCallback.IsSet(), error = kErrorNoRoute);

    // Do not pass IPv6 packets that exceed kMinimalMtu. For multicast,
    // an MPL option may make the on-mesh packet temporarily larger than
    // kMinimalMtu before `RemoveMplOption()` strips it below.
    if (!aHeader.GetDestination().IsMulticast())
    {
        VerifyOrExit(aMessagePtr->GetLength() <= kMinimalMtu, error = kErrorDrop);
    }

#if OPENTHREAD_CONFIG_BORDER_ROUTING_ENABLE && OPENTHREAD_CONFIG_BORDER_ROUTING_REACHABILITY_CHECK_ICMP6_ERROR_ENABLE
    if (!aReceive)
    {
        Get<BorderRouter::RoutingManager>().CheckReachabilityToSendIcmpError(*aMessagePtr, aHeader);
    }
#endif

    // If the sender used mesh-local address as source, do not pass to
    // host unless this message is intended for this device itself.
    if (Get<Mle::Mle>().IsMeshLocalAddress(aHeader.GetSource()))
    {
        VerifyOrExit(aReceive, error = kErrorDrop);
    }

    if (mReceiveFilterEnabled && aReceive && !aHeader.GetDestination().IsMulticastLargerThanRealmLocal())
    {
        switch (aIpProto)
        {
        case kProtoIcmp6:
            if (mIcmp.ShouldHandleEchoRequest(aHeader.GetDestination()))
            {
                Icmp6Header icmp;

                IgnoreError(aMessagePtr->Read(aMessagePtr->GetOffset(), icmp));
                VerifyOrExit(icmp.GetType() != Icmp6Header::kTypeEchoRequest, error = kErrorDrop);
            }

            break;

        case kProtoUdp:
        {
            UdpHeader udp;

            IgnoreError(aMessagePtr->Read(aMessagePtr->GetOffset(), udp));
            VerifyOrExit(!Get<Udp>().IsPortInUse(udp.GetDestinationPort()), error = kErrorNoRoute);
            break;
        }

#if OPENTHREAD_CONFIG_TCP_ENABLE
        // Do not pass TCP message to avoid dual processing from both
        // OpenThread and POSIX TCP stacks.
        case kProtoTcp:
            error = kErrorNoRoute;
            ExitNow();
#endif

        default:
            break;
        }
    }

    {
        OwnedPtr<Message> messagePtr = TakeOrCopyMessagePtr(aMessagePtr, aMessageOwnership);

        VerifyOrExit(messagePtr != nullptr, error = kErrorNoBufs);

        IgnoreError(RemoveMplOption(*messagePtr));
        VerifyOrExit(messagePtr->GetLength() <= kMinimalMtu, error = kErrorDrop);

#if OPENTHREAD_CONFIG_NAT64_TRANSLATOR_ENABLE
        error = Get<Nat64::Translator>().TranslateIp6ToIp4(*messagePtr);

        if (error == kErrorAbort) // `kErrorAbort` indicates no translation was needed or performed.
        {
            error = kErrorNone;
        }
        else
        {
            SuccessOrExit(error);
            VerifyOrExit(mIp4ReceiveCallback.IsSet(), error = kErrorNoRoute);
            // Pass message to callback transferring its ownership.
            mIp4ReceiveCallback.Invoke(messagePtr.Release());
            ExitNow();
        }
#endif

#if OPENTHREAD_CONFIG_IP6_BR_COUNTERS_ENABLE
        UpdateBorderRoutingCounters(aHeader, messagePtr->GetLength(), /* aIsInbound */ false);
#endif

#if OPENTHREAD_CONFIG_IP6_RESTRICT_FORWARDING_LARGER_SCOPE_MCAST_WITH_LOCAL_SRC
        // Some platforms (e.g. Android) currently doesn't restrict link-local/mesh-local source
        // addresses when forwarding multicast packets.
        // For a multicast packet sent from link-local/mesh-local address to scope larger
        // than realm-local, set the hop limit to 1 before sending to host, so this packet
        // will not be forwarded by host.
        if (aHeader.GetDestination().IsMulticastLargerThanRealmLocal() &&
            (aHeader.GetSource().IsLinkLocalUnicast() || (Get<Mle::Mle>().IsMeshLocalAddress(aHeader.GetSource()))))
        {
            messagePtr->Write<uint8_t>(Header::kHopLimitFieldOffset, 1);
        }
#endif

        // Pass message to callback transferring its ownership.
        mReceiveCallback.Invoke(messagePtr.Release());
    }

exit:
    return error;
}

Error Ip6::SendRaw(OwnedPtr<Message> &&aMessagePtr)
{
    Error             error = kErrorNone;
    OwnedPtr<Message> messagePtr(aMessagePtr.PassOwnership());
    Header            header;

    VerifyOrExit(!messagePtr->IsOriginThreadNetif(), error = kErrorInvalidArgs);
    SuccessOrExit(error = header.ParseFrom(*messagePtr));
    VerifyOrExit(header.IsValid(), error = kErrorParse);
    VerifyOrExit(!header.GetSource().IsMulticast(), error = kErrorInvalidSourceAddress);

    messagePtr->SetOffset(sizeof(header));

    if (messagePtr->IsOriginHostUntrusted() && HasIp6InIpTunnel(*messagePtr, header.GetNextHeader()))
    {
        LogInfo("Dropping host-untrusted IP-in-IP packet");
        ExitNow(error = kErrorDrop);
    }

    // When the message is forwarded from host to Thread, drop it if
    // its source is a link-local address that does not belong to the
    // Thread interface.
    if (header.GetSource().IsLinkLocalUnicast() && !Get<ThreadNetif>().HasUnicastAddress(header.GetSource()))
    {
        LogInfo("Dropping packet with foreign link-local source address");
        ExitNow(error = kErrorDrop);
    }

    // When the packet is forwarded from host to Thread, if its source is on-mesh or its destination is
    // mesh-local, we'll drop the packet unless the packet originates from this device.
    if (Get<NetworkData::Leader>().IsOnMesh(header.GetSource()) ||
        Get<Mle::Mle>().IsMeshLocalAddress(header.GetDestination()))
    {
        VerifyOrExit(Get<ThreadNetif>().HasUnicastAddress(header.GetSource()), error = kErrorDrop);
    }

    if (header.GetDestination().IsMulticast())
    {
        SuccessOrExit(error = InsertMplOption(*messagePtr, header));
    }

#if OPENTHREAD_CONFIG_IP6_BR_COUNTERS_ENABLE
    UpdateBorderRoutingCounters(header, messagePtr->GetLength(), /* aIsInbound */ true);
#endif

    error = HandleDatagram(messagePtr.PassOwnership());

exit:
    return error;
}

void Ip6::DetermineAction(const Message &aMessage,
                          const Header  &aHeader,
                          bool          &aForwardThread,
                          bool          &aForwardHost,
                          bool          &aReceive) const
{
    // Determine `aForwardThread`, `aForwardHost` and `aReceive`
    // based on the destination address and message origin.

    uint16_t rloc16;

    aForwardThread = false;
    aForwardHost   = false;
    aReceive       = false;

    if (aHeader.GetDestination().IsMulticast())
    {
        // Destination is multicast

        if (aHeader.GetDestination().IsMulticastLargerThanRealmLocal() && !HasMplOption(aMessage, aHeader))
        {
            // Multicast messages with scope larger than realm-local
            // may use IP-in-IP encapsulation destined to the "All MPL
            // Forwarders" multicast address. Both the encapsulated
            // (outer) and embedded (inner) messages are processed.
            //
            // For the inner message (which does not contain an MPL
            // Option), we set `aForwardThread` if the device has a
            // sleepy child that is subscribed to the destination
            // address. `MeshForwarder::SendMessage()` on an FTD will
            // then check for this and schedules the indirect tx to
            // such children. This is skipped on an MTD
            // (`aForwardThread` remains `false`) since an MTD cannot
            // have children.

#if OPENTHREAD_FTD
            aForwardThread = Get<ChildTable>().HasSleepyChildWithAddress(aHeader.GetDestination());
#endif
        }
        else
        {
            // For all other multicast messages, we forward to the
            // Thread network unless the message was received on the
            // Thread netif.

            aForwardThread = !aMessage.IsOriginThreadNetif();
        }

        // Always forward multicast packets to host network stack
        aForwardHost = true;

        // Determine `aReceive` for a multicast message destined for
        // an address to which this device is subscribed.
        //
        // 1) Accept if `MulticastLoop` is enabled.
        // 2) Otherwise, if it originates from the Thread Netif:
        //   - Always accept if the device is non-sleepy.
        //   - If sleepy, only if the source is NOT the SED itself.
        //
        // For non-sleepy devices, duplicate multicast detection is
        // handled in `Mpl::ProcessOption()`, which will update
        // `aReceive` if the message was seen before (based on the
        // MPL Seed).
        //
        // To optimize SED behavior, MPL processing is fully skipped
        // on SEDs. Therefore, the check above is added to handle the
        // specific case where an SED sends a multicast message to a
        // group it is subscribed to. The parent can send it back to
        // the SED (since the child is subscribed), we check and skip
        // processing it.

        if (Get<ThreadNetif>().IsMulticastSubscribed(aHeader.GetDestination()))
        {
            if (aMessage.GetMulticastLoop())
            {
                aReceive = true;
            }
            else if (aMessage.IsOriginThreadNetif())
            {
                if (Get<Mle::Mle>().IsRxOnWhenIdle())
                {
                    aReceive = true;
                }
                else
                {
                    aReceive = !Get<ThreadNetif>().HasUnicastAddress(aHeader.GetSource());
                }
            }
        }

        ExitNow();
    }

    // Destination is unicast

    if (Get<ThreadNetif>().HasUnicastAddress(aHeader.GetDestination()))
    {
        aReceive = true;
        ExitNow();
    }

    if (aHeader.GetDestination().IsLinkLocalUnicast())
    {
        // Forward a message with a link-local destination address
        // to thread, unless it is received on the Thread netif.

        aForwardThread = !aMessage.IsOriginThreadNetif();
        ExitNow();
    }

    if (IsOnLink(aHeader.GetDestination()))
    {
        aForwardThread = true;
        ExitNow();
    }

    if (Get<NetworkData::Leader>().RouteLookup(aHeader.GetSource(), aHeader.GetDestination(), rloc16) != kErrorNone)
    {
        // No route in mesh, forward to host (as a last resort).
        LogInfo("Failed to find valid route for: %s", aHeader.GetDestination().ToString().AsCString());
        aForwardHost = true;
        ExitNow();
    }

    // `RouteLookup()` found a destination within the mesh. If we are
    // the destination (device is acting as a Border Router), forward
    // it to the host. Otherwise, forward to Thread.

    if (Get<Mle::Mle>().HasRloc16(rloc16))
    {
        aForwardHost = true;
    }
    else
    {
        aForwardThread = true;
    }

exit:
    return;
}

#if OPENTHREAD_CONFIG_IP6_TESTING_API_ENABLE
Error Ip6::HandleDatagram(OwnedPtr<Message> &&aMessagePtr, bool aIsReassembled, uint8_t aRecursionDepth)
{
    return HandleDatagram(aMessagePtr.PassOwnership(), aIsReassembled, aRecursionDepth, /* aAllowRxHook */ true);
}

Error Ip6::HandleDatagramWithoutRxHook(OwnedPtr<Message> &&aMessagePtr)
{
    return HandleDatagram(aMessagePtr.PassOwnership(), /* aIsReassembled */ false, /* aRecursionDepth */ 0,
                          /* aAllowRxHook */ false);
}

Error Ip6::HandleDatagram(OwnedPtr<Message> &&aMessagePtr,
                          bool                aIsReassembled,
                          uint8_t             aRecursionDepth,
                          bool                aAllowRxHook)
#else
Error Ip6::HandleDatagram(OwnedPtr<Message> &&aMessagePtr, bool aIsReassembled, uint8_t aRecursionDepth)
#endif
{
    Error             error;
    OwnedPtr<Message> message(aMessagePtr.PassOwnership());
    Header            header;
    bool              receive;
    bool              forwardThread;
    bool              forwardHost;
    uint8_t           nextHeader;

    VerifyOrExit(aRecursionDepth <= kMaxRecursionDepth, error = kErrorDrop);

#if OPENTHREAD_CONFIG_IP6_TESTING_API_ENABLE
    if (aAllowRxHook && message->IsOriginThreadNetif() && !aIsReassembled && (aRecursionDepth == 0) &&
        mThreadNetifRxHook.IsSet())
    {
        message->SetOffset(0);
        SuccessOrExit(error = mThreadNetifRxHook.Invoke(*message));
    }
#endif

    SuccessOrExit(error = header.ParseFrom(*message));

    if (aRecursionDepth > 0)
    {
        VerifyOrExit(header.IsValid(), error = kErrorParse);
    }

    if (!message->IsOriginHostTrusted())
    {
        VerifyOrExit(!header.GetSource().IsLoopback() && !header.GetDestination().IsLoopback(), error = kErrorDrop);
    }

    DetermineAction(*message, header, forwardThread, forwardHost, receive);

    if (aIsReassembled && header.GetDestination().IsMulticast())
    {
        forwardThread = false;
        forwardHost   = false;
    }

    message->SetOffset(sizeof(header));

    // Drop disallowed ICMPv6, mDNS, and untrusted TMF messages before
    // processing extension headers, where an MPL option would buffer a
    // copy for retransmission, and before passing to the host.

    SuccessOrExit(error = ApplyUpperLayerFilters(*message, header.GetNextHeader()));

    // Process IPv6 Extension Headers
    nextHeader = header.GetNextHeader();
    SuccessOrExit(error = HandleExtensionHeaders(message, header, nextHeader, receive, forwardHost));

    if (receive && (nextHeader == kProtoIp6))
    {
        // Process the embedded IPv6 message in an IPv6 tunnel message.
        // If we need to `forwardThread` we create a copy by cloning
        // the message, otherwise we take ownership of `message`
        // itself and use it directly. The encapsulating header is
        // then removed before processing the embedded message.

        bool              multicastLoop = message->GetMulticastLoop();
        OwnedPtr<Message> messagePtr =
            TakeOrCopyMessagePtr(message, forwardThread ? kCopyMessageToUse : kTakeMessageCustody);

        VerifyOrExit(messagePtr != nullptr, error = kErrorNoBufs);
        messagePtr->SetMulticastLoop(multicastLoop);
        messagePtr->RemoveHeader(messagePtr->GetOffset());

        Get<MeshForwarder>().LogMessage(MeshForwarder::kMessageReceive, *messagePtr);

        SuccessOrExit(error = HandleDatagram(messagePtr.PassOwnership(), aIsReassembled, aRecursionDepth + 1));

        receive     = false;
        forwardHost = false;
    }

    if ((forwardHost || receive) && !aIsReassembled)
    {
        error = PassToHost(message, header, nextHeader, receive,
                           (receive || forwardThread) ? kCopyMessageToUse : kTakeMessageCustody);
    }

    if (receive)
    {
        error = Receive(header, message, nextHeader, forwardThread ? kCopyMessageToUse : kTakeMessageCustody);
    }

    if (forwardThread)
    {
        if (message->IsOriginThreadNetif())
        {
            VerifyOrExit(Get<Mle::Mle>().IsRouterOrLeader());
            header.SetHopLimit(header.GetHopLimit() - 1);

#if OPENTHREAD_CONFIG_MULTI_RADIO
            // The radio type of a received message is the radio
            // link it was received on. Since the message will be
            // forwarded, we clear it to allow the radio type for tx
            // to be selected later (based on the radios supported by
            // the next hop). A locally originated message keeps its
            // radio type, which may be intentionally set (e.g., MLE
            // Discovery Response).
            message->ClearRadioType();
#endif
        }

        VerifyOrExit(header.GetHopLimit() > 0, error = kErrorDrop);

        message->Write<uint8_t>(Header::kHopLimitFieldOffset, header.GetHopLimit());

        // The message is forwarded, so the result of passing it to
        // the host or receiving it locally is not reported.
        error = kErrorNone;

        Get<MeshForwarder>().SendMessage(message.PassOwnership());
    }

exit:
    return error;
}

Error Ip6::SelectSourceAddress(MessageInfo &aMessageInfo) const
{
    Error          error = kErrorNone;
    const Address *source;

    source = SelectSourceAddress(aMessageInfo.GetPeerAddr());
    VerifyOrExit(source != nullptr, error = kErrorNotFound);
    aMessageInfo.SetSockAddr(*source);

exit:
    return error;
}

const Address *Ip6::SelectSourceAddress(const Address &aDestination) const
{
    uint8_t                      destScope    = aDestination.GetScope();
    bool                         destIsRloc   = Get<Mle::Mle>().IsRoutingLocator(aDestination);
    const Netif::UnicastAddress *bestAddr     = nullptr;
    uint8_t                      bestMatchLen = 0;

    for (const Netif::UnicastAddress &addr : Get<ThreadNetif>().GetUnicastAddresses())
    {
        bool    newAddrIsPreferred = false;
        uint8_t matchLen;
        uint8_t overrideScope;

        if (Get<Mle::Mle>().IsAnycastLocator(addr.GetAddress()))
        {
            // Don't use anycast address as source address.
            continue;
        }

        matchLen = aDestination.PrefixMatch(addr.GetAddress());

        if (matchLen >= addr.mPrefixLength)
        {
            matchLen      = addr.mPrefixLength;
            overrideScope = addr.GetScope();
        }
        else
        {
            overrideScope = destScope;
        }

        if (addr.GetAddress() == aDestination)
        {
            // Rule 1: Prefer same address
            bestAddr = &addr;
            ExitNow();
        }

        if (bestAddr == nullptr)
        {
            newAddrIsPreferred = true;
        }
        else if (addr.GetScope() < bestAddr->GetScope())
        {
            // Rule 2: Prefer appropriate scope
            newAddrIsPreferred = (addr.GetScope() >= overrideScope);
        }
        else if (addr.GetScope() > bestAddr->GetScope())
        {
            newAddrIsPreferred = (bestAddr->GetScope() < overrideScope);
        }
        else if (addr.mPreferred != bestAddr->mPreferred)
        {
            // Rule 3: Avoid deprecated addresses
            newAddrIsPreferred = addr.mPreferred;
        }
        else if (matchLen > bestMatchLen)
        {
            // Rule 6: Prefer matching label
            // Rule 7: Prefer public address
            // Rule 8: Use longest prefix matching

            newAddrIsPreferred = true;
        }
        else if ((matchLen == bestMatchLen) && (destIsRloc == Get<Mle::Mle>().IsRoutingLocator(addr.GetAddress())))
        {
            // Additional rule: Prefer RLOC source for RLOC destination, EID source for anything else
            newAddrIsPreferred = true;
        }

        if (newAddrIsPreferred)
        {
            bestAddr     = &addr;
            bestMatchLen = matchLen;

            // Infer destination scope based on prefix match
            if (bestMatchLen >= bestAddr->mPrefixLength)
            {
                destScope = bestAddr->GetScope();
            }
        }
    }

exit:
    return (bestAddr != nullptr) ? &bestAddr->GetAddress() : nullptr;
}

bool Ip6::IsOnLink(const Address &aAddress) const
{
    bool isOnLink = false;

    if (Get<NetworkData::Leader>().IsOnMesh(aAddress))
    {
        ExitNow(isOnLink = true);
    }

    for (const Netif::UnicastAddress &unicastAddr : Get<ThreadNetif>().GetUnicastAddresses())
    {
        if (unicastAddr.GetAddress().PrefixMatch(aAddress) >= unicastAddr.mPrefixLength)
        {
            ExitNow(isOnLink = true);
        }
    }

exit:
    return isOnLink;
}

#if OPENTHREAD_CONFIG_IP6_BR_COUNTERS_ENABLE

void Ip6::UpdateBorderRoutingCounters(const Header &aHeader, uint16_t aMessageLength, bool aIsInbound)
{
    static constexpr uint8_t kPrefixLength = 48;

    otPacketsAndBytes *counter         = nullptr;
    otPacketsAndBytes *internetCounter = nullptr;

    VerifyOrExit(!aHeader.GetSource().IsLinkLocalUnicast());
    VerifyOrExit(!aHeader.GetDestination().IsLinkLocalUnicast());
    VerifyOrExit(!Get<Mle::Mle>().IsMeshLocalAddress(aHeader.GetSource()));
    VerifyOrExit(!Get<Mle::Mle>().IsMeshLocalAddress(aHeader.GetDestination()));

    if (aIsInbound)
    {
        VerifyOrExit(!Get<Netif>().HasUnicastAddress(aHeader.GetSource()));

        if (!aHeader.GetSource().MatchesPrefix(aHeader.GetDestination().GetPrefix().m8, kPrefixLength))
        {
            internetCounter = &mBrCounters.mInboundInternet;
        }

        if (aHeader.GetDestination().IsMulticast())
        {
            VerifyOrExit(aHeader.GetDestination().IsMulticastLargerThanRealmLocal());
            counter = &mBrCounters.mInboundMulticast;
        }
        else
        {
            counter = &mBrCounters.mInboundUnicast;
        }
    }
    else
    {
        VerifyOrExit(!Get<Netif>().HasUnicastAddress(aHeader.GetDestination()));

        if (!aHeader.GetSource().MatchesPrefix(aHeader.GetDestination().GetPrefix().m8, kPrefixLength))
        {
            internetCounter = &mBrCounters.mOutboundInternet;
        }

        if (aHeader.GetDestination().IsMulticast())
        {
            VerifyOrExit(aHeader.GetDestination().IsMulticastLargerThanRealmLocal());
            counter = &mBrCounters.mOutboundMulticast;
        }
        else
        {
            counter = &mBrCounters.mOutboundUnicast;
        }
    }

exit:

    if (counter)
    {
        counter->mPackets++;
        counter->mBytes += aMessageLength;
    }
    if (internetCounter)
    {
        internetCounter->mPackets++;
        internetCounter->mBytes += aMessageLength;
    }
}

#endif // OPENTHREAD_CONFIG_IP6_BR_COUNTERS_ENABLE

// LCOV_EXCL_START

const char *Ip6::IpProtoToString(uint8_t aIpProto)
{
    static constexpr Stringify::Entry kIpProtoTable[] = {
        {kProtoHopOpts, "HopOpts"}, {kProtoTcp, "TCP"},         {kProtoUdp, "UDP"},
        {kProtoIp6, "IP6"},         {kProtoRouting, "Routing"}, {kProtoFragment, "Frag"},
        {kProtoIcmp6, "ICMP6"},     {kProtoNone, "None"},       {kProtoDstOpts, "DstOpts"},
    };

    static_assert(Stringify::IsSorted(kIpProtoTable), "kIpProtoTable is not sorted");

    return Stringify::Lookup(aIpProto, kIpProtoTable, "Unknown");
}

const char *Ip6::EcnToString(Ecn aEcn)
{
#define EcnMapList(_)                \
    _(kEcnNotCapable, "no")          \
    _(kEcnCapable1, "e1") /* ECT1*/  \
    _(kEcnCapable0, "e0") /* ECT0 */ \
    _(kEcnMarked, "ce")   /* Congestion Encountered */

    DefineEnumStringArray(EcnMapList);

    return kStrings[aEcn];
}

// LCOV_EXCL_STOP

//---------------------------------------------------------------------------------------------------------------------
// Headers

Error Headers::ParseFrom(const Message &aMessage)
{
    Error error = kErrorParse;

    Clear();

    SuccessOrExit(mIp6Header.ParseFrom(aMessage));

    switch (mIp6Header.GetNextHeader())
    {
    case kProtoUdp:
        SuccessOrExit(aMessage.Read(sizeof(Header), mHeader.mUdp));
        break;
    case kProtoTcp:
        SuccessOrExit(aMessage.Read(sizeof(Header), mHeader.mTcp));
        break;
    case kProtoIcmp6:
        SuccessOrExit(aMessage.Read(sizeof(Header), mHeader.mIcmp));
        break;
    default:
        break;
    }

    error = kErrorNone;

exit:
    return error;
}

Error Headers::DecompressFrom(const Message &aMessage, uint16_t aOffset, const Mac::Addresses &aMacAddrs)
{
    static constexpr uint16_t kReadLength = sizeof(Lowpan::FragmentHeader::NextFrag) + sizeof(Headers);

    uint8_t   frameBuffer[kReadLength];
    uint16_t  frameLength;
    FrameData frameData;

    frameLength = aMessage.ReadBytes(aOffset, frameBuffer, sizeof(frameBuffer));
    frameData.Init(frameBuffer, frameLength);

    return DecompressFrom(frameData, aMacAddrs, aMessage.GetInstance());
}

Error Headers::DecompressFrom(const FrameData &aFrameData, const Mac::Addresses &aMacAddrs, Instance &aInstance)
{
    Error                  error     = kErrorNone;
    FrameData              frameData = aFrameData;
    Lowpan::FragmentHeader fragmentHeader;
    bool                   nextHeaderCompressed;

    if (fragmentHeader.ParseFrom(frameData) == kErrorNone)
    {
        // Only the first fragment header is followed by a LOWPAN_IPHC header
        VerifyOrExit(fragmentHeader.GetDatagramOffset() == 0, error = kErrorNotFound);
    }

    VerifyOrExit(Lowpan::Lowpan::IsLowpanHc(frameData), error = kErrorNotFound);

    SuccessOrExit(error = aInstance.Get<Lowpan::Lowpan>().DecompressBaseHeader(mIp6Header, nextHeaderCompressed,
                                                                               aMacAddrs, frameData));

    switch (mIp6Header.GetNextHeader())
    {
    case kProtoUdp:
        if (nextHeaderCompressed)
        {
            SuccessOrExit(error = Lowpan::Lowpan::DecompressUdpHeader(mHeader.mUdp, frameData));
        }
        else
        {
            SuccessOrExit(error = frameData.Read(mHeader.mUdp));
        }
        break;

    case kProtoTcp:
        SuccessOrExit(error = frameData.Read(mHeader.mTcp));
        break;

    case kProtoIcmp6:
        SuccessOrExit(error = frameData.Read(mHeader.mIcmp));
        break;

    default:
        break;
    }

exit:
    return error;
}

uint16_t Headers::GetSourcePort(void) const
{
    uint16_t port = 0;

    switch (GetIpProto())
    {
    case kProtoUdp:
        port = mHeader.mUdp.GetSourcePort();
        break;

    case kProtoTcp:
        port = mHeader.mTcp.GetSourcePort();
        break;

    default:
        break;
    }

    return port;
}

void Headers::SetSourcePort(uint16_t aSrcPort)
{
    switch (GetIpProto())
    {
    case kProtoUdp:
        mHeader.mUdp.SetSourcePort(aSrcPort);
        break;

    case kProtoTcp:
        mHeader.mTcp.SetSourcePort(aSrcPort);
        break;

    default:
        break;
    }
}

uint16_t Headers::GetDestinationPort(void) const
{
    uint16_t port = 0;

    switch (GetIpProto())
    {
    case kProtoUdp:
        port = mHeader.mUdp.GetDestinationPort();
        break;

    case kProtoTcp:
        port = mHeader.mTcp.GetDestinationPort();
        break;

    default:
        break;
    }

    return port;
}

uint16_t Headers::GetChecksum(void) const
{
    uint16_t checksum = 0;

    switch (GetIpProto())
    {
    case kProtoUdp:
        checksum = mHeader.mUdp.GetChecksum();
        break;

    case kProtoTcp:
        checksum = mHeader.mTcp.GetChecksum();
        break;

    case kProtoIcmp6:
        checksum = mHeader.mIcmp.GetChecksum();
        break;

    default:
        break;
    }

    return checksum;
}

} // namespace Ip6
} // namespace ot
