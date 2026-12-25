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
 *   This file implements the unified `Ip6::TcpService` facade.
 */

#include "tcp6_service.hpp"

#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE || OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE

#include "common/code_utils.hpp"
#include "common/new.hpp"
#include "common/num_utils.hpp"
#include "instance/instance.hpp"

namespace ot {
namespace Ip6 {

RegisterLogModule("TcpService");

//---------------------------------------------------------------------------------------------------------------------
// TcpService::Connection

TcpService::Connection::Connection(void)
    : mNext(nullptr)
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    , mPlatConnConstructed(false)
#endif
{
    ResetState();
}

TcpService::Connection::~Connection(void)
{
    FreeTxBuffers();

#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    mDeferredRxMessage.Free();

    if (mPlatConnConstructed)
    {
        mPlatConn.mConn.~PlatConnection();
        mPlatConnConstructed = false;
    }
#endif
}

void TcpService::Connection::Init(Instance &aInstance)
{
    InstanceLocatorInit::Init(aInstance);

#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    new (&mPlatConn.mConn) PlatConnection(aInstance, *this);
    mPlatConnConstructed = true;
#endif
}

void TcpService::Connection::ResetState(void)
{
    FreeTxBuffers();
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    mDeferredRxMessage.Free();
    mBackendTxQueuedBytes = 0;
    mPlatOwned            = false;
#endif
    SetBackend(kBackendPlatTcp);
    mLocalAddress.Clear();
    mPeerAddress.Clear();
    mMaxRxWindow         = kDefaultMaxRxWindow;
    mMaxTxQueue          = kDefaultMaxTxQueue;
    mKeepAliveIdleMs     = 0;
    mKeepAliveIntervalMs = 0;
    mLocalPort           = 0;
    mPeerPort            = 0;
    mState               = kStateUnused;
    mDisconnectReason    = kDisconnectReasonNone;
    mNetif               = kNetifUnspecified;
    mPendingFlags        = 0;
    mProcessingFlags     = 0;
    mKeepAliveCount      = 0;
    mIsInternal          = false;
    mAppAttached         = false;
    mInCallback          = false;
    mInApiCall           = false;
    mSendShutdown        = false;
    mNoDelay             = false;
    mKeepAliveEnabled    = false;
    mLinkSecurityEnabled = Message::Settings::GetDefault().IsLinkSecurityEnabled();
    mMessagePriority     = Message::Settings::GetDefault().GetPriority();
    mCallback.Clear();
}

void TcpService::Connection::PrepareOutbound(const ConnectConfig &aConfig, Backend aBackend, bool aIsInternal)
{
    const Message::Settings &settings = Message::Settings::From(aConfig.GetMessageSettings());

    OT_ASSERT(mState == kStateUnused);

    SetBackend(aBackend);
    mState       = kStateConnecting;
    mNetif       = aConfig.GetNetif();
    mIsInternal  = aIsInternal;
    mAppAttached = true;
    mNoDelay     = aConfig.mNoDelay;

    if (aConfig.mMaxRxWindow > 0)
    {
        mMaxRxWindow = aConfig.mMaxRxWindow;
    }

    if (aConfig.mMaxTxQueue > 0)
    {
        mMaxTxQueue = aConfig.mMaxTxQueue;
    }

    mLinkSecurityEnabled = settings.IsLinkSecurityEnabled();
    mMessagePriority     = settings.GetPriority();
    mLocalAddress        = aConfig.GetLocalAddr().GetAddress();
    mLocalPort           = aConfig.GetLocalAddr().GetPort();
    mPeerAddress         = aConfig.GetPeerAddr().GetAddress();
    mPeerPort            = aConfig.GetPeerAddr().GetPort();
    mCallback.Set(aConfig.mCallback, aConfig.mContext);
}

#if OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0
void TcpService::Connection::PrepareIncoming(const Server &aServer, const SockAddr &aPeerAddr)
{
    OT_ASSERT(mState == kStateUnused);

    SetBackend(aServer.GetBackend());
    mState        = kStateAccepting;
    mNetif        = aServer.mNetif;
    mIsInternal   = aServer.mIsInternal;
    mAppAttached  = true;
    mInCallback   = true;
    mMaxRxWindow  = aServer.mMaxRxWindow;
    mMaxTxQueue   = aServer.mMaxTxQueue;
    mLocalAddress = aServer.mLocalAddress;
    mLocalPort    = aServer.mLocalPort;
    mPeerAddress  = aPeerAddr.GetAddress();
    mPeerPort     = aPeerAddr.GetPort();
}
#endif

void TcpService::Connection::SetCallback(EventCallback aCallback, void *aContext)
{
    VerifyOrExit(mAppAttached && (mState != kStateUnused) && (mState != kStateDisconnected));
    mCallback.Set(aCallback, aContext);

exit:
    return;
}

Error TcpService::Connection::NewMessage(OwnedPtr<Message> &aMessage) const
{
    Error error = kErrorNone;

    aMessage.Free();

    VerifyOrExit(mAppAttached && (mState != kStateUnused) && (mState != kStateDisconnected),
                 error = kErrorInvalidState);

    error = Get<TcpService>().NewMessage(GetMessageSettings(), aMessage);

exit:
    return error;
}

Error TcpService::Connection::SendMessage(Message &aMessage, uint32_t aFlags)
{
    Error    error = kErrorNone;
    uint16_t length;

    VerifyOrExit((aFlags & ~kSendMore) == 0, error = kErrorInvalidArgs);
    VerifyOrExit(mAppAttached && (mState == kStateConnected) && !mSendShutdown, error = kErrorInvalidState);

    length = aMessage.GetLength();

    if (length == 0)
    {
        aMessage.Free();

#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
        if (((aFlags & kSendMore) == 0) && !mCorkedTxQueue.IsEmpty())
        {
            FlushCorkedTx();
        }
#endif

        ExitNow();
    }

    if (length > GetTxFreeBytes())
    {
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
        if (!mCorkedTxQueue.IsEmpty())
        {
            FlushCorkedTx();
        }
#endif

        ExitNow(error = kErrorNoBufs);
    }

#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    if (GetBackend() == kBackendPlatTcp)
    {
        bool wasInApiCall;

        if ((aFlags & kSendMore) != 0)
        {
            mCorkedTxQueue.Enqueue(aMessage);
            mCorkedTxBytes += length;
            SetPendingFlag(kPendingFlushCorked);
            ExitNow();
        }

        wasInApiCall = mInApiCall;
        mInApiCall   = true;

        if (!mCorkedTxQueue.IsEmpty())
        {
            FlushCorkedTx();
        }

        {
            OwnedPtr<Message> owned(&aMessage);

            if (mState == kStateConnected)
            {
                SendToPlatTcp(owned.PassOwnership(), length);
            }
        }

        mInApiCall = wasInApiCall;
        ExitNow();
    }
#endif // OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE

    aMessage.Free();

exit:
    return error;
}

Error TcpService::Connection::Send(const uint8_t *aData, uint16_t aLength, uint32_t aFlags, uint16_t *aWritten)
{
    Error             error = kErrorNone;
    uint32_t          freeBytes;
    uint16_t          toWrite;
    OwnedPtr<Message> message;

    if (aWritten != nullptr)
    {
        *aWritten = 0;
    }

    VerifyOrExit((aFlags & ~kSendMore) == 0, error = kErrorInvalidArgs);
    VerifyOrExit((aLength == 0) || (aData != nullptr), error = kErrorInvalidArgs);
    VerifyOrExit(mAppAttached && (mState == kStateConnected) && !mSendShutdown, error = kErrorInvalidState);

    if (aLength == 0)
    {
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
        if (((aFlags & kSendMore) == 0) && !mCorkedTxQueue.IsEmpty())
        {
            FlushCorkedTx();
        }
#endif

        ExitNow();
    }

    freeBytes = GetTxFreeBytes();

    if (freeBytes == 0)
    {
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
        if (!mCorkedTxQueue.IsEmpty())
        {
            FlushCorkedTx();
        }
#endif

        ExitNow(error = kErrorNoBufs);
    }

    toWrite = static_cast<uint16_t>(Min<uint32_t>(aLength, freeBytes));

    SuccessOrExit(error = NewMessage(message));
    SuccessOrExit(error = message->AppendBytes(aData, toWrite));
    SuccessOrExit(error = SendMessage(*message, aFlags));

    IgnoreReturnValue(message.Release());

    if (aWritten != nullptr)
    {
        *aWritten = toWrite;
    }

exit:
    return error;
}

const Message *TcpService::Connection::GetRxMessage(void) const
{
    const Message *rxMessage = nullptr;

    VerifyOrExit(mAppAttached);

#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    if (mDeferredRxMessage != nullptr)
    {
        rxMessage = (mDeferredRxMessage->GetLength() > 0) ? mDeferredRxMessage.Get() : nullptr;
        ExitNow();
    }

    if (GetBackend() == kBackendPlatTcp)
    {
        rxMessage = mPlatConn.mConn.GetRxMessage();

        if ((rxMessage != nullptr) && (rxMessage->GetLength() == 0))
        {
            rxMessage = nullptr;
        }
    }
#endif

exit:
    return rxMessage;
}

Error TcpService::Connection::ConsumeRx(uint16_t aLength)
{
    Error          error = kErrorNone;
    const Message *rxMessage;

    VerifyOrExit(mAppAttached, error = kErrorInvalidState);
    VerifyOrExit(aLength > 0);

    rxMessage = GetRxMessage();
    VerifyOrExit((rxMessage != nullptr) && (aLength <= rxMessage->GetLength()), error = kErrorInvalidArgs);

#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    if (mDeferredRxMessage != nullptr)
    {
        if (aLength == mDeferredRxMessage->GetLength())
        {
            mDeferredRxMessage.Free();
        }
        else
        {
            mDeferredRxMessage->RemoveHeader(aLength);
            mDeferredRxMessage->SetOffset(0);
        }

        ExitNow();
    }

    if (GetBackend() == kBackendPlatTcp)
    {
        if (aLength == rxMessage->GetLength())
        {
            mPlatConn.mConn.FreeRxMessage();
        }
        else
        {
            mPlatConn.mConn.RemoveParsedLengthFromRxMessage(aLength);
        }
    }
#endif // OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE

exit:
    return error;
}

uint16_t TcpService::Connection::Read(uint8_t *aBuffer, uint16_t aMaxLength)
{
    uint16_t       bytesRead = 0;
    const Message *rxMessage;
    uint16_t       toRead;

    VerifyOrExit((aBuffer != nullptr) && (aMaxLength > 0));

    rxMessage = GetRxMessage();
    VerifyOrExit(rxMessage != nullptr);

    toRead    = Min(aMaxLength, rxMessage->GetLength());
    bytesRead = rxMessage->ReadBytes(/* aOffset */ 0, aBuffer, toRead);

    if (bytesRead > 0)
    {
        IgnoreError(ConsumeRx(bytesRead));
    }

exit:
    return bytesRead;
}

Error TcpService::Connection::ShutdownSend(void)
{
    Error error = kErrorNone;

    VerifyOrExit(mAppAttached && (mState == kStateConnected) && !mSendShutdown, error = kErrorInvalidState);

    mSendShutdown = true;

#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    if (GetBackend() == kBackendPlatTcp)
    {
        bool wasInApiCall = mInApiCall;

        mInApiCall = true;
        FlushCorkedTx();

        if (mPlatOwned && (mState == kStateConnected))
        {
            mPlatConn.mConn.Close();
        }

        mInApiCall = wasInApiCall;
    }
#endif

exit:
    return error;
}

void TcpService::Connection::Close(void)
{
    VerifyOrExit(mAppAttached);

    mAppAttached = false;
    mCallback.Clear();
    mPendingFlags    = 0;
    mProcessingFlags = 0;

#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    mDeferredRxMessage.Free();

    if (GetBackend() == kBackendPlatTcp)
    {
        mPlatConn.mConn.FreeRxMessage();
    }
#endif

    switch (mState)
    {
#if OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0
    case kStateAccepting:
        FreeTxBuffers();
        mState = kStateDisconnected;
        break;
#endif

    case kStateConnected:
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
        // Flush corked TX before calling `PlatTcp::Connection::Close()` while `mPlatConn` is still `kStateConnected`.
        if (GetBackend() == kBackendPlatTcp)
        {
            FlushCorkedTx();
        }
#endif

        if (mState == kStateConnected)
        {
            mState = kStateClosing;
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
            if ((GetBackend() == kBackendPlatTcp) && mPlatOwned)
            {
                mPlatConn.mConn.Close();
            }
#endif
        }
        break;

    case kStateConnecting:
        FreeTxBuffers();
        mState = kStateClosing;
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
        if ((GetBackend() == kBackendPlatTcp) && mPlatOwned)
        {
            mPlatConn.mConn.Close();
        }
#endif
        break;

    case kStateUnused:
    case kStateClosing:
    case kStateDisconnected:
        FreeTxBuffers();
        break;
    }

    TryReclaim();

exit:
    return;
}

void TcpService::Connection::Abort(void)
{
    VerifyOrExit(mAppAttached);

    mAppAttached = false;
    mCallback.Clear();
    mPendingFlags     = 0;
    mProcessingFlags  = 0;
    mDisconnectReason = kDisconnectReasonAborted;
    FreeTxBuffers();
    mState = kStateDisconnected;

#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    mDeferredRxMessage.Free();

    if (GetBackend() == kBackendPlatTcp)
    {
        mPlatConn.mConn.FreeRxMessage();

        if (mPlatOwned)
        {
            mPlatConn.mConn.Abort();
        }
    }
#endif

    TryReclaim();

exit:
    return;
}

Error TcpService::Connection::SetNoDelay(bool aEnable)
{
    Error error = kErrorNone;

    VerifyOrExit(mAppAttached && (mState != kStateUnused) && (mState != kStateDisconnected),
                 error = kErrorInvalidState);
    mNoDelay = aEnable;

exit:
    return error;
}

Error TcpService::Connection::SetKeepAlive(bool aEnable, uint32_t aIdleMs, uint32_t aIntervalMs, uint8_t aCount)
{
    Error error = kErrorNone;

    VerifyOrExit(mAppAttached && (mState != kStateUnused) && (mState != kStateDisconnected),
                 error = kErrorInvalidState);

    if (aEnable)
    {
        VerifyOrExit((aIdleMs > 0) && (aIntervalMs > 0) && (aCount > 0), error = kErrorInvalidArgs);
    }

    mKeepAliveEnabled    = aEnable;
    mKeepAliveIdleMs     = aIdleMs;
    mKeepAliveIntervalMs = aIntervalMs;
    mKeepAliveCount      = aCount;

exit:
    return error;
}

Error TcpService::Connection::SetRxWindowMax(uint32_t aMaxWindow)
{
    Error error = kErrorNone;

    VerifyOrExit(mAppAttached && (mState != kStateUnused) && (mState != kStateDisconnected),
                 error = kErrorInvalidState);
    VerifyOrExit(aMaxWindow > 0, error = kErrorInvalidArgs);

    mMaxRxWindow = aMaxWindow;

exit:
    return error;
}

Error TcpService::Connection::GetInfo(ConnectionInfo &aInfo) const
{
    Error    error = kErrorNone;
    uint32_t rxQueuedBytes;

    VerifyOrExit(mAppAttached, error = kErrorInvalidState);

    rxQueuedBytes = GetRxQueuedBytes();

    aInfo.Clear();
    aInfo.GetLocalAddr().SetAddress(mLocalAddress);
    aInfo.GetLocalAddr().SetPort(mLocalPort);
    aInfo.GetPeerAddr().SetAddress(mPeerAddress);
    aInfo.GetPeerAddr().SetPort(mPeerPort);
    aInfo.SetDisconnectReason(mDisconnectReason);
    aInfo.mMss             = 0;
    aInfo.mTxQueuedBytes   = GetTxQueuedBytes();
    aInfo.mTxInFlightBytes = 0;
    aInfo.mTxFreeBytes     = GetTxFreeBytes();
    aInfo.mRxQueuedBytes   = rxQueuedBytes;
    aInfo.mRxWindowBytes   = (mMaxRxWindow > rxQueuedBytes) ? (mMaxRxWindow - rxQueuedBytes) : 0;
    aInfo.mSrttMs          = 0;

exit:
    return error;
}

uint32_t TcpService::Connection::GetTxQueuedBytes(void) const
{
    uint32_t queuedBytes = (mInitialData != nullptr) ? mInitialData->GetLength() : 0;

#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    queuedBytes += mCorkedTxBytes + mBackendTxQueuedBytes;
#endif

    return queuedBytes;
}

uint32_t TcpService::Connection::GetTxFreeBytes(void) const
{
    uint32_t freeBytes = 0;
    uint32_t queuedBytes;

    VerifyOrExit((mState != kStateDisconnected) && (mState != kStateClosing) && (mState != kStateUnused) &&
                 !mSendShutdown);

    queuedBytes = GetTxQueuedBytes();
    freeBytes   = (mMaxTxQueue > queuedBytes) ? (mMaxTxQueue - queuedBytes) : 0;

exit:
    return freeBytes;
}

uint32_t TcpService::Connection::GetRxQueuedBytes(void) const
{
    const Message *rxMessage = GetRxMessage();

    return (rxMessage != nullptr) ? rxMessage->GetLength() : 0;
}

bool TcpService::Connection::IsBackendOwned(void) const
{
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    return mPlatOwned;
#else
    return false;
#endif
}

void TcpService::Connection::SetPendingFlag(uint8_t aFlag)
{
    mPendingFlags |= aFlag;
    Get<TcpService>().PostTasklet();
}

void TcpService::Connection::FreeTxBuffers(void)
{
    mInitialData.Free();

#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    mCorkedTxQueue.DequeueAndFreeAll();
    mCorkedTxBytes = 0;
#endif
}

void TcpService::Connection::EmitEvent(Event aEvent)
{
    Callback<EventCallback> callback = mCallback;
    bool                    wasInCallback;

    VerifyOrExit(mAppAttached && callback.IsSet());

    wasInCallback = mInCallback;
    mInCallback   = true;
    callback.Invoke(this, MapEnum(aEvent));
    mInCallback = wasInCallback;

    TryReclaim();

exit:
    return;
}

void TcpService::Connection::EmitDisconnected(void)
{
    bool wasInCallback;

    VerifyOrExit(mAppAttached);

    wasInCallback = mInCallback;
    mInCallback   = true;
    mCallback.InvokeAndClearIfSet(this, OT_TCP_EVENT_DISCONNECTED);
    mInCallback  = wasInCallback;
    mAppAttached = false;
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    mDeferredRxMessage.Free();
#endif

    TryReclaim();

exit:
    return;
}

void TcpService::Connection::TryReclaim(void)
{
    VerifyOrExit((mState != kStateUnused) && !IsBackendOwned() && !mAppAttached && !mInCallback &&
                 !HasPendingFlag(kPendingDisconnect) && ((mProcessingFlags & kPendingDisconnect) == 0));

    Get<TcpService>().FreeConnection(*this);

exit:
    return;
}

#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE

void TcpService::Connection::FlushCorkedTx(void)
{
    bool     wasInApiCall = mInApiCall;
    Message *message;

    ClearPendingFlag(kPendingFlushCorked);
    VerifyOrExit(mState == kStateConnected);

    mInApiCall = true;

    while ((message = mCorkedTxQueue.GetHead()) != nullptr)
    {
        uint16_t          length = message->GetLength();
        OwnedPtr<Message> owned;

        mCorkedTxQueue.Dequeue(*message);
        mCorkedTxBytes -= length;
        owned.Reset(message);

        if ((length == 0) || (mState != kStateConnected))
        {
            continue;
        }

        if (GetBackend() == kBackendPlatTcp)
        {
            SendToPlatTcp(owned.PassOwnership(), length);
        }
    }

    mInApiCall = wasInApiCall;

exit:
    return;
}

void TcpService::Connection::PlatConnection::HandleEvent(PlatTcp::Connection &aConn, PlatTcp::Connection::Event aEvent)
{
    static_cast<PlatConnection &>(aConn).GetOwner().HandlePlatEvent(aEvent);
}

void TcpService::Connection::PlatConnection::HandleDelete(PlatTcp::Connection &aConn)
{
    static_cast<PlatConnection &>(aConn).GetOwner().HandlePlatDelete();
}

void TcpService::Connection::SendToPlatTcp(OwnedPtr<Message> &&aMessage, uint16_t aLength)
{
    Error error;

    // Account TX bytes before `Send()` because a platform may synchronously invoke `HandleTxReady` -> `kEventSendDone`.
    mBackendTxQueuedBytes += aLength;
    error = mPlatConn.mConn.Send(aMessage.PassOwnership());

    if (error != kErrorNone)
    {
        mBackendTxQueuedBytes -= aLength;
    }
}

void TcpService::Connection::HandlePlatEvent(PlatTcp::Connection::Event aEvent)
{
    switch (aEvent)
    {
    case PlatTcp::Connection::kEventConnected:
        HandlePlatConnected();
        break;
    case PlatTcp::Connection::kEventSendDone:
        HandlePlatSendDone();
        break;
    case PlatTcp::Connection::kEventReceive:
        HandlePlatReceive();
        break;
    case PlatTcp::Connection::kEventDisconnected:
        HandlePlatDisconnected();
        break;
    }
}

void TcpService::Connection::HandlePlatConnected(void)
{
    VerifyOrExit(mAppAttached && (mState == kStateConnecting));

    if (mInApiCall)
    {
        SetPendingFlag(kPendingConnected);
        ExitNow();
    }

    mState = kStateConnected;

    // Enqueue `mInitialData` before emitting `kEventConnected` so initial bytes stay ahead of any data sent
    // reentrantly inside the `kEventConnected` callback, while `mInApiCall` suppresses synchronous `kEventSendReady`.
    if (mInitialData != nullptr)
    {
        bool     wasInApiCall = mInApiCall;
        uint16_t length       = mInitialData->GetLength();

        mInApiCall = true;

        if (length > 0)
        {
            SendToPlatTcp(mInitialData.PassOwnership(), length);
        }
        else
        {
            mInitialData.Free();
        }

        mInApiCall = wasInApiCall;
    }

    VerifyOrExit(mAppAttached && (mState == kStateConnected));

    EmitEvent(kEventConnected);

    VerifyOrExit(mAppAttached && (mState == kStateConnected));

    if (HasPendingFlag(kPendingReceive))
    {
        ClearPendingFlag(kPendingReceive);

        if (GetRxQueuedBytes() > 0)
        {
            EmitEvent(kEventReceive);
        }
    }

exit:
    return;
}

void TcpService::Connection::HandlePlatSendDone(void)
{
    mBackendTxQueuedBytes = 0;

    VerifyOrExit(mAppAttached && (mState == kStateConnected) && !mSendShutdown && (GetTxFreeBytes() > 0));

    if (mInApiCall)
    {
        SetPendingFlag(kPendingSendReady);
    }
    else
    {
        EmitEvent(kEventSendReady);
    }

exit:
    return;
}

void TcpService::Connection::HandlePlatReceive(void)
{
    if (!mAppAttached)
    {
        // Discard incoming peer bytes on detached closing connections so `MessagePool` cannot be exhausted.
        mPlatConn.mConn.FreeRxMessage();
        ExitNow();
    }

    if (mState == kStateConnecting)
    {
        mPendingFlags |= kPendingReceive;
        ExitNow();
    }

    VerifyOrExit(mState == kStateConnected);

    if (mInApiCall)
    {
        SetPendingFlag(kPendingReceive);
    }
    else
    {
        EmitEvent(kEventReceive);
    }

exit:
    return;
}

void TcpService::Connection::HandlePlatDisconnected(void)
{
    FreeTxBuffers();
    mBackendTxQueuedBytes = 0;
    mState                = kStateDisconnected;
    mDisconnectReason     = MapPlatDisconnectReason(mPlatConn.mConn.GetDisconnectReason());
    ClearPendingFlag(kPendingFlushCorked | kPendingSendReady | kPendingReceive | kPendingConnected);

    VerifyOrExit(mAppAttached);

    if (mInApiCall)
    {
        // Preserve unread RX across deferred disconnect because `PlatTcp::HandleConnectionTask()` runs FIFO before
        // `TcpService::HandleTasklet()` and frees `mPlatConn`'s RX message.
        mDeferredRxMessage = mPlatConn.mConn.TakeRxMessage();
        SetPendingFlag(kPendingDisconnect);
    }
    else
    {
        EmitDisconnected();
    }

exit:
    return;
}

void TcpService::Connection::HandlePlatDelete(void)
{
    FreeTxBuffers();
    mBackendTxQueuedBytes = 0;
    mPlatOwned            = false;

    if (!HasPendingFlag(kPendingDisconnect) && ((mProcessingFlags & kPendingDisconnect) == 0))
    {
        mAppAttached = false;
        mCallback.Clear();
    }

    TryReclaim();
}

#endif // OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE

#if OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0

//---------------------------------------------------------------------------------------------------------------------
// TcpService::Server

TcpService::Server::Server(void)
    : mNext(nullptr)
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    , mPlatListenerConstructed(false)
#endif
{
    ResetState();
}

TcpService::Server::~Server(void)
{
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    if (mPlatListenerConstructed)
    {
        mPlatListener.mListener.~PlatListener();
        mPlatListenerConstructed = false;
    }
#endif
}

void TcpService::Server::Init(Instance &aInstance)
{
    InstanceLocatorInit::Init(aInstance);

#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    new (&mPlatListener.mListener) PlatListener(aInstance, *this);
    mPlatListenerConstructed = true;
#endif
}

void TcpService::Server::ResetState(void)
{
    SetBackend(kBackendPlatTcp);
    mLocalAddress.Clear();
    mMaxRxWindow   = kDefaultMaxRxWindow;
    mMaxTxQueue    = kDefaultMaxTxQueue;
    mLocalPort     = 0;
    mBacklog       = 0;
    mNetif         = kNetifUnspecified;
    mIsInternal    = false;
    mAppAttached   = false;
    mInCallback    = false;
    mAllowFastOpen = false;
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    mPlatOwned = false;
#endif
    mAcceptCallback.Clear();
}

bool TcpService::Server::IsBackendOwned(void) const
{
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    return mPlatOwned;
#else
    return false;
#endif
}

void TcpService::Server::Stop(void)
{
    VerifyOrExit(mAppAttached);

    mAppAttached = false;
    mAcceptCallback.Clear();

#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    if ((GetBackend() == kBackendPlatTcp) && mPlatOwned)
    {
        mPlatListener.mListener.Disable();
    }
#endif

    TryReclaim();

exit:
    return;
}

void TcpService::Server::TryReclaim(void)
{
    VerifyOrExit(!IsBackendOwned() && !mAppAttached && !mInCallback);
    Get<TcpService>().FreeServer(*this);

exit:
    return;
}

#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE

PlatTcp::Connection *TcpService::Server::PlatListener::HandleAccept(PlatTcp::Listener       &aListener,
                                                                    const PlatTcp::SockAddr &aPeerSockAddr)
{
    return static_cast<PlatListener &>(aListener).GetOwner().HandlePlatAccept(aPeerSockAddr);
}

void TcpService::Server::PlatListener::HandleDelete(PlatTcp::Listener &aListener)
{
    static_cast<PlatListener &>(aListener).GetOwner().HandlePlatDelete();
}

PlatTcp::Connection *TcpService::Server::HandlePlatAccept(const PlatTcp::SockAddr &aPeerSockAddr)
{
    PlatTcp::Connection     *platConn     = nullptr;
    Connection              *conn         = nullptr;
    Callback<AcceptCallback> callback     = mAcceptCallback;
    const SockAddr          &peerSockAddr = AsCoreType(&aPeerSockAddr.mSockAddr);
    otTcpAcceptAction        action;

    VerifyOrExit(mAppAttached && callback.IsSet());

    conn = Get<TcpService>().AllocateConnection(mIsInternal);
    VerifyOrExit(conn != nullptr);

    conn->PrepareIncoming(*this, peerSockAddr);

    mInCallback = true;
    action      = callback.Invoke(this, conn, &aPeerSockAddr.mSockAddr);
    mInCallback = false;

    conn->mInCallback = false;

    if ((action == OT_TCP_ACCEPT_ACTION_ACCEPT) && conn->mAppAttached)
    {
        conn->mState     = Connection::kStateConnecting;
        conn->mPlatOwned = true;
        platConn         = &conn->mPlatConn.mConn;
    }
    else
    {
        conn->mAppAttached = false;
        conn->mCallback.Clear();
        conn->mState = Connection::kStateDisconnected;
        conn->TryReclaim();
    }

    TryReclaim();

exit:
    return platConn;
}

void TcpService::Server::HandlePlatDelete(void)
{
    mPlatOwned   = false;
    mAppAttached = false;
    mAcceptCallback.Clear();
    TryReclaim();
}

#endif // OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE

#endif // OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0

//---------------------------------------------------------------------------------------------------------------------
// TcpService

TcpService::TcpService(Instance &aInstance)
    : InstanceLocator(aInstance)
    , mConnectionPool(aInstance)
#if OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0
    , mServerPool(aInstance)
#endif
    , mTasklet(aInstance)
    , mExternalConnectionCount(0)
    , mInternalConnectionCount(0)
#if OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0
    , mActiveServerCount(0)
#endif
{
}

TcpService::~TcpService(void)
{
    Connection *conn;
#if OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0
    Server *server;
#endif

    mTasklet.Unpost();

#if OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0
    while ((server = mActiveServers.GetHead()) != nullptr)
    {
        FreeServer(*server);
    }
#endif

    while ((conn = mActiveConnections.GetHead()) != nullptr)
    {
        FreeConnection(*conn);
    }
}

bool TcpService::IsValidNetif(otNetifIdentifier aNetif)
{
    bool isValid = false;

    switch (aNetif)
    {
    case OT_NETIF_UNSPECIFIED:
    case OT_NETIF_THREAD_HOST:
    case OT_NETIF_THREAD_INTERNAL:
    case OT_NETIF_BACKBONE:
        isValid = true;
        break;
    default:
        break;
    }

    return isValid;
}

#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE

TcpService::DisconnectReason TcpService::MapPlatDisconnectReason(PlatTcp::DisconnectReason aReason)
{
    DisconnectReason reason = kDisconnectReasonError;

    switch (aReason)
    {
    case PlatTcp::kDisconnectReasonClosed:
        reason = kDisconnectReasonClosed;
        break;
    case PlatTcp::kDisconnectReasonTimeout:
        reason = kDisconnectReasonTimedOut;
        break;
    case PlatTcp::kDisconnectReasonRefused:
        reason = kDisconnectReasonRefused;
        break;
    case PlatTcp::kDisconnectReasonReset:
        reason = kDisconnectReasonReset;
        break;
    case PlatTcp::kDisconnectReasonError:
        reason = kDisconnectReasonError;
        break;
    case PlatTcp::kDisconnectReasonAbort:
        reason = kDisconnectReasonAborted;
        break;
    case PlatTcp::kDisconnectReasonNoBufs:
        reason = kDisconnectReasonNoBufs;
        break;
    }

    return reason;
}

uint32_t TcpService::ResolveIfIndex(NetifIdentifier aNetif) const
{
#if !OPENTHREAD_CONFIG_BORDER_ROUTING_ENABLE
    OT_UNUSED_VARIABLE(aNetif);
#endif
    uint32_t ifIndex = 0;

#if OPENTHREAD_CONFIG_BORDER_ROUTING_ENABLE
    if ((aNetif == kNetifBackbone) && Get<BorderRouter::InfraIf>().IsInitialized())
    {
        ifIndex = Get<BorderRouter::InfraIf>().GetIfIndex();
    }
#endif

    return ifIndex;
}

#endif // OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE

TcpService::Backend TcpService::SelectBackend(NetifIdentifier aNetif) const
{
    OT_UNUSED_VARIABLE(aNetif);

#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    return kBackendPlatTcp;
#else
    return kBackendNative;
#endif
}

TcpService::Connection *TcpService::AllocateConnection(bool aIsInternal)
{
    Connection *conn = nullptr;

    if (!aIsInternal)
    {
        if constexpr (kMaxExternalConnections == 0)
        {
            ExitNow();
        }
        else
        {
            VerifyOrExit(mExternalConnectionCount < kMaxExternalConnections);
        }
    }

    conn = mConnectionPool.Allocate();
    VerifyOrExit(conn != nullptr);

    conn->mIsInternal = aIsInternal;

    if (aIsInternal)
    {
        mInternalConnectionCount++;
    }
    else
    {
        mExternalConnectionCount++;
    }

    mActiveConnections.Push(*conn);

exit:
    return conn;
}

void TcpService::FreeConnection(Connection &aConnection)
{
    if (aConnection.mIsInternal)
    {
        OT_ASSERT(mInternalConnectionCount > 0);
        mInternalConnectionCount--;
    }
    else
    {
        OT_ASSERT(mExternalConnectionCount > 0);
        mExternalConnectionCount--;
    }

    IgnoreError(mActiveConnections.Remove(aConnection));
    aConnection.ResetState();
    mConnectionPool.Free(aConnection);
}

#if OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0

TcpService::Server *TcpService::AllocateServer(void)
{
    Server *server = mServerPool.Allocate();

    VerifyOrExit(server != nullptr);

    mActiveServerCount++;
    mActiveServers.Push(*server);

exit:
    return server;
}

void TcpService::FreeServer(Server &aServer)
{
    OT_ASSERT(mActiveServerCount > 0);
    mActiveServerCount--;

    IgnoreError(mActiveServers.Remove(aServer));
    aServer.ResetState();
    mServerPool.Free(aServer);
}

#endif // OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0

Error TcpService::Connect(const ConnectConfig &aConfig, Connection *&aConnection, bool aIsInternal)
{
#if !OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    OT_UNUSED_VARIABLE(aIsInternal);
#endif
    Error          error     = kErrorNone;
    const Address &peerAddr  = aConfig.GetPeerAddr().GetAddress();
    const Address &localAddr = aConfig.GetLocalAddr().GetAddress();
    Backend        backend;
    uint32_t       maxTxQueue;

    aConnection = nullptr;

    VerifyOrExit(aConfig.GetPeerAddr().GetPort() != 0, error = kErrorInvalidArgs);
    VerifyOrExit(!peerAddr.IsUnspecified() && !peerAddr.IsMulticast(), error = kErrorInvalidArgs);
    VerifyOrExit(!localAddr.IsMulticast(), error = kErrorInvalidArgs);
    VerifyOrExit(IsValidNetif(aConfig.mNetif), error = kErrorInvalidArgs);

    if (aConfig.GetMessageSettings() != nullptr)
    {
        VerifyOrExit(aConfig.GetMessageSettings()->mPriority < Message::kNumPriorities, error = kErrorInvalidArgs);
    }

    maxTxQueue = (aConfig.mMaxTxQueue > 0) ? aConfig.mMaxTxQueue : kDefaultMaxTxQueue;

    if (aConfig.GetInitialData() != nullptr)
    {
        VerifyOrExit(aConfig.GetInitialData()->GetLength() <= maxTxQueue, error = kErrorNoBufs);
    }

    backend = SelectBackend(aConfig.GetNetif());

    switch (backend)
    {
    case kBackendPlatTcp:
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    {
        PlatTcp::SockAddr platLocalAddr;
        PlatTcp::SockAddr platPeerAddr;
        uint32_t          ifIndex = ResolveIfIndex(aConfig.GetNetif());
        Connection       *conn    = AllocateConnection(aIsInternal);

        VerifyOrExit(conn != nullptr, error = kErrorNoBufs);

        conn->PrepareOutbound(aConfig, backend, aIsInternal);

        if (!localAddr.IsUnspecified() || (aConfig.GetLocalAddr().GetPort() != 0))
        {
            platLocalAddr.mSockAddr = aConfig.GetLocalAddr();
            platLocalAddr.SetIfIndex(ifIndex);
        }

        platPeerAddr.mSockAddr = aConfig.GetPeerAddr();
        platPeerAddr.SetIfIndex(ifIndex);

        // `PlatTcp::Connection::BindAndConnect()` always retains ownership until `DeleteHandler` fires, even on error.
        // Hold `mInApiCall` across `BindAndConnect()` so synchronous connect/disconnect callbacks defer until
        // `aConnection` and `mInitialData` are wired.
        conn->mPlatOwned = true;
        conn->mInApiCall = true;
        error            = conn->mPlatConn.mConn.BindAndConnect(platLocalAddr, platPeerAddr);
        conn->mInApiCall = false;

        if (error != kErrorNone)
        {
            conn->mAppAttached = false;
            conn->mCallback.Clear();
            conn->mPendingFlags = 0;
            conn->mDeferredRxMessage.Free();
            conn->mState = Connection::kStateDisconnected;
            conn->TryReclaim();
            ExitNow();
        }

        if (aConfig.GetInitialData() != nullptr)
        {
            Message *initialData = aConfig.GetInitialData();

            if ((conn->mState == Connection::kStateDisconnected) || (initialData->GetLength() == 0))
            {
                initialData->Free();
            }
            else
            {
                conn->mInitialData.Reset(initialData);
            }
        }

        aConnection = conn;
        ExitNow();
    }
#endif // OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    break;

    case kBackendNative:
        break;
    }

    error = kErrorNotImplemented;

exit:
    return error;
}

#if OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0

Error TcpService::Listen(const ServerConfig &aConfig, Server *&aServer, bool aIsInternal)
{
#if !OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    OT_UNUSED_VARIABLE(aIsInternal);
#endif
    Error   error = kErrorNone;
    Backend backend;

    aServer = nullptr;

    VerifyOrExit(aConfig.GetLocalAddr().GetPort() != 0, error = kErrorInvalidArgs);
    VerifyOrExit(!aConfig.GetLocalAddr().GetAddress().IsMulticast(), error = kErrorInvalidArgs);
    VerifyOrExit(aConfig.mAcceptCallback != nullptr, error = kErrorInvalidArgs);
    VerifyOrExit(IsValidNetif(aConfig.mNetif), error = kErrorInvalidArgs);

    backend = SelectBackend(aConfig.GetNetif());

    switch (backend)
    {
    case kBackendPlatTcp:
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    {
        PlatTcp::SockAddr platLocalAddr;
        Server           *server = AllocateServer();

        VerifyOrExit(server != nullptr, error = kErrorNoBufs);

        server->SetBackend(backend);
        server->mNetif         = aConfig.GetNetif();
        server->mIsInternal    = aIsInternal;
        server->mAppAttached   = true;
        server->mInCallback    = false;
        server->mAllowFastOpen = aConfig.mAllowFastOpen;
        server->mBacklog       = aConfig.mBacklog;
        server->mMaxRxWindow   = (aConfig.mMaxRxWindow > 0) ? aConfig.mMaxRxWindow : kDefaultMaxRxWindow;
        server->mMaxTxQueue    = (aConfig.mMaxTxQueue > 0) ? aConfig.mMaxTxQueue : kDefaultMaxTxQueue;
        server->mLocalAddress  = aConfig.GetLocalAddr().GetAddress();
        server->mLocalPort     = aConfig.GetLocalAddr().GetPort();
        server->mAcceptCallback.Set(aConfig.mAcceptCallback, aConfig.mContext);

        platLocalAddr.mSockAddr = aConfig.GetLocalAddr();
        platLocalAddr.SetIfIndex(ResolveIfIndex(server->mNetif));

        // `PlatTcp::Listener::Enable()` always retains ownership until `DeleteHandler` fires, even on error.
        server->mPlatOwned = true;
        error              = server->mPlatListener.mListener.Enable(platLocalAddr);

        if (error != kErrorNone)
        {
            server->mAppAttached = false;
            server->mAcceptCallback.Clear();
            server->TryReclaim();
            ExitNow();
        }

        aServer = server;
        ExitNow();
    }
#endif // OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    break;

    case kBackendNative:
        break;
    }

    error = kErrorNotImplemented;

exit:
    return error;
}

#endif // OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0

void TcpService::HandleTasklet(void)
{
    static constexpr uint8_t kTaskFlags = Connection::kPendingDisconnect | Connection::kPendingConnected |
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
                                          Connection::kPendingFlushCorked |
#endif
                                          Connection::kPendingSendReady;

    // Move currently queued work into `mProcessingFlags` so newly generated events yield to the next tasklet turn
    // and rescanning from `mActiveConnections.GetHead()` stays safe across reentrant callbacks or reclamation.
    for (Connection &conn : mActiveConnections)
    {
        uint8_t mask  = kTaskFlags | ((conn.mState == Connection::kStateConnected) ? Connection::kPendingReceive : 0);
        uint8_t flags = conn.mPendingFlags & mask;

        conn.mPendingFlags &= static_cast<uint8_t>(~mask);
        conn.mProcessingFlags |= flags;
    }

    for (;;)
    {
        Connection *target = nullptr;

        for (Connection &conn : mActiveConnections)
        {
            if (conn.mProcessingFlags != 0)
            {
                target = &conn;
                break;
            }
        }

        VerifyOrExit(target != nullptr);

        if ((target->mProcessingFlags & Connection::kPendingDisconnect) != 0)
        {
            target->mProcessingFlags = 0;
            target->EmitDisconnected();
        }
        else if ((target->mProcessingFlags & Connection::kPendingConnected) != 0)
        {
            target->mProcessingFlags &= static_cast<uint8_t>(~Connection::kPendingConnected);
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
            if (target->GetBackend() == kBackendPlatTcp)
            {
                target->HandlePlatConnected();
            }
#endif
        }
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
        else if ((target->mProcessingFlags & Connection::kPendingFlushCorked) != 0)
        {
            target->mProcessingFlags &= static_cast<uint8_t>(~Connection::kPendingFlushCorked);
            target->FlushCorkedTx();
        }
#endif
        else if ((target->mProcessingFlags & Connection::kPendingReceive) != 0)
        {
            target->mProcessingFlags &= static_cast<uint8_t>(~Connection::kPendingReceive);

            if (target->mAppAttached && (target->mState == Connection::kStateConnected) &&
                (target->GetRxQueuedBytes() > 0))
            {
                target->EmitEvent(kEventReceive);
            }
        }
        else if ((target->mProcessingFlags & Connection::kPendingSendReady) != 0)
        {
            target->mProcessingFlags &= static_cast<uint8_t>(~Connection::kPendingSendReady);

            if (target->mAppAttached && (target->mState == Connection::kStateConnected) && !target->mSendShutdown &&
                (target->GetTxFreeBytes() > 0))
            {
                target->EmitEvent(kEventSendReady);
            }
        }
    }

exit:
    return;
}

} // namespace Ip6
} // namespace ot

#endif // OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE || OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE
