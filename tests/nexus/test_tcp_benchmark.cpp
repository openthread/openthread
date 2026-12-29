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

#include <cmath>
#include <memory>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <utility>
#include <vector>

#include "common/num_utils.hpp"
#include "net/tcp6.hpp"
#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"
#include "utils/parse_cmdline.hpp"

#define OT_NEXUS_FIXED_MESSAGE_POOL \
    (!OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT)

namespace ot {
namespace Nexus {

#if OPENTHREAD_CONFIG_TCP_ENABLE && OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE

static constexpr uint16_t kTcpPort             = 12345;
static constexpr uint32_t kFormNetworkTime     = 13 * 1000;
static constexpr uint32_t kAttachAsChildTime   = 10 * 1000;
static constexpr uint32_t kAttachToRouterMax   = 30 * 1000;
static constexpr uint32_t kCoapCacheExpireTime = 260 * 1000;
static constexpr uint32_t kSettleTime          = 5 * 1000;
static constexpr uint32_t kWaitStepMs          = 50;
static constexpr uint32_t kTransferTimeoutMs   = 180 * 1000;
static constexpr uint32_t kCloseTimeoutMs      = 30 * 1000;
static constexpr float    kHopSpacing          = 40.0f;
static constexpr float    kHopRadioRange       = 55.0f;

static constexpr size_t   kBulk1HopBytes       = 32768;
static constexpr size_t   kBulk4HopBytes       = 16384;
static constexpr size_t   kShortFlowReqBytes   = 64;
static constexpr size_t   kShortFlowRspBytes   = 64;
static constexpr uint16_t kShortFlowIterations = 5;
static constexpr uint32_t kSedPollPeriodMs     = 200;
static constexpr size_t   kSedTransferBytes    = 4096;

#if OPENTHREAD_CONFIG_BORDER_ROUTING_ENABLE
static constexpr uint32_t kInfraIfIndex       = 1;
static constexpr uint32_t kBrActionTime       = 20 * 1000;
static constexpr float    kStarRadius         = 30.0f;
static constexpr float    kStarRadioRange     = 100.0f;
static constexpr float    kWanHostOffsetX     = 500.0f;
static constexpr size_t   kBrWanTailDropBytes = 16384;
static constexpr size_t   kBrWanEcnBytes      = 16384;
static constexpr size_t   kBrWanAsymDownBytes = 16384;
static constexpr size_t   kBrWanAsymUpBytes   = 8192;
static constexpr uint16_t kMaxStarClients =
    (OPENTHREAD_CONFIG_MLE_MAX_CHILDREN < 100) ? OPENTHREAD_CONFIG_MLE_MAX_CHILDREN : 100;
static constexpr uint16_t kDefaultStarClients = (kMaxStarClients < 16) ? kMaxStarClients : 16;
#if OT_NEXUS_FIXED_MESSAGE_POOL && (OPENTHREAD_CONFIG_NUM_MESSAGE_BUFFERS < 128)
static constexpr uint16_t kTightPoolStarClients = (kMaxStarClients < 8) ? kMaxStarClients : 8;
#endif
static constexpr size_t kBrStarBytesPerClient = 2048;
#endif // OPENTHREAD_CONFIG_BORDER_ROUTING_ENABLE

struct BenchmarkResult
{
    std::string mName;
    uint64_t    mBytes            = 0;
    uint64_t    mElapsedUs        = 0;
    uint64_t    mGoodputBps       = 0;
    uint64_t    mTxFrames         = 0;
    uint64_t    mTxNoAck          = 0;
    uint64_t    mTxCcaFail        = 0;
    uint64_t    mRxFcsErr         = 0;
    double      mChannelUtilRatio = 0.0;
    uint64_t    mIpTxSuccess      = 0;
    uint64_t    mIpRxSuccess      = 0;
    uint64_t    mIpTxFailure      = 0;
    uint64_t    mIpRxFailure      = 0;
    uint64_t    mMleRoleChanges   = 0;
    uint64_t    mMleParentChanges = 0;
    uint64_t    mEcnMarkedPackets = 0;
    uint64_t    mQueueDrops       = 0;
    uint16_t    mPeakBuffers      = 0;
};

struct BenchmarkDetails
{
    double   mTfoMeanLatencyMs      = 0.0;
    double   mThreeWhsMeanLatencyMs = 0.0;
    double   mSedToLeaderMs         = 0.0;
    double   mLeaderToSedMs         = 0.0;
    uint16_t mStarClients           = 0;
    uint16_t mBrStarBrPeakBuffers   = 0;
    uint16_t mBrStarWanPeakBuffers  = 0;
};

static std::vector<uint8_t> MakePayload(size_t aLength, uint8_t aSeed)
{
    std::vector<uint8_t> data(aLength);

    for (size_t i = 0; i < aLength; i++)
    {
        data[i] = static_cast<uint8_t>((i * 37u + aSeed) & 0xffu);
    }

    return data;
}

static uint64_t CalcGoodputBps(uint64_t aBytes, uint64_t aElapsedUs)
{
    uint64_t bps = 0;

    if (aElapsedUs > 0)
    {
        double bitsPerSec = (static_cast<double>(aBytes) * 8.0 * 1000000.0) / static_cast<double>(aElapsedUs);

        bps = static_cast<uint64_t>(std::llround(bitsPerSec));
    }

    return bps;
}

static void AccumulateWindowKpi(BenchmarkResult  &aResult,
                                const KpiSummary &aBefore,
                                const KpiSummary &aAfter,
                                uint64_t         &aTotalAirtimeUs,
                                uint64_t         &aTotalDurationUs)
{
    VerifyOrQuit(aAfter.mTotal.mTxFrames >= aBefore.mTotal.mTxFrames);
    VerifyOrQuit(aAfter.mTotal.mTxNoAck >= aBefore.mTotal.mTxNoAck);
    VerifyOrQuit(aAfter.mTotal.mTxCcaFail >= aBefore.mTotal.mTxCcaFail);
    VerifyOrQuit(aAfter.mTotal.mRxFcsErr >= aBefore.mTotal.mRxFcsErr);
    VerifyOrQuit(aAfter.mTotal.mTxAirtimeUs >= aBefore.mTotal.mTxAirtimeUs);
    VerifyOrQuit(aAfter.mSimDurationUs >= aBefore.mSimDurationUs);

    aResult.mTxFrames += aAfter.mTotal.mTxFrames - aBefore.mTotal.mTxFrames;
    aResult.mTxNoAck += aAfter.mTotal.mTxNoAck - aBefore.mTotal.mTxNoAck;
    aResult.mTxCcaFail += aAfter.mTotal.mTxCcaFail - aBefore.mTotal.mTxCcaFail;
    aResult.mRxFcsErr += aAfter.mTotal.mRxFcsErr - aBefore.mTotal.mRxFcsErr;

    aTotalAirtimeUs += aAfter.mTotal.mTxAirtimeUs - aBefore.mTotal.mTxAirtimeUs;
    aTotalDurationUs += aAfter.mSimDurationUs - aBefore.mSimDurationUs;
    aResult.mChannelUtilRatio =
        (aTotalDurationUs > 0) ? (static_cast<double>(aTotalAirtimeUs) / static_cast<double>(aTotalDurationUs)) : 0.0;
}

static void PopulateWindowKpi(BenchmarkResult &aResult, const KpiSummary &aBefore, const KpiSummary &aAfter)
{
    uint64_t totalAirtimeUs  = 0;
    uint64_t totalDurationUs = 0;

    AccumulateWindowKpi(aResult, aBefore, aAfter, totalAirtimeUs, totalDurationUs);
}

static void PopulateWindowCounters(BenchmarkResult &aResult, const NodeCounterSummary &aCounters)
{
    aResult.mIpTxSuccess      = aCounters.mTotal.mIpCounters.mTxSuccess;
    aResult.mIpRxSuccess      = aCounters.mTotal.mIpCounters.mRxSuccess;
    aResult.mIpTxFailure      = aCounters.mTotal.mIpCounters.mTxFailure;
    aResult.mIpRxFailure      = aCounters.mTotal.mIpCounters.mRxFailure;
    aResult.mMleRoleChanges   = aCounters.mTotal.mMleRoleChanges;
    aResult.mMleParentChanges = aCounters.mTotal.mMleCounters.mParentChanges;
    aResult.mPeakBuffers      = aCounters.mTotal.mPeakUsedBuffers;
}

static void VerifyZeroMleTransitions(const NodeCounterSummary &aCounters)
{
    VerifyOrQuit(aCounters.mTotal.mMleRoleChanges == 0);
    VerifyOrQuit(aCounters.mTotal.mMleCounters.mParentChanges == 0);
    VerifyOrQuit(aCounters.mTotal.mMleCounters.mPartitionIdChanges == 0);
}

static const NodeKpi *FindNodeKpi(const KpiSummary &aSummary, uint32_t aNodeId)
{
    auto it = aSummary.mNodes.find(aNodeId);

    return (it != aSummary.mNodes.end()) ? &it->second : nullptr;
}

static void VerifyZeroRoleChanges(const KpiSummary &aBefore, const KpiSummary &aAfter)
{
    for (const auto &entry : aAfter.mNodes)
    {
        const NodeKpi *priorKpi = FindNodeKpi(aBefore, entry.first);
        uint64_t       prior    = (priorKpi != nullptr) ? priorKpi->mRoleChanges : 0;

        VerifyOrQuit(entry.second.mRoleChanges == prior);
    }
}

class ScopedPcap
{
public:
    explicit ScopedPcap(Core &aCore)
        : mCore(aCore)
        , mOpened(false)
    {
    }

    ~ScopedPcap(void)
    {
        if (mOpened)
        {
            mCore.StopPcap();
        }
    }

    void Start(const char *aScenarioName)
    {
        const char *pcapPrefix = getenv("OT_NEXUS_TCP_BENCH_PCAP");

        if ((pcapPrefix != nullptr) && (pcapPrefix[0] != '\0'))
        {
            std::string path(pcapPrefix);
            Error       error;

            if ((path.size() > 7) && (path.compare(path.size() - 7, 7, ".pcapng") == 0))
            {
                path.erase(path.size() - 7);
            }
            else if ((path.size() > 5) && (path.compare(path.size() - 5, 5, ".pcap") == 0))
            {
                path.erase(path.size() - 5);
            }

            path += "_";
            path += aScenarioName;
            path += ".pcapng";

            error = mCore.StartPcap(path.c_str());
            VerifyOrQuit((error == kErrorNone) || (error == kErrorNotImplemented));
            mOpened = (error == kErrorNone);
        }
    }

private:
    Core &mCore;
    bool  mOpened;
};

struct TcpEndpointContext
{
    void Initialize(Node &aNode, size_t aReceiveBufferSize = OT_TCP_RECEIVE_BUFFER_SIZE_FEW_HOPS)
    {
        otTcpEndpointInitializeArgs args;

        ClearAllBytes(mEndpoint);
        mReceiveBuffer.assign(aReceiveBufferSize, 0);
        mReceivedData.clear();
        mExpectedReceiveBytes = 0;
        mSendDoneCount        = 0;
        mEstablished          = false;
        mEndOfStream          = false;
        mDisconnected         = false;
        mSendDoneUs           = 0;
        mReceiveCompleteUs    = 0;
        mSendOnEstablished    = nullptr;
        mAutoRespondBuffer    = nullptr;
        mAutoResponseSent     = false;

        ClearAllBytes(args);
        args.mContext                  = this;
        args.mEstablishedCallback      = HandleEstablished;
        args.mSendDoneCallback         = HandleSendDone;
        args.mReceiveAvailableCallback = HandleReceiveAvailable;
        args.mDisconnectedCallback     = HandleDisconnected;
        args.mReceiveBuffer            = mReceiveBuffer.data();
        args.mReceiveBufferSize        = mReceiveBuffer.size();

        SuccessOrQuit(mEndpoint.Initialize(aNode, args));
    }

    static void HandleEstablished(otTcpEndpoint *aEndpoint)
    {
        TcpEndpointContext *context = static_cast<TcpEndpointContext *>(AsCoreType(aEndpoint).GetContext());

        VerifyOrQuit(context != nullptr);
        context->mEstablished = true;

        if (context->mSendOnEstablished != nullptr)
        {
            otLinkedBuffer *buffer = context->mSendOnEstablished;

            context->mSendOnEstablished = nullptr;
            SuccessOrQuit(context->mEndpoint.SendByReference(*buffer, 0));
        }
    }

    static void HandleSendDone(otTcpEndpoint *aEndpoint, otLinkedBuffer *aData)
    {
        OT_UNUSED_VARIABLE(aData);

        TcpEndpointContext *context = static_cast<TcpEndpointContext *>(AsCoreType(aEndpoint).GetContext());

        VerifyOrQuit(context != nullptr);
        context->mSendDoneCount++;
        context->mSendDoneUs = Core::Get().GetNowMicro64();
    }

    static void HandleReceiveAvailable(otTcpEndpoint *aEndpoint,
                                       size_t         aBytesAvailable,
                                       bool           aEndOfStream,
                                       size_t         aBytesRemaining)
    {
        OT_UNUSED_VARIABLE(aBytesRemaining);

        TcpEndpointContext   *context = static_cast<TcpEndpointContext *>(AsCoreType(aEndpoint).GetContext());
        const otLinkedBuffer *buffer  = nullptr;
        size_t                total   = 0;

        VerifyOrQuit(context != nullptr);

        if (aBytesAvailable > 0)
        {
            SuccessOrQuit(context->mEndpoint.ReceiveByReference(buffer));

            for (; buffer != nullptr; buffer = buffer->mNext)
            {
                context->mReceivedData.insert(context->mReceivedData.end(), buffer->mData,
                                              buffer->mData + buffer->mLength);
                total += buffer->mLength;
            }

            VerifyOrQuit(total == aBytesAvailable);
            SuccessOrQuit(context->mEndpoint.CommitReceive(total, 0));

            if ((context->mExpectedReceiveBytes > 0) &&
                (context->mReceivedData.size() >= context->mExpectedReceiveBytes))
            {
                if (context->mReceiveCompleteUs == 0)
                {
                    context->mReceiveCompleteUs = Core::Get().GetNowMicro64();
                }

                if ((context->mAutoRespondBuffer != nullptr) && !context->mAutoResponseSent)
                {
                    context->mAutoResponseSent = true;
                    SuccessOrQuit(context->mEndpoint.SendByReference(*context->mAutoRespondBuffer, 0));
                }
            }
        }

        if (aEndOfStream)
        {
            context->mEndOfStream = true;
        }
    }

    static void HandleDisconnected(otTcpEndpoint *aEndpoint, otTcpDisconnectedReason aReason)
    {
        OT_UNUSED_VARIABLE(aReason);

        TcpEndpointContext *context = static_cast<TcpEndpointContext *>(AsCoreType(aEndpoint).GetContext());

        VerifyOrQuit(context != nullptr);
        context->mDisconnected = true;
    }

    Ip6::Tcp::Endpoint   mEndpoint;
    std::vector<uint8_t> mReceiveBuffer;
    std::vector<uint8_t> mReceivedData;
    size_t               mExpectedReceiveBytes;
    uint32_t             mSendDoneCount;
    bool                 mEstablished;
    bool                 mEndOfStream;
    bool                 mDisconnected;
    uint64_t             mSendDoneUs;
    uint64_t             mReceiveCompleteUs;
    otLinkedBuffer      *mSendOnEstablished;
    otLinkedBuffer      *mAutoRespondBuffer;
    bool                 mAutoResponseSent;
};

struct TcpListenerContext
{
    void Initialize(Node &aNode, std::vector<TcpEndpointContext *> aAcceptPool)
    {
        otTcpListenerInitializeArgs args;

        ClearAllBytes(mListener);
        mAcceptPool      = std::move(aAcceptPool);
        mNextAcceptIndex = 0;
        mAcceptDoneCount = 0;

        ClearAllBytes(args);
        args.mContext             = this;
        args.mAcceptReadyCallback = HandleAcceptReady;
        args.mAcceptDoneCallback  = HandleAcceptDone;

        SuccessOrQuit(mListener.Initialize(aNode, args));
    }

    void InitializeSingle(Node &aNode, TcpEndpointContext &aAcceptEndpoint)
    {
        Initialize(aNode, std::vector<TcpEndpointContext *>{&aAcceptEndpoint});
    }

    static otTcpIncomingConnectionAction HandleAcceptReady(otTcpListener    *aListener,
                                                           const otSockAddr *aPeer,
                                                           otTcpEndpoint   **aAcceptInto)
    {
        OT_UNUSED_VARIABLE(aPeer);

        TcpListenerContext *context = static_cast<TcpListenerContext *>(AsCoreType(aListener).GetContext());

        VerifyOrQuit(context != nullptr);
        VerifyOrQuit(context->mNextAcceptIndex < context->mAcceptPool.size());
        *aAcceptInto = &context->mAcceptPool[context->mNextAcceptIndex++]->mEndpoint;

        return OT_TCP_INCOMING_CONNECTION_ACTION_ACCEPT;
    }

    static void HandleAcceptDone(otTcpListener *aListener, otTcpEndpoint *aEndpoint, const otSockAddr *aPeer)
    {
        OT_UNUSED_VARIABLE(aEndpoint);
        OT_UNUSED_VARIABLE(aPeer);

        TcpListenerContext *context = static_cast<TcpListenerContext *>(AsCoreType(aListener).GetContext());

        VerifyOrQuit(context != nullptr);
        context->mAcceptDoneCount++;
    }

    Ip6::Tcp::Listener                mListener;
    std::vector<TcpEndpointContext *> mAcceptPool;
    size_t                            mNextAcceptIndex;
    size_t                            mAcceptDoneCount;
};

template <typename Predicate> static void WaitUntil(Core &aNexus, Predicate aPredicate, uint32_t aTimeoutMs)
{
    uint32_t elapsed = 0;

    while (!aPredicate() && (elapsed < aTimeoutMs))
    {
        uint32_t step = Min(kWaitStepMs, aTimeoutMs - elapsed);

        aNexus.AdvanceTime(step);
        elapsed += step;
    }

    VerifyOrQuit(aPredicate());
}

static void CloseAndDeinitPair(Core &aNexus, TcpEndpointContext &aClient, TcpEndpointContext &aServer)
{
    SuccessOrQuit(aClient.mEndpoint.SendEndOfStream());
    SuccessOrQuit(aServer.mEndpoint.SendEndOfStream());

    WaitUntil(aNexus, [&]() { return aClient.mEndOfStream && aServer.mEndOfStream; }, kCloseTimeoutMs);

    SuccessOrQuit(aClient.mEndpoint.Deinitialize());
    SuccessOrQuit(aServer.mEndpoint.Deinitialize());
}

static void ResetForTimedRfScenario(Core &aNexus)
{
    aNexus.Reset();
    aNexus.SetInfraIfLinkParams(InfraIfLinkParams{});
    aNexus.GetRadioModel().SetPreset(RadioModel::kMidisc);
}

static void VerifyNoBufferLeaks(Core &aNexus, const std::vector<Node *> &aNodes, bool aAllowCoapCache)
{
    WaitUntil(
        aNexus,
        [&]() {
            bool allClean = true;

            for (Node *node : aNodes)
            {
                if (!NodeCounterSnapshot::HasDrainedBuffers(*node, aAllowCoapCache))
                {
                    allClean = false;
                    break;
                }
            }

            return allClean;
        },
        kSettleTime);
}

static void ResetBufferWatermarks(Core &aNexus, const std::vector<Node *> &aNodes, bool aRequireZeroBaseline)
{
    if (aRequireZeroBaseline)
    {
        VerifyNoBufferLeaks(aNexus, aNodes, false);
    }

    NodeCounterSnapshot::ResetPeakBuffers(aNodes);
}

static BenchmarkResult RunBulkTransferScenario(Core &aNexus, uint8_t aHops, size_t aTransferBytes, const char *aName)
{
    BenchmarkResult                         result;
    ScopedPcap                              pcap(aNexus);
    std::vector<Node *>                     nodes;
    Node                                   *server;
    Node                                   *client;
    TcpEndpointContext                      serverCtx;
    TcpEndpointContext                      clientCtx;
    TcpListenerContext                      listenerCtx;
    Ip6::SockAddr                           listenAddr;
    Ip6::SockAddr                           serverAddr;
    std::vector<uint8_t>                    payload;
    otLinkedBuffer                          sendBuf;
    KpiSummary                              kpiBefore;
    KpiSummary                              kpiAfter;
    std::map<uint32_t, NodeCounterSnapshot> countersBefore;
    std::map<uint32_t, NodeCounterSnapshot> countersAfter;
    NodeCounterSummary                      counterSummary;
    uint64_t                                startUs;
    uint64_t                                endUs;
    size_t                                  recvBufSize;

    ResetForTimedRfScenario(aNexus);
    pcap.Start(aName);

    nodes.reserve(static_cast<size_t>(aHops) + 1);

    for (uint16_t i = 0; i <= aHops; i++)
    {
        Node &node = aNexus.CreateNode();

        node.SetName("R", i);
        node.SetPosition(static_cast<float>(i) * kHopSpacing, 0.0f, 0.0f);
        node.SetRadioRange(kHopRadioRange);
        node.Get<Mle::Mle>().SetRouterSelectionJitter(1);
        nodes.push_back(&node);
    }

    aNexus.AdvanceTime(0);

    nodes[0]->Form();
    aNexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(nodes[0]->Get<Mle::Mle>().IsLeader());

    for (uint16_t i = 1; i <= aHops; i++)
    {
        nodes[i]->Join(*nodes[i - 1], Node::kAsFtd);
        WaitUntil(aNexus, [&]() { return nodes[i]->Get<Mle::Mle>().IsRouter(); }, kAttachToRouterMax);
    }

    if (aHops > 1)
    {
        uint16_t leaderRloc = nodes[0]->Get<Mle::Mle>().GetRloc16();
        uint16_t clientRloc = nodes[aHops]->Get<Mle::Mle>().GetRloc16();

        WaitUntil(
            aNexus,
            [&]() {
                bool ready = true;

                for (uint16_t i = 1; i <= aHops; i++)
                {
                    if (nodes[i]->Get<RouterTable>().GetNextHop(leaderRloc) !=
                        nodes[i - 1]->Get<Mle::Mle>().GetRloc16())
                    {
                        ready = false;
                        break;
                    }
                }

                for (uint16_t i = 0; i < aHops; i++)
                {
                    if (nodes[i]->Get<RouterTable>().GetNextHop(clientRloc) !=
                        nodes[i + 1]->Get<Mle::Mle>().GetRloc16())
                    {
                        ready = false;
                        break;
                    }
                }

                return ready;
            },
            kAttachToRouterMax);
    }

    server = nodes[0];
    client = nodes[aHops];

    aNexus.SendAndVerifyEchoRequest(*client, server->Get<Mle::Mle>().GetMeshLocalEid(), 16, 64, 5000);
    aNexus.SendAndVerifyEchoRequest(*server, client->Get<Mle::Mle>().GetMeshLocalEid(), 16, 64, 5000);
    aNexus.AdvanceTime(kCoapCacheExpireTime);

    ResetBufferWatermarks(aNexus, nodes, true);

    recvBufSize = (aHops <= 3) ? OT_TCP_RECEIVE_BUFFER_SIZE_FEW_HOPS : OT_TCP_RECEIVE_BUFFER_SIZE_MANY_HOPS;
    serverCtx.Initialize(*server, recvBufSize);
    serverCtx.mExpectedReceiveBytes = aTransferBytes;
    listenerCtx.InitializeSingle(*server, serverCtx);
    clientCtx.Initialize(*client, recvBufSize);

    listenAddr.Clear();
    listenAddr.SetPort(kTcpPort);
    SuccessOrQuit(listenerCtx.mListener.Listen(listenAddr));

    serverAddr.Clear();
    serverAddr.SetAddress(server->Get<Mle::Mle>().GetMeshLocalEid());
    serverAddr.SetPort(kTcpPort);
    SuccessOrQuit(clientCtx.mEndpoint.Connect(serverAddr, OT_TCP_CONNECT_NO_FAST_OPEN));

    WaitUntil(
        aNexus,
        [&]() { return clientCtx.mEstablished && serverCtx.mEstablished && (listenerCtx.mAcceptDoneCount == 1); },
        kCloseTimeoutMs);

    payload = MakePayload(aTransferBytes, static_cast<uint8_t>(0x10 + aHops));
    ClearAllBytes(sendBuf);
    sendBuf.mData   = payload.data();
    sendBuf.mLength = payload.size();

    kpiBefore      = aNexus.GetKpiSummary();
    countersBefore = NodeCounterSnapshot::Capture(nodes);
    startUs        = aNexus.GetNowMicro64();

    SuccessOrQuit(clientCtx.mEndpoint.SendByReference(sendBuf, 0));

    WaitUntil(
        aNexus,
        [&]() {
            VerifyOrQuit(!clientCtx.mDisconnected);
            VerifyOrQuit(!serverCtx.mDisconnected);
            return (clientCtx.mSendDoneCount == 1) && (serverCtx.mReceivedData.size() == aTransferBytes);
        },
        kTransferTimeoutMs);

    kpiAfter       = aNexus.GetKpiSummary();
    countersAfter  = NodeCounterSnapshot::Capture(nodes);
    counterSummary = NodeCounterSummary::Compute(countersBefore, countersAfter);
    endUs          = Max(serverCtx.mReceiveCompleteUs, clientCtx.mSendDoneUs);
    VerifyOrQuit(endUs > startUs);
    VerifyOrQuit(serverCtx.mReceivedData == payload);
    VerifyZeroRoleChanges(kpiBefore, kpiAfter);
    VerifyZeroMleTransitions(counterSummary);

    result.mName       = aName;
    result.mBytes      = aTransferBytes;
    result.mElapsedUs  = endUs - startUs;
    result.mGoodputBps = CalcGoodputBps(result.mBytes, result.mElapsedUs);
    PopulateWindowKpi(result, kpiBefore, kpiAfter);
    PopulateWindowCounters(result, counterSummary);

    VerifyOrQuit(result.mGoodputBps > 0);
    VerifyOrQuit(result.mTxFrames > 0);
    VerifyOrQuit(result.mIpTxSuccess > 0);
    VerifyOrQuit(result.mIpRxSuccess > 0);
    if (aHops == 1)
    {
        VerifyOrQuit(result.mIpTxFailure == 0);
        VerifyOrQuit(result.mIpRxFailure == 0);
    }
    VerifyOrQuit(result.mPeakBuffers > 0);
    VerifyOrQuit(result.mChannelUtilRatio > 0.0);

    CloseAndDeinitPair(aNexus, clientCtx, serverCtx);
    SuccessOrQuit(listenerCtx.mListener.StopListening());
    SuccessOrQuit(listenerCtx.mListener.Deinitialize());

    VerifyNoBufferLeaks(aNexus, nodes, false);

    return result;
}

static BenchmarkResult RunShortFlowScenario(Core &aNexus, bool aUseTfo, const char *aName, double &aOutMeanLatencyMs)
{
    BenchmarkResult                         result;
    ScopedPcap                              pcap(aNexus);
    Node                                   *server;
    Node                                   *client;
    std::vector<Node *>                     nodes;
    std::vector<uint8_t>                    reqPayload;
    std::vector<uint8_t>                    rspPayload;
    uint64_t                                totalLatencyUs  = 0;
    uint64_t                                totalBytes      = 0;
    uint64_t                                totalAirtimeUs  = 0;
    uint64_t                                totalDurationUs = 0;
    KpiSummary                              kpiBefore;
    KpiSummary                              kpiAfter;
    std::map<uint32_t, NodeCounterSnapshot> countersBefore;
    std::map<uint32_t, NodeCounterSnapshot> countersAfter;
    NodeCounterSummary                      counterSummary;

    ResetForTimedRfScenario(aNexus);
    pcap.Start(aName);

    server = &aNexus.CreateNode();
    client = &aNexus.CreateNode();

    server->SetName("SERVER");
    client->SetName("CLIENT");
    server->SetPosition(0.0f, 0.0f, 0.0f);
    client->SetPosition(kHopSpacing, 0.0f, 0.0f);
    server->SetRadioRange(kHopRadioRange);
    client->SetRadioRange(kHopRadioRange);
    client->Get<Mle::Mle>().SetRouterSelectionJitter(1);
    nodes = {server, client};

    aNexus.AdvanceTime(0);

    server->Form();
    aNexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(server->Get<Mle::Mle>().IsLeader());

    client->Join(*server, Node::kAsFtd);
    WaitUntil(aNexus, [&]() { return client->Get<Mle::Mle>().IsRouter(); }, kAttachToRouterMax);

    aNexus.SendAndVerifyEchoRequest(*client, server->Get<Mle::Mle>().GetMeshLocalEid(), 16, 64, 5000);
    aNexus.SendAndVerifyEchoRequest(*server, client->Get<Mle::Mle>().GetMeshLocalEid(), 16, 64, 5000);
    aNexus.AdvanceTime(kCoapCacheExpireTime);

    ResetBufferWatermarks(aNexus, nodes, true);

    reqPayload = MakePayload(kShortFlowReqBytes, aUseTfo ? 0x21 : 0x31);
    rspPayload = MakePayload(kShortFlowRspBytes, aUseTfo ? 0x41 : 0x51);

    kpiBefore      = aNexus.GetKpiSummary();
    countersBefore = NodeCounterSnapshot::Capture(nodes);

    for (uint16_t iter = 0; iter < kShortFlowIterations; iter++)
    {
        TcpEndpointContext                      serverCtx;
        TcpEndpointContext                      clientCtx;
        TcpListenerContext                      listenerCtx;
        Ip6::SockAddr                           listenAddr;
        Ip6::SockAddr                           serverAddr;
        otLinkedBuffer                          reqBuf;
        otLinkedBuffer                          rspBuf;
        KpiSummary                              iterKpiBefore;
        KpiSummary                              iterKpiAfter;
        std::map<uint32_t, NodeCounterSnapshot> iterCountersBefore;
        std::map<uint32_t, NodeCounterSnapshot> iterCountersAfter;
        uint64_t                                iterStartUs;
        uint64_t                                iterEndUs;
        uint16_t                                port = static_cast<uint16_t>(kTcpPort + iter);

        ClearAllBytes(reqBuf);
        reqBuf.mData   = reqPayload.data();
        reqBuf.mLength = reqPayload.size();

        ClearAllBytes(rspBuf);
        rspBuf.mData   = rspPayload.data();
        rspBuf.mLength = rspPayload.size();

        serverCtx.Initialize(*server);
        serverCtx.mExpectedReceiveBytes = reqPayload.size();
        serverCtx.mAutoRespondBuffer    = &rspBuf;
        listenerCtx.InitializeSingle(*server, serverCtx);

        clientCtx.Initialize(*client);
        clientCtx.mExpectedReceiveBytes = rspPayload.size();

        listenAddr.Clear();
        listenAddr.SetPort(port);
        SuccessOrQuit(listenerCtx.mListener.Listen(listenAddr));

        serverAddr.Clear();
        serverAddr.SetAddress(server->Get<Mle::Mle>().GetMeshLocalEid());
        serverAddr.SetPort(port);

        iterKpiBefore      = aNexus.GetKpiSummary();
        iterCountersBefore = NodeCounterSnapshot::Capture(nodes);
        iterStartUs        = aNexus.GetNowMicro64();

        if (aUseTfo)
        {
            SuccessOrQuit(clientCtx.mEndpoint.Connect(serverAddr, 0));
            SuccessOrQuit(clientCtx.mEndpoint.SendByReference(reqBuf, 0));
        }
        else
        {
            clientCtx.mSendOnEstablished = &reqBuf;
            SuccessOrQuit(clientCtx.mEndpoint.Connect(serverAddr, OT_TCP_CONNECT_NO_FAST_OPEN));
        }

        WaitUntil(
            aNexus,
            [&]() {
                VerifyOrQuit(!clientCtx.mDisconnected);
                VerifyOrQuit(!serverCtx.mDisconnected);
                return (clientCtx.mReceivedData.size() == rspPayload.size()) && (clientCtx.mSendDoneCount == 1) &&
                       (serverCtx.mSendDoneCount == 1) && (listenerCtx.mAcceptDoneCount == 1);
            },
            kCloseTimeoutMs);

        iterKpiAfter      = aNexus.GetKpiSummary();
        iterCountersAfter = NodeCounterSnapshot::Capture(nodes);
        iterEndUs         = clientCtx.mReceiveCompleteUs;
        VerifyOrQuit(iterEndUs > iterStartUs);
        VerifyOrQuit(serverCtx.mReceivedData == reqPayload);
        VerifyOrQuit(clientCtx.mReceivedData == rspPayload);

        AccumulateWindowKpi(result, iterKpiBefore, iterKpiAfter, totalAirtimeUs, totalDurationUs);
        counterSummary.Accumulate(NodeCounterSummary::Compute(iterCountersBefore, iterCountersAfter));
        totalLatencyUs += (iterEndUs - iterStartUs);
        totalBytes += (reqPayload.size() + rspPayload.size());

        CloseAndDeinitPair(aNexus, clientCtx, serverCtx);
        SuccessOrQuit(listenerCtx.mListener.StopListening());
        SuccessOrQuit(listenerCtx.mListener.Deinitialize());
        aNexus.AdvanceTime(200);
    }

    kpiAfter      = aNexus.GetKpiSummary();
    countersAfter = NodeCounterSnapshot::Capture(nodes);
    VerifyZeroRoleChanges(kpiBefore, kpiAfter);
    VerifyZeroMleTransitions(NodeCounterSummary::Compute(countersBefore, countersAfter));

    aOutMeanLatencyMs  = (static_cast<double>(totalLatencyUs) / static_cast<double>(kShortFlowIterations)) / 1000.0;
    result.mName       = aName;
    result.mBytes      = totalBytes;
    result.mElapsedUs  = totalLatencyUs;
    result.mGoodputBps = CalcGoodputBps(result.mBytes, result.mElapsedUs);
    PopulateWindowCounters(result, counterSummary);

    VerifyOrQuit(result.mGoodputBps > 0);
    VerifyOrQuit(result.mTxFrames > 0);
    VerifyOrQuit(result.mIpTxSuccess > 0);
    VerifyOrQuit(result.mIpRxSuccess > 0);
    VerifyOrQuit(result.mIpTxFailure == 0);
    VerifyOrQuit(result.mIpRxFailure == 0);
    VerifyOrQuit(result.mPeakBuffers > 0);
    VerifyOrQuit(result.mChannelUtilRatio > 0.0);

    VerifyNoBufferLeaks(aNexus, nodes, false);

    return result;
}

static BenchmarkResult RunSedTransferScenario(Core &aNexus, BenchmarkDetails &aDetails)
{
    static constexpr const char *kScenarioName = "sed_transfer";

    BenchmarkResult                         result;
    ScopedPcap                              pcap(aNexus);
    Node                                   *leader;
    Node                                   *sed;
    std::vector<Node *>                     nodes;
    TcpEndpointContext                      serverCtx;
    TcpEndpointContext                      clientCtx;
    TcpListenerContext                      listenerCtx;
    Ip6::SockAddr                           listenAddr;
    Ip6::SockAddr                           serverAddr;
    std::vector<uint8_t>                    upPayload;
    std::vector<uint8_t>                    downPayload;
    otLinkedBuffer                          upBuf;
    otLinkedBuffer                          downBuf;
    KpiSummary                              kpiBefore;
    KpiSummary                              kpiAfter;
    std::map<uint32_t, NodeCounterSnapshot> countersBefore;
    std::map<uint32_t, NodeCounterSnapshot> countersAfter;
    NodeCounterSummary                      counterSummary;
    const NodeKpi                          *sedKpi;
    uint64_t                                upStartUs;
    uint64_t                                upEndUs;
    uint64_t                                downStartUs;
    uint64_t                                downEndUs;
    uint64_t                                sedCmdBefore = 0;
    uint64_t                                sedCmdAfter  = 0;

    ResetForTimedRfScenario(aNexus);
    pcap.Start(kScenarioName);

    leader = &aNexus.CreateNode();
    sed    = &aNexus.CreateNode();

    leader->SetName("LEADER");
    sed->SetName("SED");
    leader->SetPosition(0.0f, 0.0f, 0.0f);
    sed->SetPosition(kHopSpacing, 0.0f, 0.0f);
    leader->SetRadioRange(kHopRadioRange);
    sed->SetRadioRange(kHopRadioRange);
    nodes = {leader, sed};

    aNexus.AdvanceTime(0);

    leader->Form();
    aNexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(leader->Get<Mle::Mle>().IsLeader());

    sed->Join(*leader, Node::kAsSed);
    aNexus.AdvanceTime(kAttachAsChildTime);
    VerifyOrQuit(sed->Get<Mle::Mle>().IsChild());

    SuccessOrQuit(sed->Get<DataPollSender>().SetExternalPollPeriod(kSedPollPeriodMs));

    aNexus.SendAndVerifyEchoRequest(*sed, leader->Get<Mle::Mle>().GetMeshLocalEid(), 16, 64, 5000);
    aNexus.SendAndVerifyEchoRequest(*leader, sed->Get<Mle::Mle>().GetMeshLocalEid(), 16, 64, 5000);
    aNexus.AdvanceTime(kCoapCacheExpireTime);

    ResetBufferWatermarks(aNexus, nodes, true);

    serverCtx.Initialize(*leader);
    serverCtx.mExpectedReceiveBytes = kSedTransferBytes;
    listenerCtx.InitializeSingle(*leader, serverCtx);

    clientCtx.Initialize(*sed);
    clientCtx.mExpectedReceiveBytes = kSedTransferBytes;

    listenAddr.Clear();
    listenAddr.SetPort(kTcpPort);
    SuccessOrQuit(listenerCtx.mListener.Listen(listenAddr));

    serverAddr.Clear();
    serverAddr.SetAddress(leader->Get<Mle::Mle>().GetMeshLocalEid());
    serverAddr.SetPort(kTcpPort);
    SuccessOrQuit(clientCtx.mEndpoint.Connect(serverAddr, OT_TCP_CONNECT_NO_FAST_OPEN));

    WaitUntil(
        aNexus,
        [&]() { return clientCtx.mEstablished && serverCtx.mEstablished && (listenerCtx.mAcceptDoneCount == 1); },
        kCloseTimeoutMs);

    upPayload   = MakePayload(kSedTransferBytes, 0x61);
    downPayload = MakePayload(kSedTransferBytes, 0x71);

    ClearAllBytes(upBuf);
    upBuf.mData   = upPayload.data();
    upBuf.mLength = upPayload.size();

    ClearAllBytes(downBuf);
    downBuf.mData   = downPayload.data();
    downBuf.mLength = downPayload.size();

    kpiBefore      = aNexus.GetKpiSummary();
    countersBefore = NodeCounterSnapshot::Capture(nodes);
    sedKpi         = FindNodeKpi(kpiBefore, sed->GetId());
    if (sedKpi != nullptr)
    {
        sedCmdBefore = sedKpi->mMacCmdFrames;
    }

    upStartUs = aNexus.GetNowMicro64();
    SuccessOrQuit(clientCtx.mEndpoint.SendByReference(upBuf, 0));

    WaitUntil(
        aNexus,
        [&]() {
            VerifyOrQuit(!clientCtx.mDisconnected);
            VerifyOrQuit(!serverCtx.mDisconnected);
            return (clientCtx.mSendDoneCount == 1) && (serverCtx.mReceivedData.size() == kSedTransferBytes);
        },
        kTransferTimeoutMs);

    upEndUs = Max(serverCtx.mReceiveCompleteUs, clientCtx.mSendDoneUs);
    VerifyOrQuit(upEndUs > upStartUs);
    VerifyOrQuit(serverCtx.mReceivedData == upPayload);

    downStartUs = aNexus.GetNowMicro64();
    SuccessOrQuit(serverCtx.mEndpoint.SendByReference(downBuf, 0));

    WaitUntil(
        aNexus,
        [&]() {
            VerifyOrQuit(!clientCtx.mDisconnected);
            VerifyOrQuit(!serverCtx.mDisconnected);
            return (serverCtx.mSendDoneCount == 1) && (clientCtx.mReceivedData.size() == kSedTransferBytes);
        },
        kTransferTimeoutMs);

    downEndUs = Max(clientCtx.mReceiveCompleteUs, serverCtx.mSendDoneUs);
    VerifyOrQuit(downEndUs > downStartUs);
    VerifyOrQuit(clientCtx.mReceivedData == downPayload);

    kpiAfter       = aNexus.GetKpiSummary();
    countersAfter  = NodeCounterSnapshot::Capture(nodes);
    counterSummary = NodeCounterSummary::Compute(countersBefore, countersAfter);
    VerifyZeroRoleChanges(kpiBefore, kpiAfter);
    VerifyZeroMleTransitions(counterSummary);
    VerifyOrQuit(leader->Get<Mle::Mle>().IsLeader());
    VerifyOrQuit(sed->Get<Mle::Mle>().IsChild());

    sedKpi = FindNodeKpi(kpiAfter, sed->GetId());
    VerifyOrQuit(sedKpi != nullptr);
    sedCmdAfter = sedKpi->mMacCmdFrames;
    VerifyOrQuit(sedCmdAfter > sedCmdBefore);

    aDetails.mSedToLeaderMs = static_cast<double>(upEndUs - upStartUs) / 1000.0;
    aDetails.mLeaderToSedMs = static_cast<double>(downEndUs - downStartUs) / 1000.0;

    result.mName       = kScenarioName;
    result.mBytes      = static_cast<uint64_t>(kSedTransferBytes) * 2;
    result.mElapsedUs  = (upEndUs - upStartUs) + (downEndUs - downStartUs);
    result.mGoodputBps = CalcGoodputBps(result.mBytes, result.mElapsedUs);
    PopulateWindowKpi(result, kpiBefore, kpiAfter);
    PopulateWindowCounters(result, counterSummary);

    VerifyOrQuit(result.mGoodputBps > 0);
    VerifyOrQuit(result.mTxFrames > 0);
    VerifyOrQuit(result.mIpTxSuccess > 0);
    VerifyOrQuit(result.mIpRxSuccess > 0);
    VerifyOrQuit(result.mIpTxFailure == 0);
    VerifyOrQuit(result.mIpRxFailure == 0);
    VerifyOrQuit(result.mPeakBuffers > 0);
    VerifyOrQuit(result.mChannelUtilRatio > 0.0);

    CloseAndDeinitPair(aNexus, clientCtx, serverCtx);
    SuccessOrQuit(listenerCtx.mListener.StopListening());
    SuccessOrQuit(listenerCtx.mListener.Deinitialize());

    VerifyNoBufferLeaks(aNexus, nodes, false);

    return result;
}

#if OPENTHREAD_CONFIG_BORDER_ROUTING_ENABLE

static uint16_t ParseStarClientCount(void)
{
#if OT_NEXUS_FIXED_MESSAGE_POOL && (OPENTHREAD_CONFIG_NUM_MESSAGE_BUFFERS < 128)
    uint16_t count = kTightPoolStarClients;
#else
    uint16_t count = kDefaultStarClients;
#endif
    const char *env = getenv("OT_NEXUS_TCP_BENCH_STAR_CLIENTS");

    if ((env != nullptr) && (env[0] != '\0'))
    {
        SuccessOrQuit(Utils::CmdLineParser::ParseAsUint16(env, count));
        VerifyOrQuit((count >= 1) && (count <= kMaxStarClients));
    }

    return count;
}

static bool DropInfraIfIp6(Instance &aInstance, Message &aMessage, void *aContext)
{
    OT_UNUSED_VARIABLE(aInstance);
    OT_UNUSED_VARIABLE(aMessage);
    OT_UNUSED_VARIABLE(aContext);

    return true;
}

static void SetupBrWanTopology(Core &aNexus, Node *&aBr, Node *&aEd, Node *&aWanHost, Ip6::Address &aWanOmrAddr)
{
    Ip6::Prefix wanOmrPrefix;

    aBr      = &aNexus.CreateNode();
    aEd      = &aNexus.CreateNode();
    aWanHost = &aNexus.CreateNode();

    aBr->SetName("BR");
    aEd->SetName("ED");
    aWanHost->SetName("WAN_HOST");

    aBr->SetPosition(0.0f, 0.0f, 0.0f);
    aEd->SetPosition(kHopSpacing, 0.0f, 0.0f);
    aWanHost->SetPosition(kWanHostOffsetX, 0.0f, 0.0f);
    aBr->SetRadioRange(kHopRadioRange);
    aEd->SetRadioRange(kHopRadioRange);
    aEd->mInfraIf.SetIp6Hook(DropInfraIfIp6);
    aWanHost->SetRadioRange(kHopRadioRange);

    aNexus.AdvanceTime(0);

    aBr->Form();
    aWanHost->Form();
    aNexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(aBr->Get<Mle::Mle>().IsLeader());
    VerifyOrQuit(aWanHost->Get<Mle::Mle>().IsLeader());

    aBr->Get<BorderRouter::InfraIf>().Init(kInfraIfIndex, true);
    aBr->Get<BorderRouter::RoutingManager>().Init();
    SuccessOrQuit(aBr->Get<BorderRouter::RoutingManager>().SetEnabled(true));

    aWanHost->Get<BorderRouter::InfraIf>().Init(kInfraIfIndex, true);
    aWanHost->Get<BorderRouter::RoutingManager>().Init();
    SuccessOrQuit(aWanHost->Get<BorderRouter::RoutingManager>().SetEnabled(true));

    aEd->Join(*aBr, Node::kAsFed);
    aNexus.AdvanceTime(kAttachAsChildTime);
    VerifyOrQuit(aEd->Get<Mle::Mle>().IsChild());

    aNexus.AdvanceTime(kBrActionTime);

    SuccessOrQuit(aWanHost->Get<BorderRouter::RoutingManager>().GetOmrPrefix(wanOmrPrefix));
    aWanOmrAddr = aWanHost->FindMatchingAddress(wanOmrPrefix.ToString().AsCString());
}

static BenchmarkResult RunBrWanProfile(Core                    &aNexus,
                                       const char              *aName,
                                       bool                     aUsePerNodeParams,
                                       const InfraIfLinkParams &aGlobalOrUplinkParams,
                                       const InfraIfLinkParams &aDownlinkParams,
                                       size_t                   aDownBytes,
                                       size_t                   aUpBytes,
                                       bool                     aExpectQueueDrop,
                                       bool                     aExpectEcnMarks)
{
    BenchmarkResult                         result;
    ScopedPcap                              pcap(aNexus);
    Node                                   *br      = nullptr;
    Node                                   *ed      = nullptr;
    Node                                   *wanHost = nullptr;
    Ip6::Address                            wanOmrAddr;
    std::vector<Node *>                     nodes;
    TcpEndpointContext                      serverCtx;
    TcpEndpointContext                      clientCtx;
    TcpListenerContext                      listenerCtx;
    Ip6::SockAddr                           listenAddr;
    Ip6::SockAddr                           serverAddr;
    std::vector<uint8_t>                    downPayload;
    std::vector<uint8_t>                    upPayload;
    otLinkedBuffer                          downBuf;
    otLinkedBuffer                          upBuf;
    KpiSummary                              kpiBefore;
    KpiSummary                              kpiAfter;
    std::map<uint32_t, NodeCounterSnapshot> countersBefore;
    std::map<uint32_t, NodeCounterSnapshot> countersAfter;
    NodeCounterSummary                      counterSummary;
    InfraIfLinkStats                        wanStats;
    uint64_t                                startUs;
    uint64_t                                endUs = 0;

    ResetForTimedRfScenario(aNexus);
    pcap.Start(aName);

    SetupBrWanTopology(aNexus, br, ed, wanHost, wanOmrAddr);
    nodes = {br, ed, wanHost};

    aNexus.SendAndVerifyEchoRequest(*ed, wanOmrAddr, 16, 64, 5000);
    aNexus.AdvanceTime(kSettleTime);

    if (aUsePerNodeParams)
    {
        aNexus.SetInfraIfLinkParams(InfraIfLinkParams{});
        aNexus.SetNodeInfraIfLinkParams(br->GetId(), aGlobalOrUplinkParams);
        aNexus.SetNodeInfraIfLinkParams(wanHost->GetId(), aDownlinkParams);
    }
    else
    {
        aNexus.SetInfraIfLinkParams(aGlobalOrUplinkParams);
    }

    ResetBufferWatermarks(aNexus, nodes, false);

    serverCtx.Initialize(*wanHost);
    serverCtx.mExpectedReceiveBytes = aUpBytes;
    listenerCtx.InitializeSingle(*wanHost, serverCtx);

    clientCtx.Initialize(*ed);
    clientCtx.mExpectedReceiveBytes = aDownBytes;

    listenAddr.Clear();
    listenAddr.SetPort(kTcpPort);
    SuccessOrQuit(listenerCtx.mListener.Listen(listenAddr));

    serverAddr.Clear();
    serverAddr.SetAddress(wanOmrAddr);
    serverAddr.SetPort(kTcpPort);
    SuccessOrQuit(clientCtx.mEndpoint.Connect(serverAddr, OT_TCP_CONNECT_NO_FAST_OPEN));

    WaitUntil(
        aNexus,
        [&]() { return clientCtx.mEstablished && serverCtx.mEstablished && (listenerCtx.mAcceptDoneCount == 1); },
        kCloseTimeoutMs);

    kpiBefore      = aNexus.GetKpiSummary();
    countersBefore = NodeCounterSnapshot::Capture(nodes);
    aNexus.GetInfraIfLinkModel().ResetStats();
    startUs = aNexus.GetNowMicro64();

    if (aDownBytes > 0)
    {
        downPayload = MakePayload(aDownBytes, 0x81);
        ClearAllBytes(downBuf);
        downBuf.mData   = downPayload.data();
        downBuf.mLength = downPayload.size();
        SuccessOrQuit(serverCtx.mEndpoint.SendByReference(downBuf, 0));
    }

    if (aUpBytes > 0)
    {
        upPayload = MakePayload(aUpBytes, 0x91);
        ClearAllBytes(upBuf);
        upBuf.mData   = upPayload.data();
        upBuf.mLength = upPayload.size();
        SuccessOrQuit(clientCtx.mEndpoint.SendByReference(upBuf, 0));
    }

    WaitUntil(
        aNexus,
        [&]() {
            bool downDone = (aDownBytes == 0) ||
                            ((serverCtx.mSendDoneCount == 1) && (clientCtx.mReceivedData.size() == aDownBytes));
            bool upDone =
                (aUpBytes == 0) || ((clientCtx.mSendDoneCount == 1) && (serverCtx.mReceivedData.size() == aUpBytes));

            VerifyOrQuit(!clientCtx.mDisconnected);
            VerifyOrQuit(!serverCtx.mDisconnected);
            return downDone && upDone;
        },
        kTransferTimeoutMs);

    kpiAfter       = aNexus.GetKpiSummary();
    countersAfter  = NodeCounterSnapshot::Capture(nodes);
    counterSummary = NodeCounterSummary::Compute(countersBefore, countersAfter);
    wanStats       = aNexus.GetInfraIfLinkModel().GetStats();

    if (aDownBytes > 0)
    {
        VerifyOrQuit(clientCtx.mReceivedData == downPayload);
        endUs = Max(endUs, Max(clientCtx.mReceiveCompleteUs, serverCtx.mSendDoneUs));
    }

    if (aUpBytes > 0)
    {
        VerifyOrQuit(serverCtx.mReceivedData == upPayload);
        endUs = Max(endUs, Max(serverCtx.mReceiveCompleteUs, clientCtx.mSendDoneUs));
    }

    VerifyOrQuit(endUs > startUs);
    VerifyZeroRoleChanges(kpiBefore, kpiAfter);
    VerifyZeroMleTransitions(counterSummary);
    VerifyOrQuit(br->Get<Mle::Mle>().IsLeader());
    VerifyOrQuit(ed->Get<Mle::Mle>().IsChild());

    if (aExpectQueueDrop)
    {
        VerifyOrQuit(wanStats.mDroppedQueueFull > 0);
    }

    if (aExpectEcnMarks)
    {
        VerifyOrQuit(wanStats.mEcnMarkedPackets > 0);
    }

    result.mName             = aName;
    result.mBytes            = static_cast<uint64_t>(aDownBytes) + aUpBytes;
    result.mElapsedUs        = endUs - startUs;
    result.mGoodputBps       = CalcGoodputBps(result.mBytes, result.mElapsedUs);
    result.mEcnMarkedPackets = wanStats.mEcnMarkedPackets;
    result.mQueueDrops       = wanStats.mDroppedQueueFull;
    PopulateWindowKpi(result, kpiBefore, kpiAfter);
    PopulateWindowCounters(result, counterSummary);

    VerifyOrQuit(result.mGoodputBps > 0);
    VerifyOrQuit(result.mTxFrames > 0);
    VerifyOrQuit(result.mIpTxSuccess > 0);
    VerifyOrQuit(result.mIpRxSuccess > 0);
    VerifyOrQuit(result.mIpTxFailure == 0);
    VerifyOrQuit(result.mIpRxFailure == 0);
    VerifyOrQuit(result.mPeakBuffers > 0);
    VerifyOrQuit(result.mChannelUtilRatio > 0.0);

    CloseAndDeinitPair(aNexus, clientCtx, serverCtx);
    SuccessOrQuit(listenerCtx.mListener.StopListening());
    SuccessOrQuit(listenerCtx.mListener.Deinitialize());

    WaitUntil(
        aNexus,
        [&]() {
            const InfraIfLinkStats &stats = aNexus.GetInfraIfLinkModel().GetStats();

            return (stats.mCurrentQueuePackets == 0) && (stats.mCurrentQueueBytes == 0);
        },
        kSettleTime);
    aNexus.AdvanceTime(200);
    VerifyNoBufferLeaks(aNexus, nodes, true);

    return result;
}

static BenchmarkResult RunBrStarStressScenario(Core &aNexus, uint16_t aNumClients, BenchmarkDetails &aDetails)
{
    static constexpr double kTwoPi = 6.28318530717958647692;

    BenchmarkResult                                  result;
    ScopedPcap                                       pcap(aNexus);
    std::string                                      scenarioName = "br_star_" + std::to_string(aNumClients);
    Node                                            *br;
    Node                                            *wanHost;
    std::vector<Node *>                              allNodes;
    std::vector<Node *>                              clients;
    std::vector<std::unique_ptr<TcpEndpointContext>> serverEndpoints;
    std::vector<std::unique_ptr<TcpEndpointContext>> clientEndpoints;
    std::vector<TcpEndpointContext *>                acceptPool;
    std::vector<std::vector<uint8_t>>                payloads;
    std::vector<otLinkedBuffer>                      sendBufs;
    TcpListenerContext                               listenerCtx;
    Ip6::Prefix                                      wanOmrPrefix;
    Ip6::Address                                     wanOmrAddr;
    Ip6::SockAddr                                    listenAddr;
    Ip6::SockAddr                                    serverAddr;
    KpiSummary                                       kpiBefore;
    KpiSummary                                       kpiAfter;
    std::map<uint32_t, NodeCounterSnapshot>          countersBefore;
    std::map<uint32_t, NodeCounterSnapshot>          countersAfter;
    NodeCounterSummary                               counterSummary;
    const NodeCounterDelta                          *brDelta;
    const NodeCounterDelta                          *wanDelta;
    uint64_t                                         startUs;
    uint64_t                                         endUs = 0;

    ResetForTimedRfScenario(aNexus);
    pcap.Start(scenarioName.c_str());

    br      = &aNexus.CreateNode();
    wanHost = &aNexus.CreateNode();

    br->SetName("BR");
    wanHost->SetName("WAN_HOST");
    br->SetPosition(0.0f, 0.0f, 0.0f);
    wanHost->SetPosition(kWanHostOffsetX, 0.0f, 0.0f);
    br->SetRadioRange(kStarRadioRange);
    wanHost->SetRadioRange(kHopRadioRange);

    allNodes.reserve(static_cast<size_t>(aNumClients) + 2);
    clients.reserve(aNumClients);
    allNodes.push_back(br);
    allNodes.push_back(wanHost);

    for (uint16_t i = 0; i < aNumClients; i++)
    {
        double angle = (kTwoPi * static_cast<double>(i)) / static_cast<double>(aNumClients);
        Node  &node  = aNexus.CreateNode();

        node.SetName("CLI", i + 1);
        node.SetPosition(static_cast<float>(kStarRadius * std::cos(angle)),
                         static_cast<float>(kStarRadius * std::sin(angle)), 0.0f);
        node.SetRadioRange(kStarRadioRange);
        node.mInfraIf.SetIp6Hook(DropInfraIfIp6);
        clients.push_back(&node);
        allNodes.push_back(&node);
    }

    aNexus.AdvanceTime(0);

    br->Form();
    wanHost->Form();
    aNexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(br->Get<Mle::Mle>().IsLeader());
    VerifyOrQuit(wanHost->Get<Mle::Mle>().IsLeader());

    br->Get<BorderRouter::InfraIf>().Init(kInfraIfIndex, true);
    br->Get<BorderRouter::RoutingManager>().Init();
    SuccessOrQuit(br->Get<BorderRouter::RoutingManager>().SetEnabled(true));

    wanHost->Get<BorderRouter::InfraIf>().Init(kInfraIfIndex, true);
    wanHost->Get<BorderRouter::RoutingManager>().Init();
    SuccessOrQuit(wanHost->Get<BorderRouter::RoutingManager>().SetEnabled(true));

    aNexus.AdvanceTime(kBrActionTime);
    SuccessOrQuit(wanHost->Get<BorderRouter::RoutingManager>().GetOmrPrefix(wanOmrPrefix));
    wanOmrAddr = wanHost->FindMatchingAddress(wanOmrPrefix.ToString().AsCString());

    for (uint16_t i = 0; i < aNumClients; i++)
    {
        clients[i]->Join(*br, Node::kAsMed);
        aNexus.AdvanceTime(250);
    }

    WaitUntil(
        aNexus,
        [&]() {
            bool allAttached = true;

            for (Node *client : clients)
            {
                if (!client->Get<Mle::Mle>().IsChild())
                {
                    allAttached = false;
                    break;
                }
            }

            return allAttached;
        },
        kAttachToRouterMax);

    aNexus.AdvanceTime(kSettleTime);
    ResetBufferWatermarks(aNexus, allNodes, false);

    serverEndpoints.reserve(aNumClients);
    clientEndpoints.reserve(aNumClients);
    acceptPool.reserve(aNumClients);
    payloads.reserve(aNumClients);
    sendBufs.resize(aNumClients);

    for (uint16_t i = 0; i < aNumClients; i++)
    {
        serverEndpoints.push_back(std::make_unique<TcpEndpointContext>());
        serverEndpoints.back()->Initialize(*wanHost);
        serverEndpoints.back()->mExpectedReceiveBytes = kBrStarBytesPerClient;
        acceptPool.push_back(serverEndpoints.back().get());

        clientEndpoints.push_back(std::make_unique<TcpEndpointContext>());
        clientEndpoints.back()->Initialize(*clients[i]);

        payloads.push_back(MakePayload(kBrStarBytesPerClient, static_cast<uint8_t>((i * 13u + 5u) & 0xffu)));
        ClearAllBytes(sendBufs[i]);
        sendBufs[i].mData   = payloads[i].data();
        sendBufs[i].mLength = payloads[i].size();
    }

    listenerCtx.Initialize(*wanHost, acceptPool);
    listenAddr.Clear();
    listenAddr.SetPort(kTcpPort);
    SuccessOrQuit(listenerCtx.mListener.Listen(listenAddr));

    serverAddr.Clear();
    serverAddr.SetAddress(wanOmrAddr);
    serverAddr.SetPort(kTcpPort);

    kpiBefore      = aNexus.GetKpiSummary();
    countersBefore = NodeCounterSnapshot::Capture(allNodes);
    startUs        = aNexus.GetNowMicro64();

    for (uint16_t i = 0; i < aNumClients; i++)
    {
        clientEndpoints[i]->mSendOnEstablished = &sendBufs[i];
        SuccessOrQuit(clientEndpoints[i]->mEndpoint.Connect(serverAddr, OT_TCP_CONNECT_NO_FAST_OPEN));
        aNexus.AdvanceTime(20);
    }

    WaitUntil(
        aNexus,
        [&]() {
            bool allDone = (listenerCtx.mAcceptDoneCount == aNumClients);

            for (uint16_t i = 0; i < aNumClients; i++)
            {
                VerifyOrQuit(!clientEndpoints[i]->mDisconnected);
                VerifyOrQuit(!serverEndpoints[i]->mDisconnected);

                if ((clientEndpoints[i]->mSendDoneCount != 1) ||
                    (serverEndpoints[i]->mReceivedData.size() != kBrStarBytesPerClient))
                {
                    allDone = false;
                }
            }

            return allDone;
        },
        kTransferTimeoutMs);

    kpiAfter       = aNexus.GetKpiSummary();
    countersAfter  = NodeCounterSnapshot::Capture(allNodes);
    counterSummary = NodeCounterSummary::Compute(countersBefore, countersAfter);
    VerifyZeroRoleChanges(kpiBefore, kpiAfter);
    VerifyZeroMleTransitions(counterSummary);
    VerifyOrQuit(br->Get<Mle::Mle>().IsLeader());

    {
        std::vector<bool> matchedPayloads(aNumClients, false);

        for (uint16_t i = 0; i < aNumClients; i++)
        {
            bool matched = false;

            VerifyOrQuit(clients[i]->Get<Mle::Mle>().IsChild());
            endUs = Max(endUs, Max(serverEndpoints[i]->mReceiveCompleteUs, clientEndpoints[i]->mSendDoneUs));

            for (uint16_t j = 0; j < aNumClients; j++)
            {
                if (!matchedPayloads[j] && (serverEndpoints[i]->mReceivedData == payloads[j]))
                {
                    matchedPayloads[j] = true;
                    matched            = true;
                    break;
                }
            }

            VerifyOrQuit(matched);
        }
    }

    VerifyOrQuit(endUs > startUs);

    brDelta  = counterSummary.GetNodeDelta(br->GetId());
    wanDelta = counterSummary.GetNodeDelta(wanHost->GetId());
    VerifyOrQuit((brDelta != nullptr) && (wanDelta != nullptr));

    aDetails.mStarClients          = aNumClients;
    aDetails.mBrStarBrPeakBuffers  = brDelta->mPeakUsedBuffers;
    aDetails.mBrStarWanPeakBuffers = wanDelta->mPeakUsedBuffers;

    result.mName       = scenarioName;
    result.mBytes      = static_cast<uint64_t>(aNumClients) * kBrStarBytesPerClient;
    result.mElapsedUs  = endUs - startUs;
    result.mGoodputBps = CalcGoodputBps(result.mBytes, result.mElapsedUs);
    PopulateWindowKpi(result, kpiBefore, kpiAfter);
    PopulateWindowCounters(result, counterSummary);

    VerifyOrQuit(result.mGoodputBps > 0);
    VerifyOrQuit(result.mTxFrames > 0);
    VerifyOrQuit(result.mIpTxSuccess > 0);
    VerifyOrQuit(result.mIpRxSuccess > 0);
    VerifyOrQuit(result.mPeakBuffers > 0);
    VerifyOrQuit(result.mChannelUtilRatio > 0.0);

    for (uint16_t i = 0; i < aNumClients; i++)
    {
        SuccessOrQuit(clientEndpoints[i]->mEndpoint.SendEndOfStream());
        SuccessOrQuit(serverEndpoints[i]->mEndpoint.SendEndOfStream());
        aNexus.AdvanceTime(20);
    }

    WaitUntil(
        aNexus,
        [&]() {
            bool allClosed = true;

            for (uint16_t i = 0; i < aNumClients; i++)
            {
                if (!clientEndpoints[i]->mEndOfStream || !serverEndpoints[i]->mEndOfStream)
                {
                    allClosed = false;
                    break;
                }
            }

            return allClosed;
        },
        kCloseTimeoutMs);

    for (uint16_t i = 0; i < aNumClients; i++)
    {
        SuccessOrQuit(clientEndpoints[i]->mEndpoint.Deinitialize());
        SuccessOrQuit(serverEndpoints[i]->mEndpoint.Deinitialize());
    }

    SuccessOrQuit(listenerCtx.mListener.StopListening());
    SuccessOrQuit(listenerCtx.mListener.Deinitialize());

    VerifyNoBufferLeaks(aNexus, allNodes, true);

    return result;
}

#endif // OPENTHREAD_CONFIG_BORDER_ROUTING_ENABLE

static void PrintSummaryTable(const std::vector<BenchmarkResult> &aResults,
                              const BenchmarkDetails             &aDetails,
                              uint64_t                            aSeed)
{
    uint64_t totalMleRoleChanges   = 0;
    uint64_t totalMleParentChanges = 0;

    printf("\n");
    printf(
        "============================================================================================================"
        "======================================================================\n");
#if OT_NEXUS_FIXED_MESSAGE_POOL
    printf("TCP Baseline Benchmark Summary (seed=%llu, star_clients=%u, message_pool=fixed(%u))\n",
           static_cast<unsigned long long>(aSeed), aDetails.mStarClients, OPENTHREAD_CONFIG_NUM_MESSAGE_BUFFERS);
#elif OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE
    printf("TCP Baseline Benchmark Summary (seed=%llu, star_clients=%u, message_pool=heap)\n",
           static_cast<unsigned long long>(aSeed), aDetails.mStarClients);
#else
    printf("TCP Baseline Benchmark Summary (seed=%llu, star_clients=%u, message_pool=platform)\n",
           static_cast<unsigned long long>(aSeed), aDetails.mStarClients);
#endif
    printf(
        "============================================================================================================"
        "======================================================================\n");
    printf("%-20s %8s %11s %12s %10s %10s %12s %11s %10s %8s %8s %8s %8s %10s %7s %10s\n", "scenario", "bytes",
           "elapsed_ms", "goodput_bps", "tx_frames", "tx_no_ack", "tx_cca_fail", "rx_fcs_err", "chan_util", "ip6_tx",
           "ip6_rx", "ip6_txf", "ip6_rxf", "ecn_marks", "q_drop", "peak_bufs");
    printf(
        "------------------------------------------------------------------------------------------------------------"
        "----------------------------------------------------------------------\n");

    for (const BenchmarkResult &entry : aResults)
    {
        totalMleRoleChanges += entry.mMleRoleChanges;
        totalMleParentChanges += entry.mMleParentChanges;

        printf("%-20s %8llu %11.2f %12llu %10llu %10llu %12llu %11llu %10.4f %8llu %8llu %8llu %8llu %10llu %7llu "
               "%10u\n",
               entry.mName.c_str(), static_cast<unsigned long long>(entry.mBytes),
               static_cast<double>(entry.mElapsedUs) / 1000.0, static_cast<unsigned long long>(entry.mGoodputBps),
               static_cast<unsigned long long>(entry.mTxFrames), static_cast<unsigned long long>(entry.mTxNoAck),
               static_cast<unsigned long long>(entry.mTxCcaFail), static_cast<unsigned long long>(entry.mRxFcsErr),
               entry.mChannelUtilRatio, static_cast<unsigned long long>(entry.mIpTxSuccess),
               static_cast<unsigned long long>(entry.mIpRxSuccess), static_cast<unsigned long long>(entry.mIpTxFailure),
               static_cast<unsigned long long>(entry.mIpRxFailure),
               static_cast<unsigned long long>(entry.mEcnMarkedPackets),
               static_cast<unsigned long long>(entry.mQueueDrops), entry.mPeakBuffers);
    }

    printf(
        "------------------------------------------------------------------------------------------------------------"
        "----------------------------------------------------------------------\n");
    printf("details: seed=%llu tfo_mean_ms=%.2f three_whs_mean_ms=%.2f sed_up_ms=%.2f sed_down_ms=%.2f "
           "br_star_br_peak_bufs=%u br_star_wan_peak_bufs=%u mle_role_chg=%llu mle_parent_chg=%llu\n",
           static_cast<unsigned long long>(aSeed), aDetails.mTfoMeanLatencyMs, aDetails.mThreeWhsMeanLatencyMs,
           aDetails.mSedToLeaderMs, aDetails.mLeaderToSedMs, aDetails.mBrStarBrPeakBuffers,
           aDetails.mBrStarWanPeakBuffers, static_cast<unsigned long long>(totalMleRoleChanges),
           static_cast<unsigned long long>(totalMleParentChanges));
    printf(
        "============================================================================================================"
        "======================================================================\n");
    fflush(stdout);
}

static void RunTcpBenchmarks(void)
{
    Core                         nexus;
    uint64_t                     seed = nexus.GetRandomSeed();
    std::vector<BenchmarkResult> results;
    BenchmarkDetails             details;

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelCrit));
    nexus.SetLogToStdout(false);

    results.push_back(RunBulkTransferScenario(nexus, 1, kBulk1HopBytes, "bulk_1hop"));
    results.push_back(RunBulkTransferScenario(nexus, 4, kBulk4HopBytes, "bulk_4hop"));

    results.push_back(RunShortFlowScenario(nexus, true, "short_tfo_req_rsp", details.mTfoMeanLatencyMs));
    results.push_back(RunShortFlowScenario(nexus, false, "short_3whs_req_rsp", details.mThreeWhsMeanLatencyMs));

    results.push_back(RunSedTransferScenario(nexus, details));

#if OPENTHREAD_CONFIG_BORDER_ROUTING_ENABLE
    {
        uint16_t          starClients = ParseStarClientCount();
        InfraIfLinkParams tailDropParams;
        InfraIfLinkParams ecnParams;
        InfraIfLinkParams uplinkParams;
        InfraIfLinkParams downlinkParams;

        tailDropParams.mEnabled         = true;
        tailDropParams.mLatencyUs       = 25000;
        tailDropParams.mBitrateBps      = 128000;
        tailDropParams.mMaxQueuePackets = 2;
        tailDropParams.mBypassLinkLocal = true;

        results.push_back(RunBrWanProfile(nexus, "br_wan_tail_drop", false, tailDropParams, InfraIfLinkParams{},
                                          kBrWanTailDropBytes, 0, true, false));

        ecnParams.mEnabled             = true;
        ecnParams.mLatencyUs           = 25000;
        ecnParams.mBitrateBps          = 128000;
        ecnParams.mMaxQueuePackets     = 32;
        ecnParams.mEcnThresholdPackets = 2;
        ecnParams.mEcnThresholdDelayUs = 5000;
        ecnParams.mBypassLinkLocal     = true;

        results.push_back(RunBrWanProfile(nexus, "br_wan_ecn", false, ecnParams, InfraIfLinkParams{}, kBrWanEcnBytes, 0,
                                          false, true));

        downlinkParams.mEnabled         = true;
        downlinkParams.mLatencyUs       = 15000;
        downlinkParams.mBitrateBps      = 10000000;
        downlinkParams.mBypassLinkLocal = true;

        uplinkParams.mEnabled             = true;
        uplinkParams.mLatencyUs           = 60000;
        uplinkParams.mBitrateBps          = 256000;
        uplinkParams.mEcnThresholdPackets = 2;
        uplinkParams.mBypassLinkLocal     = true;

        results.push_back(RunBrWanProfile(nexus, "br_wan_asymmetric", true, uplinkParams, downlinkParams,
                                          kBrWanAsymDownBytes, kBrWanAsymUpBytes, false, false));

        results.push_back(RunBrStarStressScenario(nexus, starClients, details));
    }
#endif // OPENTHREAD_CONFIG_BORDER_ROUTING_ENABLE

    PrintSummaryTable(results, details, seed);
}

#endif // OPENTHREAD_CONFIG_TCP_ENABLE && OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE

} // namespace Nexus
} // namespace ot

int main(void)
{
#if OPENTHREAD_CONFIG_TCP_ENABLE && OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    ot::Nexus::RunTcpBenchmarks();
#endif
    printf("All tests passed\n");
    return 0;
}
