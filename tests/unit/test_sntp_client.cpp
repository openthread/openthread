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

#include <openthread/config.h>

#include <string.h>

#include "test_platform.h"
#include "test_util.hpp"

#include <openthread/ip6.h>
#include <openthread/sntp.h>
#include <openthread/platform/radio.h>
#if OPENTHREAD_CONFIG_PLATFORM_UDP_ENABLE
#include <openthread/platform/udp.h>
#endif

#include "common/clearable.hpp"
#include "common/encoding.hpp"
#include "common/equatable.hpp"
#include "common/owned_ptr.hpp"
#include "common/time.hpp"
#include "instance/instance.hpp"

#if OPENTHREAD_CONFIG_SNTP_CLIENT_ENABLE

namespace ot {

static constexpr uint32_t kRetxTime    = OPENTHREAD_CONFIG_SNTP_CLIENT_RESPONSE_TIMEOUT;
static constexpr uint16_t kNtpPort     = 123;
static constexpr uint32_t kTimeAt1970  = 2208988800UL;
static constexpr uint32_t kTrustedTime = 1700000000;
static constexpr uint32_t kForgedTime  = 1;

// The server address does not match the 64-bit prefix of any address of
// the device, so that a query sent to it is passed to the host.
// `kNearAddress` has a longer prefix match with the server address than
// `kFarAddress`, so it is the source address that is selected when both
// addresses are assigned to the device.

static const char kServerAddress[]      = "2001:db8::1";
static const char kOtherServerAddress[] = "2001:db8::99";
static const char kNearAddress[]        = "2001:db8:0:1::2";
static const char kFarAddress[]         = "2001:db8:0:2::2";

OT_TOOL_PACKED_BEGIN
struct NtpTimestamp : public Equatable<NtpTimestamp>
{
    uint32_t mSeconds;  // Big-endian
    uint32_t mFraction; // Big-endian
} OT_TOOL_PACKED_END;

OT_TOOL_PACKED_BEGIN
struct NtpMessage : public Clearable<NtpMessage>
{
    static constexpr uint8_t kFlagsServer = (4 << 3) | 4; // Version 4, mode 4 (server)

    uint8_t      mFlags;
    uint8_t      mStratum;
    uint8_t      mPoll;
    uint8_t      mPrecision;
    uint32_t     mRootDelay;
    uint32_t     mRootDispersion;
    uint32_t     mReferenceId;
    NtpTimestamp mReferenceTimestamp;
    NtpTimestamp mOriginateTimestamp;
    NtpTimestamp mRxTimestamp;
    NtpTimestamp mTxTimestamp;
} OT_TOOL_PACKED_END;

static_assert(sizeof(NtpMessage) == 48, "NtpMessage is not packed");

struct SentQuery : public Clearable<SentQuery>
{
    uint16_t     mCount;
    NtpTimestamp mTimestamp;
    Ip6::Address mSourceAddr;
    uint16_t     mSourcePort;
};

struct Result
{
    static void Handle(void *aContext, uint64_t aTime, otError aError)
    {
        Result &self = *static_cast<Result *>(aContext);

        self.mCount++;
        self.mTime  = aTime;
        self.mError = aError;
    }

    uint16_t mCount = 0;
    uint64_t mTime  = 0;
    otError  mError = OT_ERROR_NONE;
};

static Instance *sInstance;
static uint32_t  sNow       = 0;
static uint32_t  sAlarmTime = 0;
static bool      sAlarmOn   = false;
static SentQuery sSentQuery; // The last query sent by the SNTP client

static otRadioFrame sRadioTxFrame;
static uint8_t      sRadioTxFramePsdu[OT_RADIO_FRAME_MAX_SIZE];

static void RecordSentQuery(const Message      &aMessage,
                            uint16_t            aOffset,
                            const Ip6::Address &aSourceAddr,
                            uint16_t            aSourcePort)
{
    NtpMessage query;

    SuccessOrQuit(aMessage.Read(aOffset, query));

    sSentQuery.mCount++;
    sSentQuery.mTimestamp  = query.mTxTimestamp;
    sSentQuery.mSourceAddr = aSourceAddr;
    sSentQuery.mSourcePort = aSourcePort;
}

//----------------------------------------------------------------------------------------------------------------------
// Platform APIs

extern "C" {

void otPlatAlarmMilliStop(otInstance *) { sAlarmOn = false; }

void otPlatAlarmMilliStartAt(otInstance *, uint32_t aT0, uint32_t aDt)
{
    sAlarmOn   = true;
    sAlarmTime = aT0 + aDt;
}

uint32_t otPlatAlarmMilliGetNow(void) { return sNow; }

otRadioFrame *otPlatRadioGetTransmitBuffer(otInstance *) { return &sRadioTxFrame; }

#if OPENTHREAD_CONFIG_PLATFORM_UDP_ENABLE
otError otPlatUdpSend(otUdpSocket *aUdpSocket, otMessage *aMessage, const otMessageInfo *aMessageInfo)
{
    const Ip6::MessageInfo &messageInfo = AsCoreType(aMessageInfo);

    if (messageInfo.GetPeerPort() == kNtpPort)
    {
        RecordSentQuery(AsCoreType(aMessage), 0, messageInfo.GetSockAddr(), aUdpSocket->mSockName.mPort);
    }

    otMessageFree(aMessage);

    return OT_ERROR_NONE;
}
#endif

} // extern "C"

static void HandleIp6Receive(otMessage *aMessage, void *)
{
    // Called with the IPv6 messages that the device passes to the host.

    Message     &message = AsCoreType(aMessage);
    Ip6::Headers headers;

    SuccessOrQuit(headers.ParseFrom(message));

    if (headers.IsUdp() && (headers.GetDestinationPort() == kNtpPort))
    {
        RecordSentQuery(message, sizeof(Ip6::Header) + sizeof(Ip6::UdpHeader), headers.GetSourceAddress(),
                        headers.GetSourcePort());
    }

    message.Free();
}

//----------------------------------------------------------------------------------------------------------------------

static void ProcessTasklets(void)
{
    while (otTaskletsArePending(sInstance))
    {
        otTaskletsProcess(sInstance);
    }
}

static void AdvanceTime(uint32_t aDuration)
{
    uint32_t time = sNow + aDuration;

    ProcessTasklets();

    while (sAlarmOn && (TimeMilli(sAlarmTime) <= TimeMilli(time)))
    {
        sNow     = sAlarmTime;
        sAlarmOn = false;
        otPlatAlarmMilliFired(sInstance);
        ProcessTasklets();
    }

    sNow = time;
}

static Ip6::Address AddressFrom(const char *aString)
{
    Ip6::Address address;

    SuccessOrQuit(address.FromString(aString));

    return address;
}

static void AddAddress(Ip6::Netif::UnicastAddress &aAddress, const char *aString)
{
    aAddress.InitAsThreadOrigin();
    aAddress.SetAddress(AddressFrom(aString));
    sInstance->Get<ThreadNetif>().AddUnicastAddress(aAddress);
}

static void InitTest(void)
{
    sNow     = 0;
    sAlarmOn = false;
    sSentQuery.Clear();

    memset(&sRadioTxFrame, 0, sizeof(sRadioTxFrame));
    sRadioTxFrame.mPsdu = sRadioTxFramePsdu;

    sInstance = testInitInstance();
    VerifyOrQuit(sInstance != nullptr);

    otIp6SetReceiveCallback(sInstance, HandleIp6Receive, nullptr);
    SuccessOrQuit(otIp6SetEnabled(sInstance, true));
    AdvanceTime(0);
}

static void FinalizeTest(void)
{
    SuccessOrQuit(otIp6SetEnabled(sInstance, false));
    AdvanceTime(0);

    // Make sure there is no message/buffer leak
    VerifyOrQuit(sInstance->Get<MessagePool>().GetFreeBufferCount() ==
                 sInstance->Get<MessagePool>().GetTotalBufferCount());
    testFreeInstance(sInstance);
}

static void SendQuery(Result &aResult, const Ip6::Address &aSourceAddr)
{
    Ip6::MessageInfo messageInfo;
    otSntpQuery      query;

    messageInfo.SetPeerAddr(AddressFrom(kServerAddress));
    messageInfo.SetPeerPort(kNtpPort);
    messageInfo.SetSockAddr(aSourceAddr);

    query.mMessageInfo = &messageInfo;
    SuccessOrQuit(otSntpClientQuery(sInstance, &query, Result::Handle, &aResult));
    AdvanceTime(0);
}

static void InjectResponse(const char *aPeerAddr, uint16_t aPeerPort, const char *aSockAddr, uint32_t aUnixTime)
{
    // Injects a response to the last sent query.

    OwnedPtr<Message> message;
    NtpMessage        response;
    Ip6::MessageInfo  messageInfo;

    SuccessOrQuit(sInstance->Get<MessagePool>().Allocate(Message::kTypeOther, message));

    response.Clear();
    response.mFlags                = NtpMessage::kFlagsServer;
    response.mStratum              = 1;
    response.mOriginateTimestamp   = sSentQuery.mTimestamp;
    response.mTxTimestamp.mSeconds = BigEndian::HostSwap32(aUnixTime + kTimeAt1970);
    SuccessOrQuit(message->Append(response));

    messageInfo.SetPeerAddr(AddressFrom(aPeerAddr));
    messageInfo.SetPeerPort(aPeerPort);
    messageInfo.SetSockAddr(AddressFrom(aSockAddr));
    messageInfo.SetSockPort(sSentQuery.mSourcePort);

    sInstance->Get<Ip6::Udp>().HandlePayload(*message, messageInfo);
}

static void VerifySelectedSourceAddr(const char *aAddress)
{
    // Verifies the source address of the last sent query, when the
    // caller did not specify one. With platform UDP the platform
    // selects the source address, so it is passed as unspecified.

#if OPENTHREAD_CONFIG_PLATFORM_UDP_ENABLE
    OT_UNUSED_VARIABLE(aAddress);
    VerifyOrQuit(sSentQuery.mSourceAddr.IsUnspecified());
#else
    VerifyOrQuit(sSentQuery.mSourceAddr == AddressFrom(aAddress));
#endif
}

static void VerifyAccepted(const Result &aResult)
{
    VerifyOrQuit(aResult.mCount == 1);
    SuccessOrQuit(aResult.mError);
    VerifyOrQuit(aResult.mTime == kTrustedTime);
}

//----------------------------------------------------------------------------------------------------------------------

void TestSntpClientResponseValidation(void)
{
    // Validates the source address selected for a query, and that a
    // response is accepted only from the queried server and only on
    // the selected address when it is known.

    Ip6::Netif::UnicastAddress nearAddr;
    Ip6::Netif::UnicastAddress farAddr;
    Ip6::Address               unspecified;
    Result                     result;

    printf("TestSntpClientResponseValidation\n");

    InitTest();
    AddAddress(nearAddr, kNearAddress);
    AddAddress(farAddr, kFarAddress);
    unspecified.Clear();

    SendQuery(result, unspecified);
    VerifyOrQuit(sSentQuery.mCount == 1);
    VerifySelectedSourceAddr(kNearAddress);

    // Wrong peer address
    InjectResponse(kOtherServerAddress, kNtpPort, kNearAddress, kForgedTime);
    VerifyOrQuit(result.mCount == 0);

    // Wrong peer port
    InjectResponse(kServerAddress, kNtpPort + 1, kNearAddress, kForgedTime);
    VerifyOrQuit(result.mCount == 0);

#if !OPENTHREAD_CONFIG_PLATFORM_UDP_ENABLE
    // Not the address from which the query was sent
    InjectResponse(kServerAddress, kNtpPort, kFarAddress, kForgedTime);
    VerifyOrQuit(result.mCount == 0);
#endif

    InjectResponse(kServerAddress, kNtpPort, kNearAddress, kTrustedTime);
    VerifyAccepted(result);

    sInstance->Get<ThreadNetif>().RemoveUnicastAddress(nearAddr);
    sInstance->Get<ThreadNetif>().RemoveUnicastAddress(farAddr);
    FinalizeTest();
}

void TestSntpClientRetransmission(void)
{
    // Validates that a retransmission keeps the transmit timestamp and
    // selects the source address again, after the address used by the
    // first transmission is removed.

    Ip6::Netif::UnicastAddress nearAddr;
    Ip6::Netif::UnicastAddress farAddr;
    Ip6::Address               unspecified;
    NtpTimestamp               timestamp;
    Result                     result;

    printf("TestSntpClientRetransmission\n");

    InitTest();
    AddAddress(nearAddr, kNearAddress);
    AddAddress(farAddr, kFarAddress);
    unspecified.Clear();

    SendQuery(result, unspecified);
    VerifyOrQuit(sSentQuery.mCount == 1);
    VerifySelectedSourceAddr(kNearAddress);
    timestamp = sSentQuery.mTimestamp;

    sInstance->Get<ThreadNetif>().RemoveUnicastAddress(nearAddr);

    AdvanceTime(kRetxTime);
    VerifyOrQuit(sSentQuery.mCount == 2);
    VerifyOrQuit(sSentQuery.mTimestamp == timestamp);
    VerifySelectedSourceAddr(kFarAddress);
    VerifyOrQuit(result.mCount == 0);

#if !OPENTHREAD_CONFIG_PLATFORM_UDP_ENABLE
    // The address used by the first transmission is no longer valid
    InjectResponse(kServerAddress, kNtpPort, kNearAddress, kForgedTime);
    VerifyOrQuit(result.mCount == 0);
#endif

    InjectResponse(kServerAddress, kNtpPort, kFarAddress, kTrustedTime);
    VerifyAccepted(result);

    sInstance->Get<ThreadNetif>().RemoveUnicastAddress(farAddr);
    FinalizeTest();
}

void TestSntpClientSpecifiedSourceAddress(void)
{
    // Validates that a source address specified by the caller is used
    // for all transmissions, even if another address would be selected,
    // and that a response is accepted only on this address.

    Ip6::Netif::UnicastAddress nearAddr;
    Ip6::Netif::UnicastAddress farAddr;
    NtpTimestamp               timestamp;
    Result                     result;

    printf("TestSntpClientSpecifiedSourceAddress\n");

    InitTest();
    AddAddress(nearAddr, kNearAddress);
    AddAddress(farAddr, kFarAddress);

    SendQuery(result, farAddr.GetAddress());
    VerifyOrQuit(sSentQuery.mCount == 1);
    VerifyOrQuit(sSentQuery.mSourceAddr == farAddr.GetAddress());
    timestamp = sSentQuery.mTimestamp;

    AdvanceTime(kRetxTime);
    VerifyOrQuit(sSentQuery.mCount == 2);
    VerifyOrQuit(sSentQuery.mTimestamp == timestamp);
    VerifyOrQuit(sSentQuery.mSourceAddr == farAddr.GetAddress());

    InjectResponse(kServerAddress, kNtpPort, kNearAddress, kForgedTime);
    VerifyOrQuit(result.mCount == 0);

    InjectResponse(kServerAddress, kNtpPort, kFarAddress, kTrustedTime);
    VerifyAccepted(result);

    sInstance->Get<ThreadNetif>().RemoveUnicastAddress(nearAddr);
    sInstance->Get<ThreadNetif>().RemoveUnicastAddress(farAddr);
    FinalizeTest();
}

} // namespace ot

#endif // OPENTHREAD_CONFIG_SNTP_CLIENT_ENABLE

int main(void)
{
#if OPENTHREAD_CONFIG_SNTP_CLIENT_ENABLE
    ot::TestSntpClientResponseValidation();
    ot::TestSntpClientRetransmission();
    ot::TestSntpClientSpecifiedSourceAddress();
    printf("All tests passed\n");
#else
    printf("SNTP_CLIENT feature is not enabled\n");
#endif
    return 0;
}
