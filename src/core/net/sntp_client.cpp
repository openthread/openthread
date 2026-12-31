
/*
 *  Copyright (c) 2018, The OpenThread Authors.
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

#include "sntp_client.hpp"

#if OPENTHREAD_CONFIG_SNTP_CLIENT_ENABLE

#include "instance/instance.hpp"

/**
 * @file
 *   This file implements the SNTP client.
 */

namespace ot {
namespace Sntp {

RegisterLogModule("SntpClnt");

Client::Client(Instance &aInstance)
    : InstanceLocator(aInstance)
    , mSocket(aInstance, *this)
    , mTimer(aInstance)
    , mUnixEra(0)
{
}

Error Client::Start(void)
{
    Error error;

    SuccessOrExit(error = mSocket.Open(Ip6::kNetifUnspecified));
    SuccessOrExit(error = mSocket.Bind(0));

exit:
    return error;
}

Error Client::Stop(void)
{
    for (Message &message : mPendingQueries)
    {
        QueryMetadata metadata;

        metadata.ReadFrom(message);
        Finalize(message, metadata, 0, kErrorAbort);
    }

    return mSocket.Close();
}

Error Client::Query(const QueryInfo &aQuery, ResponseHandler aHandler, void *aContext)
{
    Error             error;
    QueryMetadata     metadata;
    OwnedPtr<Message> message;
    Message          *messageCopy = nullptr;
    Header            header;
    Ip6::MessageInfo  messageInfo;

    VerifyOrExit(aQuery.IsValid(), error = kErrorInvalidArgs);

    header.Init();

    // The transmit timestamp is used only as a unique token which the
    // server copies into the originate timestamp of its response. A
    // random value does not disclose the device uptime and makes it
    // hard for an off-path attacker to forge a response.
    SuccessOrExit(error = GenerateTxTimestamp(header.GetTxTimestamp()));

    messageInfo = aQuery.GetMessageInfo();

    SuccessOrExit(error = mSocket.NewMessage(message));
    SuccessOrExit(error = message->Append(header));

    metadata.mResponseCallback.Set(aHandler, aContext);
    metadata.mTxTimestamp      = header.GetTxTimestamp();
    metadata.mRetxTime         = TimerMilli::GetNow() + kResponseTimeout;
    metadata.mSourceAddr       = messageInfo.GetSockAddr();
    metadata.mDestPort         = messageInfo.GetPeerPort();
    metadata.mDestAddr         = messageInfo.GetPeerAddr();
    metadata.mRetxCount        = 0;
    metadata.mSelectSourceAddr = metadata.mSourceAddr.IsUnspecified();

    UpdateSourceAddr(metadata);
    messageInfo.SetSockAddr(metadata.mSourceAddr);

    messageCopy = CopyAndEnqueueMessage(*message, metadata);
    VerifyOrExit(messageCopy != nullptr, error = kErrorNoBufs);

    SuccessOrExit(error = mSocket.SendTo(message.PassOwnership(), messageInfo));

    mTimer.FireAtIfEarlier(metadata.mRetxTime);
    messageCopy = nullptr;

exit:
    if (messageCopy != nullptr)
    {
        mPendingQueries.DequeueAndFree(*messageCopy);
    }

    return error;
}

Message *Client::CopyAndEnqueueMessage(const Message &aMessage, const QueryMetadata &aMetadata)
{
    OwnedPtr<Message> messageCopy;
    Message          *result = nullptr;

    SuccessOrExit(aMessage.Clone<kNoReservedHeader>(messageCopy));
    SuccessOrExit(aMetadata.AppendTo(*messageCopy));

    result = messageCopy.Get();
    mPendingQueries.Enqueue(messageCopy.PassOwnership());

exit:
    return result;
}

void Client::SendCopy(const Message &aMessage, const Ip6::MessageInfo &aMessageInfo)
{
    OwnedPtr<Message> messageCopy;

    SuccessOrExit(mSocket.CloneMessageWithout<QueryMetadata>(aMessage, messageCopy));
    IgnoreError(mSocket.SendTo(messageCopy.PassOwnership(), aMessageInfo));

exit:
    return;
}

Error Client::GenerateTxTimestamp(Timestamp &aTimestamp) const
{
    Error error;

    do
    {
        SuccessOrExit(error = Random::Crypto::Fill(aTimestamp));
    } while (aTimestamp.IsZero() || IsTxTimestampInUse(aTimestamp));

exit:
    return error;
}

bool Client::IsTxTimestampInUse(const Timestamp &aTimestamp) const
{
    bool          inUse = false;
    QueryMetadata metadata;

    for (const Message &message : mPendingQueries)
    {
        metadata.ReadFrom(message);

        if (metadata.mTxTimestamp == aTimestamp)
        {
            inUse = true;
            break;
        }
    }

    return inUse;
}

void Client::UpdateSourceAddr(QueryMetadata &aMetadata) const
{
    // Selects and records the source address for the next transmission
    // of a query, so that the destination address of the response can
    // be validated. An address given by the caller is left unchanged.
    // With platform UDP the platform selects the source address, which
    // is then not known and is left as unspecified.

    const Ip6::Address *sourceAddr;

    VerifyOrExit(aMetadata.mSelectSourceAddr);
#if OPENTHREAD_CONFIG_PLATFORM_UDP_ENABLE
    VerifyOrExit(!mSocket.ShouldUsePlatformUdp());
#endif

    sourceAddr = Get<Ip6::Ip6>().SelectSourceAddress(aMetadata.mDestAddr);

    if (sourceAddr != nullptr)
    {
        aMetadata.mSourceAddr = *sourceAddr;
    }
    else
    {
        aMetadata.mSourceAddr.Clear();
    }

exit:
    return;
}

Message *Client::FindRelatedQuery(const Header           &aResponseHeader,
                                  const Ip6::MessageInfo &aMessageInfo,
                                  QueryMetadata          &aMetadata)
{
    Message *matched = nullptr;

    for (Message &message : mPendingQueries)
    {
        aMetadata.ReadFrom(message);

        // The response must come from the server to which the query was
        // sent, and must be sent to the address the query came from.

        if ((aMetadata.mTxTimestamp == aResponseHeader.GetOriginateTimestamp()) &&
            (aMetadata.mDestAddr == aMessageInfo.GetPeerAddr()) &&
            (aMetadata.mDestPort == aMessageInfo.GetPeerPort()) &&
            (aMetadata.mSourceAddr.IsUnspecified() || (aMetadata.mSourceAddr == aMessageInfo.GetSockAddr())))
        {
            matched = &message;
            break;
        }
    }

    return matched;
}

void Client::Finalize(Message &aQuery, const QueryMetadata &aMetadata, uint64_t aTime, Error aResult)
{
    mPendingQueries.DequeueAndFree(aQuery);
    aMetadata.mResponseCallback.InvokeIfSet(aTime, aResult);
}

void Client::HandleTimer(void)
{
    NextFireTime     nextTime;
    QueryMetadata    metadata;
    Ip6::MessageInfo messageInfo;

    for (Message &message : mPendingQueries)
    {
        metadata.ReadFrom(message);

        if (nextTime.GetNow() >= metadata.mRetxTime)
        {
            if (metadata.mRetxCount >= kMaxRetransmit)
            {
                // No expected response.
                Finalize(message, metadata, 0, kErrorResponseTimeout);
                continue;
            }

            // Increment retransmission counter and timer.
            metadata.mRetxCount++;
            metadata.mRetxTime = nextTime.GetNow() + kResponseTimeout;
            UpdateSourceAddr(metadata);
            metadata.UpdateIn(message);

            // Retransmit
            messageInfo.SetPeerAddr(metadata.mDestAddr);
            messageInfo.SetPeerPort(metadata.mDestPort);
            messageInfo.SetSockAddr(metadata.mSourceAddr);

            SendCopy(message, messageInfo);
        }

        nextTime.UpdateIfEarlier(metadata.mRetxTime);
    }

    mTimer.FireAt(nextTime);
}

void Client::HandleUdpReceive(Message &aMessage, const Ip6::MessageInfo &aMessageInfo)
{
    Header        header;
    Message      *query;
    QueryMetadata metadata;

    SuccessOrExit(aMessage.Read(aMessage.GetOffset(), header));

    query = FindRelatedQuery(header, aMessageInfo, metadata);
    VerifyOrExit(query != nullptr);

    ProcessResponse(*query, metadata, header);

exit:
    return;
}

void Client::ProcessResponse(Message &aQuery, const QueryMetadata &aMetadata, Header &aResponseHeader)
{
    Error    error    = kErrorNone;
    uint64_t unixTime = 0;

    // Check if response came from the server.
    VerifyOrExit(aResponseHeader.GetMode() == Header::kModeServer, error = kErrorFailed);

    // Check the Kiss-o'-death packet.
    if (!aResponseHeader.GetStratum())
    {
        char kissCode[Header::kKissCodeLength + 1];

        memcpy(kissCode, aResponseHeader.GetKissCode(), Header::kKissCodeLength);
        kissCode[Header::kKissCodeLength] = kNullChar;

        LogInfo("SNTP response contains the Kiss-o'-death packet with %s code", kissCode);
        ExitNow(error = kErrorBusy);
    }

    VerifyOrExit(!aResponseHeader.GetTxTimestamp().IsZero(), error = kErrorFailed);

    // The NTP time starts at 1900 while the unix epoch starts at 1970.
    // Due to NTP protocol limitation, this module stops working correctly after around year 2106, if
    // unix era is not updated. This seems to be a reasonable limitation for now. Era number cannot be
    // obtained using NTP protocol, and client of this module is responsible to set it properly.
    unixTime = GetUnixEra() * (1ULL << 32);

    if (aResponseHeader.GetTxTimestamp().GetSeconds() > kTimeAt1970)
    {
        unixTime += static_cast<uint64_t>(aResponseHeader.GetTxTimestamp().GetSeconds()) - kTimeAt1970;
    }
    else
    {
        unixTime += static_cast<uint64_t>(aResponseHeader.GetTxTimestamp().GetSeconds()) + (1ULL << 32) - kTimeAt1970;
    }

exit:
    Finalize(aQuery, aMetadata, unixTime, error);
}

} // namespace Sntp
} // namespace ot

#endif // OPENTHREAD_CONFIG_SNTP_CLIENT_ENABLE
