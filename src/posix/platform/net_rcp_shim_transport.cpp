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
 *   This file implements the network RCP shim transport.
 */

#include "openthread-posix-config.h"

#include "net_rcp_shim_transport.hpp"

#if OPENTHREAD_POSIX_CONFIG_SPINEL_SHIM_INTERFACE_ENABLE

#include <string.h>

#include "logger.hpp"
#include "common/code_utils.hpp"

namespace ot {
namespace Posix {
namespace NetRcp {

namespace {

class ShimLog : public Logger<ShimLog>
{
public:
    static const char kLogModuleName[];
};

const char ShimLog::kLogModuleName[] = "NetRcpShim";

} // namespace

ShimTransport::ShimTransport(Callbacks &aCallbacks)
    : mCallbacks(aCallbacks)
{
    Init(kShimRetryDefaultUs, kShimMaxAgeUs * 5);
}

void ShimTransport::Init(uint64_t aRetryUs, uint64_t aIdleTimeoutUs)
{
    memset(&mCounters, 0, sizeof(mCounters));
    mRetryUs        = aRetryUs;
    mIdleTimeoutUs  = aIdleTimeoutUs;
    mConnected      = false;
    mLastRxUs       = 0;
    mSenderDeadline = kNoDeadline;
}

void ShimTransport::Deinit(void) { Close(); }

void ShimTransport::Disconnect(uint64_t aNowUs)
{
    OT_UNUSED_VARIABLE(aNowUs);

    // The shim has no close message: the bridge finds out through its own idle timeout, since its datagrams now go
    // unanswered.
    Close();
}

void ShimTransport::Close(void)
{
    VerifyOrExit(mConnected);

    mCounters.mRetransmissions += mSender.mRetransmissions;
    mCounters.mExpired += mSender.mExpired;
    mCounters.mDuplicates += mReceiver.mDuplicates;
    mCounters.mLost += mReceiver.mLost;
    mCounters.mRxOverflows += mReceiver.mOverflows;
    mConnected      = false;
    mSenderDeadline = kNoDeadline;

exit:
    return;
}

ShimTransport::Counters ShimTransport::GetCounters(void) const
{
    Counters counters = mCounters;

    if (mConnected)
    {
        counters.mRetransmissions += mSender.mRetransmissions;
        counters.mExpired += mSender.mExpired;
        counters.mDuplicates += mReceiver.mDuplicates;
        counters.mLost += mReceiver.mLost;
        counters.mRxOverflows += mReceiver.mOverflows;
    }

    return counters;
}

void ShimTransport::HandleSend(void *aContext, const uint8_t *aDatagram, uint16_t aLength)
{
    ShimTransport *transport = static_cast<ShimTransport *>(aContext);

    transport->mCallbacks.SendDatagram(aDatagram, aLength, transport->mPeer);
}

void ShimTransport::HandleDelivered(void *aContext, const uint8_t *aFrame, uint16_t aLength)
{
    static_cast<ShimTransport *>(aContext)->mCallbacks.HandleFrame(aFrame, aLength);
}

void ShimTransport::RunSender(uint64_t aNowUs) { mSenderDeadline = mSender.Process(aNowUs, HandleSend, this); }

void ShimTransport::HandleDatagram(const uint8_t       *aDatagram,
                                   size_t               aLength,
                                   const SocketAddress &aPeer,
                                   uint64_t             aNowUs)
{
    ShimMessage message;
    bool        fromPeer;
    uint32_t    ackNext;
    uint32_t    ackMask;
    uint8_t     ack[kShimAckSize];
    char        address[64];

    if (DecodeShim(aDatagram, aLength, message) != OT_ERROR_NONE)
    {
        mCounters.mMalformed++;
        ExitNow();
    }

    fromPeer = mConnected && mPeer.Equals(aPeer);

    if (!fromPeer)
    {
        if (message.mKind != kShimData || message.mSeq != 0 || message.mBase != 0)
        {
            mCounters.mNoConnection++;
            ExitNow();
        }

        // A new connection replaces the previous one; its windows start over.
        Close();
        mConnected = true;
        mPeer      = aPeer;
        mSender.Reset(mRetryUs);
        mReceiver.Reset();
        mCounters.mConnections++;
        ShimLog::LogNote("Connection from %s", aPeer.ToString(address, sizeof(address)));
        mCallbacks.HandleConnectionUp(aPeer);
    }

    mLastRxUs = aNowUs;

    if (message.mKind == kShimAck)
    {
        mSender.HandleAck(message.mNext, message.mMask);
        RunSender(aNowUs);
        ExitNow();
    }

    mReceiver.HandleData(message, HandleDelivered, this, ackNext, ackMask);
    mCallbacks.SendDatagram(ack, EncodeShimAck(ackNext, ackMask, ack), aPeer);

exit:
    return;
}

otError ShimTransport::SendFrame(const uint8_t *aFrame, uint16_t aLength, uint64_t aNowUs)
{
    otError error = OT_ERROR_NONE;

    VerifyOrExit((aLength > 0) && (aLength <= kMaxFrameLength), error = OT_ERROR_INVALID_ARGS);
    VerifyOrExit(mConnected, error = OT_ERROR_INVALID_STATE);

    if (!mSender.Push(aFrame, aLength, aNowUs))
    {
        mCounters.mTxFull++;
        ExitNow(error = OT_ERROR_NO_BUFS);
    }

    RunSender(aNowUs);

exit:
    return error;
}

uint64_t ShimTransport::Process(uint64_t aNowUs)
{
    uint64_t deadline = kNoDeadline;
    uint64_t idleAt;

    VerifyOrExit(mConnected);

    idleAt = mLastRxUs + mIdleTimeoutUs;

    if (aNowUs >= idleAt)
    {
        mCounters.mIdleTimeouts++;
        ShimLog::LogNote("Connection idle for %lu ms, closed", static_cast<unsigned long>(mIdleTimeoutUs / 1000));
        Close();
        mCallbacks.HandleConnectionDown();
        ExitNow();
    }

    if (mSenderDeadline <= aNowUs)
    {
        RunSender(aNowUs);
    }

    deadline = (mSenderDeadline < idleAt) ? mSenderDeadline : idleAt;

exit:
    return deadline;
}

} // namespace NetRcp
} // namespace Posix
} // namespace ot

#endif // OPENTHREAD_POSIX_CONFIG_SPINEL_SHIM_INTERFACE_ENABLE
