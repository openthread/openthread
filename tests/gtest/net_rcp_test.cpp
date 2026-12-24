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
 *   Tests for the network RCP framing, retry shim, shim transport and interface.
 */

#include <gtest/gtest.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <vector>

#include "lib/url/url.hpp"
#include "posix/platform/net_rcp_framing.hpp"
#include "posix/platform/net_rcp_interface.hpp"
#include "posix/platform/net_rcp_shim.hpp"
#include "posix/platform/net_rcp_shim_transport.hpp"

namespace ot {
namespace Posix {
namespace NetRcp {
namespace {

typedef std::vector<uint8_t> Bytes;

//---------------------------------------------------------------------------------------------------------------------
// Framing

struct Frames
{
    std::vector<Bytes> mFrames;
};

void CollectFrame(void *aContext, const uint8_t *aFrame, uint16_t aLength)
{
    static_cast<Frames *>(aContext)->mFrames.push_back(Bytes(aFrame, aFrame + aLength));
}

Bytes Prefixed(const Bytes &aFrame)
{
    Bytes out(kLengthFieldSize);

    EXPECT_EQ(EncodeFramePrefix(static_cast<uint16_t>(aFrame.size()), out.data()), OT_ERROR_NONE);
    out.insert(out.end(), aFrame.begin(), aFrame.end());

    return out;
}

TEST(PosixNetRcpFraming, PrefixIsBigEndianLength)
{
    uint8_t prefix[kLengthFieldSize];

    ASSERT_EQ(EncodeFramePrefix(0x0102, prefix), OT_ERROR_NONE);
    EXPECT_EQ(prefix[0], 0x01);
    EXPECT_EQ(prefix[1], 0x02);
    EXPECT_EQ(EncodeFramePrefix(0, prefix), OT_ERROR_INVALID_ARGS);
    EXPECT_EQ(EncodeFramePrefix(kMaxFrameLength + 1, prefix), OT_ERROR_INVALID_ARGS);
}

TEST(PosixNetRcpFraming, ReassemblerYieldsFramesSplitAnywhere)
{
    Bytes a = Prefixed(Bytes{0x80, 0x06, 0x00});
    Bytes b = Prefixed(Bytes(kMaxFrameLength, 0x42));
    Bytes stream;

    stream.insert(stream.end(), a.begin(), a.end());
    stream.insert(stream.end(), b.begin(), b.end());

    for (size_t split = 0; split <= stream.size(); split += (split < 10 ? 1 : 97))
    {
        FrameReassembler reassembler;
        Frames           frames;

        ASSERT_EQ(reassembler.Feed(stream.data(), split, CollectFrame, &frames), OT_ERROR_NONE);
        ASSERT_EQ(reassembler.Feed(stream.data() + split, stream.size() - split, CollectFrame, &frames), OT_ERROR_NONE);
        ASSERT_EQ(frames.mFrames.size(), 2u) << split;
        EXPECT_EQ(frames.mFrames[0], (Bytes{0x80, 0x06, 0x00}));
        EXPECT_EQ(frames.mFrames[1].size(), kMaxFrameLength);
        EXPECT_FALSE(reassembler.IsMidFrame());
    }
}

TEST(PosixNetRcpFraming, ReassemblerRefusesBadLength)
{
    FrameReassembler reassembler;
    Frames           frames;
    Bytes            zero     = {0x00, 0x00};
    Bytes            oversize = {0x05, 0xDD};

    EXPECT_EQ(reassembler.Feed(zero.data(), zero.size(), CollectFrame, &frames), OT_ERROR_PARSE);
    reassembler.Reset();
    EXPECT_EQ(reassembler.Feed(oversize.data(), oversize.size(), CollectFrame, &frames), OT_ERROR_PARSE);
}

//---------------------------------------------------------------------------------------------------------------------
// Shim codec

Bytes Data(uint32_t aSeq, uint32_t aBase, const Bytes &aFrame)
{
    Bytes out(kShimMaxDatagram);

    out.resize(EncodeShimData(aSeq, aBase, aFrame.data(), static_cast<uint16_t>(aFrame.size()), out.data()));

    return out;
}

Bytes Ack(uint32_t aNext, uint32_t aMask)
{
    Bytes out(kShimAckSize);

    EncodeShimAck(aNext, aMask, out.data());

    return out;
}

TEST(PosixNetRcpShim, DecodeDataAckAndErrors)
{
    Bytes       data      = Data(5, 3, Bytes{1, 2});
    Bytes       keepAlive = Data(6, 3, Bytes());
    Bytes       ack       = Ack(0x01020304, 0x80000001);
    Bytes       tooLong   = Data(0, 0, Bytes(kMaxFrameLength, 0));
    ShimMessage message;

    EXPECT_EQ(data, (Bytes{0x01, 0, 0, 0, 5, 0, 0, 0, 3, 1, 2}));
    ASSERT_EQ(DecodeShim(data.data(), data.size(), message), OT_ERROR_NONE);
    EXPECT_EQ(message.mKind, kShimData);
    EXPECT_EQ(message.mSeq, 5u);
    EXPECT_EQ(message.mBase, 3u);
    EXPECT_EQ(Bytes(message.mFrame, message.mFrame + message.mFrameLength), (Bytes{1, 2}));

    ASSERT_EQ(DecodeShim(keepAlive.data(), keepAlive.size(), message), OT_ERROR_NONE);
    EXPECT_EQ(message.mFrameLength, 0);

    EXPECT_EQ(ack, (Bytes{0x02, 1, 2, 3, 4, 0x80, 0, 0, 1}));
    ASSERT_EQ(DecodeShim(ack.data(), ack.size(), message), OT_ERROR_NONE);
    EXPECT_EQ(message.mKind, kShimAck);
    EXPECT_EQ(message.mNext, 0x01020304u);
    EXPECT_EQ(message.mMask, 0x80000001u);

    EXPECT_EQ(DecodeShim(ack.data(), ack.size() - 1, message), OT_ERROR_PARSE);
    EXPECT_EQ(DecodeShim(data.data(), kShimDataHeaderSize - 1, message), OT_ERROR_PARSE);
    tooLong.push_back(0);
    EXPECT_EQ(DecodeShim(tooLong.data(), tooLong.size(), message), OT_ERROR_PARSE);
    data[0] = 0x03;
    EXPECT_EQ(DecodeShim(data.data(), data.size(), message), OT_ERROR_PARSE);
}

//---------------------------------------------------------------------------------------------------------------------
// Shim sender

struct Sent
{
    std::vector<uint32_t> mSeqs;
    std::vector<uint32_t> mBases;
};

void CollectSent(void *aContext, const uint8_t *aDatagram, uint16_t aLength)
{
    Sent       *sent = static_cast<Sent *>(aContext);
    ShimMessage message;

    ASSERT_EQ(DecodeShim(aDatagram, aLength, message), OT_ERROR_NONE);
    sent->mSeqs.push_back(message.mSeq);
    sent->mBases.push_back(message.mBase);
}

const uint8_t kFrame[] = {0x80, 0x02, 0x01};

TEST(PosixNetRcpShim, SenderSendsAtOnceThenEveryRetryWithoutBackoff)
{
    ShimSender sender;
    Sent       sent;

    ASSERT_TRUE(sender.Push(kFrame, sizeof(kFrame), 0));
    EXPECT_EQ(sender.Process(0, CollectSent, &sent), kShimRetryDefaultUs);
    EXPECT_EQ(sent.mSeqs, (std::vector<uint32_t>{0}));

    sender.Process(4999, CollectSent, &sent);
    EXPECT_EQ(sent.mSeqs.size(), 1u);

    for (uint64_t t = 5000; t <= 50000; t += 5000)
    {
        EXPECT_EQ(sender.Process(t, CollectSent, &sent), t + kShimRetryDefaultUs);
    }

    EXPECT_EQ(sent.mSeqs.size(), 11u);
    EXPECT_EQ(sender.mRetransmissions, 10u);
}

TEST(PosixNetRcpShim, SenderRetryIntervalIsConfigurable)
{
    ShimSender sender;
    Sent       sent;

    sender.Reset(2000);
    ASSERT_TRUE(sender.Push(kFrame, sizeof(kFrame), 0));
    EXPECT_EQ(sender.Process(0, CollectSent, &sent), 2000u);
    sender.Process(2000, CollectSent, &sent);
    EXPECT_EQ(sent.mSeqs.size(), 2u);
}

TEST(PosixNetRcpShim, SenderGivesUpAfterTwoSeconds)
{
    ShimSender sender;
    Sent       sent;

    ASSERT_TRUE(sender.Push(kFrame, sizeof(kFrame), 0));
    ASSERT_TRUE(sender.Push(kFrame, sizeof(kFrame), 1000000));
    sender.Process(1000000, CollectSent, &sent);
    sent = Sent();

    sender.Process(kShimMaxAgeUs, CollectSent, &sent);
    EXPECT_EQ(sender.mExpired, 1u);
    EXPECT_EQ(sender.GetBase(), 1u);
    EXPECT_EQ(sent.mSeqs, (std::vector<uint32_t>{1}));
    EXPECT_EQ(sent.mBases, (std::vector<uint32_t>{1}));

    EXPECT_EQ(sender.Process(1000000 + kShimMaxAgeUs, CollectSent, &sent), kNoDeadline);
    EXPECT_EQ(sender.mExpired, 2u);
    EXPECT_EQ(sender.GetBase(), 2u);
}

TEST(PosixNetRcpShim, SenderWindowAndBudget)
{
    ShimSender sender;
    Bytes      large(kMaxFrameLength, 0);

    for (uint32_t i = 0; i < kShimWindow; i++)
    {
        ASSERT_TRUE(sender.Push(kFrame, sizeof(kFrame), 0));
    }

    EXPECT_FALSE(sender.Push(kFrame, sizeof(kFrame), 0));

    sender.Reset(kShimRetryDefaultUs);

    for (uint32_t i = 0; i < kShimBudget / kMaxFrameLength; i++)
    {
        ASSERT_TRUE(sender.Push(large.data(), kMaxFrameLength, 0));
    }

    EXPECT_FALSE(sender.Push(large.data(), kMaxFrameLength, 0));
    EXPECT_TRUE(sender.Push(kFrame, sizeof(kFrame), 0));
}

TEST(PosixNetRcpShim, SenderAckFreesCumulativeAndMasked)
{
    ShimSender sender;
    Sent       sent;

    for (int i = 0; i < 5; i++)
    {
        ASSERT_TRUE(sender.Push(kFrame, sizeof(kFrame), 0));
    }

    sender.Process(0, CollectSent, &sent);

    // next = 1 and seq 3 buffered (bit 1 means next + 2).
    sender.HandleAck(1, 0x2);
    EXPECT_EQ(sender.mAcked, 2u);
    EXPECT_EQ(sender.GetBase(), 1u);

    sent = Sent();
    sender.Process(kShimRetryDefaultUs, CollectSent, &sent);
    EXPECT_EQ(sent.mSeqs, (std::vector<uint32_t>{1, 2, 4}));

    sender.HandleAck(0, 0);
    EXPECT_EQ(sender.mAcked, 2u);

    sender.HandleAck(5, 0);
    EXPECT_EQ(sender.mAcked, 5u);
    EXPECT_EQ(sender.GetHeldCount(), 0u);
    EXPECT_EQ(sender.GetBase(), 5u);
}

TEST(PosixNetRcpShim, SerialNumberOrderWraps)
{
    ShimReceiver receiver;
    Frames       frames;
    ShimMessage  message;
    uint32_t     next, mask;
    Bytes        frame = {1};

    // Walk the receiver up to the wrap: each base is less than 2^31 ahead, so the gap below it is skipped.
    message.mKind        = kShimData;
    message.mFrame       = frame.data();
    message.mFrameLength = 1;

    for (uint32_t base : {0x60000000u, 0xC0000000u, 0xFFFFFFFEu})
    {
        message.mSeq  = base;
        message.mBase = base;
        receiver.HandleData(message, CollectFrame, &frames, next, mask);
    }

    EXPECT_EQ(receiver.mLost, 0xFFFFFFFEu - 2);
    frames.mFrames.clear();
    message.mSeq = 0xFFFFFFFE;
    receiver.HandleData(message, CollectFrame, &frames, next, mask);
    EXPECT_EQ(receiver.mDuplicates, 1u);
    EXPECT_EQ(next, 0xFFFFFFFFu);
    message.mSeq = 0xFFFFFFFF;
    receiver.HandleData(message, CollectFrame, &frames, next, mask);
    EXPECT_EQ(next, 0u);
    message.mSeq = 0;
    receiver.HandleData(message, CollectFrame, &frames, next, mask);
    EXPECT_EQ(next, 1u);
    EXPECT_EQ(frames.mFrames.size(), 2u);
}

//---------------------------------------------------------------------------------------------------------------------
// Shim receiver

ShimMessage DataMessage(uint32_t aSeq, uint32_t aBase, const Bytes &aFrame)
{
    ShimMessage message;

    message.mKind        = kShimData;
    message.mSeq         = aSeq;
    message.mBase        = aBase;
    message.mFrame       = aFrame.data();
    message.mFrameLength = static_cast<uint16_t>(aFrame.size());

    return message;
}

TEST(PosixNetRcpShim, ReceiverDeliversInOrderAndBuffers)
{
    ShimReceiver receiver;
    Frames       frames;
    Bytes        f0 = {10}, f1 = {11}, f2 = {12};
    uint32_t     next, mask;

    receiver.HandleData(DataMessage(2, 0, f2), CollectFrame, &frames, next, mask);
    EXPECT_EQ(next, 0u);
    EXPECT_EQ(mask, 0x2u);
    EXPECT_TRUE(frames.mFrames.empty());

    receiver.HandleData(DataMessage(0, 0, f0), CollectFrame, &frames, next, mask);
    EXPECT_EQ(next, 1u);
    EXPECT_EQ(mask, 0x1u);

    receiver.HandleData(DataMessage(1, 0, f1), CollectFrame, &frames, next, mask);
    EXPECT_EQ(next, 3u);
    EXPECT_EQ(mask, 0u);
    EXPECT_EQ(frames.mFrames, (std::vector<Bytes>{f0, f1, f2}));

    receiver.HandleData(DataMessage(1, 0, f1), CollectFrame, &frames, next, mask);
    EXPECT_EQ(receiver.mDuplicates, 1u);
    EXPECT_EQ(next, 3u);
}

TEST(PosixNetRcpShim, ReceiverOverflowIsNotAcked)
{
    ShimReceiver receiver;
    Frames       frames;
    Bytes        f = {1};
    uint32_t     next, mask;

    receiver.HandleData(DataMessage(kShimWindow + 1, 0, f), CollectFrame, &frames, next, mask);
    EXPECT_EQ(receiver.mOverflows, 1u);
    EXPECT_EQ(mask, 0u);

    for (uint32_t seq = 1; seq <= kShimRxSlots; seq++)
    {
        receiver.HandleData(DataMessage(seq, 0, f), CollectFrame, &frames, next, mask);
    }

    receiver.HandleData(DataMessage(kShimRxSlots + 1, 0, f), CollectFrame, &frames, next, mask);
    EXPECT_EQ(receiver.mOverflows, 2u);
    EXPECT_EQ(mask, (1u << kShimRxSlots) - 1);
}

TEST(PosixNetRcpShim, ReceiverSkipsGapTheSenderGaveUp)
{
    ShimReceiver receiver;
    Frames       frames;
    Bytes        f2 = {2}, f5 = {5};
    uint32_t     next, mask;

    receiver.HandleData(DataMessage(2, 0, f2), CollectFrame, &frames, next, mask);
    // The sender gave up on 0..3: 2 arrived, 0, 1 and 3 are lost.
    receiver.HandleData(DataMessage(5, 4, f5), CollectFrame, &frames, next, mask);
    EXPECT_EQ(frames.mFrames, (std::vector<Bytes>{f2}));
    EXPECT_EQ(receiver.mLost, 3u);
    EXPECT_EQ(next, 4u);
    EXPECT_EQ(mask, 0x1u);
}

TEST(PosixNetRcpShim, ReceiverConsumesKeepAliveWithoutDelivering)
{
    ShimReceiver receiver;
    Frames       frames;
    Bytes        empty, f1 = {1};
    uint32_t     next, mask;

    receiver.HandleData(DataMessage(0, 0, empty), CollectFrame, &frames, next, mask);
    EXPECT_EQ(next, 1u);
    EXPECT_TRUE(frames.mFrames.empty());
    receiver.HandleData(DataMessage(1, 0, f1), CollectFrame, &frames, next, mask);
    EXPECT_EQ(frames.mFrames, (std::vector<Bytes>{f1}));
}

//---------------------------------------------------------------------------------------------------------------------
// Shim transport (pure: datagrams in, datagrams out)

struct Datagram
{
    Bytes         mBytes;
    SocketAddress mPeer;
};

class FakeOwner : public Transport::Callbacks
{
public:
    void HandleFrame(const uint8_t *aFrame, uint16_t aLength) override
    {
        mFrames.push_back(Bytes(aFrame, aFrame + aLength));
    }

    void HandleConnectionUp(const SocketAddress &aPeer) override
    {
        OT_UNUSED_VARIABLE(aPeer);
        mUps++;
    }

    void HandleConnectionDown(void) override { mDowns++; }

    void SendDatagram(const uint8_t *aDatagram, size_t aLength, const SocketAddress &aPeer) override
    {
        mSent.push_back(Datagram{Bytes(aDatagram, aDatagram + aLength), aPeer});
    }

    std::vector<Bytes>    mFrames;
    std::vector<Datagram> mSent;
    int                   mUps   = 0;
    int                   mDowns = 0;
};

SocketAddress Peer(uint16_t aPort)
{
    SocketAddress address;
    sockaddr_in  *in = reinterpret_cast<sockaddr_in *>(&address.mAddress);

    memset(&address, 0, sizeof(address));
    in->sin_family      = AF_INET;
    in->sin_port        = htons(aPort);
    in->sin_addr.s_addr = htonl(0xC0A80202);
    address.mLength     = sizeof(sockaddr_in);

    return address;
}

class PosixNetRcpShimTransport : public testing::Test
{
protected:
    PosixNetRcpShimTransport(void)
        : mTransport(mOwner)
    {
        mTransport.Init(5000, 10000000);
    }

    void Receive(const Bytes &aDatagram, uint16_t aPort, uint64_t aNow)
    {
        mTransport.HandleDatagram(aDatagram.data(), aDatagram.size(), Peer(aPort), aNow);
    }

    FakeOwner     mOwner;
    ShimTransport mTransport;
};

TEST_F(PosixNetRcpShimTransport, FirstDataOpensConnectionAndIsAcked)
{
    Receive(Data(0, 0, Bytes{0x80, 0x06}), 4000, 0);

    EXPECT_TRUE(mTransport.IsConnected());
    EXPECT_EQ(mOwner.mUps, 1);
    EXPECT_EQ(mOwner.mFrames, (std::vector<Bytes>{Bytes{0x80, 0x06}}));
    ASSERT_EQ(mOwner.mSent.size(), 1u);
    EXPECT_EQ(mOwner.mSent[0].mBytes, Ack(1, 0));
    EXPECT_TRUE(mOwner.mSent[0].mPeer.Equals(Peer(4000)));
}

TEST_F(PosixNetRcpShimTransport, UnknownSourceIsDropped)
{
    Receive(Data(1, 0, Bytes{1}), 4000, 0);
    Receive(Ack(0, 0), 4000, 0);
    Receive(Data(0, 0, Bytes{1}), 4000, 0);
    Receive(Data(1, 0, Bytes{2}), 4001, 0);

    EXPECT_EQ(mTransport.GetCounters().mNoConnection, 3u);
    EXPECT_EQ(mOwner.mFrames.size(), 1u);
}

TEST_F(PosixNetRcpShimTransport, NewConnectionReplacesOld)
{
    Receive(Data(0, 0, Bytes{1}), 4000, 0);
    Receive(Data(0, 0, Bytes{2}), 4001, 100);
    Receive(Data(1, 0, Bytes{3}), 4000, 200);

    EXPECT_EQ(mOwner.mUps, 2);
    EXPECT_EQ(mOwner.mFrames, (std::vector<Bytes>{Bytes{1}, Bytes{2}}));
    EXPECT_EQ(mTransport.GetCounters().mNoConnection, 1u);
}

TEST_F(PosixNetRcpShimTransport, KeepAliveIsAckedNotDelivered)
{
    Receive(Data(0, 0, Bytes()), 4000, 0);

    EXPECT_TRUE(mTransport.IsConnected());
    EXPECT_TRUE(mOwner.mFrames.empty());
    ASSERT_EQ(mOwner.mSent.size(), 1u);
    EXPECT_EQ(mOwner.mSent[0].mBytes, Ack(1, 0));
}

TEST_F(PosixNetRcpShimTransport, SendFrameIsResentUntilAcked)
{
    ShimMessage message;

    EXPECT_EQ(mTransport.SendFrame(kFrame, sizeof(kFrame), 0), OT_ERROR_INVALID_STATE);
    Receive(Data(0, 0, Bytes()), 4000, 0);
    mOwner.mSent.clear();

    ASSERT_EQ(mTransport.SendFrame(kFrame, sizeof(kFrame), 10), OT_ERROR_NONE);
    ASSERT_EQ(mOwner.mSent.size(), 1u);
    ASSERT_EQ(DecodeShim(mOwner.mSent[0].mBytes.data(), mOwner.mSent[0].mBytes.size(), message), OT_ERROR_NONE);
    EXPECT_EQ(message.mKind, kShimData);
    EXPECT_EQ(message.mSeq, 0u);
    EXPECT_EQ(Bytes(message.mFrame, message.mFrame + message.mFrameLength), Bytes(kFrame, kFrame + sizeof(kFrame)));

    EXPECT_EQ(mTransport.Process(5009), 5010u);
    mTransport.Process(5010);
    EXPECT_EQ(mOwner.mSent.size(), 2u);

    Receive(Ack(1, 0), 4000, 6000);
    mTransport.Process(20000);
    EXPECT_EQ(mOwner.mSent.size(), 2u);
    EXPECT_EQ(mTransport.GetCounters().mRetransmissions, 1u);
}

TEST_F(PosixNetRcpShimTransport, SendFrameRefusesEmptyOrLong)
{
    Bytes large(kMaxFrameLength + 1, 0);

    Receive(Data(0, 0, Bytes()), 4000, 0);
    EXPECT_EQ(mTransport.SendFrame(kFrame, 0, 0), OT_ERROR_INVALID_ARGS);
    EXPECT_EQ(mTransport.SendFrame(large.data(), static_cast<uint16_t>(large.size()), 0), OT_ERROR_INVALID_ARGS);
}

TEST_F(PosixNetRcpShimTransport, IdleTimeoutEndsConnection)
{
    Receive(Data(0, 0, Bytes()), 4000, 0);
    EXPECT_EQ(mTransport.Process(1000), 10000000u);
    Receive(Ack(0, 0), 4000, 5000000);
    EXPECT_EQ(mTransport.Process(10000000), 15000000u);
    mTransport.Process(15000000);

    EXPECT_FALSE(mTransport.IsConnected());
    EXPECT_EQ(mOwner.mDowns, 1);
    EXPECT_EQ(mTransport.GetCounters().mIdleTimeouts, 1u);
}

//---------------------------------------------------------------------------------------------------------------------
// Interface over loopback UDP (the test is the bridge)

void IgnoreFrame(void *) {}

struct ReceiveCounter
{
    int mCount = 0;
};

void CountFrame(void *aContext) { static_cast<ReceiveCounter *>(aContext)->mCount++; }

class LoopbackBridge
{
public:
    explicit LoopbackBridge(uint16_t aHostPort)
    {
        mFd = socket(AF_INET, SOCK_DGRAM, 0);
        memset(&mHost, 0, sizeof(mHost));
        mHost.sin_family      = AF_INET;
        mHost.sin_port        = htons(aHostPort);
        mHost.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    }

    ~LoopbackBridge(void) { close(mFd); }

    void Send(const Bytes &aDatagram)
    {
        ASSERT_EQ(
            sendto(mFd, aDatagram.data(), aDatagram.size(), 0, reinterpret_cast<sockaddr *>(&mHost), sizeof(mHost)),
            static_cast<ssize_t>(aDatagram.size()));
    }

    std::vector<Bytes> ReceiveAll(void)
    {
        std::vector<Bytes> out;
        uint8_t            buffer[2048];
        ssize_t            length;

        while ((length = recv(mFd, buffer, sizeof(buffer), MSG_DONTWAIT)) > 0)
        {
            out.push_back(Bytes(buffer, buffer + length));
        }

        return out;
    }

private:
    int         mFd;
    sockaddr_in mHost;
};

TEST(PosixNetRcpInterface, NameMatch)
{
    EXPECT_TRUE(NetRcpInterface::IsInterfaceNameMatch("spinel+shim"));
    EXPECT_FALSE(NetRcpInterface::IsInterfaceNameMatch("spinel+shimmy"));
    EXPECT_FALSE(NetRcpInterface::IsInterfaceNameMatch("spinel+hdlc+uart"));
}

TEST(PosixNetRcpInterface, OpenRefusesBadUrl)
{
    static const char *kUrls[] = {
        "spinel+shim://127.0.0.1",
        "spinel+shim://127.0.0.1:0?retry-ms=0",
        "spinel+shim://127.0.0.1:0?idle-timeout-ms=1",
        "spinel+shim://127.0.0.1:0?reset-wait-ms=600001",
        "spinel+shim://[::1:0",
    };

    for (const char *urlString : kUrls)
    {
        Spinel::SpinelInterface::RxFrameBuffer rxBuffer;
        char                                   copy[128];
        Url::Url                               url;

        strcpy(copy, urlString);
        ASSERT_EQ(url.Init(copy), OT_ERROR_NONE);

        NetRcpInterface interface(url);
        EXPECT_EQ(interface.Open(IgnoreFrame, nullptr, rxBuffer), OT_ERROR_INVALID_ARGS) << urlString;
    }
}

TEST(PosixNetRcpInterface, ShimLoopbackExchangesFrames)
{
    Spinel::SpinelInterface::RxFrameBuffer rxBuffer;
    ReceiveCounter                         counter;
    char                                   urlString[] = "spinel+shim://127.0.0.1:0?retry-ms=20";
    Url::Url                               url;
    ShimMessage                            message;
    std::vector<Bytes>                     received;
    bool                                   gotData = false;

    ASSERT_EQ(url.Init(urlString), OT_ERROR_NONE);

    NetRcpInterface interface(url);
    ASSERT_EQ(interface.Open(CountFrame, &counter, rxBuffer), OT_ERROR_NONE);
    ASSERT_NE(interface.GetBoundPort(), 0);
    EXPECT_FALSE(interface.IsConnected());

    // No bridge yet: no frame within the timeout, and sending drops the frame without failing.
    EXPECT_EQ(interface.WaitForFrame(10000), OT_ERROR_RESPONSE_TIMEOUT);
    EXPECT_EQ(interface.SendFrame(kFrame, sizeof(kFrame)), OT_ERROR_NONE);

    LoopbackBridge bridge(interface.GetBoundPort());
    bridge.Send(Data(0, 0, Bytes{0x80, 0x06, 0x00, 0x01}));

    ASSERT_EQ(interface.WaitForFrame(1000000), OT_ERROR_NONE);
    EXPECT_TRUE(interface.IsConnected());
    EXPECT_EQ(counter.mCount, 1);
    EXPECT_EQ(Bytes(rxBuffer.GetFrame(), rxBuffer.GetFrame() + rxBuffer.GetLength()), (Bytes{0x80, 0x06, 0x00, 0x01}));

    received = bridge.ReceiveAll();
    ASSERT_EQ(received.size(), 1u);
    EXPECT_EQ(received[0], Ack(1, 0));

    // A host frame reaches the bridge and is resent until acked.
    ASSERT_EQ(interface.SendFrame(kFrame, sizeof(kFrame)), OT_ERROR_NONE);
    EXPECT_EQ(interface.WaitForFrame(50000), OT_ERROR_RESPONSE_TIMEOUT);
    received = bridge.ReceiveAll();
    ASSERT_GE(received.size(), 2u);

    for (const Bytes &datagram : received)
    {
        ASSERT_EQ(DecodeShim(datagram.data(), datagram.size(), message), OT_ERROR_NONE);
        EXPECT_EQ(message.mKind, kShimData);
        EXPECT_EQ(message.mSeq, 0u);
        gotData = true;
    }

    EXPECT_TRUE(gotData);
    bridge.Send(Ack(1, 0));
    EXPECT_EQ(interface.WaitForFrame(10000), OT_ERROR_RESPONSE_TIMEOUT);
    bridge.ReceiveAll();
    EXPECT_EQ(interface.WaitForFrame(50000), OT_ERROR_RESPONSE_TIMEOUT);
    EXPECT_TRUE(bridge.ReceiveAll().empty());

    EXPECT_EQ(interface.GetRcpInterfaceMetrics()->mRxFrameCount, 1u);
    EXPECT_EQ(interface.GetRcpInterfaceMetrics()->mTxFrameCount, 1u);

    interface.Deinit();
}

// Opens a shim interface and connects `aBridge` with one frame; the bridge's ACK is consumed.
void ConnectShim(NetRcpInterface &aInterface, LoopbackBridge &aBridge)
{
    aBridge.Send(Data(0, 0, Bytes{0x80, 0x06, 0x00, 0x01}));
    ASSERT_EQ(aInterface.WaitForFrame(1000000), OT_ERROR_NONE);
    ASSERT_TRUE(aInterface.IsConnected());
    ASSERT_EQ(aBridge.ReceiveAll(), std::vector<Bytes>{Ack(1, 0)});
}

// After a hardware reset the old connection's datagrams are dropped: not delivered, not acknowledged.
void ExpectOldBridgeIgnored(NetRcpInterface &aInterface,
                            LoopbackBridge  &aOld,
                            int              aFramesBefore,
                            ReceiveCounter  &aCounter)
{
    aOld.Send(Data(1, 1, Bytes{0x80, 0x06, 0x00, 0x02}));
    EXPECT_EQ(aInterface.WaitForFrame(50000), OT_ERROR_RESPONSE_TIMEOUT);
    EXPECT_EQ(aCounter.mCount, aFramesBefore);
    EXPECT_TRUE(aOld.ReceiveAll().empty());
}

TEST(PosixNetRcpInterface, HardwareResetWaitsForNewConnection)
{
    Spinel::SpinelInterface::RxFrameBuffer rxBuffer;
    ReceiveCounter                         counter;
    char                                   urlString[] = "spinel+shim://127.0.0.1:0?retry-ms=20";
    Url::Url                               url;

    ASSERT_EQ(url.Init(urlString), OT_ERROR_NONE);

    NetRcpInterface interface(url);
    ASSERT_EQ(interface.Open(CountFrame, &counter, rxBuffer), OT_ERROR_NONE);

    LoopbackBridge first(interface.GetBoundPort());
    ConnectShim(interface, first);

    // The bridge's next connection is already waiting in the socket when the reset ends the current one.
    LoopbackBridge second(interface.GetBoundPort());
    second.Send(Data(0, 0, Bytes{}));

    EXPECT_EQ(interface.HardwareReset(), OT_ERROR_NONE);
    EXPECT_TRUE(interface.IsConnected());
    EXPECT_EQ(second.ReceiveAll(), std::vector<Bytes>{Ack(1, 0)});
    ExpectOldBridgeIgnored(interface, first, 1, counter);

    // The new connection carries frames.
    second.Send(Data(1, 1, Bytes{0x80, 0x06, 0x00, 0x03}));
    ASSERT_EQ(interface.WaitForFrame(1000000), OT_ERROR_NONE);
    EXPECT_EQ(counter.mCount, 2);

    interface.Deinit();
}

TEST(PosixNetRcpInterface, HardwareResetTimesOutWithoutBridge)
{
    Spinel::SpinelInterface::RxFrameBuffer rxBuffer;
    ReceiveCounter                         counter;
    char                                   urlString[] = "spinel+shim://127.0.0.1:0?retry-ms=20&reset-wait-ms=100";
    Url::Url                               url;
    uint64_t                               start;

    ASSERT_EQ(url.Init(urlString), OT_ERROR_NONE);

    NetRcpInterface interface(url);
    ASSERT_EQ(interface.Open(CountFrame, &counter, rxBuffer), OT_ERROR_NONE);

    LoopbackBridge bridge(interface.GetBoundPort());
    ConnectShim(interface, bridge);

    start = MonotonicNowUs();
    EXPECT_EQ(interface.HardwareReset(), OT_ERROR_RESPONSE_TIMEOUT);
    EXPECT_GE(MonotonicNowUs() - start, 100000u);
    EXPECT_FALSE(interface.IsConnected());
    ExpectOldBridgeIgnored(interface, bridge, 1, counter);

    interface.Deinit();
}

TEST(PosixNetRcpInterface, HardwareResetDisabledKeepsConnection)
{
    Spinel::SpinelInterface::RxFrameBuffer rxBuffer;
    ReceiveCounter                         counter;
    char                                   urlString[] = "spinel+shim://127.0.0.1:0?retry-ms=20&reset-wait-ms=0";
    Url::Url                               url;

    ASSERT_EQ(url.Init(urlString), OT_ERROR_NONE);

    NetRcpInterface interface(url);
    ASSERT_EQ(interface.Open(CountFrame, &counter, rxBuffer), OT_ERROR_NONE);

    LoopbackBridge bridge(interface.GetBoundPort());
    ConnectShim(interface, bridge);

    EXPECT_EQ(interface.HardwareReset(), OT_ERROR_NOT_IMPLEMENTED);
    EXPECT_TRUE(interface.IsConnected());

    interface.Deinit();
}

} // namespace
} // namespace NetRcp
} // namespace Posix
} // namespace ot
