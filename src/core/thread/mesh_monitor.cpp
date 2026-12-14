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

#include "mesh_monitor.hpp"

#if OPENTHREAD_CONFIG_MESH_MONITOR_SERVER_ENABLE || OPENTHREAD_CONFIG_MESH_MONITOR_CLIENT_ENABLE

#include "instance/instance.hpp"
#include "thread/mesh_monitor_tlvs.hpp"

namespace ot {

RegisterLogModule("MeshMon");

namespace MeshMonitor {

#if OPENTHREAD_CONFIG_MESH_MONITOR_SERVER_ENABLE

constexpr TlvSet Server::kExtDelayTlvMask(Tlv::kLastHeard,
                                          Tlv::kConnectionTime,
                                          Tlv::kLinkMarginIn,
                                          Tlv::kMacLinkErrorRatesTx,
                                          Tlv::kMacCounters,
                                          Tlv::kMacLinkErrorRatesRx,
                                          Tlv::kMleCounters,
                                          Tlv::kLinkMarginOut);

#if OPENTHREAD_FTD
constexpr TlvSet Server::kStaticNeighborTlvMask(Tlv::kExtAddress, Tlv::kConnectionTime, Tlv::kThreadVersion);

void Server::ChildInfo::MarkHostProvidedTlvsChanged(TlvSet aTlvs)
{
    if (mIsFtd)
    {
        mDirtySet.SetAll(aTlvs.GetNotProvidedByFtdChild());
    }
    else
    {
        mDirtySet.SetAll(aTlvs.GetNotProvidedByMtdChild());
    }
}

void Server::ChildInfo::CommitCacheUpdate(void)
{
    OT_ASSERT(mDiagCacheLocked);
    mDiagCacheLocked = false;

    mAttachStateDirty = false;
    mLegacyDirty      = false;

    mDirtySet.Clear();
    mCache.Free();
    mCacheBuffers = 0;
}

void Server::ChildInfo::AbortCacheUpdate(void)
{
    OT_ASSERT(mDiagCacheLocked);
    mDiagCacheLocked = false;

    if (mCache == nullptr)
    {
        EvictCache();
    }
}

TlvSet Server::ChildInfo::GetDirtyHostProvided(TlvSet aFilter) const
{
    TlvSet set = mDirtySet.Intersect(aFilter);

    if (mIsFtd)
    {
        set = set.GetNotProvidedByFtdChild();
    }
    else
    {
        set = set.GetNotProvidedByMtdChild();
    }

    return set;
}

void Server::ChildInfo::EvictCache(void)
{
    TlvSet lost;

    OT_ASSERT(!mDiagCacheLocked);

    if (mIsFtd)
    {
        lost = mDirtySet.GetProvidedByFtdChild();
    }
    else
    {
        lost = mDirtySet.GetProvidedByMtdChild();
    }

    mDirtySet.ClearAll(lost);
    mLostSet.SetAll(lost);

    mCache.Free();
    mCacheBuffers = 0;
}

void Server::ChildInfo::ClearCache(void)
{
    OT_ASSERT(!mDiagCacheLocked);

    mDirtySet.Clear();
    mLostSet.Clear();

    mCache.Free();
    mCacheBuffers = 0;
}

void Server::ChildInfo::MarkDiagLegacy(void)
{
    OT_ASSERT(!mDiagCacheLocked);

    // Drop all child-provided diagnostic data, it can not be retrieved from a
    // legacy child.
    if (mIsFtd)
    {
        mDirtySet.ClearAll(mDirtySet.GetProvidedByFtdChild());
    }
    else
    {
        mDirtySet.ClearAll(mDirtySet.GetProvidedByMtdChild());
    }

    mLostSet.Clear();
    mCache.Free();
    mCacheBuffers = 0;

    mState       = kDiagServerLegacy;
    mLegacyDirty = true;
}

Error Server::ChildInfo::RemoveCachedTlv(uint8_t aType)
{
    Error    error  = kErrorNone;
    uint16_t offset = 0;

    VerifyOrExit(mCache != nullptr);

    while (offset < mCache->GetLength())
    {
        uint32_t tlvSize;
        union
        {
            Tlv         tlv;
            ExtendedTlv extTlv;
        };

        SuccessOrExit(error = mCache->Read(offset, tlv));

        if (tlv.IsExtended())
        {
            SuccessOrExit(error = mCache->Read(offset, extTlv));
            tlvSize = sizeof(ExtendedTlv) + extTlv.GetLength();
        }
        else
        {
            tlvSize = sizeof(Tlv) + tlv.GetLength();
        }

        VerifyOrExit(static_cast<uint32_t>(offset) + tlvSize <= mCache->GetLength(), error = kErrorParse);

        if (tlv.GetType() == aType)
        {
            uint16_t tailOffset = offset + static_cast<uint16_t>(tlvSize);
            uint16_t tailLength = mCache->GetLength() - tailOffset;

            if (tailLength > 0)
            {
                mCache->WriteBytesFromMessage(offset, *mCache, tailOffset, tailLength);
            }

            mCache->RemoveFooter(static_cast<uint16_t>(tlvSize));
            break;
        }

        offset += static_cast<uint16_t>(tlvSize);
    }

exit:
    return error;
}

Error Server::ChildInfo::UpdateCache(const Message &aMessage, TlvSet aFilter)
{
    Error    error     = kErrorNone;
    uint16_t srcOffset = aMessage.GetOffset();

    TlvSet      set;
    OffsetRange srcRange;
    union
    {
        Tlv         tlv;
        ExtendedTlv extTlv;
    };

    // Prevent freeing the cache we are currently building
    // If we run out of memory, the error handler of this function will free it
    OT_ASSERT(!mDiagCacheLocked);
    mDiagCacheLocked = true;

    while (srcOffset < aMessage.GetLength())
    {
        uint32_t tlvSize;

        SuccessOrExit(error = aMessage.Read(srcOffset, tlv));

        if (tlv.IsExtended())
        {
            SuccessOrExit(error = aMessage.Read(srcOffset, extTlv));
            tlvSize = sizeof(ExtendedTlv) + extTlv.GetLength();
        }
        else
        {
            tlvSize = sizeof(Tlv) + tlv.GetLength();
        }

        VerifyOrExit(static_cast<uint32_t>(srcOffset) + tlvSize <= aMessage.GetLength(), error = kErrorParse);

        srcRange.Init(srcOffset, static_cast<uint16_t>(tlvSize));
        srcOffset = srcRange.GetEndOffset();

        set.Clear();
        set.SetValue(tlv.GetType());
        set = set.Intersect(aFilter);

        if (mIsFtd)
        {
            set = set.GetProvidedByFtdChild();
        }
        else
        {
            set = set.GetProvidedByMtdChild();
        }

        if (set.IsEmpty())
        {
            continue;
        }

        if (mCache == nullptr)
        {
            mCache.Reset(aMessage.Get<MessagePool>().Allocate(Message::kTypeOther));
            VerifyOrExit(mCache != nullptr, error = kErrorNoBufs);
        }

        // We already made sure the TLV is child provided. To keep exactly one
        // copy of each TLV in the cache, remove any previously cached copy of
        // this type before appending the newest value.
        if (mDirtySet.ContainsAll(set))
        {
            SuccessOrExit(error = RemoveCachedTlv(tlv.GetType()));
        }

        SuccessOrExit(error = mCache->AppendBytesFromMessage(aMessage, srcRange.GetOffset(), srcRange.GetLength()));

        mDirtySet.SetAll(set);
    }

    mLostSet.ClearAll(mDirtySet);

exit:
    mDiagCacheLocked = false;
    if (error != kErrorNone)
    {
        // An error here could render the cache invalid, so we just clear it and query
        // the tlvs again using the lost set
        LogCrit("Diag cache error %s", ErrorToString(error));
        EvictCache();
    }

    if (mCache != nullptr)
    {
        mCacheBuffers = mCache->GetBufferCount();
    }

    return error;
}

Error Server::ChildInfo::AppendCachedTlvs(Message &aMessage)
{
    Error error = kErrorNone;

    VerifyOrExit(mCache != nullptr);
    OT_ASSERT(mDiagCacheLocked);

    SuccessOrExit(error = aMessage.AppendBytesFromMessage(*mCache, 0, mCache->GetLength()));

exit:
    return error;
}
#endif // OPENTHREAD_FTD

Server::Server(Instance &aInstance)
    : InstanceLocator(aInstance)
    , mActive(false)
    , mUpdateSent(false)
#if OPENTHREAD_FTD
    , mSendFullUpdate(false)
    , mSendChildBaseline(false)
    , mSendNeighborBaseline(false)
    , mUpdatePending(false)
    , mChildBatchPending(false)
    , mNeighborBatchPending(false)
    , mChildResumeIndex(0)
    , mNeighborResumeIndex(0)
    , mClientRloc(Mle::kInvalidRloc16)
    , mCacheSyncEvictions(0)
    , mCachePollEvictions(0)
    , mCacheErrors(0)
    , mRouterStateMask(0)
#endif // OPENTHREAD_FTD
    , mUpdateTimer(aInstance)
#if OPENTHREAD_FTD
    , mChildTimer(aInstance)
    , mRegistrationTimer(aInstance)
#endif // OPENTHREAD_FTD
{
    mSelfEnabled.Clear();
    mSelfPendingUpdate.Clear();
    mSelfDirty.Clear();

#if OPENTHREAD_FTD
    mChildEnabled.Clear();

    mNeighborEnabled.Clear();

    mClientRegistered = false;

    mRemovedChildIds.Clear();
#endif // OPENTHREAD_FTD
}

void Server::MarkDiagDirty(Tlv::Type aTlv)
{
    TlvSet set;
    set.Clear();
    set.Set(aTlv);
    MarkDiagDirty(set);
}

void Server::MarkDiagDirty(TlvSet aTlvs)
{
    aTlvs.Filter(mSelfEnabled);

    // If the server is inactive, the enabled set will always be 0 so this
    // check will always fail.
    if (!aTlvs.IsEmpty())
    {
        mSelfDirty.SetAll(aTlvs);
        if (IsOnlyExtDelayTlvs(aTlvs))
        {
            ScheduleUpdateTimer(kUpdateExtDelay);
        }
        else
        {
            ScheduleUpdateTimer(kUpdateBaseDelay);
        }
    }
}

#if OPENTHREAD_FTD
void Server::MarkChildDiagDirty(Child &aChild, Tlv::Type aTlv)
{
    TlvSet set;
    set.Clear();
    set.Set(aTlv);
    MarkChildDiagDirty(aChild, set);
}

void Server::MarkChildDiagDirty(Child &aChild, TlvSet aTlvs)
{
    VerifyOrExit(aChild.IsStateValid());

    aTlvs.Filter(mChildEnabled);
    // Use mIsFtd to allow the compiler to optimize away the check in MarkHostProvidedTlvsChanged
    if (aChild.mIsFtd)
    {
        aTlvs = aTlvs.GetNotProvidedByFtdChild();
    }
    else
    {
        aTlvs = aTlvs.GetNotProvidedByMtdChild();
    }

    // If the server is inactive, the enabled set will always be 0 so this
    // check will always fail.
    if (!aTlvs.IsEmpty())
    {
        aChild.MarkHostProvidedTlvsChanged(aTlvs);
        if (IsOnlyExtDelayTlvs(aTlvs))
        {
            ScheduleUpdateTimer(kUpdateExtDelay);
        }
        else
        {
            ScheduleUpdateTimer(kUpdateBaseDelay);
        }
    }

exit:
    return;
}

void Server::HandleChildAdded(Child &aChild)
{
    // Ensure no stale transaction from a previous child using
    // this child-table entry can act on the new child.
    AbortChildTransactions(aChild);

    aChild.ClearCache();
    aChild.SetChildIsFtd(aChild.IsFullThreadDevice());
    aChild.SetDiagServerState(Child::kDiagServerStopped);

    VerifyOrExit(mActive);

    aChild.SetAttachStateDirty();

    if (!mChildEnabled.IsEmpty())
    {
        // Start the child server with the full set of requested child-provided
        // TLVs and query them.
        SyncChildDiagState(aChild, /* aQuery */ true);
        ScheduleUpdateTimer(kUpdateBaseDelay);
    }

exit:
    return;
}

void Server::HandleChildRemoved(Child &aChild)
{
    // Abort any in-flight requests whose callback context is this child-table
    // entry, so a late response/timeout cannot act on the removed child or on a
    // new child reusing the entry.
    AbortChildTransactions(aChild);

    aChild.ClearCache();
    aChild.ClearAttachStateDirty();
    aChild.SetDiagServerState(Child::kDiagServerStopped);

    VerifyOrExit(mActive);

    mRemovedChildIds.Add(Mle::ChildIdFromRloc16(aChild.GetRloc16()));

    if (!mChildEnabled.IsEmpty())
    {
        ScheduleUpdateTimer(kUpdateBaseDelay);
    }

exit:
    return;
}

void Server::AbortChildTransactions(Child &aChild)
{
    IgnoreError(Get<Tmf::Agent>().AbortTransaction(HandleEndDeviceRequestAck, &aChild));
    IgnoreError(Get<Tmf::Agent>().AbortTransaction(HandleEndDeviceRecoveryAck, &aChild));
    aChild.SetLostDiagQueryPending(false);
}

void Server::HandleNeighborTableEvent(NeighborTable::Event aEvent, const Neighbor &aNeighbor)
{
    VerifyOrExit(mActive);
    VerifyOrExit(aEvent == NeighborTable::kRouterAdded || aEvent == NeighborTable::kRouterRemoved);

    mRouterStateMask |= (1ULL << aNeighbor.GetRouterId());

    if (!mNeighborEnabled.IsEmpty())
    {
        ScheduleUpdateTimer(kUpdateBaseDelay);
    }

exit:
    return;
}

Error Server::EvictCache(bool aOnlyRxOn)
{
    Error error = kErrorNotFound;

    for (Child &child : Get<ChildTable>().Iterate(Child::kInStateAny))
    {
        if (!child.CanEvictCache())
        {
            continue;
        }

        if (child.IsStateValid())
        {
            if (!child.IsRxOnWhenIdle())
            {
                if (aOnlyRxOn)
                {
                    continue;
                }

#if OPENTHREAD_CONFIG_MAC_CSL_TRANSMITTER_ENABLE
                if (!child.IsCslSynchronized())
                {
                    // First avoid non csl children as their poll intervals may be
                    // very large
                    continue;
                }
#else
                continue;
#endif // OPENTHREAD_CONFIG_MAC_CSL_TRANSMITTER_ENABLE
            }

            child.EvictCache();
            mCacheSyncEvictions++;
        }
        else
        {
            child.ClearCache();
        }

        ExitNow(error = kErrorNone);
    }

    // Try evicting from any child
    VerifyOrExit(!aOnlyRxOn);
    for (Child &child : Get<ChildTable>().Iterate(Child::kInStateValid))
    {
        if (!child.CanEvictCache())
        {
            continue;
        }

        child.EvictCache();
        mCachePollEvictions++;
        ExitNow(error = kErrorNone);
    }

exit:
    if (error == kErrorNone)
    {
        ScheduleChildTimer();
    }
    return error;
}
#endif // OPENTHREAD_FTD

void Server::HandleNotifierEvents(Events aEvents)
{
    TlvSet tlvs;

    VerifyOrExit(mActive);

    if (aEvents.ContainsAny(kEventIp6AddressAdded | kEventIp6AddressRemoved | kEventIp6MulticastSubscribed |
                            kEventIp6MulticastUnsubscribed))
    {
        tlvs.Set(Tlv::kIp6AddressList);
        tlvs.Set(Tlv::kIp6LinkLocalAddressList);
        tlvs.Set(Tlv::kAlocList);
        MarkDiagDirty(tlvs);
    }

exit:
    return;
}

template <> void Server::HandleTmf<kUriMeshMonEndDeviceRequest>(Coap::Msg &aMsg)
{
    Error          error    = kErrorNone;
    Coap::Message *response = nullptr;

    ChildRequestHeader header;
    TlvSet             set;
    uint16_t           offset;
    bool               changed = false;

    VerifyOrExit(aMsg.IsPostRequest(), error = kErrorInvalidArgs);

    LogInfo("Received %s from %s", UriToString<kUriMeshMonEndDeviceRequest>(),
            aMsg.mMessageInfo.GetPeerAddr().ToString().AsCString());

    VerifyOrExit(Get<Mle::Mle>().IsChild(), error = kErrorInvalidState);

    SuccessOrExit(error = aMsg.mMessage.Read(aMsg.mMessage.GetOffset(), header));

    offset = aMsg.mMessage.GetOffset() + sizeof(ChildRequestHeader);
    SuccessOrExit(error = set.ReadFrom(aMsg.mMessage, offset, header.GetRequestSetCount()));

    response = Get<Tmf::Agent>().AllocateAndInitResponseFor(aMsg.mMessage);
    VerifyOrExit(response != nullptr, error = kErrorNoBufs);

    switch (header.GetCommand())
    {
    case ChildRequestHeader::kStart:
        changed = ConfigureAsEndDevice(set);
        break;

    case ChildRequestHeader::kStop:
        StopServer();
        break;

    default:
        break;
    }

    if (header.GetQuery())
    {
        set.FilterChildSupportedTlv();
        SuccessOrExit(error = AppendHostTlvs(*response, set));
    }
    else if (changed)
    {
        SuccessOrExit(error = AppendHostTlvs(*response, mSelfEnabled));
    }

    SuccessOrExit(error = Get<Tmf::Agent>().SendMessage(*response, aMsg.mMessageInfo));

exit:
    FreeMessageOnError(response, error);
}

#if OPENTHREAD_FTD
template <> void Server::HandleTmf<kUriMeshMonEndDeviceUpdate>(Coap::Msg &aMsg)
{
    Child *child = nullptr;
    TlvSet set;

    VerifyOrExit(aMsg.mMessageInfo.GetPeerAddr().GetIid().IsRoutingLocator());
    child = Get<ChildTable>().FindChild(aMsg.mMessageInfo.GetPeerAddr().GetIid().GetLocator(), Child::kInStateValid);

    VerifyOrExit(child != nullptr);
    VerifyOrExit(aMsg.IsPostRequest());

    LogInfo("Received %s from %s", UriToString<kUriMeshMonEndDeviceUpdate>(),
            aMsg.mMessageInfo.GetPeerAddr().ToString().AsCString());

    IgnoreError(Get<Tmf::Agent>().SendAckResponse(aMsg));

    // If the child should be disabled, this will update it
    SyncChildDiagState(*child, false);

    if (child->IsFullThreadDevice())
    {
        set = mChildEnabled.GetProvidedByFtdChild();
    }
    else
    {
        set = mChildEnabled.GetProvidedByMtdChild();
    }

    if (child->UpdateCache(aMsg.mMessage, set) != kErrorNone)
    {
        mCacheErrors++;
    }

    if (child->ShouldSendDiagUpdate())
    {
        ScheduleUpdateTimer(kUpdateBaseDelay);
    }

    UpdateIfCacheBufferLimit();

exit:
    return;
}

template <> void Server::HandleTmf<kUriMeshMonServerRequest>(Coap::Msg &aMsg)
{
    Error          error = kErrorNone;
    RequestHeader  header;
    RequestContext context;
    uint16_t       offset;
    uint16_t       setOffset;
    uint32_t       contextEnd;
    TlvSet         set;

    TlvSet   hostSet;
    TlvSet   childSet;
    TlvSet   neighborSet;
    uint16_t peerRloc;
    bool     isMulticast;
    uint32_t responseDelay = 0;

    VerifyOrExit(aMsg.IsPostRequest());

    LogInfo("Received %s from %s", UriToString<kUriMeshMonServerRequest>(),
            aMsg.mMessageInfo.GetPeerAddr().ToString().AsCString());

    VerifyOrExit(Get<Mle::Mle>().IsRouterOrLeader());
    VerifyOrExit(aMsg.mMessageInfo.GetPeerAddr().GetIid().IsRoutingLocator());

    peerRloc    = aMsg.mMessageInfo.GetPeerAddr().GetIid().GetLocator();
    isMulticast = aMsg.mMessageInfo.GetSockAddr().IsMulticast();

    SuccessOrExit(error = aMsg.mMessage.Read(aMsg.mMessage.GetOffset(), header));

    if (header.GetRegistration() && (mClientRloc != Mle::kInvalidRloc16) && (peerRloc != mClientRloc))
    {
        LogInfo("Rejecting registration from %04x, client %04x already registered", peerRloc, mClientRloc);

        // Error responses to multicast requests are suppressed
        if (!isMulticast)
        {
            IgnoreError(Get<Tmf::Agent>().SendAckResponse(aMsg, Coap::kCodeTooManyRequests));
        }

        ExitNow();
    }

    hostSet.Clear();
    childSet.Clear();
    neighborSet.Clear();

    offset = aMsg.mMessage.GetOffset() + sizeof(RequestHeader);
    while (offset < aMsg.mMessage.GetLength())
    {
        SuccessOrExit(error = aMsg.mMessage.Read(offset, context));

        contextEnd = static_cast<uint32_t>(offset) + context.GetLength();
        VerifyOrExit(context.GetLength() >= sizeof(RequestContext) && contextEnd <= aMsg.mMessage.GetLength(),
                     error = kErrorParse);

        setOffset = offset + sizeof(RequestContext);
        SuccessOrExit(error = set.ReadFrom(aMsg.mMessage, setOffset, context.GetRequestSetCount()));
        VerifyOrExit(setOffset <= contextEnd, error = kErrorParse);

        switch (context.GetType())
        {
        case kTypeHost:
            hostSet.SetAll(set);
            break;

        case kTypeChild:
            childSet.SetAll(set);
            break;

        case kTypeNeighbor:
            neighborSet.SetAll(set);
            break;

        default:
            break;
        }

        offset = static_cast<uint16_t>(contextEnd);
    }

    if (isMulticast)
    {
        responseDelay = Random::NonCrypto::GenerateFromMinUpToExcluding<uint32_t>(0, 500);
    }

    if (!header.GetRegistration())
    {
        // Query-only request: only accepted from the registered client as a
        // state resynchronization. Ignored from any other source.
        VerifyOrExit(header.GetQuery() && mActive && (peerRloc == mClientRloc));

        IgnoreError(Get<Tmf::Agent>().SendAckResponseIfUnicastRequest(aMsg, kErrorNone));

        mSendFullUpdate = true;
        ScheduleUpdateTimer(responseDelay);
        ExitNow();
    }

    SuccessOrExit(error = ConfigureAsRouter(hostSet, childSet, neighborSet, header.GetQuery()));

    mClientRloc = peerRloc;

    IgnoreError(Get<Tmf::Agent>().SendAckResponseIfUnicastRequest(aMsg, kErrorNone));

    if (header.GetQuery())
    {
        mSendFullUpdate = true;
        ScheduleUpdateTimer(responseDelay);
    }
    else
    {
        IgnoreError(SendEmptyServerUpdate(aMsg.mMessageInfo.GetPeerAddr()));
    }

exit:
    if (error != kErrorNone)
    {
        IgnoreError(Get<Tmf::Agent>().SendAckResponseIfUnicastRequest(aMsg, kErrorParse));
    }
}
#endif // OPENTHREAD_FTD

bool Server::ConfigureAsEndDevice(const TlvSet &aTypes)
{
    bool   changed = false;
    TlvSet filtered;

    if (!mActive)
    {
        mActive     = true;
        mUpdateSent = false;

        mSelfEnabled.Clear();
        mSelfPendingUpdate.Clear();
        mSelfDirty.Clear();

#if OPENTHREAD_FTD
        mChildEnabled.Clear();

        mNeighborEnabled.Clear();

        mClientRegistered = false;
#endif
    }

    // Filter incoming requested TLVs to child-valid before comparing
    filtered = aTypes;
    filtered.FilterChildSupportedTlv();

    changed      = mSelfEnabled != filtered;
    mSelfEnabled = filtered;

    // Seed dirty set with existing ExtDelay policy
    mSelfDirty.SetAll(GetExtDelayTlvs(mSelfEnabled));

    // Mark dirty any requested TLVs that are child-provided (MTD/FTD)
    // so they are sent via EU when explicitly requested by the router/client
    {
        TlvSet childProvidedRequested;
        if (Get<Mle::Mle>().IsFullThreadDevice())
        {
            childProvidedRequested = mSelfEnabled.GetProvidedByFtdChild();
        }
        else
        {
            childProvidedRequested = mSelfEnabled.GetProvidedByMtdChild();
        }

        // Union requested child-provided TLVs into dirty set
        mSelfDirty.SetAll(mSelfDirty.Join(childProvidedRequested));
    }

    if (!mSelfDirty.IsEmpty())
    {
        ScheduleUpdateTimer(Random::NonCrypto::AddJitter(kUpdateExtDelay, kUpdateJitter));
    }

    return changed;
}

void Server::StopServer(void)
{
    mActive = false;

    IgnoreError(Get<Tmf::Agent>().AbortTransaction(HandleEndDeviceUpdateAck, this));

    mSelfEnabled.Clear();
    mSelfPendingUpdate.Clear();
    mSelfDirty.Clear();
    mUpdateSent = false;

    mUpdateTimer.Stop();
#if OPENTHREAD_FTD
    IgnoreError(Get<Tmf::Agent>().AbortTransaction(HandleServerUpdateAck, this));

    mRegistrationTimer.Stop();
    mUpdatePending        = false;
    mSendFullUpdate       = false;
    mSendChildBaseline    = false;
    mSendNeighborBaseline = false;
    mChildBatchPending    = false;
    mNeighborBatchPending = false;
    mChildResumeIndex     = 0;
    mNeighborResumeIndex  = 0;
    mRouterStateMask      = 0;
    mRemovedChildIds.Clear();

    mChildEnabled.Clear();
    mNeighborEnabled.Clear();

    mClientRegistered = false;
    mClientRloc       = Mle::kInvalidRloc16;

    for (Child &child : Get<ChildTable>().Iterate(Child::kInStateAny))
    {
        child.ClearCache();
        child.ClearAttachStateDirty();

        // Recovery queries only fetch data for this session; always cancel them.
        IgnoreError(Get<Tmf::Agent>().AbortTransaction(HandleEndDeviceRecoveryAck, &child));
        child.SetLostDiagQueryPending(false);

        if (!Get<Mle::Mle>().IsRouterOrLeader())
        {
            // No longer a parent, so no stop request will be sent. Abort any
            // in-flight start/stop request so its response cannot act on stale state.
            // As a router, the request is kept: a pending stop must complete, and a
            // pending start is replaced by the stop sent from the child timer.
            IgnoreError(Get<Tmf::Agent>().AbortTransaction(HandleEndDeviceRequestAck, &child));

            if (child.IsDiagServerPending())
            {
                child.SetDiagServerState(Child::kDiagServerUnknown);
            }
        }
    }

    if (Get<Mle::Mle>().IsRouterOrLeader())
    {
        // Stop child servers
        ScheduleChildTimer();
    }
    else
    {
        mChildTimer.Stop();
    }
#endif
}

Error Server::SendEndDeviceUpdate(void)
{
    Error          error   = kErrorNone;
    Coap::Message *message = nullptr;

    VerifyOrExit(Get<Mle::Mle>().IsChild(), error = kErrorInvalidState);
    VerifyOrExit(!mUpdateSent, error = kErrorAlready);
    VerifyOrExit(!mSelfDirty.IsEmpty());

    message = Get<Tmf::Agent>().AllocateAndInitConfirmablePostMessage(kUriMeshMonEndDeviceUpdate);
    VerifyOrExit(message != nullptr, error = kErrorNoBufs);

    SuccessOrExit(error = AppendHostTlvs(*message, mSelfDirty));

    SuccessOrExit(error = Get<Tmf::Agent>().SendMessageToRloc(*message, Get<Mle::Mle>().GetParentRloc16(),
                                                              HandleEndDeviceUpdateAck, this));

    mSelfPendingUpdate = mSelfDirty;
    mSelfDirty.Clear();
    mUpdateSent = true;

exit:
    if (error != kErrorNone)
    {
        LogCrit("Failed to send child update: %s", ErrorToString(error));
    }
    FreeMessageOnError(message, error);
    return error;
}

void Server::HandleEndDeviceUpdateAck(Coap::Msg *aMsg, Error aResult)
{
    VerifyOrExit(aResult != kErrorAbort && mActive);

    mUpdateSent = false;

    if (aResult == kErrorNone && aMsg->GetCode() != Coap::kCodeChanged)
    {
        aResult = kErrorFailed;
    }

    if (aResult != kErrorNone)
    {
        mSelfDirty = mSelfDirty.Join(mSelfPendingUpdate);
        ScheduleUpdateTimer(kUpdateBaseDelay);
    }

exit:
    return;
}

#if OPENTHREAD_FTD
Error Server::SendFullServerUpdate(const Ip6::Address &aClientAddr)
{
    Error error = kErrorNone;

    Coap::Message *message = nullptr;

    UpdateHeader header;

    // Don't send if we have a pending update awaiting ACK
    VerifyOrExit(!mUpdatePending, error = kErrorBusy);

    message = Get<Tmf::Agent>().AllocateAndInitConfirmablePostMessage(kUriMeshMonServerUpdate);
    VerifyOrExit(message != nullptr, error = kErrorNoBufs);

    header.Init();
    header.SetComplete(true);
    header.SetRouterId(Mle::RouterIdFromRloc16(Get<Mle::Mle>().GetRloc16()));
    header.SetFullSeqNumber(mSequenceNumber + 1);
    SuccessOrExit(error = header.AppendTo(*message));

    if (!mSelfEnabled.IsEmpty())
    {
        SuccessOrExit(error = AppendHostContext(*message, mSelfEnabled));
    }

    SuccessOrExit(error = Get<Tmf::Agent>().SendMessageTo(*message, aClientAddr, HandleServerUpdateAck, this));
    mUpdatePending = true;

    // Full update carries all enabled host TLVs
    mSelfDirty.Clear();

    // The full update and its baseline replace the client state, so earlier
    // removals no longer need to be reported.
    mRemovedChildIds.Clear();

    mChildResumeIndex     = 0;
    mChildBatchPending    = false;
    mNeighborResumeIndex  = 0;
    mNeighborBatchPending = false;

    mSendChildBaseline    = !mChildEnabled.IsEmpty();
    mSendNeighborBaseline = !mNeighborEnabled.IsEmpty();

    if (mSendNeighborBaseline)
    {
        // Mark all valid routers for the baseline
        mRouterStateMask = 0;

        for (uint8_t id = 0; id <= Mle::kMaxRouterId; id++)
        {
            Router *router = Get<RouterTable>().FindRouterById(id);

            if (router != nullptr && router->IsStateValid())
            {
                mRouterStateMask |= (1ULL << id);
            }
        }
    }

exit:
    if (error != kErrorNone)
    {
        LogCrit("Failed to send response: %s", ErrorToString(error));
    }
    FreeMessageOnError(message, error);
    return error;
}

Error Server::SendEmptyServerUpdate(const Ip6::Address &aClientAddr)
{
    Error error = kErrorNone;

    Coap::Message *message = nullptr;

    UpdateHeader header;

    // Don't send if we have a pending update awaiting ACK
    VerifyOrExit(!mUpdatePending, error = kErrorBusy);

    message = Get<Tmf::Agent>().AllocateAndInitConfirmablePostMessage(kUriMeshMonServerUpdate);
    VerifyOrExit(message != nullptr, error = kErrorNoBufs);

    header.Init();
    header.SetRouterId(Mle::RouterIdFromRloc16(Get<Mle::Mle>().GetRloc16()));
    header.SetFullSeqNumber(mSequenceNumber + 1);
    SuccessOrExit(error = header.AppendTo(*message));

    SuccessOrExit(error = Get<Tmf::Agent>().SendMessageTo(*message, aClientAddr, HandleServerUpdateAck, this));
    mUpdatePending = true;

exit:
    if (error != kErrorNone)
    {
        LogCrit("Failed to send response: %s", ErrorToString(error));
    }
    FreeMessageOnError(message, error);
    return error;
}

Error Server::SendServerUpdate(void)
{
    Error error = kErrorNone;

    Coap::Message *message = nullptr;

    UpdateHeader header;
    TlvSet       hostSet;
    uint16_t     headerEnd;
    bool         isFirstBatch       = (!mChildBatchPending && !mNeighborBatchPending);
    bool         needsAnotherUpdate = false;
    bool         neighborNeedsMore  = false;

    // State modified by the batch helpers, restored if the message is not sent
    uint16_t savedChildResumeIndex     = mChildResumeIndex;
    uint8_t  savedNeighborResumeIndex  = mNeighborResumeIndex;
    bool     savedChildBatchPending    = mChildBatchPending;
    bool     savedNeighborBatchPending = mNeighborBatchPending;
    bool     savedSendChildBaseline    = mSendChildBaseline;
    bool     savedSendNeighborBaseline = mSendNeighborBaseline;
    uint64_t savedRouterStateMask      = mRouterStateMask;

    BitSet<Mle::kMaxChildId + 1> savedRemovedChildIds = mRemovedChildIds;

    // Don't send if we have a pending update awaiting ACK
    VerifyOrExit(!mUpdatePending, error = kErrorBusy);

    message = Get<Tmf::Agent>().AllocateAndInitConfirmablePostMessage(kUriMeshMonServerUpdate);
    VerifyOrExit(message != nullptr, error = kErrorNoBufs);

    header.Init();
    header.SetRouterId(Mle::RouterIdFromRloc16(Get<Mle::Mle>().GetRloc16()));
    header.SetShortSeqNumber(mSequenceNumber + 1);

    SuccessOrExit(error = header.AppendTo(*message));
    headerEnd = message->GetLength();

    // Host TLVs only in first batch
    if (isFirstBatch)
    {
        hostSet = mSelfDirty.Intersect(mSelfEnabled);
        if (!hostSet.IsEmpty())
        {
            SuccessOrExit(error = AppendHostContext(*message, hostSet));
        }
    }

    // Child updates
    if (!mChildEnabled.IsEmpty())
    {
        VerifyOrExit(AppendChildContextBatch(*message, headerEnd, needsAnotherUpdate), error = kErrorFailed);
    }

    // Neighbor updates only after children are done
    if (!mNeighborEnabled.IsEmpty() && !needsAnotherUpdate)
    {
        VerifyOrExit(AppendNeighborContextBatch(*message, headerEnd, neighborNeedsMore), error = kErrorFailed);
    }

    if (message->GetLength() == headerEnd)
    {
        FreeMessage(message);
        ExitNow();
    }

    SuccessOrExit(error = Get<Tmf::Agent>().SendMessageToRloc(*message, mClientRloc, HandleServerUpdateAck, this));

    mUpdatePending = true;

    // The sent state is committed immediately. If the message is lost, HandleServerUpdateAck()
    // advances the sequence number so the client detects the gap and resynchronizes.
    CommitChildCacheUpdates();

    if (isFirstBatch)
    {
        mSelfDirty.Clear();
    }

exit:
    if (error != kErrorNone && error != kErrorBusy)
    {
        LogCrit("Failed to send router update %s", ErrorToString(error));
        UnlockChildCaches();
        FreeMessage(message);

        mChildResumeIndex     = savedChildResumeIndex;
        mNeighborResumeIndex  = savedNeighborResumeIndex;
        mChildBatchPending    = savedChildBatchPending;
        mNeighborBatchPending = savedNeighborBatchPending;
        mSendChildBaseline    = savedSendChildBaseline;
        mSendNeighborBaseline = savedSendNeighborBaseline;
        mRouterStateMask |= savedRouterStateMask;
        mRemovedChildIds.UnionWith(savedRemovedChildIds);

        ScheduleChildTimer();
    }
    return error;
}

Error Server::ConfigureAsRouter(const TlvSet &aSelf, const TlvSet &aChild, const TlvSet &aNeighbor, bool aQuery)
{
    Error  error = kErrorNone;
    TlvSet oldFtd;
    TlvSet oldMtd;

    if (!mActive)
    {
        VerifyOrExit(!aSelf.IsEmpty() || !aChild.IsEmpty() || !aNeighbor.IsEmpty(), error = kErrorInvalidArgs);

        mSequenceNumber = Random::NonCrypto::Generate<uint32_t>();

        mSelfEnabled.Clear();
        mSelfPendingUpdate.Clear();
        mSelfDirty.Clear();

        mChildEnabled.Clear();
        mChildBatchPending = false;
        mChildResumeIndex  = 0;
        mUpdatePending     = false;

        mNeighborEnabled.Clear();

        mClientRegistered = false;

        mActive = true;

        mRouterStateMask = 0;
        mRemovedChildIds.Clear();

        mRegistrationTimer.Start(kRegistrationInterval);
    }

    mSelfEnabled = aSelf;
    mSelfEnabled.FilterHostSupportedTlv();

    mSelfDirty.SetAll(GetExtDelayTlvs(mSelfEnabled));

    oldFtd = mChildEnabled.GetProvidedByFtdChild();
    oldMtd = mChildEnabled.GetProvidedByMtdChild();

    mChildEnabled = aChild;
    mChildEnabled.FilterChildSupportedTlv();

    SyncAllChildDiagStates(oldMtd != mChildEnabled.GetProvidedByMtdChild(),
                           oldFtd != mChildEnabled.GetProvidedByFtdChild(), aQuery);

    mNeighborEnabled = aNeighbor;
    mNeighborEnabled.FilterNeighborSupportedTlv();

    // Mark client registered for this interval
    mClientRegistered = true;

    if (!mSelfDirty.IsEmpty())
    {
        ScheduleUpdateTimer(Random::NonCrypto::AddJitter(kUpdateExtDelay, kUpdateJitter));
    }

exit:
    return error;
}

void Server::SyncAllChildDiagStates(bool aMtdChanged, bool aFtdChanged, bool aQuery)
{
    bool changed;

    for (Child &child : Get<ChildTable>().Iterate(Child::kInStateValid))
    {
        if (child.IsFullThreadDevice())
        {
            changed = aFtdChanged;
        }
        else
        {
            changed = aMtdChanged;
        }

        SyncChildDiagState(child, changed | aQuery);
    }
}

void Server::SyncChildDiagState(Child &aChild, bool aQuery)
{
    TlvSet set;

    if (aChild.IsFullThreadDevice())
    {
        set = mChildEnabled.GetProvidedByFtdChild();
    }
    else
    {
        set = mChildEnabled.GetProvidedByMtdChild();
    }

    if (set.IsEmpty())
    {
        aChild.ClearCache();

        switch (aChild.GetDiagServerState())
        {
        case Child::kDiagServerActive:
        case Child::kDiagServerActivePending:
        case Child::kDiagServerUnknown:
            IgnoreError(SendEndDeviceRequestStop(aChild));
            break;

        case Child::kDiagServerStopped:
        case Child::kDiagServerStopPending:
        case Child::kDiagServerLegacy:
            break;
        }
    }
    else
    {
        switch (aChild.GetDiagServerState())
        {
        case Child::kDiagServerActive:
        case Child::kDiagServerActivePending:
            if (!aQuery)
            {
                break;
            }
            // If SendEndDeviceRequestStart fails it will still stop the pending transaction
            // and set state to unknown so the next update will retry even
            // without aQuery being set.
            OT_FALL_THROUGH;

        case Child::kDiagServerUnknown:
            // Make sure we always query after failed updates
            aQuery = true;
            OT_FALL_THROUGH;

        case Child::kDiagServerStopped:
        case Child::kDiagServerStopPending:
            IgnoreError(SendEndDeviceRequestStart(aChild, set, aQuery));
            break;

        case Child::kDiagServerLegacy:
            break;
        }
    }
}

Error Server::SendEndDeviceRequestStop(Child &aChild)
{
    Error          error   = kErrorNone;
    Coap::Message *message = nullptr;

    ChildRequestHeader header;

    if (aChild.IsDiagServerPending())
    {
        // The ack handler ignores `kErrorAbort`, so mark the state unknown here.
        // This ensures a retry if sending the new request below fails.
        IgnoreError(Get<Tmf::Agent>().AbortTransaction(HandleEndDeviceRequestAck, &aChild));
        aChild.SetDiagServerState(Child::kDiagServerUnknown);
        ScheduleChildTimer();
    }

    message = Get<Tmf::Agent>().AllocateAndInitConfirmablePostMessage(kUriMeshMonEndDeviceRequest);
    VerifyOrExit(message != nullptr, error = kErrorNoBufs);

    header.Clear();
    header.SetCommand(ChildRequestHeader::kStop);

    SuccessOrExit(error = message->Append(header));

    SuccessOrExit(
        error = Get<Tmf::Agent>().SendMessageToRloc(*message, aChild.GetRloc16(), HandleEndDeviceRequestAck, &aChild));
    aChild.SetDiagServerState(Child::kDiagServerStopPending);

    LogInfo("Sent DiagServer stop to child %04x", aChild.GetRloc16());

exit:
    FreeMessageOnError(message, error);
    return error;
}

Error Server::SendEndDeviceRequestStart(Child &aChild, const TlvSet &aTypes, bool aQuery)
{
    Error          error   = kErrorNone;
    Coap::Message *message = nullptr;

    ChildRequestHeader header;
    uint16_t           offset;
    uint8_t            setCount = 0;

    if (aChild.IsDiagServerPending())
    {
        // The ack handler ignores `kErrorAbort`, so mark the state unknown here.
        // This ensures a retry if sending the new request below fails.
        IgnoreError(Get<Tmf::Agent>().AbortTransaction(HandleEndDeviceRequestAck, &aChild));
        aChild.SetDiagServerState(Child::kDiagServerUnknown);
        ScheduleChildTimer();
    }

    message = Get<Tmf::Agent>().AllocateAndInitConfirmablePostMessage(kUriMeshMonEndDeviceRequest);
    VerifyOrExit(message != nullptr, error = kErrorNoBufs);

    offset = message->GetLength();

    header.Clear();
    header.SetCommand(ChildRequestHeader::kStart);
    header.SetQuery(aQuery);

    SuccessOrExit(error = message->Append(header));
    SuccessOrExit(error = aTypes.AppendTo(*message, setCount));

    header.SetRequestSetCount(setCount);
    message->Write(offset, header);

    SuccessOrExit(
        error = Get<Tmf::Agent>().SendMessageToRloc(*message, aChild.GetRloc16(), HandleEndDeviceRequestAck, &aChild));
    aChild.SetDiagServerState(Child::kDiagServerActivePending);

    LogInfo("Sent DiagServer start to child %04x", aChild.GetRloc16());

exit:
    FreeMessageOnError(message, error);
    return error;
}

Error Server::SendEndDeviceRecoveryQuery(Child &aChild, const TlvSet &aTypes)
{
    Error          error   = kErrorNone;
    Coap::Message *message = nullptr;

    ChildRequestHeader header;
    uint16_t           offset;
    uint8_t            setCount = 0;

    message = Get<Tmf::Agent>().AllocateAndInitConfirmablePostMessage(kUriMeshMonEndDeviceRequest);
    VerifyOrExit(message != nullptr, error = kErrorNoBufs);

    offset = message->GetLength();

    header.Clear();
    header.SetCommand(ChildRequestHeader::kNone);
    header.SetQuery(true);

    SuccessOrExit(error = message->Append(header));
    SuccessOrExit(error = aTypes.AppendTo(*message, setCount));

    header.SetRequestSetCount(setCount);
    message->Write(offset, header);

    SuccessOrExit(
        error = Get<Tmf::Agent>().SendMessageToRloc(*message, aChild.GetRloc16(), HandleEndDeviceRecoveryAck, &aChild));
    aChild.SetLostDiagQueryPending(true);

    LogInfo("Sent DiagServer lost query to child %04x", aChild.GetRloc16());

exit:
    FreeMessageOnError(message, error);
    return error;
}

Error Server::HandleEndDeviceResponseCode(Child &aChild, const Coap::Msg &aMsg)
{
    Error error = kErrorNone;

    switch (aMsg.GetCode())
    {
    case Coap::kCodeChanged:
        break;

    case Coap::kCodeNotFound:
        // A child that does not support the Mesh Monitor protocol responds with
        // 4.04 Not Found. Stop all requests to it and report it as legacy.
        LogInfo("Child %04x does not support Mesh Monitor", aChild.GetRloc16());

        AbortChildTransactions(aChild);
        aChild.MarkDiagLegacy();
        ScheduleUpdateTimer(kUpdateBaseDelay);
        error = kErrorNotFound;
        break;

    default:
        LogWarn("Child %04x responded with CoAP code %u", aChild.GetRloc16(), aMsg.GetCode());
        error = kErrorFailed;
        break;
    }

    return error;
}

void Server::HandleEndDeviceRequestAck(Child &aChild, Coap::Msg *aMsg, Error aResult)
{
    ChildInfo::DiagState state = aChild.GetDiagServerState();

    // Ignore a stale response for a child that is no longer valid.
    VerifyOrExit(aChild.IsStateValid());

    if (aResult == kErrorNone)
    {
        OT_ASSERT(aMsg != nullptr);

        aResult = HandleEndDeviceResponseCode(aChild, *aMsg);
        VerifyOrExit(aResult != kErrorNotFound);
    }

    if (aResult == kErrorNone)
    {
        if (state == Child::kDiagServerActivePending)
        {
            state = Child::kDiagServerActive;
            LogInfo("Child %04x state changed to active", aChild.GetRloc16());
        }
        else if (state == Child::kDiagServerStopPending)
        {
            state = Child::kDiagServerStopped;
            LogInfo("Child %04x state changed to stopped", aChild.GetRloc16());
        }
        else
        {
            LogWarn("Received response for child but state is not pending");
            state = Child::kDiagServerUnknown;
        }

        aChild.SetDiagServerState(state);

        if (aChild.UpdateCache(aMsg->mMessage, mChildEnabled) != kErrorNone)
        {
            mCacheErrors++;
            // TODO: Cache allocation failure handling
            //
            // When UpdateCache() fails, typically kErrorNoBufs, we face a recovery dilemma:
            // 1. The CoAP ACK was already sent -> child thinks we received the data
            // 2. We are out of memory -> cannot allocate buffers to store the response
            // 3. The child won't retry -> it believes transmission succeeded
            //
            // Current mitigation: mCacheErrors counter tracks failures, mLostSet marks
            // missing TLVs for later re-query via SendEndDeviceRecoveryQuery().
        }

        if (aChild.ShouldSendDiagUpdate())
        {
            ScheduleUpdateTimer(kUpdateBaseDelay);
        }

        UpdateIfCacheBufferLimit();
    }
    else
    {
        aChild.SetDiagServerState(Child::kDiagServerUnknown);
    }

exit:
    // Verify child state
    ScheduleChildTimer();
}

void Server::HandleEndDeviceRequestAck(void *aContext, Coap::Msg *aMsg, Error aResult)
{
    OT_ASSERT(aContext != nullptr);

    Child *child = static_cast<Child *>(aContext);

    // An aborted transaction was cancelled on purpose by the caller, which
    // takes care of updating the child state.
    VerifyOrExit(aResult != kErrorAbort);

    child->GetInstance().Get<Server>().HandleEndDeviceRequestAck(*child, aMsg, aResult);

exit:
    return;
}

void Server::HandleEndDeviceRecoveryAck(Child &aChild, Coap::Msg *aMsg, Error aResult)
{
    aChild.SetLostDiagQueryPending(false);

    // Ignore a stale response for a child that is no longer valid.
    VerifyOrExit(aChild.IsStateValid());

    if (aResult == kErrorNone)
    {
        OT_ASSERT(aMsg != nullptr);

        aResult = HandleEndDeviceResponseCode(aChild, *aMsg);
        VerifyOrExit(aResult != kErrorNotFound);
    }

    if (aResult == kErrorNone)
    {
        if (aChild.UpdateCache(aMsg->mMessage, aChild.GetLostDiag()) != kErrorNone)
        {
            mCacheErrors++;

            ScheduleChildTimer();
        }

        if (aChild.ShouldSendDiagUpdate())
        {
            ScheduleUpdateTimer(kUpdateBaseDelay);
        }

        UpdateIfCacheBufferLimit();
    }
    else
    {
        // Retry later
        ScheduleChildTimer();
    }

exit:
    return;
}

void Server::HandleEndDeviceRecoveryAck(void *aContext, Coap::Msg *aMsg, Error aResult)
{
    OT_ASSERT(aContext != nullptr);

    Child *child = static_cast<Child *>(aContext);

    // An aborted transaction was cancelled on purpose by the caller, which
    // takes care of updating the child state.
    VerifyOrExit(aResult != kErrorAbort);

    child->GetInstance().Get<Server>().HandleEndDeviceRecoveryAck(*child, aMsg, aResult);

exit:
    return;
}

void Server::HandleServerUpdateAck(Coap::Msg *aMsg, Error aResult)
{
    mUpdatePending = false;

    VerifyOrExit(mActive);

    mSequenceNumber++;

    if (aResult == kErrorNone && aMsg->GetCode() != Coap::kCodeChanged)
    {
        aResult = kErrorFailed;
    }

    if (aResult == kErrorNone)
    {
        // If more batches pending, schedule next send
        if (HasPendingBatches())
        {
            ScheduleUpdateTimer(0);
        }
    }
    else
    {
        // The update was not acknowledged. Its state was already committed when it was sent, so it
        // cannot be retransmitted. The sequence number is still advanced:
        //
        // - Client received the update but the ACK was lost: both sides stay in sync.
        // - Client never received the update: the next update reveals a sequence gap, and the client
        //   resynchronizes with a query (Registration and Query flags set).
        //
        // Remaining batches of a split update are discarded, since the client resynchronizes anyway.

        bool roundAborted = HasPendingBatches();

        LogWarn("Server update not acknowledged: %s", ErrorToString(aResult));

        mChildResumeIndex     = 0;
        mChildBatchPending    = false;
        mSendChildBaseline    = false;
        mNeighborResumeIndex  = 0;
        mNeighborBatchPending = false;

        if (mSendNeighborBaseline)
        {
            mRouterStateMask      = 0;
            mSendNeighborBaseline = false;
        }

        if (roundAborted)
        {
            RearmExtDelayTlvs();
            ScheduleUpdateTimer(kUpdateBaseDelay);
        }
    }

exit:
    return;
}

static void SetCslTlvValue(CslTlvValue &aTlvValue, const Child &aChild)
{
#if OPENTHREAD_CONFIG_MAC_CSL_TRANSMITTER_ENABLE
    aTlvValue.SetChannel(aChild.GetCslChannel());
    aTlvValue.SetTimeout(aChild.GetCslTimeout());
    aTlvValue.SetPeriod(aChild.IsCslSynchronized() ? aChild.GetCslPeriod() : 0);
#else
    OT_UNUSED_VARIABLE(aChild);

    aTlvValue.SetChannel(CslTlvValue::kUnspecifiedChannel);
    aTlvValue.SetTimeout(0);
    aTlvValue.SetPeriod(0);
#endif
}
#endif // OPENTHREAD_FTD

static void SetLinkMarginTlvValue(LinkMarginTlvValue &aTlvValue, const LinkQualityInfo &aLinkInfo)
{
    int8_t averageRssi = aLinkInfo.GetAverageRss();

    aTlvValue.SetLinkMargin((averageRssi == LinkMarginTlvValue::kUnknownRssi)
                                ? LinkMarginTlvValue::kUnknownLinkMargin
                                : Min(aLinkInfo.GetLinkMargin(), LinkMarginTlvValue::kMaxLinkMargin));
    aTlvValue.SetAverageRssi(averageRssi);
    aTlvValue.SetLastRssi(aLinkInfo.GetLastRss());
}

Error Server::AppendHostTlvs(Message &aMessage, TlvSet aTlvs)
{
    Error error = kErrorNone;

    for (Tlv::Type type : aTlvs)
    {
        switch (type)
        {
#if OPENTHREAD_FTD
        case Tlv::kExtAddress:
            SuccessOrExit(error = Tlv::Append<ExtAddressTlv>(aMessage, Get<Mac::Mac>().GetExtAddress()));
            break;

        case Tlv::kMode:
            SuccessOrExit(error = Tlv::Append<ModeTlv>(aMessage, Get<Mle::Mle>().GetDeviceMode().Get()));
            break;

        case Tlv::kRoute64:
            SuccessOrExit(error = Get<RouterTable>().AppendRouteTlv(aMessage, Tlv::kRoute64));
            break;
#endif

        case Tlv::kMlEid:
            SuccessOrExit(error = Tlv::Append<MlEidTlv>(aMessage, Get<Mle::Mle>().GetMeshLocalEid().GetIid()));
            break;

        case Tlv::kIp6AddressList:
            SuccessOrExit(error = AppendHostIp6AddressList(aMessage));
            break;

        case Tlv::kAlocList:
            SuccessOrExit(error = AppendHostAlocList(aMessage));
            break;

#if OPENTHREAD_FTD
        case Tlv::kThreadVersion:
            SuccessOrExit(error = Tlv::Append<ThreadVersionTlv>(aMessage, kThreadVersion));
            break;
#endif

        case Tlv::kThreadStackVersion:
            SuccessOrExit(error = Tlv::Append<ThreadStackVersionTlv>(aMessage, otGetVersionString()));
            break;

        case Tlv::kVendorName:
            SuccessOrExit(error = Tlv::Append<VendorNameTlv>(aMessage, Get<VendorInfo>().GetName()));
            break;

        case Tlv::kVendorModel:
            SuccessOrExit(error = Tlv::Append<VendorModelTlv>(aMessage, Get<VendorInfo>().GetModel()));
            break;

        case Tlv::kVendorSwVersion:
            SuccessOrExit(error = Tlv::Append<VendorSwVersionTlv>(aMessage, Get<VendorInfo>().GetSwVersion()));
            break;

        case Tlv::kVendorAppUrl:
            SuccessOrExit(error = Tlv::Append<VendorAppUrlTlv>(aMessage, Get<VendorInfo>().GetAppUrl()));
            break;

        case Tlv::kIp6LinkLocalAddressList:
            SuccessOrExit(error = AppendHostLinkLocalAddressList(aMessage));
            break;

        case Tlv::kEui64:
        {
            Mac::ExtAddress eui64;

            Get<Radio::Radio>().GetIeeeEui64(eui64);
            SuccessOrExit(error = Tlv::Append<Eui64Tlv>(aMessage, eui64));
            break;
        }

        case Tlv::kMacCounters:
        {
            NetDiag::MacCountersTlvValue tlvValue;
            const Mac::Counters         &counters = Get<Mac::Mac>().GetCounters();

            tlvValue.InitFrom(counters);
            SuccessOrExit(error = Tlv::Append<MacCountersTlv>(aMessage, tlvValue));
            break;
        }

        case Tlv::kMacLinkErrorRatesRx:
        {
            MacLinkErrorRatesTlvValue tlvValue;
            Parent                   &parent = Get<Mle::Mle>().GetParent();

            if (!Get<Mle::Mle>().IsChild())
            {
                break;
            }

            tlvValue.SetMessageErrorRate(parent.GetLinkInfo().GetMessageErrorRate());
            tlvValue.SetFrameErrorRate(parent.GetLinkInfo().GetFrameErrorRate());
            SuccessOrExit(error = Tlv::Append<MacLinkErrorRatesRxTlv>(aMessage, tlvValue));
            break;
        }

        case Tlv::kMleCounters:
        {
            NetDiag::MleCountersTlvValue tlvValue;

            tlvValue.InitFrom(Get<Mle::Mle>().GetCounters());
            SuccessOrExit(error = Tlv::Append<MleCountersTlv>(aMessage, tlvValue));
            break;
        }

        case Tlv::kLinkMarginOut:
        {
            LinkMarginTlvValue tlvValue;
            Parent            &parent = Get<Mle::Mle>().GetParent();

            if (!Get<Mle::Mle>().IsChild())
            {
                break;
            }

            SetLinkMarginTlvValue(tlvValue, parent.GetLinkInfo());
            SuccessOrExit(error = Tlv::Append<LinkMarginOutTlv>(aMessage, tlvValue));
            break;
        }

        default:
            break;
        }
    }

exit:
    return error;
}

#if OPENTHREAD_FTD
Error Server::AppendHostContext(Message &aMessage, TlvSet aTlvs)
{
    Error error = kErrorNone;

    Context  context;
    uint16_t offset = aMessage.GetLength();

    context.Init();
    context.SetType(kTypeHost);
    SuccessOrExit(error = aMessage.Append(context));

    SuccessOrExit(error = AppendHostTlvs(aMessage, aTlvs));

    context.SetLength(aMessage.GetLength() - offset);
    aMessage.Write(offset, context);

exit:
    return error;
}

Error Server::AppendChildContext(Message &aMessage, Child &aChild)
{
    Error error = kErrorNone;

    ChildContext context;
    uint16_t     offset  = aMessage.GetLength();
    bool         allTlvs = false;

    VerifyOrExit(aChild.ShouldSendDiagUpdate());

    context.Init();
    context.SetType(kTypeChild);
    context.SetId(Mle::ChildIdFromRloc16(aChild.GetRloc16()));
    context.SetLegacy(aChild.IsDiagLegacy());
    SuccessOrExit(error = aMessage.Append(context));

    // Removed children are reported by `AppendRemovedChildContext()`, so only
    // valid children are handled here.
    context.SetUpdateMode(kModeUpdated);

    if (aChild.IsAttachStateDirty())
    {
        context.SetUpdateMode(kModeAdded);
        allTlvs = true;
    }

    {
        TlvSet tlvs = aChild.GetDirtyHostProvided(mChildEnabled);
        if (allTlvs)
        {
            if (aChild.mIsFtd)
            {
                tlvs = mChildEnabled.GetNotProvidedByFtdChild();
            }
            else
            {
                tlvs = mChildEnabled.GetNotProvidedByMtdChild();
            }
        }

        SuccessOrExit(error = AppendChildTlvs(aMessage, tlvs, aChild));
        SuccessOrExit(error = aChild.AppendCachedTlvs(aMessage));
    }

    context.SetLength(aMessage.GetLength() - offset);
    aMessage.Write(offset, context);

exit:
    return error;
}

Error Server::AppendRemovedChildContext(Message &aMessage, uint16_t aChildId)
{
    ChildContext context;

    context.Init();
    context.SetType(kTypeChild);
    context.SetId(aChildId);
    context.SetUpdateMode(kModeRemoved);
    context.SetLength(sizeof(ChildContext));

    return aMessage.Append(context);
}

Error Server::AppendChildTlvs(Message &aMessage, TlvSet aTlvs, const Child &aChild)
{
    Error error = kErrorNone;

    for (Tlv::Type type : aTlvs)
    {
        switch (type)
        {
        case Tlv::kExtAddress:
            SuccessOrExit(error = Tlv::Append<ExtAddressTlv>(aMessage, aChild.GetExtAddress()));
            break;

        case Tlv::kMode:
            SuccessOrExit(error = Tlv::Append<ModeTlv>(aMessage, aChild.GetDeviceMode().Get()));
            break;

        case Tlv::kTimeout:
            SuccessOrExit(error = Tlv::Append<TimeoutTlv>(aMessage, aChild.GetTimeout()));
            break;

        case Tlv::kLastHeard:
            SuccessOrExit(error = Tlv::Append<LastHeardTlv>(
                              aMessage, Time::MsecToSec(TimerMilli::GetNow() - aChild.GetLastHeard())));
            break;

        case Tlv::kConnectionTime:
            SuccessOrExit(error = Tlv::Append<ConnectionTimeTlv>(aMessage, aChild.GetConnectionTime()));
            break;

        case Tlv::kCsl:
        {
            CslTlvValue tlvValue;

            SetCslTlvValue(tlvValue, aChild);
            SuccessOrExit(error = Tlv::Append<CslTlv>(aMessage, tlvValue));
            break;
        }

        case Tlv::kLinkMarginIn:
        {
            LinkMarginTlvValue tlvValue;

            SetLinkMarginTlvValue(tlvValue, aChild.GetLinkInfo());
            SuccessOrExit(error = Tlv::Append<LinkMarginInTlv>(aMessage, tlvValue));
            break;
        }

        case Tlv::kMacLinkErrorRatesTx:
        {
            MacLinkErrorRatesTlvValue tlvValue;

            tlvValue.SetMessageErrorRate(aChild.GetLinkInfo().GetMessageErrorRate());
            tlvValue.SetFrameErrorRate(aChild.GetLinkInfo().GetFrameErrorRate());
            SuccessOrExit(error = Tlv::Append<MacLinkErrorRatesTxTlv>(aMessage, tlvValue));
            break;
        }

        case Tlv::kMlEid:
            SuccessOrExit(error = Tlv::Append<MlEidTlv>(aMessage, aChild.GetMeshLocalIid()));
            break;

        case Tlv::kIp6AddressList:
            SuccessOrExit(error = AppendChildIp6AddressList(aMessage, aChild));
            break;

        case Tlv::kAlocList:
            SuccessOrExit(error = AppendChildAlocList(aMessage, aChild));
            break;

        case Tlv::kThreadVersion:
            SuccessOrExit(error = Tlv::Append<ThreadVersionTlv>(aMessage, aChild.GetVersion()));
            break;

        default:
            break;
        }
    }

exit:
    return error;
}

Error Server::AppendNeighborContextBaseline(Message &aMessage, const Router &aRouter)
{
    Error error = kErrorNone;

    NeighborContext context;
    uint16_t        offset = aMessage.GetLength();

    context.Init();
    context.SetType(kTypeNeighbor);
    context.SetId(aRouter.GetRouterId());
    context.SetUpdateMode(kModeAdded);
    SuccessOrExit(error = aMessage.Append(context));
    SuccessOrExit(error = AppendNeighborTlvs(aMessage, mNeighborEnabled, aRouter));

    context.SetLength(aMessage.GetLength() - offset);
    aMessage.Write(offset, context);

exit:
    return error;
}

Error Server::AppendNeighborContextUpdate(Message &aMessage, uint8_t aId)
{
    Error   error  = kErrorNone;
    Router *router = Get<RouterTable>().FindRouterById(aId);
    bool    valid  = (router != nullptr) && router->IsStateValid();
    TlvSet  tlvs   = mNeighborEnabled;

    NeighborContext context;
    uint16_t        offset = aMessage.GetLength();

    VerifyOrExit(valid || (mRouterStateMask & (1ULL << aId)) != 0);

    context.Init();
    context.SetType(kTypeNeighbor);
    context.SetId(aId);
    if (valid)
    {
        if (mRouterStateMask & (1ULL << aId))
        {
            context.SetUpdateMode(kModeAdded);
        }
        else
        {
            context.SetUpdateMode(kModeUpdated);

            tlvs.ClearAll(kStaticNeighborTlvMask);
            VerifyOrExit(!tlvs.IsEmpty());
        }
    }
    else
    {
        context.SetUpdateMode(kModeRemoved);
    }
    SuccessOrExit(error = aMessage.Append(context));

    if (valid)
    {
        SuccessOrExit(error = AppendNeighborTlvs(aMessage, tlvs, *router));
    }

    context.SetLength(aMessage.GetLength() - offset);
    aMessage.Write(offset, context);

exit:
    return error;
}

Error Server::AppendNeighborTlvs(Message &aMessage, TlvSet aTlvs, const Router &aNeighbor)
{
    Error error = kErrorNone;

    for (Tlv::Type type : aTlvs)
    {
        switch (type)
        {
        case Tlv::kExtAddress:
            SuccessOrExit(error = Tlv::Append<ExtAddressTlv>(aMessage, aNeighbor.GetExtAddress()));
            break;

        case Tlv::kLastHeard:
            SuccessOrExit(error = Tlv::Append<LastHeardTlv>(
                              aMessage, Time::MsecToSec(TimerMilli::GetNow() - aNeighbor.GetLastHeard())));
            break;

        case Tlv::kConnectionTime:
            SuccessOrExit(error = Tlv::Append<ConnectionTimeTlv>(aMessage, aNeighbor.GetConnectionTime()));
            break;

        case Tlv::kLinkMarginIn:
        {
            LinkMarginTlvValue tlvValue;

            SetLinkMarginTlvValue(tlvValue, aNeighbor.GetLinkInfo());
            SuccessOrExit(error = Tlv::Append<LinkMarginInTlv>(aMessage, tlvValue));
            break;
        }

        case Tlv::kMacLinkErrorRatesTx:
        {
            MacLinkErrorRatesTlvValue tlvValue;

            tlvValue.SetMessageErrorRate(aNeighbor.GetLinkInfo().GetMessageErrorRate());
            tlvValue.SetFrameErrorRate(aNeighbor.GetLinkInfo().GetFrameErrorRate());
            SuccessOrExit(error = Tlv::Append<MacLinkErrorRatesTxTlv>(aMessage, tlvValue));
            break;
        }

        case Tlv::kThreadVersion:
            SuccessOrExit(error = Tlv::Append<ThreadVersionTlv>(aMessage, aNeighbor.GetVersion()));
            break;

        default:
            break;
        }
    }

exit:
    return error;
}

bool Server::AppendChildContextBatch(Message &aMessage, uint16_t aHeaderEnd, bool &aNeedsMore)
{
    bool success = true;

    aNeedsMore = false;

    for (uint16_t childId = Mle::kMinChildId; !mRemovedChildIds.IsEmpty() && childId <= Mle::kMaxChildId; childId++)
    {
        uint16_t beforeLen;
        Error    error;

        if (!mRemovedChildIds.Has(childId))
        {
            continue;
        }

        if (Get<ChildTable>().FindChild(Get<Mle::Mle>().GetRloc16() | childId, Child::kInStateValid) != nullptr)
        {
            // The child ID is already used by a new child, which is reported as added.
            mRemovedChildIds.Remove(childId);
            continue;
        }

        beforeLen = aMessage.GetLength();
        error     = AppendRemovedChildContext(aMessage, childId);

        if (error == kErrorNoBufs || aMessage.GetLength() > kMaxUpdateMessageLength)
        {
            IgnoreError(aMessage.SetLength(beforeLen));

            if (beforeLen == aHeaderEnd)
            {
                // A removed child context always fits into an otherwise empty SU,
                // so this can only be a buffer allocation failure.
                success = false;
            }
            else
            {
                aNeedsMore         = true;
                mChildBatchPending = true;
            }

            ExitNow();
        }

        if (error != kErrorNone)
        {
            success = false;
            ExitNow();
        }

        mRemovedChildIds.Remove(childId);
    }

    for (Child &child : Get<ChildTable>().Iterate(Child::kInStateValid))
    {
        uint16_t childIndex = Get<ChildTable>().GetChildIndex(child);
        uint16_t beforeLen;
        Error    error;

        if (childIndex < mChildResumeIndex)
        {
            continue;
        }

        if (mSendChildBaseline)
        {
            child.SetAttachStateDirty();
        }
        else if (!child.ShouldSendDiagUpdate())
        {
            continue;
        }

        beforeLen = aMessage.GetLength();

        child.LockCache();
        error = AppendChildContext(aMessage, child);

        if (error == kErrorNoBufs || aMessage.GetLength() > kMaxUpdateMessageLength)
        {
            IgnoreError(aMessage.SetLength(beforeLen));

            if (beforeLen == aHeaderEnd)
            {
                // The context does not fit even into an otherwise empty SU.
                // Skip it so the remaining children are still reported.

                if (error == kErrorNoBufs)
                {
                    child.AbortCacheUpdate();
                    success = false;
                    break;
                }

                child.CommitCacheUpdate();
                LogWarn("Child %04x context exceeds max SU length, skipped", child.GetRloc16());
                continue;
            }

            child.AbortCacheUpdate();
            aNeedsMore         = true;
            mChildBatchPending = true;
            mChildResumeIndex  = childIndex;
            break;
        }

        if (error != kErrorNone)
        {
            success = false;
            break;
        }
    }

    if (!aNeedsMore)
    {
        mSendChildBaseline = false;
        mChildBatchPending = false;
        mChildResumeIndex  = 0;
    }

exit:
    return success;
}

bool Server::AppendNeighborContextBatch(Message &aMessage, uint16_t aHeaderEnd, bool &aNeedsMore)
{
    bool    success    = true;
    uint8_t startIndex = mNeighborResumeIndex;
    aNeedsMore         = false;

    for (uint8_t id = startIndex; id <= Mle::kMaxRouterId; id++)
    {
        Router *router = Get<RouterTable>().FindRouterById(id);
        bool    valid  = (router != nullptr) && router->IsStateValid();

        // In baseline mode, only process valid routers that are in the state mask
        // In update mode, process if there's a state change (added/removed)
        if (mSendNeighborBaseline)
        {
            if (!valid || (mRouterStateMask & (1ULL << id)) == 0)
            {
                continue;
            }
        }
        else
        {
            // Skip if no state change and router not valid (nothing to report)
            if (!valid && (mRouterStateMask & (1ULL << id)) == 0)
            {
                continue;
            }
        }

        uint16_t beforeLen = aMessage.GetLength();
        Error    error;

        if (mSendNeighborBaseline)
        {
            error = AppendNeighborContextBaseline(aMessage, *router);
        }
        else
        {
            error = AppendNeighborContextUpdate(aMessage, id);
        }

        if (error == kErrorNoBufs || aMessage.GetLength() > kMaxUpdateMessageLength)
        {
            IgnoreError(aMessage.SetLength(beforeLen));

            if (beforeLen == aHeaderEnd)
            {
                // The context does not fit even into an otherwise empty SU.
                // Skip it so the remaining neighbors are still reported.

                if (error == kErrorNoBufs)
                {
                    success = false;
                    break;
                }

                LogWarn("Neighbor %u context exceeds max SU length, skipped", id);
                continue;
            }

            aNeedsMore            = true;
            mNeighborBatchPending = true;
            mNeighborResumeIndex  = id;
            break;
        }

        if (error != kErrorNone)
        {
            // kErrorNotFound is expected when neighbor has no changes
            if (error != kErrorNotFound)
            {
                success = false;
                break;
            }
        }

        mRouterStateMask &= ~(1ULL << id);
    }

    if (!aNeedsMore)
    {
        mSendNeighborBaseline = false;
        mNeighborBatchPending = false;
        mNeighborResumeIndex  = 0;
        mRouterStateMask      = 0;
    }

    return success;
}

void Server::CommitChildCacheUpdates(void)
{
    for (Child &child : Get<ChildTable>().Iterate(Child::kInStateAny))
    {
        // Only commit if the cache is still locked (meaning it wasn't aborted)
        if (child.IsDiagCacheLocked())
        {
            child.CommitCacheUpdate();
        }
    }
}

void Server::UnlockChildCaches(void)
{
    for (Child &child : Get<ChildTable>().Iterate(Child::kInStateAny))
    {
        if (child.IsDiagCacheLocked())
        {
            child.AbortCacheUpdate();
        }
    }
}
#endif // OPENTHREAD_FTD

bool Server::ShouldIncludeIp6Address(const Ip6::Address &aAddress)
{
    bool pass = false;

    VerifyOrExit(!Get<Mle::Mle>().IsMeshLocalAddress(aAddress));
    VerifyOrExit(!aAddress.IsLinkLocalUnicastOrMulticast());
    VerifyOrExit(aAddress != Ip6::Address::GetRealmLocalAllNodesMulticast());
    VerifyOrExit(aAddress != Ip6::Address::GetRealmLocalAllRoutersMulticast());
    VerifyOrExit(aAddress != Ip6::Address::GetRealmLocalAllMplForwarders());

    pass = true;

exit:
    return pass;
}

bool Server::ShouldIncludeAloc(const Ip6::Address &aAddress, uint8_t &aAloc)
{
    bool pass = false;

    VerifyOrExit(Get<Mle::Mle>().IsAnycastLocator(aAddress));
    aAloc = static_cast<uint8_t>(aAddress.GetIid().GetLocator());

    pass = true;

exit:
    return pass;
}

bool Server::ShouldIncludeLinkLocalAddress(const Ip6::Address &aAddress)
{
    bool pass = false;

    VerifyOrExit(aAddress.IsLinkLocalUnicastOrMulticast());
    VerifyOrExit(aAddress != Ip6::Address::GetLinkLocalAllNodesMulticast());
    VerifyOrExit(aAddress != Ip6::Address::GetLinkLocalAllRoutersMulticast());

    pass = true;

exit:
    return pass;
}

Error Server::AppendHostIp6AddressList(Message &aMessage)
{
    Error         error;
    Tlv::Bookmark tlvBookmark;

    SuccessOrExit(error = Tlv::StartTlv(aMessage, Tlv::kIp6AddressList, tlvBookmark));

    for (const Ip6::Netif::UnicastAddress &address : Get<ThreadNetif>().GetUnicastAddresses())
    {
        if (ShouldIncludeIp6Address(address.GetAddress()))
        {
            SuccessOrExit(error = aMessage.Append(address.GetAddress()));
            SuccessOrExit(error = Tlv::AdjustTlv(aMessage, tlvBookmark));
        }
    }

    for (const Ip6::Netif::MulticastAddress &address : Get<ThreadNetif>().GetMulticastAddresses())
    {
        if (ShouldIncludeIp6Address(address.GetAddress()))
        {
            SuccessOrExit(error = aMessage.Append(address.GetAddress()));
            SuccessOrExit(error = Tlv::AdjustTlv(aMessage, tlvBookmark));
        }
    }

    error = Tlv::EndTlv(aMessage, tlvBookmark);

exit:
    return error;
}

Error Server::AppendHostAlocList(Message &aMessage)
{
    Error         error;
    Tlv::Bookmark tlvBookmark;
    uint8_t       aloc;

    SuccessOrExit(error = Tlv::StartTlv(aMessage, Tlv::kAlocList, tlvBookmark));

    for (const Ip6::Netif::UnicastAddress &address : Get<ThreadNetif>().GetUnicastAddresses())
    {
        if (ShouldIncludeAloc(address.GetAddress(), aloc))
        {
            SuccessOrExit(error = aMessage.Append(aloc));
        }
    }

    error = Tlv::EndTlv(aMessage, tlvBookmark);

exit:
    return error;
}

Error Server::AppendHostLinkLocalAddressList(Message &aMessage)
{
    Error         error;
    Tlv::Bookmark tlvBookmark;

    SuccessOrExit(error = Tlv::StartTlv(aMessage, Tlv::kIp6LinkLocalAddressList, tlvBookmark));

    for (const Ip6::Netif::UnicastAddress &address : Get<ThreadNetif>().GetUnicastAddresses())
    {
        if (ShouldIncludeLinkLocalAddress(address.GetAddress()))
        {
            SuccessOrExit(error = aMessage.Append(address.GetAddress()));
            SuccessOrExit(error = Tlv::AdjustTlv(aMessage, tlvBookmark));
        }
    }

    for (const Ip6::Netif::MulticastAddress &address : Get<ThreadNetif>().GetMulticastAddresses())
    {
        if (ShouldIncludeLinkLocalAddress(address.GetAddress()))
        {
            SuccessOrExit(error = aMessage.Append(address.GetAddress()));
            SuccessOrExit(error = Tlv::AdjustTlv(aMessage, tlvBookmark));
        }
    }

    error = Tlv::EndTlv(aMessage, tlvBookmark);

exit:
    return error;
}

#if OPENTHREAD_FTD
Error Server::AppendChildIp6AddressList(Message &aMessage, const Child &aChild)
{
    Error         error;
    Tlv::Bookmark tlvBookmark;

    SuccessOrExit(error = Tlv::StartTlv(aMessage, Tlv::kIp6AddressList, tlvBookmark));

    for (const Ip6::Address &address : aChild.GetIp6Addresses())
    {
        if (ShouldIncludeIp6Address(address))
        {
            SuccessOrExit(error = aMessage.Append(address));
            SuccessOrExit(error = Tlv::AdjustTlv(aMessage, tlvBookmark));
        }
    }

    error = Tlv::EndTlv(aMessage, tlvBookmark);

exit:
    return error;
}

Error Server::AppendChildAlocList(Message &aMessage, const Child &aChild)
{
    Error         error;
    Tlv::Bookmark tlvBookmark;
    uint8_t       aloc;

    SuccessOrExit(error = Tlv::StartTlv(aMessage, Tlv::kAlocList, tlvBookmark));

    for (const Ip6::Address &address : aChild.GetIp6Addresses())
    {
        if (ShouldIncludeAloc(address, aloc))
        {
            SuccessOrExit(error = aMessage.Append(aloc));
        }
    }

    error = Tlv::EndTlv(aMessage, tlvBookmark);

exit:
    return error;
}
#endif // OPENTHREAD_FTD

void Server::HandleUpdateTimer(void)
{
    Error error         = kErrorNone;
    bool  roundComplete = true;

    VerifyOrExit(mActive);

#if OPENTHREAD_FTD
    if (Get<Mle::Mle>().IsRouterOrLeader())
    {
        if (mSendFullUpdate)
        {
            Ip6::Address clientAddr;

            clientAddr.InitAsLocator(Get<Mle::Mle>().GetMeshLocalPrefix(), mClientRloc);
            error = SendFullServerUpdate(clientAddr);

            if (error == kErrorNone)
            {
                mSendFullUpdate = false;
            }
        }
        else
        {
            error = SendServerUpdate();
        }

        roundComplete = !HasPendingBatches();
    }
    else
#endif // OPENTHREAD_FTD
    {
        error = SendEndDeviceUpdate();
    }

    if (error != kErrorNone)
    {
        ScheduleUpdateTimer(kUpdateBaseDelay);
        ExitNow();
    }

    // Re-arm extended-delay TLVs once per update round, after the last batch has been sent.
    VerifyOrExit(roundComplete);

    RearmExtDelayTlvs();

exit:
    return;
}

void Server::RearmExtDelayTlvs(void)
{
    mSelfDirty.SetAll(GetExtDelayTlvs(mSelfEnabled));

#if OPENTHREAD_FTD
    {
        TlvSet childExtDelay = GetExtDelayTlvs(mChildEnabled);

        if (!childExtDelay.IsEmpty())
        {
            for (Child &child : Get<ChildTable>().Iterate(Child::kInStateValid))
            {
                child.MarkHostProvidedTlvsChanged(childExtDelay);
            }
        }
    }
#endif

    if (!mSelfDirty.IsEmpty()
#if OPENTHREAD_FTD
        || HasExtDelayTlvs(mChildEnabled) || HasExtDelayTlvs(mNeighborEnabled)
#endif
    )
    {
        ScheduleUpdateTimer(Random::NonCrypto::AddJitter(kUpdateExtDelay, kUpdateJitter));
    }
}

#if OPENTHREAD_FTD
void Server::UpdateIfCacheBufferLimit(void)
{
    uint16_t total = 0;

    for (Child &child : Get<ChildTable>().Iterate(Child::kInStateValid))
    {
        total += child.GetUsedCacheBuffers();
    }

    if (total > kCacheBuffersLimit)
    {
        ScheduleUpdateTimer(0);
    }
}

void Server::HandleChildTimer(void)
{
    VerifyOrExit(Get<Mle::Mle>().IsRouterOrLeader());

    for (Child &child : Get<ChildTable>().Iterate(Child::kInStateValid))
    {
        SyncChildDiagState(child, false);

        // Potential future enhancement is to only try this when message
        // buffers are available
        if (child.ShouldSendLostDiagQuery())
        {
            IgnoreError(SendEndDeviceRecoveryQuery(child, child.GetLostDiag()));
        }
    }

exit:
    return;
}

void Server::HandleRegistrationTimer(void)
{
    VerifyOrExit(mActive && Get<Mle::Mle>().IsRouterOrLeader());

    // If client didn't register this interval, stop server
    if (!mClientRegistered)
    {
        StopServer();
        ExitNow();
    }

    // Reset registration flag for next interval
    mClientRegistered = false;

    if (mSelfEnabled.IsEmpty() && mChildEnabled.IsEmpty() && mNeighborEnabled.IsEmpty())
    {
        StopServer();
    }
    else
    {
        mRegistrationTimer.Start(kRegistrationInterval);
        SyncAllChildDiagStates(false, false, false);
    }

exit:
    return;
}
#endif // OPENTHREAD_FTD
#endif // OPENTHREAD_CONFIG_MESH_MONITOR_SERVER_ENABLE

} // namespace MeshMonitor
} // namespace ot

#endif // OPENTHREAD_CONFIG_MESH_MONITOR_SERVER_ENABLE || OPENTHREAD_CONFIG_MESH_MONITOR_CLIENT_ENABLE
