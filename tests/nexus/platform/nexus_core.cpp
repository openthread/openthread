/*
 *  Copyright (c) 2024, The OpenThread Authors.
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

#include "nexus_core.hpp"
#include "nexus_sim.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <utility>

#include "mac_frame.h"
#include "nexus_node.hpp"
#include "common/encoding.hpp"
#include "common/num_utils.hpp"
#include "common/numeric_limits.hpp"
#include "thread/child_table.hpp"
#include "thread/mle.hpp"
#include "thread/network_data_leader.hpp"
#include "utils/parse_cmdline.hpp"

namespace ot {
namespace Nexus {

Core *Core::sCore = nullptr;

static uint64_t GenerateRandomSeed(void)
{
    uint64_t seed = 0;
    FILE    *file = fopen("/dev/urandom", "rb");

    if (file != nullptr)
    {
        size_t readLength = fread(&seed, 1, sizeof(seed), file);

        fclose(file);

        if (readLength == sizeof(seed))
        {
            ExitNow();
        }
    }

    seed = static_cast<uint64_t>(time(nullptr)) ^ (static_cast<uint64_t>(clock()) << 32) ^
           static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&seed));

exit:
    return seed;
}

Core::Core(void)
    : mCurNodeId(0)
    , mResetCount(0)
    , mNextNodeInstanceToken(1)
    , mNextExternalInstanceToken(1)
    , mNextExternalTxToken(1)
    , mNextKeyRefIndex(0)
    , mSaveNodeLogs(false)
    , mLogToStdout(true)
    , mNotifyingLogOutput(false)
    , mRandomSeed(kDefaultRandomSeed)
    , mNow(0)
    , mNextInfraIfDeliveryId(1)
    , mNextLogObserver(nullptr)
{
    const char *pcapFile;
    const char *replayFile;
    const char *saveLogs;

    VerifyOrQuit(sCore == nullptr);
    sCore = this;

    ClearAllBytes(mLowpanContexts);

#if OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
    Trel::ResetUdpPort();
#endif

    InitRandomSeed();

    pcapFile = getenv("OT_NEXUS_PCAP_FILE");

    if ((pcapFile != nullptr) && (pcapFile[0] != '\0'))
    {
        IgnoreError(mPcap.Open(pcapFile));
    }

    replayFile = getenv("OT_NEXUS_REPLAY_FILE");

    if ((replayFile != nullptr) && (replayFile[0] != '\0'))
    {
        IgnoreError(StartReplay(replayFile));
    }

    saveLogs = getenv("OT_NEXUS_SAVE_LOGS");

    if (saveLogs != nullptr)
    {
        static const char *kActivateStrings[] = {"1", "yes", "y", "true", "t", "on"};

        bool activate = false;

        for (const char *activateString : kActivateStrings)
        {
            if (StringMatch(saveLogs, activateString, kStringCaseInsensitiveMatch))
            {
                activate = true;
                break;
            }
        }

        mSaveNodeLogs = activate;
    }
}

void Core::InitRandomSeed(void)
{
    const char *seedEnv = getenv("OT_NEXUS_SEED");

    mRandomSeed = kDefaultRandomSeed;

    if ((seedEnv != nullptr) && (seedEnv[0] != '\0'))
    {
        if (StringMatch(seedEnv, "random", kStringCaseInsensitiveMatch))
        {
            mRandomSeed = GenerateRandomSeed();
            Log("Using random Nexus seed: %llu", static_cast<unsigned long long>(mRandomSeed));
        }
        else
        {
            VerifyOrQuit(Utils::CmdLineParser::ParseAsUint64(seedEnv, mRandomSeed) == kErrorNone,
                         "Invalid OT_NEXUS_SEED value");
        }
    }

    mPrng.Seed(mRandomSeed);
    mRadioModel.Reset(mRandomSeed);
    mInfraIfLinkModel.Seed(mRandomSeed ^ kInfraIfLinkSeedSalt);
    mInfraIfLinkModel.Reset();
}

void Core::SetRandomSeed(uint64_t aSeed)
{
    mRandomSeed = aSeed;
    mPrng.Seed(aSeed);
    mRadioModel.Reset(aSeed);
    mRadioModel.AdvanceTime(mNow);
    mInfraIfLinkModel.Seed(aSeed ^ kInfraIfLinkSeedSalt);
}

void Core::SetInfraIfLinkParams(const InfraIfLinkParams &aParams)
{
    mInfraIfLinkModel.AdvanceTime(mNow);
    mInfraIfLinkModel.SetParams(aParams);
}

void Core::SetNodeInfraIfLinkParams(uint32_t aNodeId, const InfraIfLinkParams &aParams)
{
    mInfraIfLinkModel.AdvanceTime(mNow);
    mInfraIfLinkModel.SetNodeParams(aNodeId, aParams);
}

void Core::ClearNodeInfraIfLinkParams(uint32_t aNodeId)
{
    mInfraIfLinkModel.AdvanceTime(mNow);
    mInfraIfLinkModel.ClearNodeParams(aNodeId);
}

void Core::SaveTestInfo(const char *aFilename, Node *aLeaderNode)
{
    FILE       *file = fopen(aFilename, "w");
    Node       *tail = mNodes.GetTail();
    const char *testcase;
    const char *slash;
    const char *dot;
    const char *version;
    int         testcaseLen;
    Node       *leaderNode = aLeaderNode;

    VerifyOrExit(file != nullptr);

    testcase = aFilename;
    slash    = strrchr(aFilename, '/');

    if (slash != nullptr)
    {
        testcase = slash + 1;
    }

    dot         = strrchr(testcase, '.');
    testcaseLen = (dot != nullptr) ? static_cast<int>(dot - testcase) : static_cast<int>(strlen(testcase));

    switch (otThreadGetVersion())
    {
    case OT_THREAD_VERSION_1_1:
        version = "1.1";
        break;
    case OT_THREAD_VERSION_1_2:
        version = "1.2";
        break;
    case OT_THREAD_VERSION_1_3:
        version = "1.3";
        break;
    case OT_THREAD_VERSION_1_4:
        version = "1.4";
        break;
    default:
        version = "unknown";
        break;
    }

    fprintf(file, "{\n");
    fprintf(file, "  \"testcase\": \"%.*s\",\n", testcaseLen, testcase);
    fprintf(file, "  \"pcap\": \"%s\",\n", getenv("OT_NEXUS_PCAP_FILE") ? getenv("OT_NEXUS_PCAP_FILE") : "");

    if (leaderNode == nullptr)
    {
        for (Node &node : mNodes)
        {
            if (node.Get<Mle::Mle>().IsLeader())
            {
                leaderNode = &node;
                break;
            }
        }
    }

    if (leaderNode == nullptr)
    {
        leaderNode = mNodes.GetTail();
    }

    if (leaderNode != nullptr)
    {
        NetworkKey                          networkKey;
        String<OT_NETWORK_KEY_SIZE * 2 + 1> keyString;

        leaderNode->Get<KeyManager>().GetNetworkKey(networkKey);
        keyString.AppendHexBytes(networkKey.m8, OT_NETWORK_KEY_SIZE);
        fprintf(file, "  \"network_key\": \"%s\",\n", keyString.AsCString());

        fprintf(file, "  \"network_keys\": [\n");
        for (const NetworkKey &key : mNetworkKeys)
        {
            String<OT_NETWORK_KEY_SIZE * 2 + 1> keyStr;
            keyStr.AppendHexBytes(key.m8, OT_NETWORK_KEY_SIZE);
            fprintf(file, "    \"%s\"%s\n", keyStr.AsCString(), (&key == mNetworkKeys.Back()) ? "" : ",");
        }
        fprintf(file, "  ],\n");

        if (leaderNode->Get<Mle::Mle>().IsLeader())
        {
            Ip6::Address aloc;
            leaderNode->Get<Mle::Mle>().ComposeLeaderAloc(aloc);
            fprintf(file, "  \"leader_aloc\": \"%s\",\n", aloc.ToString().AsCString());
        }
    }

    fprintf(file, "  \"topology\": {\n");
    for (Node &node : mNodes)
    {
        fprintf(file, "    \"%u\": {\"name\": \"%s\", \"version\": \"%s\"}%s\n", node.GetInstance().GetId(),
                node.GetName() ? node.GetName() : "", version, (&node == tail) ? "" : ",");
    }
    fprintf(file, "  },\n");

    fprintf(file, "  \"extaddrs\": {\n");
    for (Node &node : mNodes)
    {
        fprintf(file, "    \"%u\": \"%s\"%s\n", node.GetInstance().GetId(),
                node.Get<Mac::Mac>().GetExtAddress().ToString().AsCString(), (&node == tail) ? "" : ",");
    }
    fprintf(file, "  },\n");

    fprintf(file, "  \"ipaddrs\": {\n");
    for (Node &node : mNodes)
    {
        bool first = true;

        fprintf(file, "    \"%u\": [\n", node.GetInstance().GetId());

        for (const Ip6::Netif::UnicastAddress &addr : node.Get<Ip6::Netif>().GetUnicastAddresses())
        {
            fprintf(file, "%s      \"%s\"", first ? "" : ",\n", addr.GetAddress().ToString().AsCString());
            first = false;
        }

        for (const Ip6::Address &infraAddr : node.mInfraIf.GetAddresses())
        {
            fprintf(file, "%s      \"%s\"", first ? "" : ",\n", infraAddr.ToString().AsCString());
            first = false;
        }

        fprintf(file, "\n    ]%s\n", (&node == tail) ? "" : ",");
    }
    fprintf(file, "  },\n");

    fprintf(file, "  \"ethaddrs\": {\n");
    for (Node &node : mNodes)
    {
        InfraIf::LinkLayerAddress mac;

        node.mInfraIf.GetLinkLayerAddress(mac);
        fprintf(file, "    \"%u\": \"%s\"%s\n", node.GetInstance().GetId(), mac.ToString().AsCString(),
                (&node == tail) ? "" : ",");
    }
    fprintf(file, "  },\n");

    fprintf(file, "  \"rloc16s\": {\n");
    for (Node &node : mNodes)
    {
        fprintf(file, "    \"%u\": \"0x%04x\"%s\n", node.GetInstance().GetId(), node.Get<Mle::Mle>().GetRloc16(),
                (&node == tail) ? "" : ",");
    }
    fprintf(file, "  },\n");

    fprintf(file, "  \"mleids\": {\n");
    for (Node &node : mNodes)
    {
        fprintf(file, "    \"%u\": \"%s\"%s\n", node.GetInstance().GetId(),
                node.Get<Mle::Mle>().GetMeshLocalEid().ToString().AsCString(), (&node == tail) ? "" : ",");
    }
    fprintf(file, "  },\n");

    fprintf(file, "  \"rlocs\": {\n");
    for (Node &node : mNodes)
    {
        fprintf(file, "    \"%u\": \"%s\"%s\n", node.GetInstance().GetId(),
                node.Get<Mle::Mle>().GetMeshLocalRloc().ToString().AsCString(), (&node == tail) ? "" : ",");
    }
    fprintf(file, "  },\n");

    fprintf(file, "  \"channels\": {\n");
    for (Node &node : mNodes)
    {
        fprintf(file, "    \"%u\": %u%s\n", node.GetInstance().GetId(), node.Get<Mac::Mac>().GetPanChannel(),
                (&node == tail) ? "" : ",");
    }
    fprintf(file, "  },\n");

    fprintf(file, "  \"trel_udp_ports\": {\n");
    for (Node &node : mNodes)
    {
#if OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
        fprintf(file, "    \"%u\": %u%s\n", node.GetInstance().GetId(), node.mTrel.mUdpPort,
                (&node == tail) ? "" : ",");
#else
        fprintf(file, "    \"%u\": 0%s\n", node.GetInstance().GetId(), (&node == tail) ? "" : ",");
#endif
    }
    fprintf(file, "  },\n");

    for (Node &node : mNodes)
    {
        UpdateLowpanContexts(node);
    }

    fprintf(file, "  \"lowpan_contexts\": {\n");
    {
        bool first = true;

        for (uint8_t cid = 1; cid < GetArrayLength(mLowpanContexts); cid++)
        {
            const Ip6::Prefix &prefix = mLowpanContexts[cid];

            if (prefix.GetLength() == 0)
            {
                continue;
            }

            fprintf(file, "%s    \"%u\": \"%s\"", first ? "" : ",\n", cid, prefix.ToString().AsCString());
            first = false;
        }

        if (!first)
        {
            fprintf(file, "\n");
        }
    }
    fprintf(file, "  },\n");

    fprintf(file, "  \"extra_vars\": {\n");
    if (leaderNode != nullptr)
    {
        Ip6::Prefix prefix;

        prefix.InitFrom(leaderNode->Get<Mle::Mle>().GetMeshLocalPrefix());
        fprintf(file, "    \"mesh_local_prefix\": \"%s\"%s\n", prefix.ToString().AsCString(),
                mTestVars.IsEmpty() ? "" : ",");
    }
    for (const TestVar &var : mTestVars)
    {
        fprintf(file, "    \"%s\": \"%s\"%s\n", var.mName.AsCString(), var.mValue.AsCString(),
                (&var == mTestVars.Back()) ? "" : ",");
    }
    fprintf(file, "  }\n");

    fprintf(file, "}\n");

exit:
    if (file != nullptr)
    {
        fclose(file);
    }
}

void Core::AddNetworkKey(const NetworkKey &aKey) { SuccessOrQuit(mNetworkKeys.PushBack(aKey)); }

void Core::UpdateLowpanContexts(Node &aNode)
{
    NetworkData::Iterator          iterator = NetworkData::kIteratorInit;
    NetworkData::LowpanContextInfo contextInfo;

    while (aNode.Get<NetworkData::Leader>().GetNext(iterator, contextInfo) == kErrorNone)
    {
        if ((contextInfo.mContextId >= 1) && (contextInfo.mContextId < GetArrayLength(mLowpanContexts)))
        {
            mLowpanContexts[contextInfo.mContextId] = AsConst(contextInfo).GetPrefix();
        }
    }
}

Core::TestVar &Core::NewTestVar(const char *aName)
{
    TestVar *var = mTestVars.PushBack();

    VerifyOrQuit(var != nullptr);
    var->mName.Clear().Append("%s", aName);
    var->mValue.Clear();

    return *var;
}

void Core::AddTestVar(const char *aName, const char *aValue) { NewTestVar(aName).mValue.Append("%s", aValue); }

void Core::AddTestVar(const char *aName, uint32_t aUintValue)
{
    NewTestVar(aName).mValue.Append("%lu", ToUlong(aUintValue));
}

void Core::AddOmrPrefixTestVar(const char *aName, Node &aNode)
{
#if OPENTHREAD_CONFIG_BORDER_ROUTING_ENABLE
    BorderRouter::RoutingManager &routingManager = aNode.Get<BorderRouter::RoutingManager>();
    Ip6::Prefix                   omrPrefix;
    BorderRouter::RoutePreference preference;
    String<17>                    omrPrefixString;

    if (routingManager.GetFavoredOmrPrefix(omrPrefix, preference) != kErrorNone)
    {
        SuccessOrQuit(routingManager.GetOmrPrefix(omrPrefix));
    }

    omrPrefixString.AppendHexBytes(omrPrefix.GetBytes(), 8);
    AddTestVar(aName, omrPrefixString.AsCString());
#else
    OT_UNUSED_VARIABLE(aName);
    OT_UNUSED_VARIABLE(aNode);
#endif
}

void Core::DestroyAllNodes(void)
{
    while (!mNodes.IsEmpty())
    {
        Node *node = mNodes.GetHead();

        node->mPowered = false;
        UpdateActiveInstance(&node->GetInstance());
        node->mInfraIf.Reset();
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
        node->mTcp.Reset();
#endif
        node->mRadio.CancelScheduledTx();
        node->mRadio.CancelEnergyScan();
        node->mRadio.CancelTimedTx();
        node->mRadio.mAckSelfNodeId   = kInvalidNodeId;
        node->mRadio.mPendingAckCount = 0;
        node->mRadio.mAckOnAirCount   = 0;
        mNodes.Pop();
    }

    UpdateActiveInstance(nullptr);
}

Core::~Core(void)
{
    StopReplay();

    mImpairment.Reset(mScheduler);
    mScheduler.Clear();
    mPendingInfraIfDeliveries.clear();
    mInfraIfLinkModel.Reset();
    mPendingActionNodes.clear();
    mPendingExternalInfraIfNodes.clear();
    mPendingThreadIp6Rx.clear();
    mExternalNodes.clear();
    mNodesById.clear();
#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    mNodesByExtAddr.clear();
#endif
    mSpatialIndex.Clear();
    mTxCandidates.clear();

    DestroyAllNodes();
    sCore = nullptr;
}

void Core::RemoveObserver(Observer &aObserver)
{
    if (mNextLogObserver == &aObserver)
    {
        mNextLogObserver = aObserver.GetNext();
    }

    IgnoreError(mObservers.Remove(aObserver));
}

void Core::NotifyHeartbeat(void)
{
    for (Observer &observer : mObservers)
    {
        observer.OnHeartbeat(mNow);
    }
}

void Core::NotifyDumpState(void)
{
    for (Observer &observer : mObservers)
    {
        observer.DumpState();
    }
}

Error Core::StartReplay(const char *aFilename)
{
    Error error;

#ifndef __EMSCRIPTEN__
    VerifyOrExit((aFilename != nullptr) && (aFilename[0] != '\0'), error = kErrorInvalidArgs);
#endif

    RemoveObserver(mReplay);
    SuccessOrExit(error = mReplay.Open(aFilename));

    AddObserver(mReplay);
    mReplay.DumpState();

    if (!mReplay.IsOpen())
    {
        RemoveObserver(mReplay);
        error = kErrorFailed;
    }

exit:
    return error;
}

void Core::StopReplay(void)
{
    RemoveObserver(mReplay);
    mReplay.Close();
}

void Core::NotifyNodeStateChanged(Node &aNode)
{
    if (aNode.IsPowered())
    {
        mKpiTracker.RecordRoleObservation(aNode.GetId(), MapEnum(aNode.Get<Mle::Mle>().GetRole()));
    }

    NotifyObserversNodeStateChanged(aNode);
}

void Core::NotifyObserversNodeStateChanged(Node &aNode)
{
    for (Observer &observer : mObservers)
    {
        observer.OnNodeStateChanged(&aNode);
    }
}

void Core::NotifyLogOutput(uint32_t aNodeId, otLogLevel aLogLevel, const char *aLogLine)
{
    VerifyOrExit((aLogLine != nullptr) && !mNotifyingLogOutput && !mObservers.IsEmpty());

    mNotifyingLogOutput = true;

    for (Observer *observer = mObservers.GetHead(); observer != nullptr; observer = mNextLogObserver)
    {
        mNextLogObserver = observer->GetNext();
        observer->OnLogOutput(aNodeId, aLogLevel, aLogLine);
    }

    mNextLogObserver    = nullptr;
    mNotifyingLogOutput = false;

exit:
    return;
}

void Core::SetNodeEnabled(uint32_t aNodeId, bool aEnabled)
{
    Node *node = FindNodeById(aNodeId);

    if ((node != nullptr) && node->IsPowered())
    {
        Log("Core::SetNodeEnabled: Node %u found. Setting Thread enabled=%d", aNodeId, aEnabled);

        if (!aEnabled)
        {
            node->Get<ThreadNetif>().Down();
            node->Get<Mle::Mle>().Stop();
        }
        else
        {
            node->Get<ThreadNetif>().Up();
            SuccessOrQuit(node->Get<Mle::Mle>().Start());
        }
    }
}

Error Core::SetNodePowered(uint32_t aNodeId, bool aPowered)
{
    Error error = kErrorNone;
    Node *node  = FindNodeById(aNodeId);

    VerifyOrExit(node != nullptr, error = kErrorNotFound);
    node->SetPowered(aPowered);

exit:
    return error;
}

Node *Core::FindNodeById(uint32_t aNodeId)
{
    auto it = mNodesById.find(aNodeId);

    return (it != mNodesById.end()) ? it->second : nullptr;
}

bool Core::FindRadioEndpoint(uint32_t aNodeId, RadioEndpoint &aOutEndpoint) const
{
    bool found = false;
    auto it    = mNodesById.find(aNodeId);

    if (it != mNodesById.end())
    {
        aOutEndpoint = RadioEndpoint::FromNode(*it->second);
        ExitNow(found = true);
    }

    if (!mExternalNodes.empty())
    {
        const ExternalNode *extNode = FindExternalNodeById(aNodeId);

        if (extNode != nullptr)
        {
            aOutEndpoint = extNode->ToRadioEndpoint();
            found        = true;
        }
    }

exit:
    return found;
}

bool Core::IsInstantTxContextValid(const InstantTxGuard &aGuard) const
{
    return aGuard.mIsExternal
               ? IsExternalTxContextValid(aGuard.mNodeId, aGuard.mToken, ExternalNode::kTxInstantActive)
               : IsRadioTxContextValid(aGuard.mNodeId, aGuard.mToken, aGuard.mRadioDisableCount, aGuard.mTxType);
}

bool Core::IsRadioTxContextValid(uint32_t      aTxNodeId,
                                 uint64_t      aTxResetCount,
                                 uint64_t      aTxRadioDisableCount,
                                 Radio::TxType aTxType) const
{
    bool valid = false;
    auto it    = mNodesById.find(aTxNodeId);

    VerifyOrExit(it != mNodesById.end());

    {
        const Node &node = *it->second;

        VerifyOrExit(node.IsPowered() && (node.GetResetCount() == aTxResetCount) &&
                     (node.mRadio.mDisableCount == aTxRadioDisableCount));
        VerifyOrExit((aTxType == Radio::kRegularTx) ? (node.mRadio.mState == Radio::kStateTransmit)
                                                    : (node.mRadio.mState != Radio::kStateDisabled));
    }

    valid = true;

exit:
    return valid;
}

Node *Core::FindNodeByExtAddress(const Mac::ExtAddress &aExtAddress)
{
#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    auto it = mNodesByExtAddr.find(BigEndian::ReadUint64(aExtAddress.m8));

    return (it != mNodesByExtAddr.end()) ? it->second : nullptr;
#else
    return mNodes.FindMatching(aExtAddress);
#endif
}

#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
void Core::UpdateNodeExtAddress(Node &aNode, const Mac::ExtAddress &aExtAddress)
{
    uint64_t key = BigEndian::ReadUint64(aExtAddress.m8);

    VerifyOrExit(!aNode.mHasIndexedExtAddr || (aNode.mIndexedExtAddr != key));

    RemoveNodeExtAddress(aNode);

    mNodesByExtAddr.emplace(key, &aNode);
    aNode.mIndexedExtAddr    = key;
    aNode.mHasIndexedExtAddr = true;

exit:
    return;
}

void Core::RemoveNodeExtAddress(Node &aNode)
{
    VerifyOrExit(aNode.mHasIndexedExtAddr);

    {
        auto range = mNodesByExtAddr.equal_range(aNode.mIndexedExtAddr);

        for (auto it = range.first; it != range.second; ++it)
        {
            if (it->second == &aNode)
            {
                mNodesByExtAddr.erase(it);
                break;
            }
        }
    }

    aNode.mHasIndexedExtAddr = false;

exit:
    return;
}
#endif // OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE

void Core::UpdateNodePosition(const Node &aNode)
{
    mSpatialIndex.Upsert(aNode.GetId(),
                         Position{static_cast<double>(aNode.GetPositionX()), static_cast<double>(aNode.GetPositionY()),
                                  static_cast<double>(aNode.GetPositionZ())});
}

bool Core::IsValidNodeId(uint32_t aNodeId) { return (aNodeId != kBroadcastNodeId) && (aNodeId != kInvalidNodeId); }

uint32_t Core::NextValidNodeId(uint32_t aNodeId)
{
    do
    {
        aNodeId++;
    } while (!IsValidNodeId(aNodeId));

    return aNodeId;
}

Node &Core::CreateNodeInternal(uint32_t aNodeId)
{
    Node *node;

    node = Node::Allocate();
    VerifyOrQuit(node != nullptr);

    node->GetInstance().SetId(aNodeId);
    node->mInstanceToken = mNextNodeInstanceToken++;
    node->mKeyRefIndex   = mNextKeyRefIndex++;
    node->SetKeyRefOffset();

    if (mSaveNodeLogs)
    {
        node->mLogging.Init(node->GetId());
    }

    node->mInfraIf.AfterInit();

    node->mMdns.Init(*node);
#if OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
    node->mTrel.Init(*node);
#endif

    mNodes.Push(*node);
    mNodesById[node->GetId()] = node;
    UpdateNodePosition(*node);

    node->GetInstance().AfterInit();

    node->Get<Ip6::Ip6>().SetReceiveCallback(Node::HandleIp6Receive, node);
    SyncThreadIp6RxHook(*node);

    node->Get<NeighborTable>().RegisterCallback(&Core::HandleNeighborTableChanged);
    SuccessOrQuit(node->Get<Notifier>().RegisterCallback(&Core::HandleStateChanged, node));

    NotifyNodeStateChanged(*node);

    return *node;
}

bool Core::HasNodeId(uint32_t aNodeId) const
{
    return (mNodesById.find(aNodeId) != mNodesById.end()) || (mExternalNodes.find(aNodeId) != mExternalNodes.end());
}

Error Core::AllocateNodeId(uint32_t &aOutNodeId)
{
    Error    error   = kErrorNone;
    uint32_t startId = mCurNodeId;
    uint32_t nodeId  = mCurNodeId;

    while (!IsValidNodeId(nodeId) || HasNodeId(nodeId))
    {
        nodeId++;
        VerifyOrExit(nodeId != startId, error = kErrorNoBufs);
    }

    mCurNodeId = NextValidNodeId(nodeId);
    aOutNodeId = nodeId;

exit:
    return error;
}

Node &Core::CreateNode(void)
{
    uint32_t nodeId;

    SuccessOrQuit(AllocateNodeId(nodeId));

    return CreateNodeInternal(nodeId);
}

Error Core::CreateNodeWithId(uint32_t aNodeId, Node *&aOutNode)
{
    Error error = kErrorNone;

    aOutNode = nullptr;

    VerifyOrExit(IsValidNodeId(aNodeId), error = kErrorInvalidArgs);
    VerifyOrExit(!HasNodeId(aNodeId), error = kErrorAlready);

    if (aNodeId >= mCurNodeId)
    {
        mCurNodeId = NextValidNodeId(aNodeId);
    }

    aOutNode = &CreateNodeInternal(aNodeId);

exit:
    return error;
}

Error Core::RemoveNode(uint32_t aNodeId)
{
    Error error = kErrorNone;
    Node *node  = FindNodeById(aNodeId);

    VerifyOrExit(node != nullptr, error = kErrorNotFound);

    node->mPowered = false;

    mNodesById.erase(aNodeId);
#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    RemoveNodeExtAddress(*node);
#endif
    mSpatialIndex.Remove(aNodeId);
    mInfraIfLinkModel.RemoveNode(aNodeId);
    CancelPendingInfraIfDeliveriesForTarget(aNodeId);

    UpdateActiveInstance(&node->GetInstance());
    node->mInfraIf.Reset();
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    node->mTcp.Reset();
#endif
    node->mAlarmMilli.Reset();
    node->mAlarmMicro.Reset();
    node->mRadio.CancelScheduledTx();
    node->mRadio.CancelEnergyScan();
    node->mRadio.CancelTimedTx();
    node->mRadio.CancelPendingAcks();
    node->mPendingTasklet = false;
    ClearPendingAction(*node);
    CancelImpairmentEventsForNode(aNodeId);

    VerifyOrQuit(mNodes.RemoveAndFree(*node));
    UpdateActiveInstance(nullptr);

    for (Observer &observer : mObservers)
    {
        observer.OnNodeRemoved(aNodeId);
    }

exit:
    return error;
}

void Core::HandleNeighborTableChanged(otNeighborTableEvent aEvent, const otNeighborTableEntryInfo *aInfo)
{
    NeighborTable::Event event = static_cast<NeighborTable::Event>(aEvent);

    Core    &core     = Core::Get();
    uint32_t srcId    = 0;
    uint32_t dstId    = 0;
    bool     foundSrc = false;
    bool     foundDst = false;
    bool     isActive;

    const Mac::ExtAddress *extAddr = nullptr;

    VerifyOrExit(!core.mObservers.IsEmpty());

    Log("HandleNeighborTableChanged: Event %d", event);

    {
        Node &srcNode = Node::From(aInfo->mInstance);

        srcId    = srcNode.GetId();
        foundSrc = true;
    }

    switch (event)
    {
    case NeighborTable::kChildAdded:
    case NeighborTable::kChildRemoved:
        extAddr  = &AsCoreType(&aInfo->mInfo.mChild.mExtAddress);
        isActive = (event == NeighborTable::kChildAdded);

        if (event == NeighborTable::kChildRemoved)
        {
            Instance &instance = *static_cast<Instance *>(aInfo->mInstance);

            if (instance.Get<RouterTable>().FindRouter(*extAddr, Router::kInStateValid) != nullptr)
            {
                Log("Suppressing CHILD_REMOVED event because neighbor is a valid router");
                ExitNow();
            }
        }
        break;

    case NeighborTable::kRouterAdded:
    case NeighborTable::kRouterRemoved:
        extAddr  = &AsCoreType(&aInfo->mInfo.mRouter.mExtAddress);
        isActive = (event == NeighborTable::kRouterAdded);
        break;

    default:
        break;
    }

    if (extAddr != nullptr)
    {
        Node *node = core.FindNodeByExtAddress(*extAddr);

        if (node != nullptr)
        {
            dstId    = node->GetInstance().GetId();
            foundDst = true;
        }
    }

    if (foundSrc && foundDst)
    {
        for (Observer &observer : core.mObservers)
        {
            observer.OnLinkUpdate(srcId, dstId, isActive);
        }
    }
    else
    {
        Log("HandleNeighborTableChanged: Failed to find srcId or dstId. foundSrc: %d, foundDst: %d", foundSrc,
            foundDst);
    }

exit:
    return;
}

void Core::HandleStateChanged(otChangedFlags aFlags, void *aContext)
{
    Core &core = Core::Get();
    Node *node = static_cast<Node *>(aContext);

    if (node != nullptr)
    {
        if ((aFlags & OT_CHANGED_THREAD_NETDATA) != 0)
        {
            core.UpdateLowpanContexts(*node);
        }

        if (node->IsPowered())
        {
            core.mKpiTracker.RecordRoleObservation(node->GetId(), MapEnum(node->Get<Mle::Mle>().GetRole()));
        }
    }

    VerifyOrExit(!core.mObservers.IsEmpty() && node != nullptr);

    for (Observer &observer : core.mObservers)
    {
        observer.OnNodeStateChanged(node);
    }

    // Decoupled from flags to capture SED parent changes
    switch (node->Get<Mle::Mle>().GetRole())
    {
    case Mle::kRoleChild:
    {
        Router::Info parentInfo;

        if (node->Get<Mle::Mle>().GetParentInfo(parentInfo) == kErrorNone)
        {
            uint32_t srcId  = node->GetInstance().GetId();
            uint32_t dstId  = 0xffff;
            Node    *rxNode = core.FindNodeByExtAddress(AsCoreType(&parentInfo.mExtAddress));

            if (rxNode != nullptr)
            {
                dstId = rxNode->GetInstance().GetId();
            }

            if (dstId != 0xffff && dstId != node->GetLastParentId())
            {
                if (node->GetLastParentId() != 0xffff)
                {
                    for (Observer &observer : core.mObservers)
                    {
                        observer.OnLinkUpdate(srcId, node->GetLastParentId(), false);
                    }
                }
                node->SetLastParentId(dstId);
                for (Observer &observer : core.mObservers)
                {
                    observer.OnLinkUpdate(srcId, dstId, true);
                }
            }
        }
        break;
    }
    case Mle::kRoleDetached:
    {
        uint32_t srcId = node->GetInstance().GetId();

        for (Node &rxNode : core.mNodes)
        {
            if (&rxNode == node)
            {
                continue;
            }

            if (node->Get<NeighborTable>().FindNeighbor(rxNode.Get<Mac::Mac>().GetExtAddress(),
                                                        Neighbor::kInStateValid) != nullptr)
            {
                uint32_t dstId = rxNode.GetInstance().GetId();

                for (Observer &observer : core.mObservers)
                {
                    observer.OnLinkUpdate(srcId, dstId, false);
                    observer.OnLinkUpdate(dstId, srcId, false);
                }
            }
        }

        if (node->GetLastParentId() != 0xffff)
        {
            for (Observer &observer : core.mObservers)
            {
                observer.OnLinkUpdate(srcId, node->GetLastParentId(), false);
            }
            node->SetLastParentId(0xffff);
        }
        break;
    }
    case Mle::kRoleRouter:
    case Mle::kRoleLeader:
        node->SetLastParentId(0xffff);
        break;

    default:
        break;
    }

exit:
    return;
}

void Core::ScheduleAlarmMilli(Node &aNode)
{
    Alarm   &alarm = aNode.mAlarmMilli;
    uint64_t alarmTime;

    if (alarm.mEventId != Scheduler::kInvalidEventId)
    {
        mScheduler.Cancel(alarm.mEventId);
        alarm.mEventId = Scheduler::kInvalidEventId;
    }

    VerifyOrExit(aNode.IsPowered() && alarm.mScheduled);

    if (GetNow() >= alarm.mAlarmTime)
    {
        alarmTime = mNow;
    }
    else
    {
        uint64_t alarmMs = (mNow / 1000u) + static_cast<uint64_t>(alarm.mAlarmTime - GetNow());

        VerifyOrExit(alarmMs <= (NumericLimits<uint64_t>::kMax / 1000u));
        alarmTime = alarmMs * 1000u;
    }

    alarm.mEventId = mScheduler.ScheduleAt(alarmTime, HandleAlarmMilli, &aNode);

exit:
    return;
}

void Core::ScheduleAlarmMicro(Node &aNode)
{
    Alarm   &alarm = aNode.mAlarmMicro;
    uint64_t alarmTime;

    if (alarm.mEventId != Scheduler::kInvalidEventId)
    {
        mScheduler.Cancel(alarm.mEventId);
        alarm.mEventId = Scheduler::kInvalidEventId;
    }

    VerifyOrExit(aNode.IsPowered() && alarm.mScheduled);

    if (GetNowMicro() >= alarm.mAlarmTime)
    {
        alarmTime = mNow;
    }
    else
    {
        uint64_t deltaUs = static_cast<uint64_t>(alarm.mAlarmTime - GetNowMicro());

        VerifyOrExit(CanAddSafely(mNow, deltaUs));
        alarmTime = mNow + deltaUs;
    }

    alarm.mEventId = mScheduler.ScheduleAt(alarmTime, HandleAlarmMicro, &aNode);

exit:
    return;
}

void Core::ScheduleRadioTx(Node &aNode)
{
    Radio   &radio = aNode.mRadio;
    uint64_t txTime;

    if (radio.mScheduledTxEventId != Scheduler::kInvalidEventId)
    {
        mScheduler.Cancel(radio.mScheduledTxEventId);
        radio.mScheduledTxEventId = Scheduler::kInvalidEventId;
    }

    VerifyOrExit(aNode.IsPowered() && radio.mScheduledTxPending);

    txTime = radio.mScheduledTxTime;

    if (mRadioModel.IsTimedMode() && radio.mScheduledTxFrame.mInfo.mTxInfo.mCsmaCaEnabled)
    {
        txTime = (txTime >= Radio::kCcaDurationUs) ? Max(txTime - Radio::kCcaDurationUs, mNow) : mNow;
    }
    else
    {
        txTime = Max(txTime, mNow);
    }

    radio.mScheduledTxEventId = mScheduler.ScheduleAt(txTime, HandleScheduledTx, &aNode);

exit:
    return;
}

void Core::ScheduleEnergyScan(Node &aNode, uint16_t aScanDuration)
{
    Radio   &radio = aNode.mRadio;
    uint64_t endTime;

    if (radio.mEnergyScanEventId != Scheduler::kInvalidEventId)
    {
        mScheduler.Cancel(radio.mEnergyScanEventId);
        radio.mEnergyScanEventId = Scheduler::kInvalidEventId;
    }

    VerifyOrExit(aNode.IsPowered() && radio.mEnergyScanning);

    endTime                  = mNow + (static_cast<uint64_t>(aScanDuration) * 1000u);
    radio.mEnergyScanEventId = mScheduler.ScheduleAt(endTime, HandleEnergyScanDone, &aNode);

exit:
    return;
}

void Core::MarkPendingAction(Node &aNode)
{
    VerifyOrExit(aNode.IsPowered() && !aNode.mHasPendingAction);

    aNode.mHasPendingAction = true;
    mPendingActionNodes.push_back(&aNode);

exit:
    return;
}

void Core::SetInfraIfImpairmentHook(InfraIfImpairmentHook aHook, void *aContext)
{
    mImpairment.SetInfraIfHook(aHook, aContext);
}

void Core::SetRadioImpairmentHook(RadioImpairmentHook aHook, void *aContext)
{
    mImpairment.SetRadioHook(aHook, aContext);
}

void Core::SetThreadIp6ImpairmentHook(ThreadIp6ImpairmentHook aHook, void *aContext)
{
    mImpairment.SetThreadIp6Hook(aHook, aContext);

    for (Node &node : mNodes)
    {
        SyncThreadIp6RxHook(node);
    }
}

void Core::SyncThreadIp6RxHook(Node &aNode)
{
#if OPENTHREAD_CONFIG_IP6_TESTING_API_ENABLE
    if (mImpairment.HasThreadIp6Hook())
    {
        aNode.Get<Ip6::Ip6>().SetThreadNetifRxHook(&Core::HandleThreadIp6Rx, &aNode);
    }
    else
    {
        aNode.Get<Ip6::Ip6>().SetThreadNetifRxHook(nullptr, nullptr);
    }
#else
    OT_UNUSED_VARIABLE(aNode);
#endif
}

void Core::CancelImpairmentEventsForNode(uint32_t aNodeId)
{
    mImpairment.CancelForNode(mScheduler, aNodeId);
    mPendingThreadIp6Rx.erase(
        std::remove_if(mPendingThreadIp6Rx.begin(), mPendingThreadIp6Rx.end(),
                       [aNodeId](const PendingThreadIp6Rx &aItem) { return aItem.mDelivery.mRxNodeId == aNodeId; }),
        mPendingThreadIp6Rx.end());
}

void Core::ClearPendingAction(Node &aNode)
{
    VerifyOrExit(aNode.mHasPendingAction);

    aNode.mHasPendingAction = false;
    mPendingActionNodes.erase(std::remove(mPendingActionNodes.begin(), mPendingActionNodes.end(), &aNode),
                              mPendingActionNodes.end());

exit:
    return;
}

bool Core::IsUiConnected(void) const
{
    bool connected = false;

    for (const Observer &observer : mObservers)
    {
        if (observer.IsConnected())
        {
            connected = true;
            break;
        }
    }

    return connected;
}

void Core::Reset(void)
{
    mResetCount++;
    mImpairment.Reset(mScheduler);
    mScheduler.Clear();
    mPendingInfraIfDeliveries.clear();
    mNextInfraIfDeliveryId = 1;
    mPendingActionNodes.clear();
    mPendingExternalInfraIfNodes.clear();
    mPendingThreadIp6Rx.clear();
    mExternalNodes.clear();
    mNodesById.clear();
#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    mNodesByExtAddr.clear();
#endif
    mSpatialIndex.Clear();
    mTxCandidates.clear();

    DestroyAllNodes();

    mNetworkKeys.Clear();
    mTestVars.Clear();
    ClearAllBytes(mLowpanContexts);
#if OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
    Trel::ResetUdpPort();
#endif
    mCurNodeId                 = 0;
    mNextExternalInstanceToken = 1;
    mNextExternalTxToken       = 1;
    mNextKeyRefIndex           = 0;
    mNow                       = 0;
    mPrng.Seed(mRandomSeed);
    mRadioModel.Reset(mRandomSeed);
    mKpiTracker.Reset();
    mInfraIfLinkModel.Seed(mRandomSeed ^ kInfraIfLinkSeedSalt);
    mInfraIfLinkModel.Reset();

    for (Observer &observer : mObservers)
    {
        observer.OnClearEvents();
    }
}

Error Core::SetStartTimeUs(uint64_t aStartTimeUs)
{
    Error    error = kErrorNone;
    uint64_t nextEventTime;

    VerifyOrExit(mNodes.IsEmpty() && mExternalNodes.empty(), error = kErrorInvalidState);
    VerifyOrExit(!mScheduler.GetNextEventTimeUs(nextEventTime), error = kErrorInvalidState);

    mNow = aStartTimeUs;
    mRadioModel.Reset(mRandomSeed);
    mRadioModel.AdvanceTime(mNow);

    for (Observer &observer : mObservers)
    {
        observer.OnClearEvents();
    }

exit:
    return error;
}

void Core::AdvanceTime(uint32_t aDuration) { AdvanceTimeUs(static_cast<uint64_t>(aDuration) * 1000u); }

void Core::AdvanceTimeUs(uint64_t aDurationUs)
{
    uint64_t resetCount = mResetCount;
    uint64_t targetTime = AddSafely(mNow, aDurationUs);
    uint64_t nextEventTime;

    mRadioModel.AdvanceTime(mNow);
    mInfraIfLinkModel.AdvanceTime(mNow);
    ProcessPendingActions();
    VerifyOrExit(mResetCount == resetCount);

    while (mScheduler.GetNextEventTimeUs(nextEventTime) && (nextEventTime <= targetTime))
    {
        uint64_t eventTime = Max(mNow, nextEventTime);

        mRadioModel.AdvanceTime(eventTime);
        mInfraIfLinkModel.AdvanceTime(eventTime);
        VerifyOrQuit(mScheduler.DispatchNext(targetTime, mNow));
        VerifyOrExit(mResetCount == resetCount);
        ProcessPendingActions();
        VerifyOrExit(mResetCount == resetCount);
    }

    mNow = targetTime;
    mRadioModel.AdvanceTime(mNow);
    mInfraIfLinkModel.AdvanceTime(mNow);

exit:
    return;
}

void Core::ProcessPendingActions(void)
{
    uint64_t resetCount = mResetCount;

    while (!mPendingThreadIp6Rx.empty() || !mPendingActionNodes.empty() || !mPendingExternalInfraIfNodes.empty())
    {
        if (!mPendingThreadIp6Rx.empty())
        {
            ProcessPendingThreadIp6Rx();
            VerifyOrExit(mResetCount == resetCount);
            continue;
        }

        if (!mPendingActionNodes.empty())
        {
            Node *node = mPendingActionNodes.front();

            mPendingActionNodes.pop_front();
            node->mHasPendingAction = false;
            ProcessPendingActions(*node);
            VerifyOrExit(mResetCount == resetCount);
            continue;
        }

        if (!mPendingExternalInfraIfNodes.empty())
        {
            uint32_t extNodeId = mPendingExternalInfraIfNodes.front();

            mPendingExternalInfraIfNodes.pop_front();
            ProcessExternalInfraIf(extNodeId);
            VerifyOrExit(mResetCount == resetCount);
        }
    }

exit:
    return;
}

Error Core::HandleThreadIp6Rx(Message &aMessage, void *aContext)
{
    return Core::Get().HandleThreadIp6Rx(*static_cast<Node *>(aContext), aMessage);
}

Error Core::HandleThreadIp6Rx(Node &aRxNode, Message &aMessage)
{
    Error              error = kErrorNone;
    PendingThreadIp6Rx pending;
    uint16_t           length;

    VerifyOrExit(mImpairment.HasThreadIp6Hook());

    length = aMessage.GetLength();

    pending.mRxInstanceToken               = aRxNode.GetInstanceToken();
    pending.mRxResetCount                  = aRxNode.GetResetCount();
    pending.mDelivery.mRxNodeId            = aRxNode.GetId();
    pending.mDelivery.mLinkSecurityEnabled = aMessage.IsLinkSecurityEnabled();
    pending.mDelivery.mMulticastLoop       = aMessage.GetMulticastLoop();
    pending.mDelivery.mPriority            = aMessage.GetPriority();
    pending.mDelivery.mHasLinkInfo         = (aMessage.GetLinkInfo(pending.mDelivery.mLinkInfo) == kErrorNone);
#if OPENTHREAD_CONFIG_MULTI_RADIO
    pending.mDelivery.mIsRadioTypeSet = aMessage.IsRadioTypeSet();
#endif
    pending.mDelivery.mPacket.resize(length);

    if (length > 0)
    {
        VerifyOrQuit(aMessage.ReadBytes(0, pending.mDelivery.mPacket.data(), length) == length);
    }

    mPendingThreadIp6Rx.push_back(std::move(pending));
    error = kErrorDrop;

exit:
    return error;
}

void Core::ProcessPendingThreadIp6Rx(void)
{
    PendingThreadIp6Rx  pending    = std::move(mPendingThreadIp6Rx.front());
    uint64_t            resetCount = mResetCount;
    Node               *rxNode;
    ThreadIp6PacketInfo info;
    PacketAction        action;

    mPendingThreadIp6Rx.pop_front();

    rxNode = FindNodeById(pending.mDelivery.mRxNodeId);
    VerifyOrExit((rxNode != nullptr) && rxNode->IsPowered() &&
                 (rxNode->GetInstanceToken() == pending.mRxInstanceToken) &&
                 (rxNode->GetResetCount() == pending.mRxResetCount));

    info.mRxNodeId = pending.mDelivery.mRxNodeId;

    mImpairment.InvokeThreadIp6Hook(info, pending.mDelivery.mPacket, action);

    VerifyOrExit(mResetCount == resetCount);

    rxNode = FindNodeById(pending.mDelivery.mRxNodeId);
    VerifyOrExit((rxNode != nullptr) && rxNode->IsPowered() &&
                 (rxNode->GetInstanceToken() == pending.mRxInstanceToken) &&
                 (rxNode->GetResetCount() == pending.mRxResetCount));

    if (action.mDrop || pending.mDelivery.mPacket.empty() ||
        (pending.mDelivery.mPacket.size() > NumericLimits<uint16_t>::kMax))
    {
        ExitNow();
    }

    if (action.mDelayUs == 0)
    {
        if (action.mDuplicate && (action.mDuplicateDelayUs > 0))
        {
            mImpairment.ScheduleThreadIp6Delivery(
                mScheduler, PacketImpairment::AddDelayUs(mNow, action.mDuplicateDelayUs), pending.mDelivery);
        }

        DeliverThreadIp6Packet(pending.mDelivery);

        if (action.mDuplicate && (action.mDuplicateDelayUs == 0))
        {
            VerifyOrExit(mResetCount == resetCount);

            rxNode = FindNodeById(pending.mDelivery.mRxNodeId);
            VerifyOrExit((rxNode != nullptr) && rxNode->IsPowered() &&
                         (rxNode->GetInstanceToken() == pending.mRxInstanceToken) &&
                         (rxNode->GetResetCount() == pending.mRxResetCount));

            DeliverThreadIp6Packet(pending.mDelivery);
        }
    }
    else
    {
        uint64_t primaryTimeUs = PacketImpairment::AddDelayUs(mNow, action.mDelayUs);

        if (action.mDuplicate)
        {
            uint64_t dupTimeUs = PacketImpairment::AddDelayUs(primaryTimeUs, action.mDuplicateDelayUs);

            mImpairment.ScheduleThreadIp6Delivery(mScheduler, primaryTimeUs, pending.mDelivery);
            mImpairment.ScheduleThreadIp6Delivery(mScheduler, dupTimeUs, std::move(pending.mDelivery));
        }
        else
        {
            mImpairment.ScheduleThreadIp6Delivery(mScheduler, primaryTimeUs, std::move(pending.mDelivery));
        }
    }

exit:
    return;
}

void Core::DeliverThreadIp6Packet(const PacketImpairment::ThreadIp6Delivery &aDelivery)
{
    Node             *rxNode = FindNodeById(aDelivery.mRxNodeId);
    uint16_t          length;
    OwnedPtr<Message> messagePtr;

    VerifyOrExit((rxNode != nullptr) && rxNode->IsPowered());
    VerifyOrExit(!aDelivery.mPacket.empty() && (aDelivery.mPacket.size() <= NumericLimits<uint16_t>::kMax));
    length = static_cast<uint16_t>(aDelivery.mPacket.size());

    UpdateActiveInstance(&rxNode->GetInstance());

    {
        Message::Settings settings(aDelivery.mLinkSecurityEnabled ? kWithLinkSecurity : kNoLinkSecurity,
                                   aDelivery.mPriority);

        SuccessOrExit(
            rxNode->Get<MessagePool>().Allocate(Message::kTypeIp6, /* aReserveHeader */ 0, settings, messagePtr));
    }

    messagePtr->SetOrigin(Message::kOriginThreadNetif);
    messagePtr->SetMulticastLoop(aDelivery.mMulticastLoop);

    if (aDelivery.mHasLinkInfo)
    {
        messagePtr->UpdateLinkInfoFrom(aDelivery.mLinkInfo);
#if OPENTHREAD_CONFIG_MULTI_RADIO
        if (!aDelivery.mIsRadioTypeSet)
        {
            messagePtr->ClearRadioType();
        }
#endif
    }

    SuccessOrExit(messagePtr->AppendBytes(aDelivery.mPacket.data(), length));

#if OPENTHREAD_CONFIG_IP6_TESTING_API_ENABLE
    IgnoreError(rxNode->Get<Ip6::Ip6>().HandleDatagramWithoutRxHook(messagePtr.PassOwnership()));
#else
    IgnoreError(rxNode->Get<Ip6::Ip6>().HandleDatagram(messagePtr.PassOwnership()));
#endif

exit:
    return;
}

void Core::ProcessPendingActions(Node &aNode)
{
    uint64_t resetCount = mResetCount;
    uint32_t nodeId     = aNode.GetId();

    VerifyOrExit(aNode.IsPowered());

    if (aNode.mPendingReset)
    {
        aNode.Reset();
        ExitNow();
    }

    if (aNode.mPendingTasklet)
    {
        aNode.mPendingTasklet = false;
        otTaskletsProcess(&aNode.GetInstance());
    }

    // A tasklet may have requested a reset (e.g. factory reset), which is done on the next pending action.
    VerifyOrExit((mResetCount == resetCount) && (FindNodeById(nodeId) == &aNode) && aNode.IsPowered() &&
                 !aNode.mPendingReset);

    if ((aNode.mRadio.mState == Radio::kStateTransmit) && !aNode.mRadio.IsTimedTxActive())
    {
        ProcessRadioTx(aNode, aNode.mRadio.mTxFrame, Radio::kRegularTx);
    }

    if ((mResetCount == resetCount) && (FindNodeById(nodeId) == &aNode) && aNode.IsPowered() && !aNode.mPendingReset)
    {
        ProcessInfraIf(aNode);
    }

exit:
    return;
}

void Core::HandleAlarmMilli(void *aContext)
{
    Node &node = *static_cast<Node *>(aContext);

    node.mAlarmMilli.mScheduled = false;
    node.mAlarmMilli.mEventId   = Scheduler::kInvalidEventId;

    VerifyOrExit(node.IsPowered());

    otPlatAlarmMilliFired(&node.GetInstance());

exit:
    return;
}

void Core::HandleAlarmMicro(void *aContext)
{
    Node &node = *static_cast<Node *>(aContext);

    node.mAlarmMicro.mScheduled = false;
    node.mAlarmMicro.mEventId   = Scheduler::kInvalidEventId;

    VerifyOrExit(node.IsPowered());

    otPlatAlarmMicroFired(&node.GetInstance());

exit:
    return;
}

void Core::HandleScheduledTx(void *aContext) { Core::Get().HandleScheduledTx(*static_cast<Node *>(aContext)); }

void Core::HandleScheduledTx(Node &aNode)
{
    uint64_t ccaLeadUs;
    bool     missedTime;

    aNode.mRadio.mScheduledTxPending = false;
    aNode.mRadio.mScheduledTxEventId = Scheduler::kInvalidEventId;

    VerifyOrExit(aNode.IsPowered());

    if (!mRadioModel.IsTimedMode() && (mNow < aNode.mRadio.mScheduledTxTime))
    {
        aNode.mRadio.mScheduledTxPending = true;
        ScheduleRadioTx(aNode);
        ExitNow();
    }

    ccaLeadUs  = (mRadioModel.IsTimedMode() && aNode.mRadio.mScheduledTxFrame.mInfo.mTxInfo.mCsmaCaEnabled)
                     ? Radio::kCcaDurationUs
                     : 0;
    missedTime = (aNode.mRadio.mScheduledTxTime < ccaLeadUs) || (mNow > (aNode.mRadio.mScheduledTxTime - ccaLeadUs));

    if (missedTime || (aNode.mRadio.mState == Radio::kStateDisabled) ||
        (aNode.mRadio.mState == Radio::kStateTransmit) || aNode.mRadio.mEnergyScanning ||
        aNode.mRadio.IsTimedTxActive())
    {
        UpdateActiveInstance(&aNode.GetInstance());
        otPlatRadioScheduledTxDone(&aNode.GetInstance(), nullptr, kErrorAbort);
    }
    else
    {
        ProcessRadioTx(aNode, aNode.mRadio.mScheduledTxFrame, Radio::kScheduledTx);
    }

exit:
    return;
}

void Core::HandleEnergyScanDone(void *aContext) { Core::Get().HandleEnergyScanDone(*static_cast<Node *>(aContext)); }

void Core::HandleEnergyScanDone(Node &aNode)
{
    Radio  &radio = aNode.mRadio;
    uint8_t scanChannel;
    int8_t  maxRssi;

    radio.mEnergyScanEventId = Scheduler::kInvalidEventId;

    VerifyOrExit(aNode.IsPowered() && radio.mEnergyScanning);

    scanChannel              = radio.mEnergyScanChannel;
    radio.mEnergyScanning    = false;
    radio.mEnergyScanChannel = 0;
    radio.mEnergyScanNodeId  = kInvalidNodeId;

    if (mRadioModel.IsTimedMode())
    {
        maxRssi = mRadioModel.EndEnergyScan(aNode.GetId(), scanChannel);

        if (maxRssi == OT_RADIO_RSSI_INVALID)
        {
            maxRssi = ClipRssiToInt8(mRadioModel.SampleChannelRssi(aNode, scanChannel, *this));
        }
    }
    else
    {
        IgnoreReturnValue(mRadioModel.EndEnergyScan(aNode.GetId(), scanChannel));
        maxRssi = Radio::kRadioSensitivity;
    }

    radio.mState   = Radio::kStateReceive;
    radio.mChannel = scanChannel;

    UpdateActiveInstance(&aNode.GetInstance());
    otPlatRadioEnergyScanDone(&aNode.GetInstance(), maxRssi);

exit:
    return;
}

Core::AckPriority Core::DetermineAckPriority(const Node &aTxNode, const Node &aRxNode, const Neighbor *aDstNeighbor)
{
    AckPriority priority = kAckPriorityMatch;

    if ((aDstNeighbor != nullptr) && (aDstNeighbor->GetExtAddress() == aRxNode.Get<Mac::Mac>().GetExtAddress()))
    {
        ExitNow(priority = kAckPriorityNeighbor);
    }

#if OPENTHREAD_CONFIG_MAC_FILTER_ENABLE
    {
        int8_t rss;
        bool   txAllowsRx =
            (aTxNode.Get<Mac::Filter>().Apply(aRxNode.Get<Mac::Mac>().GetExtAddress(), rss) == kErrorNone);
        bool rxAllowsTx =
            (aRxNode.Get<Mac::Filter>().Apply(aTxNode.Get<Mac::Mac>().GetExtAddress(), rss) == kErrorNone);

        if (txAllowsRx && rxAllowsTx)
        {
            priority = kAckPriorityFilterAllowed;
        }
        else if (aDstNeighbor != nullptr)
        {
            // `aTxNode` knows a different neighbor for the destination address and
            // MAC filter isolates `aTxNode` and `aRxNode`, so `aRxNode` is a
            // colliding node in another partition and should not ACK this frame.
            priority = kAckPriorityNone;
        }
    }
#else
    OT_UNUSED_VARIABLE(aTxNode);
#endif

exit:
    return priority;
}

void Core::AbortPendingAcksFrom(uint32_t aAckNodeId, Radio &aAckRadio)
{
    VerifyOrExit(aAckRadio.IsAckTxBusy());

    for (Node &txNode : mNodes)
    {
        Radio::TimedTx &timedTx = txNode.mRadio.mTimedTx;

        if (timedTx.mAckIsExternal || (timedTx.mAckNodeId != aAckNodeId))
        {
            continue;
        }

        if (timedTx.mPhase == Radio::kTimedTxAckTurnaround)
        {
            timedTx.mAckNodeId = kInvalidNodeId;
            VerifyOrQuit(aAckRadio.mPendingAckCount > 0);
            aAckRadio.mPendingAckCount--;
            ScheduleTimedTxAckTimeout(txNode);
        }
        else if (timedTx.mPhase == Radio::kTimedTxAckAir)
        {
            mRadioModel.EndTx(aAckNodeId, timedTx.mChannel);
            timedTx.mAckNodeId = kInvalidNodeId;
            VerifyOrQuit(aAckRadio.mAckOnAirCount > 0);
            aAckRadio.mAckOnAirCount--;
            ScheduleTimedTxAckTimeout(txNode);
        }
    }

    if (!mExternalNodes.empty())
    {
        AbortExternalPendingAcksFrom(aAckNodeId, /* aAckIsExternal */ false, /* aExtInstanceToken */ 0,
                                     aAckRadio.mPendingAckCount, aAckRadio.mAckOnAirCount);
    }

    VerifyOrQuit(!aAckRadio.IsAckTxBusy());

exit:
    return;
}

Radio::Frame &Core::GetTimedTxFrame(Node &aNode, Radio::TxType aTxType)
{
    return (aTxType == Radio::kScheduledTx) ? aNode.mRadio.mScheduledTxFrame : aNode.mRadio.mTxFrame;
}

void Core::NotifyPacketObservers(uint32_t            aSenderId,
                                 int8_t              aTxPowerDbm,
                                 const Node         *aTxNode,
                                 const Radio::Frame &aTxFrame,
                                 uint8_t             aChannel,
                                 uint64_t            aTimestampUs,
                                 uint64_t            aDurationUs,
                                 const Mac::Address &aDstAddr,
                                 uint16_t            aDstPanId,
                                 const Neighbor     *aDstNeighbor)
{
    uint32_t              dstNodeId   = kBroadcastNodeId;
    AckPriority           dstPriority = kAckPriorityNone;
    Observer::PacketEvent event;

    VerifyOrExit(!mObservers.IsEmpty());

    if (!aDstAddr.IsNone() && !aDstAddr.IsBroadcast())
    {
        for (Node &rxNode : mNodes)
        {
            if (rxNode.GetId() == aSenderId)
            {
                continue;
            }

            if (rxNode.mRadio.Matches(aDstAddr, aDstPanId))
            {
                AckPriority priority =
                    (aTxNode != nullptr) ? DetermineAckPriority(*aTxNode, rxNode, aDstNeighbor) : kAckPriorityMatch;

                if (priority > dstPriority)
                {
                    dstPriority = priority;
                    dstNodeId   = rxNode.GetInstance().GetId();
                }
            }
        }
    }

    if ((aTxNode != nullptr) && mExternalNodes.empty() && !aDstAddr.IsNone() && !aDstAddr.IsBroadcast() &&
        (dstNodeId == kBroadcastNodeId))
    {
        Log("ProcessRadio: Failed to resolve dstNodeId for unicast from node %u to %s", aSenderId,
            aDstAddr.ToString().AsCString());
    }

    event.mTimestampUs   = aTimestampUs;
    event.mSenderId      = aSenderId;
    event.mDestinationId = dstNodeId;
    event.mChannel       = aChannel;
    event.mDurationUs    = aDurationUs;
    event.mTxPowerDbm    = aTxPowerDbm;
    event.mData          = aTxFrame.GetPsdu();
    event.mLength        = aTxFrame.GetLength();
    event.mIsAck         = false;

    for (Observer &observer : mObservers)
    {
        observer.OnPacketEvent(event);
    }

exit:
    return;
}

void Core::NotifyAckPacketObservers(uint32_t            aSenderId,
                                    int8_t              aTxPowerDbm,
                                    uint32_t            aDstNodeId,
                                    const Radio::Frame &aAckFrame,
                                    uint8_t             aChannel,
                                    uint64_t            aTimestampUs,
                                    uint64_t            aDurationUs)
{
    Observer::PacketEvent event;

    VerifyOrExit(!mObservers.IsEmpty());

    event.mTimestampUs   = aTimestampUs;
    event.mSenderId      = aSenderId;
    event.mDestinationId = aDstNodeId;
    event.mChannel       = aChannel;
    event.mDurationUs    = aDurationUs;
    event.mTxPowerDbm    = aTxPowerDbm;
    event.mData          = aAckFrame.GetPsdu();
    event.mLength        = aAckFrame.GetLength();
    event.mIsAck         = true;

    for (Observer &observer : mObservers)
    {
        observer.OnPacketEvent(event);
    }

exit:
    return;
}

Error Core::GenerateAckFrame(Node                          &aAckNode,
                             const Radio::Frame            &aTxFrame,
                             const Mac::TxFrame::ParseInfo &aTxFrameInfo,
                             bool                           aAckFramePending,
                             int8_t                         aAckRxRssi,
                             Radio::Frame                  &aAckFrame)
{
#if !OPENTHREAD_CONFIG_MLE_LINK_METRICS_SUBJECT_ENABLE
    OT_UNUSED_VARIABLE(aAckRxRssi);
#endif

    Error               error   = kErrorNone;
    const Mac::RxFrame &rxFrame = static_cast<const Mac::RxFrame &>(static_cast<const Mac::Frame &>(aTxFrame));

    aAckFrame.Reset();

    if (aTxFrameInfo.mVersion == Mac::Frame::kVersion2015)
    {
        uint8_t ackIeData[OT_ACK_IE_MAX_SIZE];
        uint8_t ackIeDataLength = 0;

#if OPENTHREAD_CONFIG_MAC_CSL_RECEIVER_ENABLE
        if ((aAckNode.mRadio.mRadioContext.mCslPeriod > 0) &&
            otMacFrameSrcAddrMatchCslReceiverPeer(&aTxFrame, &aAckNode.mRadio.mRadioContext))
        {
            ackIeDataLength = otMacFrameGenerateCslIeTemplate(ackIeData);
        }
#endif

#if OPENTHREAD_CONFIG_MLE_LINK_METRICS_SUBJECT_ENABLE
        {
            uint8_t linkMetricsData[OT_ENH_PROBING_IE_DATA_MAX_SIZE];
            uint8_t linkMetricsDataLen;

            if (!aTxFrameInfo.mAddrs.mSource.IsNone())
            {
                linkMetricsDataLen = aAckNode.mRadio.GenerateEnhAckProbingData(
                    aTxFrameInfo.mAddrs.mSource, kDefaultRxLqi, aAckRxRssi, linkMetricsData);

                if (linkMetricsDataLen > 0)
                {
                    ackIeDataLength += otMacFrameGenerateEnhAckProbingIe(ackIeData + ackIeDataLength, linkMetricsData,
                                                                         linkMetricsDataLen);
                }
            }
        }
#endif
        if ((ackIeDataLength == 0) && otMacFrameIsCslIeOmittedFromEnhAck(&aAckNode.mRadio.mRadioContext))
        {
            SuccessOrExit(error = aAckFrame.GenerateUnsecuredEnhAck(rxFrame, aAckFramePending));
        }
        else
        {
            SuccessOrExit(error = aAckFrame.GenerateEnhAck(rxFrame, aAckFramePending, ackIeData, ackIeDataLength));
        }

        SuccessOrExit(error = otMacFrameProcessTxSfd(&aAckFrame, mNow, &aAckNode.mRadio.mRadioContext));
    }
    else
    {
        aAckFrame.GenerateImmAck(rxFrame, aAckFramePending);
    }

    aAckFrame.UpdateFcs();

exit:
    return error;
}

void Core::CompleteRadioTx(Node         &aNode,
                           Radio::Frame &aTxFrame,
                           Radio::TxType aTxType,
                           Radio::Frame *aAckFrame,
                           Error         aError)
{
    uint32_t txNodeId = aNode.GetId();

    if (aError == kErrorChannelAccessFailure)
    {
        mKpiTracker.RecordTxOutcome(txNodeId, false, false, true);
    }
    else if (aError == kErrorNone)
    {
        mKpiTracker.RecordTxOutcome(txNodeId, (aAckFrame != nullptr), (aAckFrame != nullptr), false);
    }
    else if (aError == kErrorNoAck)
    {
        mKpiTracker.RecordTxOutcome(txNodeId, true, false, false);
    }

    if (aTxType == Radio::kRegularTx)
    {
        aNode.mRadio.mChannel = aTxFrame.mChannel;
        aNode.mRadio.mState   = Radio::kStateReceive;
    }

    UpdateActiveInstance(&aNode.GetInstance());

    switch (aTxType)
    {
    case Radio::kRegularTx:
        otPlatRadioTxDone(&aNode.GetInstance(), &aTxFrame, aAckFrame, aError);
        break;
    case Radio::kScheduledTx:
        otPlatRadioScheduledTxDone(&aNode.GetInstance(), aAckFrame, aError);
        break;
    }

    if ((aTxType == Radio::kScheduledTx) && (FindNodeById(txNodeId) != nullptr) && aNode.IsPowered() &&
        (aNode.mRadio.mState == Radio::kStateTransmit))
    {
        MarkPendingAction(aNode);
    }
}

void Core::StartTimedRadioTx(Node &aNode, Radio::Frame &aTxFrame, Radio::TxType aTxType)
{
    Radio::TimedTx &timedTx = aNode.mRadio.mTimedTx;

    VerifyOrQuit(!timedTx.IsActive());

    if (aNode.mRadio.IsAckTxBusy())
    {
        if (aTxType == Radio::kScheduledTx)
        {
            aNode.mRadio.CancelPendingAcks();
        }
        else
        {
            CompleteRadioTx(aNode, aTxFrame, aTxType, nullptr, kErrorChannelAccessFailure);
            ExitNow();
        }
    }

    timedTx.Reset();
    timedTx.mTxNodeId = aNode.GetId();
    timedTx.mChannel  = aTxFrame.GetChannel();
    timedTx.mTxType   = aTxType;

    if (aTxFrame.mInfo.mTxInfo.mCsmaCaEnabled)
    {
        timedTx.mPhase   = Radio::kTimedTxCca;
        timedTx.mEventId = mScheduler.ScheduleAt(AddSafely(mNow, Radio::kCcaDurationUs), HandleTimedTxCcaDone, &aNode);
    }
    else
    {
        StartTimedTxOnAir(aNode);
    }

exit:
    return;
}

void Core::HandleTimedTxCcaDone(void *aContext) { Core::Get().HandleTimedTxCcaDone(*static_cast<Node *>(aContext)); }

void Core::HandleTimedTxCcaDone(Node &aNode)
{
    Radio::TimedTx &timedTx = aNode.mRadio.mTimedTx;
    double          chRssi;

    timedTx.mEventId = Scheduler::kInvalidEventId;

    VerifyOrExit(aNode.IsPowered() && (timedTx.mPhase == Radio::kTimedTxCca));

    chRssi = mRadioModel.SampleChannelRssi(aNode, timedTx.mChannel, *this);

    if (aNode.mRadio.IsAckTxBusy() || (chRssi >= static_cast<double>(aNode.mRadio.mCcaEnergyDetectThreshold)))
    {
        Radio::TxType txType = timedTx.mTxType;

        timedTx.Reset();
        CompleteRadioTx(aNode, GetTimedTxFrame(aNode, txType), txType, nullptr, kErrorChannelAccessFailure);
        ExitNow();
    }

    StartTimedTxOnAir(aNode);

exit:
    return;
}

void Core::StartTimedTxOnAir(Node &aNode)
{
    Radio::TimedTx         &timedTx             = aNode.mRadio.mTimedTx;
    Radio::TxType           txType              = timedTx.mTxType;
    Radio::Frame           &txFrame             = GetTimedTxFrame(aNode, txType);
    uint32_t                txNodeId            = aNode.GetId();
    uint64_t                txResetCount        = aNode.GetResetCount();
    uint64_t                txRadioDisableCount = aNode.mRadio.mDisableCount;
    uint8_t                 channel             = timedTx.mChannel;
    const Neighbor         *dstNeighbor         = nullptr;
    Mac::TxFrame::ParseInfo txFrameInfo;
    Mac::Address            dstAddr;
    uint16_t                dstPanId;
    uint64_t                txDurUs;

    if (aNode.mRadio.IsAckTxBusy())
    {
        if (txType == Radio::kScheduledTx)
        {
            aNode.mRadio.CancelPendingAcks();
        }
        else
        {
            timedTx.Reset();
            CompleteRadioTx(aNode, txFrame, txType, nullptr, kErrorChannelAccessFailure);
            ExitNow();
        }
    }

    IgnoreError(txFrameInfo.ParseFrom(txFrame, Mac::Frame::kParseFully));
    dstAddr  = txFrameInfo.mAddrs.mDestination;
    dstPanId = txFrameInfo.mPanIds.GetDestinationOr(Mac::kPanIdBroadcast);

    if (dstAddr.IsShort())
    {
        dstNeighbor = aNode.Get<NeighborTable>().FindNeighbor(dstAddr.GetShort());
    }

    SuccessOrQuit(otMacFrameProcessTxSfd(&txFrame, mNow, &aNode.mRadio.mRadioContext));
    txFrame.UpdateFcs();

    txDurUs = Radio::CalcFrameDurationUs(txFrame.GetLength());

    mRadioModel.BeginTx(aNode.GetId(), channel, aNode.mRadio.mTxPower);
    mRadioModel.UpdateEnergyScans(channel, *this);

    timedTx.mPhase   = Radio::kTimedTxAir;
    timedTx.mEventId = mScheduler.ScheduleAt(AddSafely(mNow, txDurUs), HandleTimedTxAirDone, &aNode);

    mKpiTracker.RecordTxStart(aNode.GetId(), txFrame.GetLength(), txDurUs,
                              KpiTracker::ClassifyMacFrameType(txFrame.GetPsdu(), txFrame.GetLength()));
    mPcap.WriteFrame(txFrame, mNow, OT_RADIO_RSSI_INVALID, OT_RADIO_LQI_NONE);
    NotifyPacketObservers(txNodeId, aNode.mRadio.mTxPower, &aNode, txFrame, channel, mNow, txDurUs, dstAddr, dstPanId,
                          dstNeighbor);

    if ((txType == Radio::kRegularTx) && IsRadioTxContextValid(txNodeId, txResetCount, txRadioDisableCount, txType) &&
        (timedTx.mPhase == Radio::kTimedTxAir))
    {
        UpdateActiveInstance(&aNode.GetInstance());
        otPlatRadioTxStarted(&aNode.GetInstance(), &txFrame);
    }

exit:
    return;
}

void Core::ScheduleTimedTxAckTimeout(Node &aNode)
{
    Radio::TimedTx &timedTx = aNode.mRadio.mTimedTx;
    uint64_t        timeoutTime;

    if (timedTx.mEventId != Scheduler::kInvalidEventId)
    {
        mScheduler.Cancel(timedTx.mEventId);
        timedTx.mEventId = Scheduler::kInvalidEventId;
    }

    timeoutTime      = Max(mNow, AddSafely(timedTx.mTxEndTimeUs, Radio::kAckWaitTimeoutUs));
    timedTx.mPhase   = Radio::kTimedTxAckWaitTimeout;
    timedTx.mEventId = mScheduler.ScheduleAt(timeoutTime, HandleTimedTxAckTimeout, &aNode);
}

bool Core::DeliverTimedRxFrame(const Radio::Frame    &aTxFrame,
                               uint64_t               aSfdTimeUs,
                               const TimedRxDelivery &aDelivery,
                               ExternalRadioAck      *aOutAck)
{
    bool         gotAck = false;
    Node        *rxNode = nullptr;
    Radio::Frame rxFrame(aTxFrame);

    if (aDelivery.mIsExternal)
    {
        ExternalNode *extRx = FindExternalNodeById(aDelivery.mNodeId);

        VerifyOrExit((extRx != nullptr) && (extRx->mInstanceToken == aDelivery.mExtInstanceToken) &&
                     (extRx->mPowerOffCount == aDelivery.mExtPowerOffCount) &&
                     extRx->CanReceiveTimedOnChannel(aTxFrame.mChannel));
    }
    else
    {
        rxNode = FindNodeById(aDelivery.mNodeId);
        VerifyOrExit(
            (rxNode != nullptr) && rxNode->IsPowered() && (rxNode->GetResetCount() == aDelivery.mNodeResetCount) &&
            (rxNode->mRadio.mDisableCount == aDelivery.mNodeDisableCount) &&
            (rxNode->mRadio.mState == Radio::kStateReceive) && (rxNode->mRadio.mChannel == aTxFrame.mChannel) &&
            !rxNode->mRadio.mEnergyScanning && !rxNode->mRadio.IsTimedTxActive());
    }

    if (aDelivery.mHasCustomPsdu)
    {
        VerifyOrExit(!aDelivery.mPsdu.empty() && (aDelivery.mPsdu.size() <= Radio::kMaxFrameSize));
        rxFrame.mLength = static_cast<uint16_t>(aDelivery.mPsdu.size());
        memcpy(rxFrame.mPsdu, aDelivery.mPsdu.data(), rxFrame.mLength);
    }

    rxFrame.mInfo.mRxInfo.mTimestamp             = aSfdTimeUs;
    rxFrame.mInfo.mRxInfo.mRssi                  = aDelivery.mRssi;
    rxFrame.mInfo.mRxInfo.mLqi                   = kDefaultRxLqi;
    rxFrame.mInfo.mRxInfo.mAckedWithFramePending = aDelivery.mAckedWithFramePending;

    if (aDelivery.mIsExternal)
    {
        gotAck = DeliverExternalRadioRxFrame(aDelivery.mNodeId, rxFrame, aDelivery.mAction, aOutAck);
    }
    else
    {
        DeliverRadioRxFrame(*rxNode, rxFrame, aDelivery.mAction);
    }

exit:
    return gotAck;
}

void Core::DeliverRadioRxFrame(Node &aRxNode, Radio::Frame &aRxFrame, const PacketAction &aAction)
{
    if (aAction.mDelayUs == 0)
    {
        if (aAction.mDuplicate && (aAction.mDuplicateDelayUs == 0))
        {
            uint64_t     resetCount          = mResetCount;
            uint32_t     rxNodeId            = aRxNode.GetId();
            uint64_t     rxResetCount        = aRxNode.GetResetCount();
            uint64_t     rxRadioDisableCount = aRxNode.mRadio.mDisableCount;
            Radio::Frame dupFrame(aRxFrame);
            Node        *rxNode;

            dupFrame.mInfo.mRxInfo = aRxFrame.mInfo.mRxInfo;

            mKpiTracker.RecordRxOutcome(rxNodeId, aRxFrame.GetLength(), true);
            UpdateActiveInstance(&aRxNode.GetInstance());
            otPlatRadioReceiveDone(&aRxNode.GetInstance(), &aRxFrame, kErrorNone);

            VerifyOrExit(mResetCount == resetCount);

            rxNode = FindNodeById(rxNodeId);

            if ((rxNode != nullptr) && rxNode->IsPowered() && (rxNode->GetResetCount() == rxResetCount) &&
                (rxNode->mRadio.mDisableCount == rxRadioDisableCount) &&
                rxNode->mRadio.CanReceiveOnChannel(dupFrame.mChannel))
            {
                mKpiTracker.RecordRxOutcome(rxNodeId, dupFrame.GetLength(), true);
                UpdateActiveInstance(&rxNode->GetInstance());
                otPlatRadioReceiveDone(&rxNode->GetInstance(), &dupFrame, kErrorNone);
            }
        }
        else
        {
            if (aAction.mDuplicate)
            {
                ScheduleRadioRxDelivery(aRxNode.GetId(), aRxFrame,
                                        PacketImpairment::AddDelayUs(mNow, aAction.mDuplicateDelayUs));
            }

            mKpiTracker.RecordRxOutcome(aRxNode.GetId(), aRxFrame.GetLength(), true);
            UpdateActiveInstance(&aRxNode.GetInstance());
            otPlatRadioReceiveDone(&aRxNode.GetInstance(), &aRxFrame, kErrorNone);
        }
    }
    else
    {
        uint64_t primaryTimeUs = PacketImpairment::AddDelayUs(mNow, aAction.mDelayUs);

        ScheduleRadioRxDelivery(aRxNode.GetId(), aRxFrame, primaryTimeUs);

        if (aAction.mDuplicate)
        {
            uint64_t dupTimeUs = PacketImpairment::AddDelayUs(primaryTimeUs, aAction.mDuplicateDelayUs);

            ScheduleRadioRxDelivery(aRxNode.GetId(), aRxFrame, dupTimeUs);
        }
    }

exit:
    return;
}

void Core::ScheduleRadioRxDelivery(uint32_t aRxNodeId, const Radio::Frame &aRxFrame, uint64_t aDeliveryTimeUs)
{
    PacketImpairment::RadioRxDelivery delivery;

    delivery.mRxNodeId              = aRxNodeId;
    delivery.mChannel               = aRxFrame.mChannel;
    delivery.mRadioType             = aRxFrame.mRadioType;
    delivery.mRssi                  = aRxFrame.mInfo.mRxInfo.mRssi;
    delivery.mLqi                   = aRxFrame.mInfo.mRxInfo.mLqi;
    delivery.mAckedWithFramePending = aRxFrame.mInfo.mRxInfo.mAckedWithFramePending;
    delivery.mTimestampUs           = aRxFrame.mInfo.mRxInfo.mTimestamp;
    delivery.mPsdu.assign(aRxFrame.GetPsdu(), aRxFrame.GetPsdu() + aRxFrame.GetLength());

    mImpairment.ScheduleRadioRxDelivery(mScheduler, aDeliveryTimeUs, std::move(delivery));
}

void Core::DeliverDeferredRadioRx(const PacketImpairment::RadioRxDelivery &aDelivery)
{
    Node *rxNode = FindNodeById(aDelivery.mRxNodeId);

    VerifyOrExit(!aDelivery.mPsdu.empty() && (aDelivery.mPsdu.size() <= Radio::kMaxFrameSize));

    if (rxNode != nullptr)
    {
        VerifyOrExit(rxNode->IsPowered() && rxNode->mRadio.CanReceiveOnChannel(aDelivery.mChannel));

        {
            Radio::Frame rxFrame;

            rxFrame.mLength                              = static_cast<uint16_t>(aDelivery.mPsdu.size());
            rxFrame.mChannel                             = aDelivery.mChannel;
            rxFrame.mRadioType                           = aDelivery.mRadioType;
            rxFrame.mInfo.mRxInfo.mTimestamp             = aDelivery.mTimestampUs;
            rxFrame.mInfo.mRxInfo.mRssi                  = aDelivery.mRssi;
            rxFrame.mInfo.mRxInfo.mLqi                   = aDelivery.mLqi;
            rxFrame.mInfo.mRxInfo.mAckedWithFramePending = aDelivery.mAckedWithFramePending;
            memcpy(rxFrame.mPsdu, aDelivery.mPsdu.data(), rxFrame.mLength);

            mKpiTracker.RecordRxOutcome(rxNode->GetId(), rxFrame.GetLength(), true);
            UpdateActiveInstance(&rxNode->GetInstance());
            otPlatRadioReceiveDone(&rxNode->GetInstance(), &rxFrame, kErrorNone);
        }
    }
    else if (!mExternalNodes.empty())
    {
        ExternalNode *extRx = FindExternalNodeById(aDelivery.mRxNodeId);

        VerifyOrExit((extRx != nullptr) &&
                     (mRadioModel.IsTimedMode() ? extRx->CanReceiveTimedOnChannel(aDelivery.mChannel)
                                                : extRx->CanReceiveOnChannel(aDelivery.mChannel)));

        {
            ExternalRadioRxFrame                   rxInfo;
            ExternalRadioAck                       ignoredAck;
            ExternalNodeCallbacks::RadioRxCallback callback = extRx->mCallbacks.mOnRadioRx;
            void                                  *context  = extRx->mCallbacks.mContext;

            rxInfo.mChannel     = aDelivery.mChannel;
            rxInfo.mRssi        = aDelivery.mRssi;
            rxInfo.mLqi         = aDelivery.mLqi;
            rxInfo.mTimestampUs = aDelivery.mTimestampUs;
            rxInfo.mPsdu        = aDelivery.mPsdu.data();
            rxInfo.mLength      = static_cast<uint16_t>(aDelivery.mPsdu.size());

            mKpiTracker.RecordRxOutcome(aDelivery.mRxNodeId, rxInfo.mLength, true);

            if (callback != nullptr)
            {
                callback(aDelivery.mRxNodeId, rxInfo, ignoredAck, context);
            }
        }
    }

exit:
    return;
}

bool Core::ApplyRadioAckImpairment(uint32_t aAckNodeId, uint32_t aTxNodeId, uint8_t aChannel, Radio::Frame &aAckFrame)
{
    bool deliver = true;

    VerifyOrExit(mImpairment.HasRadioHook());

    {
        RadioPacketInfo      info;
        PacketAction         action;
        std::vector<uint8_t> psdu(aAckFrame.GetPsdu(), aAckFrame.GetPsdu() + aAckFrame.GetLength());

        info.mTxNodeId = aAckNodeId;
        info.mRxNodeId = aTxNodeId;
        info.mChannel  = aChannel;
        info.mRssi     = aAckFrame.mInfo.mRxInfo.mRssi;
        info.mIsAck    = true;

        mImpairment.InvokeRadioHook(info, psdu, action);

        if (action.mDrop || psdu.empty() || (psdu.size() > Radio::kMaxFrameSize))
        {
            deliver = false;
            ExitNow();
        }

        aAckFrame.mLength = static_cast<uint16_t>(psdu.size());
        memcpy(aAckFrame.mPsdu, psdu.data(), aAckFrame.mLength);
    }

exit:
    return deliver;
}

void Core::HandleTimedTxAirDone(void *aContext) { Core::Get().HandleTimedTxAirDone(*static_cast<Node *>(aContext)); }

void Core::HandleTimedTxAirDone(Node &aNode)
{
    uint64_t                     resetCount          = mResetCount;
    uint32_t                     txNodeId            = aNode.GetId();
    uint64_t                     txResetCount        = aNode.GetResetCount();
    uint64_t                     txRadioDisableCount = aNode.mRadio.mDisableCount;
    Radio::TimedTx              &timedTx             = aNode.mRadio.mTimedTx;
    std::vector<uint32_t>        txCandidates;
    std::vector<TimedRxDelivery> deliveries;
    Mac::TxFrame::ParseInfo      txFrameInfo;
    Mac::Address                 dstAddr;
    uint16_t                     dstPanId;
    bool                         ackRequested;
    bool                         ackFramePending     = false;
    AckPriority                  ackPriority         = kAckPriorityNone;
    uint32_t                     ackNodeId           = kInvalidNodeId;
    uint64_t                     ackNodeResetCount   = 0;
    uint64_t                     ackNodeDisableCount = 0;
    int8_t                       ackRxRssi           = OT_RADIO_RSSI_INVALID;
    const Neighbor              *dstNeighbor         = nullptr;
    Radio::TxType                txType;
    uint8_t                      channel;
    uint64_t                     txSfdTimeUs;
    Position                     txPos;

    timedTx.mEventId = Scheduler::kInvalidEventId;

    VerifyOrExit(aNode.IsPowered() && (timedTx.mPhase == Radio::kTimedTxAir));

    txCandidates.swap(mTxCandidates);

    txType  = timedTx.mTxType;
    channel = timedTx.mChannel;

    {
        Radio::Frame &txFrame = GetTimedTxFrame(aNode, txType);

        txSfdTimeUs = txFrame.mInfo.mTxInfo.mTimestamp;

        IgnoreError(txFrameInfo.ParseFrom(txFrame, Mac::Frame::kParseFully));
        dstAddr      = txFrameInfo.mAddrs.mDestination;
        dstPanId     = txFrameInfo.mPanIds.GetDestinationOr(Mac::kPanIdBroadcast);
        ackRequested = txFrameInfo.mIsAckRequest;

        if (dstAddr.IsShort())
        {
            dstNeighbor = aNode.Get<NeighborTable>().FindNeighbor(dstAddr.GetShort());
        }

        txPos = Position{static_cast<double>(aNode.GetPositionX()), static_cast<double>(aNode.GetPositionY()),
                         static_cast<double>(aNode.GetPositionZ())};
        mSpatialIndex.QueryRadius(txPos, mRadioModel.GetMaxSearchRadius(aNode), txCandidates);

        for (uint32_t rxNodeId : txCandidates)
        {
            Node           *rxNode = FindNodeById(rxNodeId);
            bool            matchesDst;
            int16_t         localRssi;
            int8_t          rxRssi;
            bool            framePending = false;
            bool            fcsError     = false;
            TimedRxDelivery delivery;

            if (rxNode == nullptr)
            {
                if (!mExternalNodes.empty())
                {
                    ExternalNode *extRx = FindExternalNodeById(rxNodeId);
                    uint64_t      rxInstanceToken;
                    uint64_t      rxPowerOffCount;

                    if ((extRx == nullptr) || !extRx->CanReceiveTimedOnChannel(channel))
                    {
                        continue;
                    }

                    if (!mRadioModel.EvaluateRxSuccess(RadioEndpoint::FromNode(aNode), extRx->ToRadioEndpoint(),
                                                       channel, txFrame.GetLength(), localRssi, *this, &fcsError))
                    {
                        if (fcsError)
                        {
                            mKpiTracker.RecordRxOutcome(rxNodeId, txFrame.GetLength(), false);
                        }

                        continue;
                    }

                    rxRssi                     = ClampToInt8(localRssi);
                    rxInstanceToken            = extRx->mInstanceToken;
                    rxPowerOffCount            = extRx->mPowerOffCount;
                    delivery.mNodeId           = rxNodeId;
                    delivery.mExtInstanceToken = rxInstanceToken;
                    delivery.mExtPowerOffCount = rxPowerOffCount;
                    delivery.mRssi             = rxRssi;
                    delivery.mIsExternal       = true;
                    delivery.mHasCustomPsdu    = false;

                    if (mImpairment.HasRadioHook())
                    {
                        RadioPacketInfo info;

                        info.mTxNodeId = txNodeId;
                        info.mRxNodeId = rxNodeId;
                        info.mChannel  = channel;
                        info.mRssi     = rxRssi;
                        info.mIsAck    = false;

                        delivery.mPsdu.assign(txFrame.GetPsdu(), txFrame.GetPsdu() + txFrame.GetLength());
                        mImpairment.InvokeRadioHook(info, delivery.mPsdu, delivery.mAction);

                        VerifyOrExit(mResetCount == resetCount);

                        if (!IsRadioTxContextValid(txNodeId, txResetCount, txRadioDisableCount, txType) ||
                            (timedTx.mPhase != Radio::kTimedTxAir))
                        {
                            break;
                        }

                        extRx = FindExternalNodeById(rxNodeId);

                        if ((extRx == nullptr) || (extRx->mInstanceToken != rxInstanceToken) ||
                            (extRx->mPowerOffCount != rxPowerOffCount) || !extRx->CanReceiveTimedOnChannel(channel))
                        {
                            continue;
                        }

                        if (delivery.mAction.mDrop || delivery.mPsdu.empty() ||
                            (delivery.mPsdu.size() > Radio::kMaxFrameSize))
                        {
                            continue;
                        }

                        delivery.mHasCustomPsdu = true;
                    }

                    deliveries.push_back(std::move(delivery));
                }

                continue;
            }

            if ((rxNode == &aNode) || !rxNode->IsPowered() || !rxNode->mRadio.CanReceiveTimedOnChannel(channel))
            {
                continue;
            }

            matchesDst = rxNode->mRadio.Matches(dstAddr, dstPanId);

            if (!matchesDst && !rxNode->mRadio.mPromiscuous)
            {
                continue;
            }

            if (!mRadioModel.EvaluateRxSuccess(aNode, *rxNode, channel, txFrame.GetLength(), localRssi, *this,
                                               &fcsError))
            {
                if (fcsError)
                {
                    mKpiTracker.RecordRxOutcome(rxNodeId, txFrame.GetLength(), false);
                }

                continue;
            }

            rxRssi = ClampToInt8(localRssi);

            delivery.mNodeId                = rxNodeId;
            delivery.mNodeResetCount        = rxNode->GetResetCount();
            delivery.mNodeDisableCount      = rxNode->mRadio.mDisableCount;
            delivery.mRssi                  = rxRssi;
            delivery.mIsExternal            = false;
            delivery.mAckedWithFramePending = false;
            delivery.mHasCustomPsdu         = false;

            if (mImpairment.HasRadioHook())
            {
                RadioPacketInfo info;

                info.mTxNodeId = txNodeId;
                info.mRxNodeId = rxNodeId;
                info.mChannel  = channel;
                info.mRssi     = rxRssi;
                info.mIsAck    = false;

                delivery.mPsdu.assign(txFrame.GetPsdu(), txFrame.GetPsdu() + txFrame.GetLength());
                mImpairment.InvokeRadioHook(info, delivery.mPsdu, delivery.mAction);

                VerifyOrExit(mResetCount == resetCount);

                if (!IsRadioTxContextValid(txNodeId, txResetCount, txRadioDisableCount, txType) ||
                    (timedTx.mPhase != Radio::kTimedTxAir))
                {
                    break;
                }

                if (delivery.mAction.mDrop || delivery.mPsdu.empty() || (delivery.mPsdu.size() > Radio::kMaxFrameSize))
                {
                    continue;
                }

                delivery.mHasCustomPsdu = true;

                rxNode = FindNodeById(rxNodeId);

                if ((rxNode == nullptr) || !rxNode->IsPowered() ||
                    (rxNode->GetResetCount() != delivery.mNodeResetCount) ||
                    (rxNode->mRadio.mDisableCount != delivery.mNodeDisableCount) ||
                    !rxNode->mRadio.CanReceiveTimedOnChannel(channel))
                {
                    continue;
                }
            }

            if (matchesDst && !dstAddr.IsNone() && !dstAddr.IsBroadcast() && ackRequested)
            {
                AckPriority priority = DetermineAckPriority(aNode, *rxNode, dstNeighbor);

                if (priority > kAckPriorityNone)
                {
                    framePending = rxNode->mRadio.HasFramePendingFor(txFrameInfo.mAddrs.mSource);

                    if (priority > ackPriority)
                    {
                        ackPriority         = priority;
                        ackFramePending     = framePending;
                        ackNodeId           = rxNodeId;
                        ackNodeResetCount   = rxNode->GetResetCount();
                        ackNodeDisableCount = rxNode->mRadio.mDisableCount;
                        ackRxRssi           = rxRssi;
                    }
                }
            }

            delivery.mAckedWithFramePending = framePending;
            deliveries.push_back(std::move(delivery));
        }

        VerifyOrExit((mResetCount == resetCount) &&
                     IsRadioTxContextValid(txNodeId, txResetCount, txRadioDisableCount, txType) &&
                     (timedTx.mPhase == Radio::kTimedTxAir));

        mRadioModel.EndTx(txNodeId, channel);

        {
            Radio::Frame txFrameCopy(txFrame);

            if (!ackRequested)
            {
                for (const TimedRxDelivery &delivery : deliveries)
                {
                    VerifyOrExit(mResetCount == resetCount);
                    IgnoreReturnValue(DeliverTimedRxFrame(txFrameCopy, txSfdTimeUs, delivery));
                }

                VerifyOrExit((mResetCount == resetCount) &&
                             IsRadioTxContextValid(txNodeId, txResetCount, txRadioDisableCount, txType) &&
                             (timedTx.mPhase == Radio::kTimedTxAir));
                timedTx.Reset();
                CompleteRadioTx(aNode, GetTimedTxFrame(aNode, txType), txType, nullptr, kErrorNone);
                ExitNow();
            }

            {
                uint32_t extAckNodeId        = kInvalidNodeId;
                uint64_t extAckInstanceToken = 0;
                uint64_t extAckPowerOffCount = 0;
                uint16_t extAckLength        = 0;
                uint8_t  extAckPsdu[Radio::kMaxFrameSize];

                if (!mExternalNodes.empty())
                {
                    for (const TimedRxDelivery &delivery : deliveries)
                    {
                        bool             wantExtAck;
                        ExternalRadioAck candidateAck;

                        VerifyOrExit(mResetCount == resetCount);

                        if (!delivery.mIsExternal)
                        {
                            continue;
                        }

                        wantExtAck = (ackNodeId == kInvalidNodeId) && (extAckNodeId == kInvalidNodeId);

                        if (DeliverTimedRxFrame(txFrameCopy, txSfdTimeUs, delivery,
                                                wantExtAck ? &candidateAck : nullptr) &&
                            wantExtAck)
                        {
                            extAckNodeId        = delivery.mNodeId;
                            extAckInstanceToken = delivery.mExtInstanceToken;
                            extAckPowerOffCount = delivery.mExtPowerOffCount;
                            extAckLength        = candidateAck.mLength;
                            memcpy(extAckPsdu, candidateAck.mPsdu, extAckLength);
                        }
                    }
                }

                VerifyOrExit(mResetCount == resetCount);

                if (IsRadioTxContextValid(txNodeId, txResetCount, txRadioDisableCount, txType) &&
                    (timedTx.mPhase == Radio::kTimedTxAir))
                {
                    Node         *ackNode = (ackNodeId != kInvalidNodeId) ? FindNodeById(ackNodeId) : nullptr;
                    ExternalNode *extAckNode =
                        (extAckNodeId != kInvalidNodeId) ? FindExternalNodeById(extAckNodeId) : nullptr;

                    timedTx.mTxEndTimeUs = mNow;

                    if ((ackNode != nullptr) && ackNode->IsPowered() &&
                        (ackNode->GetResetCount() == ackNodeResetCount) &&
                        (ackNode->mRadio.mDisableCount == ackNodeDisableCount) &&
                        ackNode->mRadio.CanReceiveTimedOnChannel(channel))
                    {
                        timedTx.mPhase                 = Radio::kTimedTxAckTurnaround;
                        timedTx.mAckNodeId             = ackNodeId;
                        timedTx.mAckIsExternal         = false;
                        timedTx.mAckFramePending       = ackFramePending;
                        timedTx.mAckRxRssi             = ackRxRssi;
                        ackNode->mRadio.mAckSelfNodeId = ackNodeId;
                        ackNode->mRadio.mPendingAckCount++;
                        timedTx.mEventId = mScheduler.ScheduleAt(AddSafely(mNow, Radio::kAckTurnaroundUs),
                                                                 HandleTimedTxAckStart, &aNode);
                    }
                    else if ((extAckNode != nullptr) && (extAckNode->mInstanceToken == extAckInstanceToken) &&
                             (extAckNode->mPowerOffCount == extAckPowerOffCount) &&
                             extAckNode->CanReceiveTimedOnChannel(channel) && (extAckLength > 0) &&
                             (extAckLength <= Radio::kMaxFrameSize))
                    {
                        timedTx.mPhase               = Radio::kTimedTxAckTurnaround;
                        timedTx.mAckNodeId           = extAckNodeId;
                        timedTx.mAckIsExternal       = true;
                        timedTx.mAckExtInstanceToken = extAckInstanceToken;
                        timedTx.mAckExtPowerOffCount = extAckPowerOffCount;
                        timedTx.mAckFrame.Reset();
                        timedTx.mAckFrame.mChannel = channel;
                        timedTx.mAckFrame.mLength  = extAckLength;
                        memcpy(timedTx.mAckFrame.mPsdu, extAckPsdu, extAckLength);
                        extAckNode->mPendingAckCount++;
                        timedTx.mEventId = mScheduler.ScheduleAt(AddSafely(mNow, Radio::kAckTurnaroundUs),
                                                                 HandleTimedTxAckStart, &aNode);
                    }
                    else
                    {
                        ScheduleTimedTxAckTimeout(aNode);
                    }
                }
            }

            for (const TimedRxDelivery &delivery : deliveries)
            {
                VerifyOrExit(mResetCount == resetCount);

                if (!delivery.mIsExternal)
                {
                    IgnoreReturnValue(DeliverTimedRxFrame(txFrameCopy, txSfdTimeUs, delivery));
                }
            }
        }
    }

exit:
    txCandidates.clear();

    if (txCandidates.capacity() > mTxCandidates.capacity())
    {
        mTxCandidates.swap(txCandidates);
    }

    return;
}

void Core::HandleTimedTxAckStart(void *aContext) { Core::Get().HandleTimedTxAckStart(*static_cast<Node *>(aContext)); }

void Core::HandleTimedTxAckStart(Node &aNode)
{
    Radio::TimedTx         &timedTx = aNode.mRadio.mTimedTx;
    uint32_t                ackNodeId;
    bool                    ackIsExternal;
    uint64_t                ackExtInstanceToken;
    uint64_t                ackExtPowerOffCount;
    int8_t                  ackTxPower;
    Mac::TxFrame::ParseInfo txFrameInfo;
    uint64_t                ackDurUs;

    timedTx.mEventId = Scheduler::kInvalidEventId;

    VerifyOrExit(aNode.IsPowered() && (timedTx.mPhase == Radio::kTimedTxAckTurnaround));

    ackNodeId                    = timedTx.mAckNodeId;
    ackIsExternal                = timedTx.mAckIsExternal;
    ackExtInstanceToken          = timedTx.mAckExtInstanceToken;
    ackExtPowerOffCount          = timedTx.mAckExtPowerOffCount;
    timedTx.mAckNodeId           = kInvalidNodeId;
    timedTx.mAckIsExternal       = false;
    timedTx.mAckExtInstanceToken = 0;
    timedTx.mAckExtPowerOffCount = 0;

    ReleaseAck(ackNodeId, ackIsExternal, /* aOnAir */ false, ackExtInstanceToken, ackExtPowerOffCount);

    if (ackIsExternal)
    {
        ExternalNode *extAck = FindExternalNodeById(ackNodeId);

        if ((extAck == nullptr) || (extAck->mInstanceToken != ackExtInstanceToken) ||
            (extAck->mPowerOffCount != ackExtPowerOffCount) || !extAck->mPowered || !extAck->mRxOn ||
            (extAck->mChannel != timedTx.mChannel) || extAck->mEnergyScanning || extAck->IsTxActive() ||
            extAck->IsAckOnAir() || (timedTx.mAckFrame.GetLength() == 0) ||
            (timedTx.mAckFrame.GetLength() > Radio::kMaxFrameSize))
        {
            ScheduleTimedTxAckTimeout(aNode);
            ExitNow();
        }

        extAck->mAckOnAirCount++;
        ackTxPower = extAck->mTxPower;
    }
    else
    {
        Node *ackNode = FindNodeById(ackNodeId);

        if ((ackNode == nullptr) || !ackNode->IsPowered() || (ackNode->mRadio.mState == Radio::kStateDisabled) ||
            ackNode->mRadio.mEnergyScanning || ackNode->mRadio.IsTimedTxActive() ||
            (ackNode->mRadio.mAckOnAirCount > 0))
        {
            ScheduleTimedTxAckTimeout(aNode);
            ExitNow();
        }

        {
            Radio::Frame &txFrame = GetTimedTxFrame(aNode, timedTx.mTxType);

            IgnoreError(txFrameInfo.ParseFrom(txFrame, Mac::Frame::kParseFully));

            if (GenerateAckFrame(*ackNode, txFrame, txFrameInfo, timedTx.mAckFramePending, timedTx.mAckRxRssi,
                                 timedTx.mAckFrame) != kErrorNone)
            {
                ScheduleTimedTxAckTimeout(aNode);
                ExitNow();
            }
        }

        ackNode->mRadio.mAckSelfNodeId = ackNodeId;
        ackNode->mRadio.mAckOnAirCount++;
        ackTxPower = ackNode->mRadio.mTxPower;
    }

    timedTx.mAckSfdTimeUs        = mNow;
    timedTx.mAckNodeId           = ackNodeId;
    timedTx.mAckIsExternal       = ackIsExternal;
    timedTx.mAckExtInstanceToken = ackExtInstanceToken;
    timedTx.mAckExtPowerOffCount = ackExtPowerOffCount;
    timedTx.mPhase               = Radio::kTimedTxAckAir;

    ackDurUs = Radio::CalcFrameDurationUs(timedTx.mAckFrame.GetLength());

    mRadioModel.BeginTx(ackNodeId, timedTx.mChannel, ackTxPower);
    mRadioModel.UpdateEnergyScans(timedTx.mChannel, *this);
    timedTx.mEventId = mScheduler.ScheduleAt(AddSafely(mNow, ackDurUs), HandleTimedTxAckDone, &aNode);

    mKpiTracker.RecordTxStart(
        ackNodeId, timedTx.mAckFrame.GetLength(), ackDurUs,
        KpiTracker::ClassifyMacFrameType(timedTx.mAckFrame.GetPsdu(), timedTx.mAckFrame.GetLength()));
    mPcap.WriteFrame(timedTx.mAckFrame, mNow, OT_RADIO_RSSI_INVALID, OT_RADIO_LQI_NONE);
    NotifyAckPacketObservers(ackNodeId, ackTxPower, aNode.GetId(), timedTx.mAckFrame, timedTx.mChannel, mNow, ackDurUs);

exit:
    return;
}

void Core::HandleTimedTxAckDone(void *aContext) { Core::Get().HandleTimedTxAckDone(*static_cast<Node *>(aContext)); }

void Core::HandleTimedTxAckDone(Node &aNode)
{
    uint64_t        resetCount          = mResetCount;
    uint32_t        txNodeId            = aNode.GetId();
    uint64_t        txResetCount        = aNode.GetResetCount();
    uint64_t        txRadioDisableCount = aNode.mRadio.mDisableCount;
    Radio::TimedTx &timedTx             = aNode.mRadio.mTimedTx;
    uint32_t        ackNodeId;
    bool            ackIsExternal;
    uint64_t        ackExtInstanceToken;
    uint64_t        ackExtPowerOffCount;
    uint8_t         channel;
    Radio::TxType   txType;
    uint64_t        ackSfdTimeUs;
    Error           txError     = kErrorNoAck;
    Radio::Frame   *ackFramePtr = nullptr;

    timedTx.mEventId = Scheduler::kInvalidEventId;

    VerifyOrExit(aNode.IsPowered() && (timedTx.mPhase == Radio::kTimedTxAckAir));

    ackNodeId           = timedTx.mAckNodeId;
    ackIsExternal       = timedTx.mAckIsExternal;
    ackExtInstanceToken = timedTx.mAckExtInstanceToken;
    ackExtPowerOffCount = timedTx.mAckExtPowerOffCount;
    channel             = timedTx.mChannel;
    txType              = timedTx.mTxType;
    ackSfdTimeUs        = timedTx.mAckSfdTimeUs;

    {
        Radio::Frame  ackFrame(timedTx.mAckFrame);
        RadioEndpoint ackEndpoint;
        bool          ackEndpointValid = false;
        bool          ackReceived      = false;

        if (ackIsExternal)
        {
            const ExternalNode *extAck = FindExternalNodeById(ackNodeId);

            if ((extAck != nullptr) && (extAck->mInstanceToken == ackExtInstanceToken) &&
                (extAck->mPowerOffCount == ackExtPowerOffCount) && extAck->mPowered)
            {
                ackEndpoint      = extAck->ToRadioEndpoint();
                ackEndpointValid = true;
            }
        }
        else
        {
            const Node *ackNode = FindNodeById(ackNodeId);

            if ((ackNode != nullptr) && ackNode->IsPowered())
            {
                ackEndpoint      = RadioEndpoint::FromNode(*ackNode);
                ackEndpointValid = true;
            }
        }

        if (ackEndpointValid)
        {
            int16_t ackRssi  = RadioModel::kRssiOutOfRange;
            bool    fcsError = false;

            if (mRadioModel.EvaluateRxSuccess(ackEndpoint, RadioEndpoint::FromNode(aNode), channel,
                                              ackFrame.GetLength(), ackRssi, *this, &fcsError))
            {
                ackFrame.mInfo.mRxInfo.mRssi      = ClampToInt8(ackRssi);
                ackFrame.mInfo.mRxInfo.mLqi       = kDefaultRxLqi;
                ackFrame.mInfo.mRxInfo.mTimestamp = ackSfdTimeUs;
                ackReceived                       = true;
            }
            else if (fcsError)
            {
                mKpiTracker.RecordRxOutcome(txNodeId, ackFrame.GetLength(), false);
            }
        }

        mRadioModel.EndTx(ackNodeId, channel);
        ReleaseAck(ackNodeId, ackIsExternal, /* aOnAir */ true, ackExtInstanceToken, ackExtPowerOffCount);

        timedTx.Reset();

        if (ackReceived && ApplyRadioAckImpairment(ackNodeId, txNodeId, channel, ackFrame))
        {
            ackFramePtr = &ackFrame;
            txError     = kErrorNone;
        }

        VerifyOrExit((mResetCount == resetCount) &&
                     IsRadioTxContextValid(txNodeId, txResetCount, txRadioDisableCount, txType));

        if (ackFramePtr != nullptr)
        {
            mKpiTracker.RecordRxOutcome(txNodeId, ackFrame.GetLength(), true);
        }

        CompleteRadioTx(aNode, GetTimedTxFrame(aNode, txType), txType, ackFramePtr, txError);
    }

exit:
    return;
}

void Core::HandleTimedTxAckTimeout(void *aContext)
{
    Core::Get().HandleTimedTxAckTimeout(*static_cast<Node *>(aContext));
}

void Core::HandleTimedTxAckTimeout(Node &aNode)
{
    Radio::TimedTx &timedTx = aNode.mRadio.mTimedTx;
    Radio::TxType   txType;

    timedTx.mEventId = Scheduler::kInvalidEventId;

    VerifyOrExit(aNode.IsPowered() && (timedTx.mPhase == Radio::kTimedTxAckWaitTimeout));

    txType = timedTx.mTxType;
    timedTx.Reset();
    CompleteRadioTx(aNode, GetTimedTxFrame(aNode, txType), txType, nullptr, kErrorNoAck);

exit:
    return;
}

void Core::ProcessRadioTx(Node &aNode, Radio::Frame &aTxFrame, Radio::TxType aTxType)
{
    Mac::TxFrame::ParseInfo txFrameInfo;
    Mac::Address            dstAddr;
    uint16_t                dstPanId;
    bool                    ackRequested;
    AckPriority             ackPriority         = kAckPriorityNone;
    uint32_t                txNodeId            = aNode.GetId();
    uint64_t                txResetCount        = aNode.GetResetCount();
    uint64_t                txRadioDisableCount = aNode.mRadio.mDisableCount;
    uint8_t                 channel             = aTxFrame.GetChannel();
    InstantTxGuard          txGuard = InstantTxGuard::ForNode(txNodeId, txResetCount, txRadioDisableCount, aTxType);
    InstantAckInfo          ackInfo;
    Radio::Frame            ackFrame;
    Radio::Frame           *ackFramePtr = nullptr;
    Error                   txError;
    const Neighbor         *dstNeighbor = nullptr;
    Position                txPos;
    std::vector<uint32_t>   txCandidates;
    uint64_t                txDurUs;

    if (mRadioModel.IsTimedMode())
    {
        StartTimedRadioTx(aNode, aTxFrame, aTxType);
        ExitNow();
    }

    txCandidates.swap(mTxCandidates);

    IgnoreError(txFrameInfo.ParseFrom(aTxFrame, Mac::Frame::kParseFully));

    dstAddr      = txFrameInfo.mAddrs.mDestination;
    dstPanId     = txFrameInfo.mPanIds.GetDestinationOr(Mac::kPanIdBroadcast);
    ackRequested = txFrameInfo.mIsAckRequest;
    txError      = ackRequested ? kErrorNoAck : kErrorNone;

    if (dstAddr.IsShort())
    {
        dstNeighbor = aNode.Get<NeighborTable>().FindNeighbor(dstAddr.GetShort());
    }

    SuccessOrQuit(otMacFrameProcessTxSfd(&aTxFrame, mNow, &aNode.mRadio.mRadioContext));
    aTxFrame.UpdateFcs();

    txDurUs = Radio::CalcFrameDurationUs(aTxFrame.GetLength());

    mKpiTracker.RecordTxStart(aNode.GetId(), aTxFrame.GetLength(), txDurUs,
                              KpiTracker::ClassifyMacFrameType(aTxFrame.GetPsdu(), aTxFrame.GetLength()));

    // A transmitted frame has no single RSSI or LQI, since each receiver sees its own.
    mPcap.WriteFrame(aTxFrame, mNow, OT_RADIO_RSSI_INVALID, OT_RADIO_LQI_NONE);
    NotifyPacketObservers(txNodeId, aNode.mRadio.mTxPower, &aNode, aTxFrame, channel, mNow, txDurUs, dstAddr, dstPanId,
                          dstNeighbor);

    VerifyOrExit(IsRadioTxContextValid(txNodeId, txResetCount, txRadioDisableCount, aTxType));

    if (aTxType == Radio::kRegularTx)
    {
        UpdateActiveInstance(&aNode.GetInstance());
        otPlatRadioTxStarted(&aNode.GetInstance(), &aTxFrame);
        VerifyOrExit(IsRadioTxContextValid(txNodeId, txResetCount, txRadioDisableCount, aTxType));
    }

    txPos = Position{static_cast<double>(aNode.GetPositionX()), static_cast<double>(aNode.GetPositionY()),
                     static_cast<double>(aNode.GetPositionZ())};
    mSpatialIndex.QueryRadius(txPos, mRadioModel.GetMaxSearchRadius(aNode), txCandidates);

    for (uint32_t rxNodeId : txCandidates)
    {
        Node *rxNode = FindNodeById(rxNodeId);
        bool  matchesDst;

        if (rxNode == nullptr)
        {
            if (!mExternalNodes.empty())
            {
                VerifyOrExit(DeliverInstantToExternalNode(txGuard, RadioEndpoint::FromNode(aNode), rxNodeId, aTxFrame,
                                                          channel, ackRequested, ackInfo));
            }

            continue;
        }

        if ((rxNode == &aNode) || !rxNode->IsPowered() || !rxNode->mRadio.CanReceiveOnChannel(channel))
        {
            continue;
        }

        matchesDst = rxNode->mRadio.Matches(dstAddr, dstPanId);

        if (matchesDst || rxNode->mRadio.mPromiscuous)
        {
            Radio::Frame rxFrame(aTxFrame);
            int16_t      localRssi = mRadioModel.ComputeRssi(aNode, *rxNode);
            PacketAction action;

            rxFrame.mInfo.mRxInfo.mTimestamp = mNow;

            if (mRadioModel.ShouldDropPacket(aNode, *rxNode, localRssi))
            {
                continue;
            }

            rxFrame.mInfo.mRxInfo.mRssi = ClampToInt8(localRssi);
            rxFrame.mInfo.mRxInfo.mLqi  = kDefaultRxLqi;

            if (mImpairment.HasRadioHook())
            {
                RadioPacketInfo      info;
                std::vector<uint8_t> psdu(rxFrame.GetPsdu(), rxFrame.GetPsdu() + rxFrame.GetLength());

                info.mTxNodeId = txNodeId;
                info.mRxNodeId = rxNodeId;
                info.mChannel  = channel;
                info.mRssi     = rxFrame.mInfo.mRxInfo.mRssi;
                info.mIsAck    = false;

                mImpairment.InvokeRadioHook(info, psdu, action);

                VerifyOrExit(IsRadioTxContextValid(txNodeId, txResetCount, txRadioDisableCount, aTxType));

                rxNode = FindNodeById(rxNodeId);

                if ((rxNode == nullptr) || !rxNode->IsPowered())
                {
                    continue;
                }

                if (action.mDrop || psdu.empty() || (psdu.size() > Radio::kMaxFrameSize))
                {
                    continue;
                }

                rxFrame.mLength = static_cast<uint16_t>(psdu.size());
                memcpy(rxFrame.mPsdu, psdu.data(), rxFrame.mLength);
            }

            if (matchesDst && !dstAddr.IsNone() && !dstAddr.IsBroadcast() && ackRequested)
            {
                AckPriority priority = DetermineAckPriority(aNode, *rxNode, dstNeighbor);

                if (priority > kAckPriorityNone)
                {
                    bool framePending = rxNode->mRadio.HasFramePendingFor(txFrameInfo.mAddrs.mSource);

                    rxFrame.mInfo.mRxInfo.mAckedWithFramePending = framePending;

                    if (priority > ackPriority)
                    {
                        ackPriority               = priority;
                        ackInfo.mFramePending     = framePending;
                        ackInfo.mNodeId           = rxNodeId;
                        ackInfo.mNodeResetCount   = rxNode->GetResetCount();
                        ackInfo.mNodeDisableCount = rxNode->mRadio.mDisableCount;
                        ackInfo.mRxRssi           = rxFrame.mInfo.mRxInfo.mRssi;
                    }
                }
            }

            DeliverRadioRxFrame(*rxNode, rxFrame, action);

            VerifyOrExit(IsRadioTxContextValid(txNodeId, txResetCount, txRadioDisableCount, aTxType));
        }
    }

    if (DeliverInstantAck(txGuard, RadioEndpoint::FromNode(aNode), channel, aTxFrame, txFrameInfo, ackInfo, ackFrame))
    {
        ackFramePtr = &ackFrame;
        txError     = kErrorNone;
    }

    VerifyOrExit(IsRadioTxContextValid(txNodeId, txResetCount, txRadioDisableCount, aTxType));

    if (aTxType == Radio::kRegularTx)
    {
        aNode.mRadio.mChannel = channel;
        aNode.mRadio.mState   = Radio::kStateReceive;
    }

    if (ackFramePtr != nullptr)
    {
        mKpiTracker.RecordRxOutcome(txNodeId, ackFrame.GetLength(), true);
    }

    mKpiTracker.RecordTxOutcome(txNodeId, ackRequested, (txError == kErrorNone), false);
    UpdateActiveInstance(&aNode.GetInstance());

    switch (aTxType)
    {
    case Radio::kRegularTx:
        otPlatRadioTxDone(&aNode.GetInstance(), &aTxFrame, ackFramePtr, txError);
        break;
    case Radio::kScheduledTx:
        otPlatRadioScheduledTxDone(&aNode.GetInstance(), ackFramePtr, txError);
        break;
    }

exit:
    txCandidates.clear();

    if (txCandidates.capacity() > mTxCandidates.capacity())
    {
        mTxCandidates.swap(txCandidates);
    }

    return;
}

bool Core::DeliverInstantAck(const InstantTxGuard          &aTxGuard,
                             const RadioEndpoint           &aTxEndpoint,
                             uint8_t                        aChannel,
                             const Radio::Frame            &aTxFrame,
                             const Mac::TxFrame::ParseInfo &aTxFrameInfo,
                             const InstantAckInfo          &aAckInfo,
                             Radio::Frame                  &aOutAckFrame)
{
    bool          delivered     = false;
    Node         *ackNode       = (aAckInfo.mNodeId != kInvalidNodeId) ? FindNodeById(aAckInfo.mNodeId) : nullptr;
    ExternalNode *ackExt        = nullptr;
    uint32_t      resolvedAckId = kInvalidNodeId;
    int8_t        ackTxPower    = 0;
    RadioEndpoint ackEndpoint;

    if ((ackNode != nullptr) && ackNode->IsPowered() && (ackNode->GetResetCount() == aAckInfo.mNodeResetCount) &&
        (ackNode->mRadio.mDisableCount == aAckInfo.mNodeDisableCount) &&
        (GenerateAckFrame(*ackNode, aTxFrame, aTxFrameInfo, aAckInfo.mFramePending, aAckInfo.mRxRssi, aOutAckFrame) ==
         kErrorNone))
    {
        resolvedAckId = aAckInfo.mNodeId;
        ackTxPower    = ackNode->mRadio.mTxPower;
        ackEndpoint   = RadioEndpoint::FromNode(*ackNode);
    }
    else if (aAckInfo.mExtNodeId != kInvalidNodeId)
    {
        ackExt = FindExternalNodeById(aAckInfo.mExtNodeId);

        if ((ackExt != nullptr) && (ackExt->mInstanceToken == aAckInfo.mExtInstanceToken) &&
            (ackExt->mPowerOffCount == aAckInfo.mExtPowerOffCount) && ackExt->mPowered && (aAckInfo.mExtLength > 0) &&
            (aAckInfo.mExtLength <= Radio::kMaxFrameSize))
        {
            aOutAckFrame.Reset();
            aOutAckFrame.mChannel = aChannel;
            aOutAckFrame.mLength  = aAckInfo.mExtLength;
            memcpy(aOutAckFrame.mPsdu, aAckInfo.mExtPsdu, aAckInfo.mExtLength);

            resolvedAckId = aAckInfo.mExtNodeId;
            ackTxPower    = ackExt->mTxPower;
            ackEndpoint   = ackExt->ToRadioEndpoint();
        }
    }

    VerifyOrExit(resolvedAckId != kInvalidNodeId);

    {
        uint64_t ackDurUs     = Radio::CalcFrameDurationUs(aOutAckFrame.GetLength());
        int16_t  ackRssi      = mRadioModel.ComputeRssi(ackEndpoint, aTxEndpoint);
        bool     ackDelivered = !mRadioModel.ShouldDropPacket(ackEndpoint, aTxEndpoint, ackRssi);
        int8_t   pcapRssi     = OT_RADIO_RSSI_INVALID;
        uint8_t  pcapLqi      = OT_RADIO_LQI_NONE;

        if (ackDelivered)
        {
            aOutAckFrame.mInfo.mRxInfo.mRssi      = ClampToInt8(ackRssi);
            aOutAckFrame.mInfo.mRxInfo.mLqi       = kDefaultRxLqi;
            aOutAckFrame.mInfo.mRxInfo.mTimestamp = mNow;
            pcapRssi                              = aOutAckFrame.mInfo.mRxInfo.mRssi;
            pcapLqi                               = aOutAckFrame.mInfo.mRxInfo.mLqi;
        }

        mKpiTracker.RecordTxStart(resolvedAckId, aOutAckFrame.GetLength(), ackDurUs,
                                  KpiTracker::ClassifyMacFrameType(aOutAckFrame.GetPsdu(), aOutAckFrame.GetLength()));
        mPcap.WriteFrame(aOutAckFrame, mNow, pcapRssi, pcapLqi);
        NotifyAckPacketObservers(resolvedAckId, ackTxPower, aTxGuard.mNodeId, aOutAckFrame, aChannel, mNow, ackDurUs);

        VerifyOrExit(IsInstantTxContextValid(aTxGuard));

        if (ackDelivered && ApplyRadioAckImpairment(resolvedAckId, aTxGuard.mNodeId, aChannel, aOutAckFrame))
        {
            delivered = true;
        }

        VerifyOrExit(IsInstantTxContextValid(aTxGuard), delivered = false);
    }

exit:
    return delivered;
}

void Core::DispatchInfraIfPacket(uint32_t           aSrcNodeId,
                                 const Ip6::Header &aHeader,
                                 const uint8_t     *aBytes,
                                 uint16_t           aLength,
                                 bool               aLinkSecurityEnabled)
{
    uint64_t resetCount = mResetCount;
    Node    *targetNode = nullptr;

    if (mPcap.IsOpen() && (aLength <= (Pcapng::Encoder::kSnapLength - Pcapng::Encoder::kEthernetHeaderSize)))
    {
        InfraIf::LinkLayerAddress srcMac;
        InfraIf::LinkLayerAddress dstMac;

        InfraIf::GetLinkLayerAddress(aSrcNodeId, srcMac);

        if (aHeader.GetDestination().IsMulticast())
        {
            dstMac.mLength     = 6;
            dstMac.mAddress[0] = 0x33;
            dstMac.mAddress[1] = 0x33;
            dstMac.mAddress[2] = aHeader.GetDestination().mFields.m8[12];
            dstMac.mAddress[3] = aHeader.GetDestination().mFields.m8[13];
            dstMac.mAddress[4] = aHeader.GetDestination().mFields.m8[14];
            dstMac.mAddress[5] = aHeader.GetDestination().mFields.m8[15];
        }
        else
        {
            Node *dstNode = FindNodeByInfraIfAddress(aHeader.GetDestination());

            if (dstNode != nullptr)
            {
                dstNode->mInfraIf.GetLinkLayerAddress(dstMac);
            }
            else
            {
                dstMac.mLength = 6;
                memset(dstMac.mAddress, 0xff, 6);
            }
        }

        mPcap.WritePacket(srcMac, dstMac, aBytes, aLength, mNow);
    }

    if (!aHeader.GetDestination().IsMulticast())
    {
        if (!IsThreadAddress(aHeader.GetDestination()))
        {
            targetNode = FindNodeByAddress(aHeader.GetDestination());
        }
    }

    if (!mImpairment.HasInfraIfHook())
    {
        uint32_t targetNodeId = (targetNode != nullptr) ? targetNode->GetId() : kInvalidNodeId;

        if (!ShouldBypassInfraIfLinkModel(aSrcNodeId, aBytes, aLength))
        {
            SubmitInfraIfLinkDelivery(aSrcNodeId, targetNodeId, aLinkSecurityEnabled, aBytes, aLength);
        }
        else
        {
            DeliverInfraIfPacketDirect(aSrcNodeId, targetNodeId, aLinkSecurityEnabled, aBytes, aLength);
        }

        ExitNow();
    }

    {
        InfraIfPacketInfo    info;
        PacketAction         action;
        std::vector<uint8_t> packet(aBytes, aBytes + aLength);

        info.mSrcNodeId = aSrcNodeId;
        info.mDstNodeId = (targetNode != nullptr) ? targetNode->GetId() : kBroadcastNodeId;

        mImpairment.InvokeInfraIfHook(info, packet, action);

        VerifyOrExit(mResetCount == resetCount);
        VerifyOrExit(!action.mDrop && !packet.empty() && (packet.size() <= NumericLimits<uint16_t>::kMax));

        if (action.mDelayUs == 0)
        {
            PacketImpairment::InfraIfDelivery delivery;

            delivery.mSrcNodeId           = info.mSrcNodeId;
            delivery.mDstNodeId           = info.mDstNodeId;
            delivery.mLinkSecurityEnabled = aLinkSecurityEnabled;

            if (action.mDuplicate && (action.mDuplicateDelayUs > 0))
            {
                mImpairment.ScheduleInfraIfDelivery(mScheduler,
                                                    PacketImpairment::AddDelayUs(mNow, action.mDuplicateDelayUs),
                                                    info.mSrcNodeId, info.mDstNodeId, aLinkSecurityEnabled, packet);
            }

            delivery.mPacket = std::move(packet);
            DeliverInfraIfPacket(delivery, (action.mDuplicate && (action.mDuplicateDelayUs == 0)) ? 2 : 1);
        }
        else
        {
            uint64_t primaryTimeUs = PacketImpairment::AddDelayUs(mNow, action.mDelayUs);

            if (action.mDuplicate)
            {
                uint64_t dupTimeUs = PacketImpairment::AddDelayUs(primaryTimeUs, action.mDuplicateDelayUs);

                mImpairment.ScheduleInfraIfDelivery(mScheduler, primaryTimeUs, info.mSrcNodeId, info.mDstNodeId,
                                                    aLinkSecurityEnabled, packet);
                mImpairment.ScheduleInfraIfDelivery(mScheduler, dupTimeUs, info.mSrcNodeId, info.mDstNodeId,
                                                    aLinkSecurityEnabled, std::move(packet));
            }
            else
            {
                mImpairment.ScheduleInfraIfDelivery(mScheduler, primaryTimeUs, info.mSrcNodeId, info.mDstNodeId,
                                                    aLinkSecurityEnabled, std::move(packet));
            }
        }
    }

exit:
    return;
}

void Core::ProcessInfraIf(Node &aNode)
{
    uint32_t srcNodeId      = aNode.GetId();
    uint64_t resetCount     = mResetCount;
    uint64_t nodeResetCount = aNode.GetResetCount();
    Message *message;

    while ((mResetCount == resetCount) && (FindNodeById(srcNodeId) == &aNode) && aNode.IsPowered() &&
           (aNode.GetResetCount() == nodeResetCount) &&
           ((message = aNode.mInfraIf.mPendingTxQueue.GetHead()) != nullptr))
    {
        Ip6::Header header;
        Heap::Data  msgData;
        bool        linkSecurityEnabled;

        aNode.mInfraIf.mPendingTxQueue.Dequeue(*message);

        SuccessOrQuit(message->Read(0, header));

        VerifyOrQuit(message->GetLength() >= sizeof(Ip6::Header) && header.IsVersion6());

        SuccessOrQuit(msgData.SetFrom(*message, 0, message->GetLength()));
        linkSecurityEnabled = message->IsLinkSecurityEnabled();
        message->Free();

        DispatchInfraIfPacket(srcNodeId, header, msgData.GetBytes(), msgData.GetLength(), linkSecurityEnabled);
    }
}

bool Core::DeliverInfraIfPacketDirect(uint32_t                     aSrcNodeId,
                                      uint32_t                     aTargetNodeId,
                                      bool                         aLinkSecurityEnabled,
                                      const uint8_t               *aBytes,
                                      uint16_t                     aLength,
                                      const std::vector<uint32_t> *aExcludedDstNodeIds,
                                      uint8_t                      aCopyCount)
{
    struct NodeTarget
    {
        uint32_t mNodeId;
        uint64_t mResetCount;
    };

    struct ExternalTarget
    {
        uint32_t mNodeId;
        uint64_t mInstanceToken;
        uint64_t mPowerOffCount;
        uint64_t mInfraIfDisableCount;
    };

    bool                        delivered  = false;
    uint64_t                    resetCount = mResetCount;
    std::vector<NodeTarget>     rxNodes;
    std::vector<ExternalTarget> extRxNodes;

    VerifyOrExit(aCopyCount > 0);

    if (aTargetNodeId != kInvalidNodeId)
    {
        Node    *rxNode;
        uint64_t nodeResetCount;

        VerifyOrExit(aTargetNodeId != aSrcNodeId);
        VerifyOrExit((aExcludedDstNodeIds == nullptr) ||
                     (std::find(aExcludedDstNodeIds->begin(), aExcludedDstNodeIds->end(), aTargetNodeId) ==
                      aExcludedDstNodeIds->end()));

        rxNode = FindNodeById(aTargetNodeId);
        VerifyOrExit((rxNode != nullptr) && rxNode->IsPowered());
        nodeResetCount = rxNode->GetResetCount();

        for (uint8_t copy = 0; copy < aCopyCount; copy++)
        {
            VerifyOrExit(mResetCount == resetCount);

            rxNode = FindNodeById(aTargetNodeId);
            VerifyOrExit((rxNode != nullptr) && rxNode->IsPowered() && (rxNode->GetResetCount() == nodeResetCount));

            DeliverInfraIfPacketToNode(*rxNode, aBytes, aLength, aLinkSecurityEnabled);
            delivered = true;
        }

        ExitNow();
    }

    for (Node &rxNode : mNodes)
    {
        uint32_t rxNodeId = rxNode.GetId();

        if ((rxNodeId == aSrcNodeId) || !rxNode.IsPowered())
        {
            continue;
        }

        if ((aExcludedDstNodeIds != nullptr) && (std::find(aExcludedDstNodeIds->begin(), aExcludedDstNodeIds->end(),
                                                           rxNodeId) != aExcludedDstNodeIds->end()))
        {
            continue;
        }

        rxNodes.push_back(NodeTarget{rxNodeId, rxNode.GetResetCount()});
    }

    if (!mExternalNodes.empty())
    {
        extRxNodes.reserve(mExternalNodes.size());

        for (const auto &entry : mExternalNodes)
        {
            const ExternalNode &extRx = *entry.second;

            if ((extRx.mId == aSrcNodeId) || !extRx.mPowered || !extRx.mInfraIfEnabled ||
                (extRx.mCallbacks.mOnInfraIfRx == nullptr))
            {
                continue;
            }

            if ((aExcludedDstNodeIds != nullptr) && (std::find(aExcludedDstNodeIds->begin(), aExcludedDstNodeIds->end(),
                                                               extRx.mId) != aExcludedDstNodeIds->end()))
            {
                continue;
            }

            extRxNodes.push_back(
                ExternalTarget{extRx.mId, extRx.mInstanceToken, extRx.mPowerOffCount, extRx.mInfraIfDisableCount});
        }

        std::sort(extRxNodes.begin(), extRxNodes.end(),
                  [](const ExternalTarget &aFirst, const ExternalTarget &aSecond) {
                      return aFirst.mNodeId < aSecond.mNodeId;
                  });
    }

    for (uint8_t copy = 0; copy < aCopyCount; copy++)
    {
        for (const NodeTarget &target : rxNodes)
        {
            Node *rxNode;

            VerifyOrExit(mResetCount == resetCount);

            rxNode = FindNodeById(target.mNodeId);

            if ((rxNode != nullptr) && rxNode->IsPowered() && (rxNode->GetResetCount() == target.mResetCount))
            {
                DeliverInfraIfPacketToNode(*rxNode, aBytes, aLength, aLinkSecurityEnabled);
                delivered = true;
            }
        }

        for (const ExternalTarget &target : extRxNodes)
        {
            ExternalNode *extRx;

            VerifyOrExit(mResetCount == resetCount);

            extRx = FindExternalNodeById(target.mNodeId);

            if ((extRx != nullptr) && (extRx->mInstanceToken == target.mInstanceToken) &&
                (extRx->mPowerOffCount == target.mPowerOffCount) &&
                (extRx->mInfraIfDisableCount == target.mInfraIfDisableCount) && extRx->mPowered &&
                extRx->mInfraIfEnabled && (extRx->mCallbacks.mOnInfraIfRx != nullptr))
            {
                ExternalNodeCallbacks::InfraIfRxCallback callback = extRx->mCallbacks.mOnInfraIfRx;
                void                                    *context  = extRx->mCallbacks.mContext;

                callback(target.mNodeId, aBytes, aLength, context);
                delivered = true;
            }
        }
    }

exit:
    return delivered;
}

bool Core::ShouldBypassInfraIfLinkModel(uint32_t aSrcNodeId, const uint8_t *aBytes, uint16_t aLength) const
{
    bool bypass = true;

    VerifyOrExit(mInfraIfLinkModel.IsEnabled());

    {
        const InfraIfLinkParams &params = mInfraIfLinkModel.GetEffectiveParams(aSrcNodeId);

        VerifyOrExit(params.mEnabled);

        bypass = false;

        if (params.mBypassLinkLocal && (aLength >= sizeof(Ip6::Header)))
        {
            Ip6::Header header;

            memcpy(&header, aBytes, sizeof(header));

            if (header.IsVersion6() && (header.GetSource().IsLinkLocalUnicastOrMulticast() ||
                                        header.GetDestination().IsLinkLocalUnicastOrMulticast()))
            {
                bypass = true;
            }
        }
    }

exit:
    return bypass;
}

void Core::SubmitInfraIfLinkDelivery(uint32_t                     aSrcNodeId,
                                     uint32_t                     aTargetNodeId,
                                     bool                         aLinkSecurityEnabled,
                                     const uint8_t               *aBytes,
                                     uint16_t                     aLength,
                                     const std::vector<uint32_t> *aExcludedDstNodeIds)
{
    InfraIfLinkModel::SubmitResult submitResult = mInfraIfLinkModel.Submit(aSrcNodeId, aLength, mNow);

    VerifyOrExit(submitResult.mAccepted);

    {
        uint64_t                  deliveryId = mNextInfraIfDeliveryId++;
        auto                      inserted = mPendingInfraIfDeliveries.emplace(deliveryId, ScheduledInfraIfDelivery{});
        ScheduledInfraIfDelivery &entry    = inserted.first->second;

        entry.mDeliveryId          = deliveryId;
        entry.mSrcNodeId           = aSrcNodeId;
        entry.mTargetNodeId        = aTargetNodeId;
        entry.mLinkSecurityEnabled = aLinkSecurityEnabled;
        entry.mData.assign(aBytes, aBytes + aLength);

        if (submitResult.mMarkEcnCe && (entry.mData.size() >= sizeof(Ip6::Header)))
        {
            Ip6::Header header;

            memcpy(&header, entry.mData.data(), sizeof(header));

            if (header.IsVersion6() && ((sizeof(Ip6::Header) + header.GetPayloadLength()) == entry.mData.size()))
            {
                switch (header.GetEcn())
                {
                case Ip6::kEcnCapable0:
                case Ip6::kEcnCapable1:
                    header.SetEcn(Ip6::kEcnMarked);
                    memcpy(entry.mData.data(), &header, sizeof(header));
                    mInfraIfLinkModel.RecordEcnMarked();
                    break;

                case Ip6::kEcnNotCapable:
                case Ip6::kEcnMarked:
                    break;
                }
            }
        }

        if (aExcludedDstNodeIds != nullptr)
        {
            entry.mExcludedDstNodeIds = *aExcludedDstNodeIds;
        }

        entry.mEventId = mScheduler.ScheduleAt(submitResult.mDeliverAtUs, HandleInfraIfDelivery, &entry);
    }

exit:
    return;
}

void Core::DeliverInfraIfPacket(const PacketImpairment::InfraIfDelivery &aDelivery, uint8_t aCopyCount)
{
    uint16_t length;
    uint32_t targetNodeId;

    VerifyOrExit((aCopyCount > 0) && !aDelivery.mPacket.empty() &&
                 (aDelivery.mPacket.size() <= NumericLimits<uint16_t>::kMax));
    length       = static_cast<uint16_t>(aDelivery.mPacket.size());
    targetNodeId = (aDelivery.mDstNodeId != kBroadcastNodeId) ? aDelivery.mDstNodeId : kInvalidNodeId;

    if (!ShouldBypassInfraIfLinkModel(aDelivery.mSrcNodeId, aDelivery.mPacket.data(), length))
    {
        for (uint8_t copy = 0; copy < aCopyCount; copy++)
        {
            SubmitInfraIfLinkDelivery(aDelivery.mSrcNodeId, targetNodeId, aDelivery.mLinkSecurityEnabled,
                                      aDelivery.mPacket.data(), length, &aDelivery.mExcludedDstNodeIds);
        }

        ExitNow();
    }

    DeliverInfraIfPacketDirect(aDelivery.mSrcNodeId, targetNodeId, aDelivery.mLinkSecurityEnabled,
                               aDelivery.mPacket.data(), length, &aDelivery.mExcludedDstNodeIds, aCopyCount);

exit:
    return;
}

void Core::DeliverInfraIfPacketToNode(Node &aRxNode, const uint8_t *aBytes, uint16_t aLength, bool aLinkSecurityEnabled)
{
    Message::Settings settings(aLinkSecurityEnabled ? kWithLinkSecurity : kNoLinkSecurity, Message::kPriorityNormal);
    OwnedPtr<Message> messagePtr;

    if (aLength >= sizeof(Ip6::Header))
    {
        Ip6::Header header;

        memcpy(&header, aBytes, sizeof(header));

        if (header.IsVersion6())
        {
            settings.mPriority = Ip6::Ip6::DscpToPriority(header.GetDscp());
        }
    }

    UpdateActiveInstance(&aRxNode.GetInstance());

    SuccessOrExit(aRxNode.Get<MessagePool>().Allocate(Message::kTypeIp6, /* aReserveHeader */ 0, settings, messagePtr));
    SuccessOrExit(messagePtr->AppendBytes(aBytes, aLength));

    aRxNode.mInfraIf.Receive(*messagePtr);

exit:
    return;
}

void Core::CancelPendingInfraIfDeliveriesForTarget(uint32_t aNodeId)
{
    for (auto it = mPendingInfraIfDeliveries.begin(); it != mPendingInfraIfDeliveries.end();)
    {
        if (it->second.mTargetNodeId == aNodeId)
        {
            mScheduler.Cancel(it->second.mEventId);
            it = mPendingInfraIfDeliveries.erase(it);
        }
        else
        {
            if ((it->second.mTargetNodeId == kInvalidNodeId) &&
                (std::find(it->second.mExcludedDstNodeIds.begin(), it->second.mExcludedDstNodeIds.end(), aNodeId) ==
                 it->second.mExcludedDstNodeIds.end()))
            {
                it->second.mExcludedDstNodeIds.push_back(aNodeId);
            }

            ++it;
        }
    }
}

void Core::HandleInfraIfDelivery(void *aContext)
{
    Core::Get().HandleInfraIfDelivery(*static_cast<ScheduledInfraIfDelivery *>(aContext));
}

void Core::HandleInfraIfDelivery(ScheduledInfraIfDelivery &aDelivery)
{
    ScheduledInfraIfDelivery delivery   = std::move(aDelivery);
    uint64_t                 resetCount = mResetCount;
    bool                     delivered;

    mPendingInfraIfDeliveries.erase(delivery.mDeliveryId);

    VerifyOrExit(!delivery.mData.empty() && (delivery.mData.size() <= NumericLimits<uint16_t>::kMax));

    delivered = DeliverInfraIfPacketDirect(delivery.mSrcNodeId, delivery.mTargetNodeId, delivery.mLinkSecurityEnabled,
                                           delivery.mData.data(), static_cast<uint16_t>(delivery.mData.size()),
                                           &delivery.mExcludedDstNodeIds);

    if (delivered && (mResetCount == resetCount))
    {
        mInfraIfLinkModel.RecordDelivered();
    }

exit:
    return;
}

Node *Core::FindNodeByAddress(const Ip6::Address &aAddress)
{
    return mNodes.FindMatching(aAddress, Node::kAnyNetifAddress);
}

bool Core::IsThreadAddress(const Ip6::Address &aAddress)
{
    return mNodes.ContainsMatching(aAddress, Node::kThreadNetifAddress);
}

Node *Core::FindNodeByThreadAddress(const Ip6::Address &aAddress)
{
    return mNodes.FindMatching(aAddress, Node::kThreadNetifAddress);
}

Node *Core::FindNodeByInfraIfAddress(const Ip6::Address &aAddress)
{
    return mNodes.FindMatching(aAddress, Node::kInfraNetifAddress);
}

//---------------------------------------------------------------------------------------------------------------------

Core::IcmpEchoResponseContext::IcmpEchoResponseContext(Node &aNode, uint16_t aIdentifier)
    : mNode(aNode)
    , mIdentifier(aIdentifier)
    , mResponseReceived(false)
    , mExpectedSourceCheck(false)
{
}

void Core::HandleIcmpResponse(void                *aContext,
                              otMessage           *aMessage,
                              const otMessageInfo *aMessageInfo,
                              const otIcmp6Header *aIcmpHeader)
{
    OT_UNUSED_VARIABLE(aMessage);

    IcmpEchoResponseContext *context     = static_cast<IcmpEchoResponseContext *>(aContext);
    const Ip6::Icmp6Header  *header      = AsCoreTypePtr(aIcmpHeader);
    const Ip6::MessageInfo  *messageInfo = AsCoreTypePtr(aMessageInfo);

    VerifyOrQuit(context != nullptr);
    VerifyOrQuit(header != nullptr);
    VerifyOrQuit(messageInfo != nullptr);

    if ((header->GetType() == Ip6::Icmp6Header::kTypeEchoReply) && (header->GetId() == context->mIdentifier))
    {
        context->mResponseReceived = true;

        Log("Received Echo Reply on Node %u (%s) from %s", context->mNode.GetId(), context->mNode.GetName(),
            messageInfo->GetPeerAddr().ToString().AsCString());

        if (context->mExpectedSourceCheck)
        {
            Log("Verifying source address: Expected %s, Actual %s", context->mExpectedSource.ToString().AsCString(),
                messageInfo->GetSockAddr().ToString().AsCString());

            VerifyOrQuit(messageInfo->GetSockAddr() == context->mExpectedSource);
        }
    }
}

void Core::SendAndVerifyEchoRequest(Node               &aSender,
                                    const Ip6::Address &aDestination,
                                    uint16_t            aPayloadSize,
                                    uint8_t             aHopLimit,
                                    uint32_t            aResponseTimeout)
{
    static constexpr uint16_t kIdentifier = 0x1234;

    IcmpEchoResponseContext icmpContext(aSender, kIdentifier);
    Ip6::Icmp::Handler      icmpHandler(HandleIcmpResponse, &icmpContext);

    SuccessOrQuit(aSender.Get<Ip6::Icmp>().RegisterHandler(icmpHandler));

    aSender.SendEchoRequest(aDestination, kIdentifier, aPayloadSize, aHopLimit);
    AdvanceTime(aResponseTimeout);

    SuccessOrQuit(aSender.Get<Ip6::Icmp>().UnregisterHandler(icmpHandler));

    VerifyOrQuit(icmpContext.mResponseReceived);
}

void Core::SendAndVerifyEchoRequest(Node               &aSender,
                                    const Ip6::Address &aExpectedSource,
                                    const Ip6::Address &aDestination,
                                    uint16_t            aPayloadSize,
                                    uint8_t             aHopLimit,
                                    uint32_t            aResponseTimeout,
                                    bool                aForceSource)
{
    static constexpr uint16_t kIdentifier = 0x1234;

    IcmpEchoResponseContext icmpContext(aSender, kIdentifier);
    icmpContext.mExpectedSource      = aExpectedSource;
    icmpContext.mExpectedSourceCheck = true;

    Ip6::Icmp::Handler icmpHandler(HandleIcmpResponse, &icmpContext);

    SuccessOrQuit(aSender.Get<Ip6::Icmp>().RegisterHandler(icmpHandler));

    aSender.SendEchoRequest(aDestination, kIdentifier, aPayloadSize, aHopLimit,
                            aForceSource ? &aExpectedSource : nullptr);
    AdvanceTime(aResponseTimeout);

    SuccessOrQuit(aSender.Get<Ip6::Icmp>().UnregisterHandler(icmpHandler));

    VerifyOrQuit(icmpContext.mResponseReceived);
}

void Core::SendAndVerifyNoEchoResponse(Node               &aSender,
                                       const Ip6::Address &aDestination,
                                       uint16_t            aPayloadSize,
                                       uint8_t             aHopLimit,
                                       uint32_t            aResponseTimeout)
{
    static constexpr uint16_t kIdentifier = 0x1234;

    IcmpEchoResponseContext icmpContext(aSender, kIdentifier);
    Ip6::Icmp::Handler      icmpHandler(HandleIcmpResponse, &icmpContext);

    SuccessOrQuit(aSender.Get<Ip6::Icmp>().RegisterHandler(icmpHandler));

    aSender.SendEchoRequest(aDestination, kIdentifier, aPayloadSize, aHopLimit);
    AdvanceTime(aResponseTimeout);

    SuccessOrQuit(aSender.Get<Ip6::Icmp>().UnregisterHandler(icmpHandler));

    VerifyOrQuit(!icmpContext.mResponseReceived);
}

void Core::SendAndVerifyNoEchoResponse(Node               &aSender,
                                       const Ip6::Address &aSrcAddress,
                                       const Ip6::Address &aDestination,
                                       uint16_t            aPayloadSize,
                                       uint8_t             aHopLimit,
                                       uint32_t            aResponseTimeout)
{
    static constexpr uint16_t kIdentifier = 0x1234;

    IcmpEchoResponseContext icmpContext(aSender, kIdentifier);
    Ip6::Icmp::Handler      icmpHandler(HandleIcmpResponse, &icmpContext);

    SuccessOrQuit(aSender.Get<Ip6::Icmp>().RegisterHandler(icmpHandler));

    aSender.SendEchoRequest(aDestination, kIdentifier, aPayloadSize, aHopLimit, &aSrcAddress);
    AdvanceTime(aResponseTimeout);

    SuccessOrQuit(aSender.Get<Ip6::Icmp>().UnregisterHandler(icmpHandler));

    VerifyOrQuit(!icmpContext.mResponseReceived);
}

} // namespace Nexus
} // namespace ot
