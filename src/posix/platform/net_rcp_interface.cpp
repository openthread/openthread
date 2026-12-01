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
 *   This file implements the network RCP interface.
 */

#include "net_rcp_interface.hpp"

#if OPENTHREAD_POSIX_CONFIG_SPINEL_SHIM_INTERFACE_ENABLE || OPENTHREAD_POSIX_CONFIG_SPINEL_QUIC_INTERFACE_ENABLE

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include <openthread/openthread-system.h>

#include "common/code_utils.hpp"

namespace ot {
namespace Posix {

namespace {

static const char kShimProtocol[] = "spinel+shim";
static const char kQuicProtocol[] = "spinel+quic";

bool ProtocolIs(const char *aProtocol, const char *aName)
{
    return (aProtocol != nullptr) && (strcmp(aProtocol, aName) == 0);
}

} // namespace

const char NetRcpInterface::kLogModuleName[] = "NetRcp";

bool NetRcpInterface::IsInterfaceNameMatch(const char *aInterfaceName)
{
    bool match = false;

#if OPENTHREAD_POSIX_CONFIG_SPINEL_SHIM_INTERFACE_ENABLE
    match = match || ProtocolIs(aInterfaceName, kShimProtocol);
#endif
#if OPENTHREAD_POSIX_CONFIG_SPINEL_QUIC_INTERFACE_ENABLE
    match = match || ProtocolIs(aInterfaceName, kQuicProtocol);
#endif

    return match;
}

NetRcpInterface::NetRcpInterface(const Url::Url &aRadioUrl)
    : mRadioUrl(aRadioUrl)
    , mReceiveFrameCallback(nullptr)
    , mReceiveFrameContext(nullptr)
    , mReceiveFrameBuffer(nullptr)
    , mSockFd(-1)
    , mBoundPort(0)
    , mNextDeadlineUs(UINT64_MAX)
    , mResetWaitUs(0)
    , mFrameDelivered(false)
    , mTransport(nullptr)
#if OPENTHREAD_POSIX_CONFIG_SPINEL_SHIM_INTERFACE_ENABLE
    , mShim(*this)
#endif
#if OPENTHREAD_POSIX_CONFIG_SPINEL_QUIC_INTERFACE_ENABLE
    , mQuic(*this)
#endif
{
    memset(&mInterfaceMetrics, 0, sizeof(mInterfaceMetrics));
    mInterfaceMetrics.mRcpInterfaceType = kSpinelInterfaceTypeNetRcp;
}

NetRcpInterface::~NetRcpInterface(void) { Deinit(); }

uint64_t NetRcpInterface::Now(void) { return NetRcp::MonotonicNowUs(); }

otError NetRcpInterface::Bind(NetRcp::SocketAddress &aLocal)
{
    otError          error = OT_ERROR_NONE;
    const char      *path  = mRadioUrl.GetPath();
    char             host[256];
    const char      *port;
    const char      *colon;
    struct addrinfo  hints;
    struct addrinfo *result = nullptr;
    int              flags;

    VerifyOrExit((path != nullptr) && (path[0] != '\0'), error = OT_ERROR_INVALID_ARGS);

    // `host:port` or `[v6-host]:port`.
    if (path[0] == '[')
    {
        const char *close = strchr(path, ']');

        VerifyOrExit((close != nullptr) && (close[1] == ':'), error = OT_ERROR_INVALID_ARGS);
        VerifyOrExit(static_cast<size_t>(close - path - 1) < sizeof(host), error = OT_ERROR_INVALID_ARGS);
        memcpy(host, path + 1, static_cast<size_t>(close - path - 1));
        host[close - path - 1] = '\0';
        port                   = close + 2;
    }
    else
    {
        colon = strrchr(path, ':');
        VerifyOrExit(colon != nullptr, error = OT_ERROR_INVALID_ARGS);
        VerifyOrExit(static_cast<size_t>(colon - path) < sizeof(host), error = OT_ERROR_INVALID_ARGS);
        memcpy(host, path, static_cast<size_t>(colon - path));
        host[colon - path] = '\0';
        port               = colon + 1;
    }

    VerifyOrExit(port[0] != '\0', error = OT_ERROR_INVALID_ARGS);

    memset(&hints, 0, sizeof(hints));
    hints.ai_family   = AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_flags    = AI_PASSIVE | AI_NUMERICSERV;

    if (getaddrinfo(host[0] == '\0' ? nullptr : host, port, &hints, &result) != 0 || result == nullptr)
    {
        LogCrit("Cannot resolve bind address '%s'", path);
        ExitNow(error = OT_ERROR_INVALID_ARGS);
    }

    mSockFd = socket(result->ai_family, SOCK_DGRAM, IPPROTO_UDP);
    VerifyOrExit(mSockFd != -1, error = OT_ERROR_FAILED);

    flags = fcntl(mSockFd, F_GETFL, 0);
    VerifyOrExit((flags != -1) && (fcntl(mSockFd, F_SETFL, flags | O_NONBLOCK) == 0), error = OT_ERROR_FAILED);
    VerifyOrExit(fcntl(mSockFd, F_SETFD, FD_CLOEXEC) == 0, error = OT_ERROR_FAILED);

    if (bind(mSockFd, result->ai_addr, result->ai_addrlen) != 0)
    {
        LogCrit("Cannot bind '%s': %s", path, strerror(errno));
        ExitNow(error = OT_ERROR_FAILED);
    }

    aLocal.mLength = sizeof(aLocal.mAddress);
    VerifyOrExit(getsockname(mSockFd, reinterpret_cast<sockaddr *>(&aLocal.mAddress), &aLocal.mLength) == 0,
                 error = OT_ERROR_FAILED);
    mBoundPort =
        ntohs((aLocal.mAddress.ss_family == AF_INET6) ? reinterpret_cast<sockaddr_in6 *>(&aLocal.mAddress)->sin6_port
                                                      : reinterpret_cast<sockaddr_in *>(&aLocal.mAddress)->sin_port);

exit:
    if (result != nullptr)
    {
        freeaddrinfo(result);
    }

    if (error != OT_ERROR_NONE && mSockFd != -1)
    {
        close(mSockFd);
        mSockFd = -1;
    }

    return error;
}

otError NetRcpInterface::Open(ReceiveFrameCallback aCallback, void *aCallbackContext, RxFrameBuffer &aFrameBuffer)
{
    otError               error    = OT_ERROR_NONE;
    const char           *protocol = mRadioUrl.GetProtocol();
    uint32_t              idleTimeoutMs;
    uint32_t              resetWaitMs;
    NetRcp::SocketAddress local;

    VerifyOrExit(mSockFd == -1, error = OT_ERROR_ALREADY);

    mTransport = nullptr;
    SuccessOrExit(error = ParseMs("idle-timeout-ms", kDefaultIdleTimeoutMs, 100, 600000, idleTimeoutMs));
    SuccessOrExit(error = ParseMs("reset-wait-ms", kDefaultResetWaitMs, 0, 600000, resetWaitMs));
    mResetWaitUs = static_cast<uint64_t>(resetWaitMs) * 1000;

#if OPENTHREAD_POSIX_CONFIG_SPINEL_SHIM_INTERFACE_ENABLE
    if (ProtocolIs(protocol, kShimProtocol))
    {
        uint32_t retryMs;

        SuccessOrExit(error = ParseMs("retry-ms", kDefaultShimRetryMs, 1, 1000, retryMs));
        mShim.Init(static_cast<uint64_t>(retryMs) * 1000, static_cast<uint64_t>(idleTimeoutMs) * 1000);
        mTransport = &mShim;
    }
#endif
#if OPENTHREAD_POSIX_CONFIG_SPINEL_QUIC_INTERFACE_ENABLE
    if (ProtocolIs(protocol, kQuicProtocol))
    {
        uint32_t initialRttMs;

        SuccessOrExit(error = ParseMs("quic-initial-rtt-ms", kDefaultQuicInitialRttMs, 1, 10000, initialRttMs));
        SuccessOrExit(error = mQuic.Init(mRadioUrl, static_cast<uint64_t>(idleTimeoutMs) * 1000,
                                         static_cast<uint64_t>(initialRttMs) * 1000));
        mTransport = &mQuic;
    }
#endif
    VerifyOrExit(mTransport != nullptr, error = OT_ERROR_INVALID_ARGS);

    SuccessOrExit(error = Bind(local));
#if OPENTHREAD_POSIX_CONFIG_SPINEL_QUIC_INTERFACE_ENABLE
    mQuic.SetLocalAddress(local);
#endif

    mReceiveFrameCallback = aCallback;
    mReceiveFrameContext  = aCallbackContext;
    mReceiveFrameBuffer   = &aFrameBuffer;
    mNextDeadlineUs       = UINT64_MAX;

    LogNote("Listening for a radio bridge on %s://%s (port %u)", protocol, mRadioUrl.GetPath(), mBoundPort);

exit:
    if (error != OT_ERROR_NONE && error != OT_ERROR_ALREADY && mTransport != nullptr)
    {
        mTransport->Deinit();
        mTransport = nullptr;
    }

    return error;
}

otError NetRcpInterface::Init(ReceiveFrameCallback aCallback, void *aCallbackContext, RxFrameBuffer &aFrameBuffer)
{
    otError  error = Open(aCallback, aCallbackContext, aFrameBuffer);
    uint64_t nextLog;

    if (error == OT_ERROR_INVALID_ARGS)
    {
        DieNowWithMessage("Invalid network RCP radio URL", OT_EXIT_INVALID_ARGUMENTS);
    }

    SuccessOrExit(error);

    // The Spinel driver resets the RCP right after `Init()` and dies when no answer comes within 2 s, so wait for a
    // bridge first.
    nextLog = Now();

    while (!mTransport->IsConnected())
    {
        uint64_t now = Now();

        if (now >= nextLog)
        {
            LogNote("Waiting for the radio bridge to connect");
            nextLog = now + kWaitLogIntervalUs;
        }

        WaitAndService(nextLog);
    }

exit:
    return error;
}

otError NetRcpInterface::HardwareReset(void)
{
    otError  error = OT_ERROR_NOT_IMPLEMENTED;
    uint64_t end;

    VerifyOrExit((mTransport != nullptr) && (mResetWaitUs != 0));

    // The Spinel driver gave up on the RCP: end the session, whether the connection still looks alive or not, and let
    // the bridge start a new one. The bridge resets the RCP before it forwards anything on a new connection, so the
    // reset notification the driver then waits for comes after the connection is up.
    LogNote("Resetting the RCP: waiting for the radio bridge to reconnect");
    mTransport->Disconnect(Now());
    end   = Now() + mResetWaitUs;
    error = OT_ERROR_RESPONSE_TIMEOUT;

    while (Now() < end)
    {
        WaitAndService(end);

        if (mTransport->IsConnected())
        {
            error = OT_ERROR_NONE;
            break;
        }
    }

    if (error != OT_ERROR_NONE)
    {
        LogWarn("No radio bridge connected within %lu ms", static_cast<unsigned long>(mResetWaitUs / 1000));
    }

exit:
    return error;
}

void NetRcpInterface::Deinit(void)
{
    if (mTransport != nullptr)
    {
        mTransport->Deinit();
        mTransport = nullptr;
    }

    if (mSockFd != -1)
    {
        close(mSockFd);
        mSockFd = -1;
    }

    mBoundPort            = 0;
    mReceiveFrameCallback = nullptr;
    mReceiveFrameContext  = nullptr;
    mReceiveFrameBuffer   = nullptr;
}

void NetRcpInterface::ReceiveAll(void)
{
    // One byte more than the largest accepted datagram, so that a larger one shows up as too long instead of being
    // silently truncated by recvfrom().
    uint8_t datagram[NetRcp::kMaxDatagramLength + 1];

    while (mSockFd != -1)
    {
        NetRcp::SocketAddress peer;
        ssize_t               length;

        peer.mLength = sizeof(peer.mAddress);
        length       = recvfrom(mSockFd, datagram, sizeof(datagram), 0, reinterpret_cast<sockaddr *>(&peer.mAddress),
                                &peer.mLength);

        if (length < 0)
        {
            VerifyOrDie(errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR || errno == ECONNREFUSED,
                        OT_EXIT_ERROR_ERRNO);
            break;
        }

        if (static_cast<size_t>(length) > NetRcp::kMaxDatagramLength)
        {
            continue;
        }

        mTransport->HandleDatagram(datagram, static_cast<size_t>(length), peer, Now());
    }
}

void NetRcpInterface::RunTimers(void)
{
    if (mTransport != nullptr)
    {
        mNextDeadlineUs = mTransport->Process(Now());
    }
}

void NetRcpInterface::WaitAndService(uint64_t aUntilUs)
{
    uint64_t       now;
    uint64_t       until;
    struct timeval timeout;
    fd_set         readFds;
    int            rval;

    RunTimers();
    now   = Now();
    until = (mNextDeadlineUs < aUntilUs) ? mNextDeadlineUs : aUntilUs;
    until = (until > now) ? until - now : 0;

    timeout.tv_sec  = static_cast<time_t>(until / OT_US_PER_S);
    timeout.tv_usec = static_cast<suseconds_t>(until % OT_US_PER_S);

    FD_ZERO(&readFds);
    FD_SET(mSockFd, &readFds);

    rval = select(mSockFd + 1, &readFds, nullptr, nullptr, &timeout);

    if (rval > 0)
    {
        ReceiveAll();
    }
    else if (rval < 0)
    {
        VerifyOrDie(errno == EINTR, OT_EXIT_ERROR_ERRNO);
    }

    RunTimers();
}

otError NetRcpInterface::WaitForFrame(uint64_t aTimeoutUs)
{
    otError  error = OT_ERROR_RESPONSE_TIMEOUT;
    uint64_t end   = Now() + aTimeoutUs;

    mFrameDelivered = false;

    do
    {
        WaitAndService(end);

        if (mFrameDelivered)
        {
            error = OT_ERROR_NONE;
            break;
        }
    } while (Now() < end);

    return error;
}

void NetRcpInterface::UpdateFdSet(void *aMainloopContext)
{
    otSysMainloopContext *context = reinterpret_cast<otSysMainloopContext *>(aMainloopContext);
    uint64_t              now     = Now();
    uint64_t              remain;

    assert(context != nullptr);
    VerifyOrExit(mSockFd != -1);

    FD_SET(mSockFd, &context->mReadFdSet);

    if (context->mMaxFd < mSockFd)
    {
        context->mMaxFd = mSockFd;
    }

    VerifyOrExit(mNextDeadlineUs != UINT64_MAX);

    remain = (mNextDeadlineUs > now) ? mNextDeadlineUs - now : 0;

    if (remain < static_cast<uint64_t>(context->mTimeout.tv_sec) * OT_US_PER_S +
                     static_cast<uint64_t>(context->mTimeout.tv_usec))
    {
        context->mTimeout.tv_sec  = static_cast<time_t>(remain / OT_US_PER_S);
        context->mTimeout.tv_usec = static_cast<suseconds_t>(remain % OT_US_PER_S);
    }

exit:
    return;
}

void NetRcpInterface::Process(const void *aMainloopContext)
{
    const otSysMainloopContext *context = reinterpret_cast<const otSysMainloopContext *>(aMainloopContext);

    assert(context != nullptr);
    VerifyOrExit(mSockFd != -1);

    if (FD_ISSET(mSockFd, &context->mReadFdSet))
    {
        ReceiveAll();
    }

    RunTimers();

exit:
    return;
}

otError NetRcpInterface::SendFrame(const uint8_t *aFrame, uint16_t aLength)
{
    otError error = OT_ERROR_INVALID_STATE;

    VerifyOrExit(aLength <= NetRcp::kMaxFrameLength, error = OT_ERROR_NO_BUFS);

    if (mTransport != nullptr)
    {
        error = mTransport->SendFrame(aFrame, aLength, Now());
    }

    mInterfaceMetrics.mTransferredFrameCount++;

    if (error == OT_ERROR_NONE)
    {
        mInterfaceMetrics.mTxFrameCount++;
        mInterfaceMetrics.mTxFrameByteCount += aLength;
        mInterfaceMetrics.mTransferredValidFrameCount++;
    }
    else
    {
        mInterfaceMetrics.mTransferredGarbageFrameCount++;
        LogDebg("Frame not sent: %s", otThreadErrorToString(error));
    }

    // No bridge connected, or its window is full: the frame is lost, as on a link outage, and the Spinel driver's own
    // timeouts and RCP recovery take over.
    error = OT_ERROR_NONE;

    RunTimers();

exit:
    return error;
}

void NetRcpInterface::HandleFrame(const uint8_t *aFrame, uint16_t aLength)
{
    VerifyOrExit((mReceiveFrameCallback != nullptr) && (mReceiveFrameBuffer != nullptr));

    if (mReceiveFrameBuffer->GetFrameMaxLength() < aLength)
    {
        LogWarn("No room for a %u-byte Spinel frame; dropped", aLength);
        mInterfaceMetrics.mTransferredGarbageFrameCount++;
        ExitNow();
    }

    memcpy(mReceiveFrameBuffer->GetFrame(), aFrame, aLength);
    IgnoreError(mReceiveFrameBuffer->SetLength(aLength));

    mInterfaceMetrics.mTransferredFrameCount++;
    mInterfaceMetrics.mTransferredValidFrameCount++;
    mInterfaceMetrics.mRxFrameCount++;
    mInterfaceMetrics.mRxFrameByteCount += aLength;
    mFrameDelivered = true;

    mReceiveFrameCallback(mReceiveFrameContext);

exit:
    return;
}

void NetRcpInterface::HandleConnectionUp(const NetRcp::SocketAddress &aPeer)
{
    char address[64];

    LogNote("Radio bridge connected from %s", aPeer.ToString(address, sizeof(address)));
}

void NetRcpInterface::HandleConnectionDown(void) { LogWarn("Radio bridge disconnected"); }

void NetRcpInterface::SendDatagram(const uint8_t *aDatagram, size_t aLength, const NetRcp::SocketAddress &aPeer)
{
    ssize_t rval =
        sendto(mSockFd, aDatagram, aLength, 0, reinterpret_cast<const sockaddr *>(&aPeer.mAddress), aPeer.mLength);

    if (rval < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
    {
        LogDebg("sendto failed: %s", strerror(errno));
    }
}

otError NetRcpInterface::ParseMs(const char *aName,
                                 uint32_t    aDefault,
                                 uint32_t    aMin,
                                 uint32_t    aMax,
                                 uint32_t   &aValue) const
{
    otError error = OT_ERROR_NONE;

    aValue = aDefault;
    VerifyOrExit(mRadioUrl.HasParam(aName));

    if (mRadioUrl.ParseUint32(aName, aValue) != OT_ERROR_NONE || aValue < aMin || aValue > aMax)
    {
        LogCrit("Invalid %s (allowed %lu..%lu)", aName, static_cast<unsigned long>(aMin),
                static_cast<unsigned long>(aMax));
        error = OT_ERROR_INVALID_ARGS;
    }

exit:
    return error;
}

} // namespace Posix
} // namespace ot

#endif // OPENTHREAD_POSIX_CONFIG_SPINEL_SHIM_INTERFACE_ENABLE || OPENTHREAD_POSIX_CONFIG_SPINEL_QUIC_INTERFACE_ENABLE
