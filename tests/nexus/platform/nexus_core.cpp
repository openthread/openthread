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
#include "thread/child_table.hpp"
#include "thread/mle.hpp"
#include "thread/network_data_leader.hpp"
#include "utils/parse_cmdline.hpp"

namespace ot {
namespace Nexus {

Core *Core::sCore  = nullptr;
bool  Core::sInUse = false;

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
    , mSaveNodeLogs(false)
    , mRandomSeed(kDefaultRandomSeed)
    , mNow(0)
{
    const char *pcapFile;
    const char *saveLogs;

    VerifyOrQuit(!sInUse);
    sCore  = this;
    sInUse = true;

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
}

void Core::SetRandomSeed(uint64_t aSeed)
{
    mRandomSeed = aSeed;
    mPrng.Seed(aSeed);
    mRadioModel.Reset(aSeed);
    mRadioModel.AdvanceTime(mNow);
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
        node->mRadio.CancelScheduledTx();
        node->mRadio.CancelEnergyScan();
        mNodes.Pop();
    }

    UpdateActiveInstance(nullptr);
}

Core::~Core(void)
{
    mScheduler.Clear();
    mPendingActionNodes.clear();
    mNodesById.clear();
#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    mNodesByExtAddr.clear();
#endif
    mSpatialIndex.Clear();
    mTxCandidates.clear();

    DestroyAllNodes();
    sInUse = false;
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

void Core::NotifyNodeStateChanged(Node &aNode)
{
    for (Observer &observer : mObservers)
    {
        observer.OnNodeStateChanged(&aNode);
    }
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

Node &Core::CreateNode(void)
{
    Node *node;

    node = Node::Allocate();
    VerifyOrQuit(node != nullptr);

    node->GetInstance().SetId(mCurNodeId++);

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

    node->Get<NeighborTable>().RegisterCallback(&Core::HandleNeighborTableChanged);
    SuccessOrQuit(node->Get<Notifier>().RegisterCallback(&Core::HandleStateChanged, node));

    NotifyNodeStateChanged(*node);

    return *node;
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

    UpdateActiveInstance(&node->GetInstance());
    node->mInfraIf.Reset();
    node->mAlarmMilli.Reset();
    node->mAlarmMicro.Reset();
    node->mRadio.CancelScheduledTx();
    node->mRadio.CancelEnergyScan();
    node->mPendingTasklet = false;
    ClearPendingAction(*node);

    VerifyOrQuit(mNodes.RemoveAndFree(*node));
    UpdateActiveInstance(nullptr);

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

    if ((node != nullptr) && ((aFlags & OT_CHANGED_THREAD_NETDATA) != 0))
    {
        core.UpdateLowpanContexts(*node);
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
        alarmTime = ((mNow / 1000u) + static_cast<uint64_t>(alarm.mAlarmTime - GetNow())) * 1000u;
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
        alarmTime = mNow + static_cast<uint64_t>(alarm.mAlarmTime - GetNowMicro());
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

    txTime                    = Max(radio.mScheduledTxTime, mNow);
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
    mScheduler.Clear();
    mPendingActionNodes.clear();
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
    mCurNodeId = 0;
    mNow       = 0;
    mPrng.Seed(mRandomSeed);
    mRadioModel.Reset(mRandomSeed);

    for (Observer &observer : mObservers)
    {
        observer.OnClearEvents();
    }
}

void Core::AdvanceTime(uint32_t aDuration)
{
    uint64_t targetTime = mNow + (static_cast<uint64_t>(aDuration) * 1000u);
    uint64_t nextEventTime;

    mRadioModel.AdvanceTime(mNow);
    ProcessPendingActions();

    while (mScheduler.GetNextEventTimeUs(nextEventTime) && (nextEventTime <= targetTime))
    {
        mRadioModel.AdvanceTime(Max(mNow, nextEventTime));
        VerifyOrQuit(mScheduler.DispatchNext(targetTime, mNow));
        ProcessPendingActions();
    }

    mNow = targetTime;
    mRadioModel.AdvanceTime(mNow);
}

void Core::ProcessPendingActions(void)
{
    while (!mPendingActionNodes.empty())
    {
        Node *node = mPendingActionNodes.front();

        mPendingActionNodes.pop_front();
        node->mHasPendingAction = false;
        ProcessPendingActions(*node);
    }
}

void Core::ProcessPendingActions(Node &aNode)
{
    VerifyOrExit(aNode.IsPowered());

    if (aNode.mPendingTasklet)
    {
        aNode.mPendingTasklet = false;
        otTaskletsProcess(&aNode.GetInstance());
    }

    if (aNode.IsPowered() && (aNode.mRadio.mState == Radio::kStateTransmit))
    {
        ProcessRadioTx(aNode, aNode.mRadio.mTxFrame, kRegularTx);
    }

    if (aNode.IsPowered())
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
    aNode.mRadio.mScheduledTxPending = false;
    aNode.mRadio.mScheduledTxEventId = Scheduler::kInvalidEventId;

    VerifyOrExit(aNode.IsPowered());

    if (mNow > aNode.mRadio.mScheduledTxTime)
    {
        otPlatRadioScheduledTxDone(&aNode.GetInstance(), nullptr, kErrorAbort);
    }
    else
    {
        ProcessRadioTx(aNode, aNode.mRadio.mScheduledTxFrame, kScheduledTx);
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

void Core::ProcessRadioTx(Node &aNode, Radio::Frame &aTxFrame, TxType aTxType)
{
    Mac::TxFrame::ParseInfo txFrameInfo;
    Mac::Address            dstAddr;
    uint16_t                dstPanId;
    bool                    ackRequested;
    bool                    ackFramePending = false;
    AckPriority             ackPriority     = kAckPriorityNone;
    Node                   *ackNode         = nullptr;
    Radio::Frame            ackFrame;
    Radio::Frame           *ackFramePtr = nullptr;
    Error                   txError;
    const Neighbor         *dstNeighbor = nullptr;
    Position                txPos;
    std::vector<uint32_t>   txCandidates;
#if OPENTHREAD_CONFIG_MLE_LINK_METRICS_SUBJECT_ENABLE
    int8_t ackRxRssi = OT_RADIO_RSSI_INVALID;
#endif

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

    // A transmitted frame has no single RSSI or LQI, since each receiver sees its own.
    mPcap.WriteFrame(aTxFrame, mNow, OT_RADIO_RSSI_INVALID, OT_RADIO_LQI_NONE);

    if (!mObservers.IsEmpty())
    {
        uint32_t    dstNodeId   = 0xffff; // Default to broadcast / unknown
        AckPriority dstPriority = kAckPriorityNone;

        if (!dstAddr.IsBroadcast())
        {
            for (Node &rxNode : mNodes)
            {
                if (&rxNode == &aNode)
                {
                    continue;
                }

                if (rxNode.mRadio.Matches(dstAddr, dstPanId))
                {
                    AckPriority priority = DetermineAckPriority(aNode, rxNode, dstNeighbor);

                    if (priority > dstPriority)
                    {
                        dstPriority = priority;
                        dstNodeId   = rxNode.GetInstance().GetId();
                    }
                }
            }
        }

        if (!dstAddr.IsBroadcast() && dstNodeId == 0xffff)
        {
            Log("ProcessRadio: Failed to resolve dstNodeId for unicast from node %u to %s", aNode.GetInstance().GetId(),
                dstAddr.ToString().AsCString());
        }

        for (Observer &observer : mObservers)
        {
            observer.OnPacketEvent(aNode.GetInstance().GetId(), dstNodeId, aTxFrame.GetPsdu(), aTxFrame.GetLength());
        }
    }

    if (aTxType == kRegularTx)
    {
        otPlatRadioTxStarted(&aNode.GetInstance(), &aTxFrame);
    }

    txPos = Position{static_cast<double>(aNode.GetPositionX()), static_cast<double>(aNode.GetPositionY()),
                     static_cast<double>(aNode.GetPositionZ())};
    mSpatialIndex.QueryRadius(txPos, mRadioModel.GetMaxSearchRadius(aNode), txCandidates);

    for (uint32_t rxNodeId : txCandidates)
    {
        Node *rxNode = FindNodeById(rxNodeId);
        bool  matchesDst;

        if ((rxNode == nullptr) || (rxNode == &aNode) || !rxNode->IsPowered() ||
            !rxNode->mRadio.CanReceiveOnChannel(aTxFrame.GetChannel()))
        {
            continue;
        }

        matchesDst = rxNode->mRadio.Matches(dstAddr, dstPanId);

        if (matchesDst || rxNode->mRadio.mPromiscuous)
        {
            Radio::Frame rxFrame(aTxFrame);
            int16_t      localRssi = mRadioModel.ComputeRssi(aNode, *rxNode);

            rxFrame.mInfo.mRxInfo.mTimestamp = mNow;

            if (mRadioModel.ShouldDropPacket(aNode, *rxNode, localRssi))
            {
                continue;
            }

            rxFrame.mInfo.mRxInfo.mRssi = ClampToInt8(localRssi);
            rxFrame.mInfo.mRxInfo.mLqi  = kDefaultRxLqi;

            if (matchesDst && !dstAddr.IsNone() && !dstAddr.IsBroadcast() && ackRequested)
            {
                AckPriority priority = DetermineAckPriority(aNode, *rxNode, dstNeighbor);

                if (priority > kAckPriorityNone)
                {
                    bool framePending = rxNode->mRadio.HasFramePendingFor(txFrameInfo.mAddrs.mSource);

                    rxFrame.mInfo.mRxInfo.mAckedWithFramePending = framePending;

                    if (priority > ackPriority)
                    {
                        ackPriority     = priority;
                        ackFramePending = framePending;
                        ackNode         = rxNode;
#if OPENTHREAD_CONFIG_MLE_LINK_METRICS_SUBJECT_ENABLE
                        ackRxRssi = rxFrame.mInfo.mRxInfo.mRssi;
#endif
                    }
                }
            }

            otPlatRadioReceiveDone(&rxNode->GetInstance(), &rxFrame, kErrorNone);
        }
    }

    VerifyOrExit(aNode.IsPowered());

    if (aTxType == kRegularTx)
    {
        aNode.mRadio.mChannel = aTxFrame.mChannel;
        aNode.mRadio.mState   = Radio::kStateReceive;
    }

    if ((ackNode != nullptr) && ackNode->IsPowered())
    {
        const Mac::RxFrame &rxFrame = static_cast<const Mac::RxFrame &>(static_cast<const Mac::Frame &>(aTxFrame));
        int16_t             ackRssi;

        if (txFrameInfo.mVersion == Mac::Frame::kVersion2015)
        {
            uint8_t ackIeData[OT_ACK_IE_MAX_SIZE];
            uint8_t ackIeDataLength = 0;

#if OPENTHREAD_CONFIG_MAC_CSL_RECEIVER_ENABLE
            if ((ackNode->mRadio.mRadioContext.mCslPeriod > 0) &&
                otMacFrameSrcAddrMatchCslReceiverPeer(&aTxFrame, &ackNode->mRadio.mRadioContext))
            {
                ackIeDataLength = otMacFrameGenerateCslIeTemplate(ackIeData);
            }
#endif

#if OPENTHREAD_CONFIG_MLE_LINK_METRICS_SUBJECT_ENABLE
            {
                uint8_t linkMetricsData[OT_ENH_PROBING_IE_DATA_MAX_SIZE];
                uint8_t linkMetricsDataLen;

                if (!txFrameInfo.mAddrs.mSource.IsNone())
                {
                    linkMetricsDataLen = ackNode->mRadio.GenerateEnhAckProbingData(
                        txFrameInfo.mAddrs.mSource, kDefaultRxLqi, ackRxRssi, linkMetricsData);

                    if (linkMetricsDataLen > 0)
                    {
                        ackIeDataLength += otMacFrameGenerateEnhAckProbingIe(ackIeData + ackIeDataLength,
                                                                             linkMetricsData, linkMetricsDataLen);
                    }
                }
            }
#endif
            SuccessOrExit(ackFrame.GenerateEnhAck(rxFrame, ackFramePending, ackIeData, ackIeDataLength));
            SuccessOrExit(otMacFrameProcessTxSfd(&ackFrame, mNow, &ackNode->mRadio.mRadioContext));
        }
        else
        {
            ackFrame.GenerateImmAck(rxFrame, ackFramePending);
        }

        ackFrame.UpdateFcs();

        ackRssi = mRadioModel.ComputeRssi(*ackNode, aNode);

        ackFrame.mInfo.mRxInfo.mRssi      = ClampToInt8(ackRssi);
        ackFrame.mInfo.mRxInfo.mLqi       = kDefaultRxLqi;
        ackFrame.mInfo.mRxInfo.mTimestamp = mNow;

        mPcap.WriteFrame(ackFrame, mNow, ackFrame.mInfo.mRxInfo.mRssi, ackFrame.mInfo.mRxInfo.mLqi);

        if (!mRadioModel.ShouldDropPacket(*ackNode, aNode, ackRssi))
        {
            ackFramePtr = &ackFrame;
            txError     = kErrorNone;
        }
    }

    switch (aTxType)
    {
    case kRegularTx:
        otPlatRadioTxDone(&aNode.GetInstance(), &aTxFrame, ackFramePtr, txError);
        break;
    case kScheduledTx:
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

void Core::ProcessInfraIf(Node &aNode)
{
    // Deliver pending packets on the infrastructure interface.

    Message *message;

    while ((message = aNode.mInfraIf.mPendingTxQueue.GetHead()) != nullptr)
    {
        Ip6::Header header;
        Node       *targetNode = nullptr;
        Heap::Data  msgData;

        aNode.mInfraIf.mPendingTxQueue.Dequeue(*message);

        SuccessOrQuit(message->Read(0, header));

        VerifyOrQuit(message->GetLength() >= sizeof(Ip6::Header) && header.IsVersion6());

        SuccessOrQuit(msgData.SetFrom(*message, 0, message->GetLength()));

        {
            InfraIf::LinkLayerAddress srcMac;
            InfraIf::LinkLayerAddress dstMac;

            aNode.mInfraIf.GetLinkLayerAddress(srcMac);

            if (header.GetDestination().IsMulticast())
            {
                dstMac.mLength     = 6;
                dstMac.mAddress[0] = 0x33;
                dstMac.mAddress[1] = 0x33;
                dstMac.mAddress[2] = header.GetDestination().mFields.m8[12];
                dstMac.mAddress[3] = header.GetDestination().mFields.m8[13];
                dstMac.mAddress[4] = header.GetDestination().mFields.m8[14];
                dstMac.mAddress[5] = header.GetDestination().mFields.m8[15];
            }
            else
            {
                Node *dstNode = FindNodeByInfraIfAddress(header.GetDestination());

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

            mPcap.WritePacket(srcMac, dstMac, msgData.GetBytes(), msgData.GetLength(), mNow);
        }

        if (!header.GetDestination().IsMulticast())
        {
            if (!IsThreadAddress(header.GetDestination()))
            {
                targetNode = FindNodeByAddress(header.GetDestination());
            }
        }

        for (Node &rxNode : mNodes)
        {
            if ((&rxNode == &aNode) || !rxNode.IsPowered())
            {
                continue;
            }

            if (targetNode != nullptr && &rxNode != targetNode)
            {
                continue;
            }

            rxNode.mInfraIf.Receive(*message);
        }

        message->Free();
    }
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
