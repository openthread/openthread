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

#include <stdio.h>

#include <openthread/link_metrics.h>

#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"
#include "thread/mle.hpp"
#include "thread/mle_tlvs.hpp"

namespace ot {

class UnitTester
{
public:
    // Decrypts a copy of a received MLE message the same way
    // `Mle::HandleUdpReceive()` does. On success, the offset of
    // `aDecrypted` is set to the first TLV after the command.
    static bool DecryptMleMessage(Nexus::Node            &aReceiver,
                                  const Message          &aMessage,
                                  const Ip6::MessageInfo &aMessageInfo,
                                  OwnedPtr<Message>      &aDecrypted,
                                  uint8_t                &aCommand)
    {
        bool                     decrypted = false;
        uint8_t                  securitySuite;
        Mle::Mle::AesCcmAuthData authData;

        SuccessOrQuit(aMessage.Clone<kNoReservedHeader>(aDecrypted));

        SuccessOrQuit(aDecrypted->ReadAtAndAdvanceOffset(securitySuite));
        VerifyOrExit(securitySuite == Mle::Mle::k154Security);

        SuccessOrQuit(aDecrypted->ReadAtAndAdvanceOffset(authData.mSecurityHeader));
        VerifyOrQuit(authData.mSecurityHeader.IsSecurityControlValid());

        authData.mSenderAddr   = aMessageInfo.GetPeerAddr();
        authData.mReceiverAddr = aMessageInfo.GetSockAddr();

        SuccessOrQuit(aReceiver.Get<Mle::Mle>().ProcessMessageSecurity(Crypto::AesCcm::kDecrypt, *aDecrypted,
                                                                       aDecrypted->GetOffset(), authData));
        SuccessOrQuit(aDecrypted->ReadAtAndAdvanceOffset(aCommand));
        decrypted = true;

    exit:
        return decrypted;
    }
};

namespace Nexus {

static constexpr uint32_t kFormNetworkTime = 13 * 1000;
static constexpr uint32_t kAttachTime      = 5 * 1000;
static constexpr uint32_t kProbeTime       = 1 * 1000;

static constexpr uint8_t kSeriesId       = 1;
static constexpr uint8_t kMaxProbeLength = 64;

struct ProbeInfo : public Clearable<ProbeInfo>
{
    uint16_t mNumProbes;
    uint8_t  mSeriesId;
    uint16_t mDataLength;
    uint8_t  mData[kMaxProbeLength];
};

struct ProbeContext
{
    Node     *mReceiver;
    ProbeInfo mInfo;
};

static bool HandleMleUdp(void *aContext, const otMessage *aMessage, const otMessageInfo *aMessageInfo)
{
    ProbeContext           &context     = *static_cast<ProbeContext *>(aContext);
    ProbeInfo              &info        = context.mInfo;
    const Ip6::MessageInfo &messageInfo = AsCoreType(aMessageInfo);
    OwnedPtr<Message>       message;
    OffsetRange             offsetRange;
    uint8_t                 command;

    VerifyOrExit(messageInfo.GetSockPort() == Mle::kUdpPort);
    VerifyOrExit(
        UnitTester::DecryptMleMessage(*context.mReceiver, AsCoreType(aMessage), messageInfo, message, command));
    VerifyOrExit(command == Mle::kCommandLinkProbe);

    SuccessOrQuit(Tlv::FindTlvValueOffsetRange(*message, Mle::Tlv::kLinkProbe, offsetRange));

    SuccessOrQuit(message->Read(offsetRange, info.mSeriesId));
    offsetRange.AdvanceOffset(sizeof(info.mSeriesId));

    info.mDataLength = offsetRange.GetLength();
    VerifyOrQuit(info.mDataLength <= sizeof(info.mData));
    message->ReadBytes(offsetRange, info.mData);

    info.mNumProbes++;

exit:
    return false;
}

static void FillStackWithNonZero(void)
{
    // Leaves non-zero bytes in the stack area that the next function
    // call uses, so that any uninitialized stack memory it sends is
    // detected regardless of what ran before.

    static constexpr uint16_t kSize    = 2048;
    static constexpr uint8_t  kPattern = 0xa5;

    volatile uint8_t buffer[kSize];

    for (volatile uint8_t &byte : buffer)
    {
        byte = kPattern;
    }
}

void TestLinkProbePayload(void)
{
    // Validates that the data in a Link Probe TLV sent by
    // `otLinkMetricsSendLinkProbe()` has the requested length and
    // contains only zeros, and not leftover memory of the sender.

    static constexpr uint8_t kProbeLengths[] = {0, 1, kMaxProbeLength};

    // Called through a `volatile` pointer so it cannot be inlined.
    void (*volatile fillStack)(void) = FillStackWithNonZero;

    Core               nexus;
    Node              &sender   = nexus.CreateNode();
    Node              &neighbor = nexus.CreateNode();
    ProbeContext       context;
    Ip6::Udp::Receiver receiver(HandleMleUdp, &context);

    context.mReceiver = &neighbor;

    nexus.AdvanceTime(0);

    Log("Form a network with `sender` as leader and `neighbor` as its child");

    sender.Form();
    nexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(sender.Get<Mle::Mle>().IsLeader());

    neighbor.Join(sender, Node::kAsFed);
    nexus.AdvanceTime(kAttachTime);
    VerifyOrQuit(neighbor.Get<Mle::Mle>().IsChild());

    SuccessOrQuit(neighbor.Get<Ip6::Udp>().AddReceiver(receiver));

    for (uint8_t length : kProbeLengths)
    {
        const Ip6::Address &destination = neighbor.Get<ThreadNetif>().GetLinkLocalAddress();
        uint16_t            nonZero     = 0;
        Error               error;

        context.mInfo.Clear();

        fillStack();
        error = otLinkMetricsSendLinkProbe(&sender.GetInstance(), &destination, kSeriesId, length);
        SuccessOrQuit(error);

        nexus.AdvanceTime(kProbeTime);

        VerifyOrQuit(context.mInfo.mNumProbes == 1);
        VerifyOrQuit(context.mInfo.mSeriesId == kSeriesId);
        VerifyOrQuit(context.mInfo.mDataLength == length);

        for (uint8_t i = 0; i < length; i++)
        {
            nonZero += (context.mInfo.mData[i] != 0) ? 1 : 0;
        }

        Log("Link Probe with %u bytes of data: %u non-zero", length, nonZero);
        VerifyOrQuit(nonZero == 0);
    }

    SuccessOrQuit(neighbor.Get<Ip6::Udp>().RemoveReceiver(receiver));
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestLinkProbePayload();
    printf("All tests passed\n");
    return 0;
}
