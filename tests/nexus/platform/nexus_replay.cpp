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

#include "nexus_replay.hpp"

#include <cmath>
#include <cstring>
#include <set>

#include <openthread/platform/radio.h>

#include "nexus_core.hpp"
#include "nexus_kpi.hpp"
#include "nexus_node.hpp"
#include "nexus_radio_model.hpp"
#include "nexus_utils.hpp"
#include "common/code_utils.hpp"
#include "common/encoding.hpp"
#include "common/num_utils.hpp"
#include "thread/child_table.hpp"
#include "thread/mle.hpp"
#include "thread/neighbor.hpp"
#include "thread/router_table.hpp"

namespace ot {
namespace Nexus {

#ifndef __EMSCRIPTEN__

namespace {

const char *PresetToString(RadioModel::Preset aPreset)
{
    const char *str = "InstantDefault";

    switch (aPreset)
    {
    case RadioModel::kInstantDefault:
        str = "InstantDefault";
        break;
    case RadioModel::kIdeal:
        str = "Ideal";
        break;
    case RadioModel::kIdealRssi:
        str = "IdealRssi";
        break;
    case RadioModel::kMutualInterference:
        str = "MutualInterference";
        break;
    case RadioModel::kMidisc:
        str = "Midisc";
        break;
    case RadioModel::kOutdoor:
        str = "Outdoor";
        break;
    }

    return str;
}

size_t ValidUtf8SequenceLength(const unsigned char *aBytes)
{
    size_t        len = 0;
    unsigned char b0  = aBytes[0];

    if ((b0 >= 0xc2) && (b0 <= 0xdf))
    {
        if ((aBytes[1] & 0xc0) == 0x80)
        {
            len = 2;
        }
    }
    else if ((b0 >= 0xe0) && (b0 <= 0xef))
    {
        unsigned char b1 = aBytes[1];

        if (((b1 & 0xc0) == 0x80) && ((aBytes[2] & 0xc0) == 0x80))
        {
            if (!((b0 == 0xe0) && (b1 < 0xa0)) && !((b0 == 0xed) && (b1 >= 0xa0)))
            {
                len = 3;
            }
        }
    }
    else if ((b0 >= 0xf0) && (b0 <= 0xf4))
    {
        unsigned char b1 = aBytes[1];

        if (((b1 & 0xc0) == 0x80) && ((aBytes[2] & 0xc0) == 0x80) && ((aBytes[3] & 0xc0) == 0x80))
        {
            if (!((b0 == 0xf0) && (b1 < 0x90)) && !((b0 == 0xf4) && (b1 >= 0x90)))
            {
                len = 4;
            }
        }
    }

    return len;
}

} // namespace

bool ReplayRecorder::CachedNode::operator==(const CachedNode &aOther) const
{
    return (mId == aOther.mId) && (mX == aOther.mX) && (mY == aOther.mY) && (mZ == aOther.mZ) &&
           (mRole == aOther.mRole) && (mRloc16 == aOther.mRloc16) && (mPartitionId == aOther.mPartitionId) &&
           (mParentId == aOther.mParentId) && (mRadioRange == aOther.mRadioRange) && (mFailed == aOther.mFailed) &&
           (mExtAddr == aOther.mExtAddr) && (mLabel == aOther.mLabel);
}

bool ReplayRecorder::LinkKey::operator<(const LinkKey &aOther) const
{
    return (mSrc != aOther.mSrc) ? (mSrc < aOther.mSrc)
                                 : ((mDst != aOther.mDst) ? (mDst < aOther.mDst) : (mKind < aOther.mKind));
}

bool ReplayRecorder::CachedLink::operator==(const CachedLink &aOther) const
{
    return (mHasRssi == aOther.mHasRssi) && (!mHasRssi || (mRssiDbm == aOther.mRssiDbm)) &&
           (mHasLqi == aOther.mHasLqi) && (!mHasLqi || (mLqi == aOther.mLqi));
}

ReplayRecorder::ReplayRecorder(void) = default;

ReplayRecorder::~ReplayRecorder(void) { Close(); }

Error ReplayRecorder::Open(const char *aFilename)
{
    Error error = kErrorNone;

    VerifyOrExit((aFilename != nullptr) && (aFilename[0] != '\0'), error = kErrorInvalidArgs);

    Close();
    mEventCount = 0;

    mFile = fopen(aFilename, "wb");
    VerifyOrExit(mFile != nullptr, error = kErrorFailed);

    mLineBuffer.reserve(kInitialLineBufSize);

exit:
    return error;
}

void ReplayRecorder::Close(void)
{
    mNodes.clear();
    mLinks.clear();
    mLineBuffer.clear();

    VerifyOrExit(mFile != nullptr);

    IgnoreReturnValue(fflush(mFile));
    IgnoreReturnValue(fclose(mFile));
    mFile = nullptr;

exit:
    return;
}

bool ReplayRecorder::IsOpen(void) const { return (mFile != nullptr); }

uint64_t ReplayRecorder::GetEventCount(void) const { return mEventCount; }

bool ReplayRecorder::IsConnected(void) const { return false; }

bool ReplayRecorder::IsValidNodeId(uint32_t aNodeId)
{
    return (aNodeId != kInvalidNodeId) && (aNodeId != kBroadcastNodeId);
}

uint32_t ReplayRecorder::ToVizNodeId(uint32_t aNodeId) { return aNodeId + 1u; }

uint32_t ReplayRecorder::ToVizOptionalNodeId(uint32_t aNodeId)
{
    return IsValidNodeId(aNodeId) ? ToVizNodeId(aNodeId) : 0u;
}

double ReplayRecorder::SanitizeDouble(double aValue)
{
    double sanitized = std::isfinite(aValue) ? aValue : 0.0;

    return (sanitized == 0.0) ? 0.0 : sanitized;
}

double ReplayRecorder::SanitizeNonNegativeDouble(double aValue)
{
    double sanitized = (std::isfinite(aValue) && (aValue >= 0.0)) ? aValue : 0.0;

    return (sanitized == 0.0) ? 0.0 : sanitized;
}

ReplayRecorder::VizNodeRole ReplayRecorder::GetVizRole(const Node &aNode)
{
    VizNodeRole     vizRole = VizNodeRole::kDisabled;
    const Mle::Mle &mle     = aNode.Get<Mle::Mle>();

    switch (mle.GetRole())
    {
    case Mle::kRoleDisabled:
        vizRole = VizNodeRole::kDisabled;
        break;
    case Mle::kRoleDetached:
        vizRole = VizNodeRole::kDetached;
        break;
    case Mle::kRoleLeader:
        vizRole = VizNodeRole::kLeader;
        break;
    case Mle::kRoleRouter:
        vizRole = VizNodeRole::kRouter;
        break;
    case Mle::kRoleChild:
        if (mle.IsFullThreadDevice())
        {
            vizRole = mle.IsRouterRoleAllowed() ? VizNodeRole::kReed : VizNodeRole::kFed;
        }
        else
        {
            vizRole = mle.IsRxOnWhenIdle() ? VizNodeRole::kMed : VizNodeRole::kSed;
        }
        break;
    }

    return vizRole;
}

const char *ReplayRecorder::VizRoleToString(VizNodeRole aRole)
{
    const char *str = "disabled";

    switch (aRole)
    {
    case VizNodeRole::kDisabled:
        str = "disabled";
        break;
    case VizNodeRole::kDetached:
        str = "detached";
        break;
    case VizNodeRole::kLeader:
        str = "leader";
        break;
    case VizNodeRole::kRouter:
        str = "router";
        break;
    case VizNodeRole::kReed:
        str = "reed";
        break;
    case VizNodeRole::kFed:
        str = "fed";
        break;
    case VizNodeRole::kMed:
        str = "med";
        break;
    case VizNodeRole::kSed:
        str = "sed";
        break;
    }

    return str;
}

const char *ReplayRecorder::LinkKindToString(LinkKind aKind)
{
    const char *str = "neighbor";

    switch (aKind)
    {
    case LinkKind::kParent:
        str = "parent";
        break;
    case LinkKind::kRouter:
        str = "router";
        break;
    case LinkKind::kChild:
        str = "child";
        break;
    case LinkKind::kNeighbor:
        str = "neighbor";
        break;
    }

    return str;
}

ReplayRecorder::CachedNode ReplayRecorder::CaptureNode(Node &aNode)
{
    CachedNode  cached;
    Mle::Mle   &mle  = aNode.Get<Mle::Mle>();
    const char *name = aNode.GetName();

    cached.mId          = ToVizNodeId(aNode.GetId());
    cached.mX           = SanitizeDouble(static_cast<double>(aNode.GetPositionX()));
    cached.mY           = SanitizeDouble(static_cast<double>(aNode.GetPositionY()));
    cached.mZ           = SanitizeDouble(static_cast<double>(aNode.GetPositionZ()));
    cached.mRole        = GetVizRole(aNode);
    cached.mRloc16      = mle.GetRloc16();
    cached.mPartitionId = mle.GetLeaderData().GetPartitionId();
    cached.mParentId    = 0;
    cached.mRadioRange  = SanitizeNonNegativeDouble(static_cast<double>(aNode.GetRadioRange()));
    cached.mFailed      = !aNode.IsPowered();
    cached.mExtAddr     = aNode.Get<Mac::Mac>().GetExtAddress().ToString().AsCString();

    if (mle.IsChild() && mle.GetParent().IsStateValid())
    {
        Node *parentNode = Core::Get().FindNodeByExtAddress(mle.GetParent().GetExtAddress());

        if ((parentNode != nullptr) && (parentNode != &aNode) && IsValidNodeId(parentNode->GetId()))
        {
            cached.mParentId = ToVizNodeId(parentNode->GetId());
        }
    }

    if ((name != nullptr) && (name[0] != '\0'))
    {
        cached.mLabel.assign(name, Min<size_t>(strlen(name), kMaxLabelLength));
    }

    return cached;
}

ReplayRecorder::CachedLink ReplayRecorder::CaptureNeighborLink(const Neighbor &aNeighbor)
{
    CachedLink link;
    int8_t     rssi = aNeighbor.GetLinkInfo().GetAverageRss();

    link.mLqi    = Min<uint8_t>(aNeighbor.GetLinkQualityIn(), kMaxLqi);
    link.mHasLqi = true;

    if (rssi != OT_RADIO_RSSI_INVALID)
    {
        link.mRssiDbm = rssi;
        link.mHasRssi = true;
    }

    return link;
}

void ReplayRecorder::FormatPacketSummary(const PacketEvent &aEvent, char *aBuf, size_t aBufSize)
{
    static constexpr uint16_t kFcfSeqSuppression = 1u << 8;
    static constexpr uint16_t kFcfVersionShift   = 12;
    static constexpr uint16_t kFcfVersionMask    = 0x03u;
    static constexpr uint16_t kVersion2015       = 2u;

    MacFrameType frameType = KpiTracker::ClassifyMacFrameType(aEvent.mData, aEvent.mLength);
    const char  *typeName;
    bool         hasSeqNum = false;

    switch (frameType)
    {
    case MacFrameType::kBeacon:
        typeName = "Beacon";
        break;
    case MacFrameType::kData:
        typeName = "Data";
        break;
    case MacFrameType::kAck:
        typeName = "ACK";
        break;
    case MacFrameType::kCommand:
        typeName = "Command";
        break;
    case MacFrameType::kUnknown:
        typeName = aEvent.mIsAck ? "ACK" : "Frame";
        break;
    }

    if ((frameType != MacFrameType::kUnknown) && (aEvent.mData != nullptr) && (aEvent.mLength >= 3))
    {
        uint16_t fcf           = LittleEndian::ReadUint16(aEvent.mData);
        bool     isVersion2015 = (((fcf >> kFcfVersionShift) & kFcfVersionMask) == kVersion2015);

        hasSeqNum = !(isVersion2015 && ((fcf & kFcfSeqSuppression) != 0));
    }

    if (hasSeqNum)
    {
        snprintf(aBuf, aBufSize, "%s (seq=%u)", typeName, static_cast<unsigned int>(aEvent.mData[2]));
    }
    else
    {
        snprintf(aBuf, aBufSize, "%s", typeName);
    }
}

ReplayRecorder::NodeStats ReplayRecorder::ComputeStats(void) const
{
    NodeStats          stats;
    std::set<uint32_t> partitions;

    for (const auto &entry : mNodes)
    {
        const CachedNode &node = entry.second;

        stats.mTotal++;

        if (node.mFailed)
        {
            stats.mFailed++;
            continue;
        }

        switch (node.mRole)
        {
        case VizNodeRole::kDisabled:
            stats.mDisabled++;
            break;
        case VizNodeRole::kDetached:
            stats.mDetached++;
            break;
        case VizNodeRole::kLeader:
            stats.mLeaders++;
            partitions.insert(node.mPartitionId);
            break;
        case VizNodeRole::kRouter:
            stats.mRouters++;
            partitions.insert(node.mPartitionId);
            break;
        case VizNodeRole::kReed:
        case VizNodeRole::kFed:
        case VizNodeRole::kMed:
        case VizNodeRole::kSed:
            stats.mChildren++;
            partitions.insert(node.mPartitionId);
            break;
        }
    }

    stats.mPartitions = static_cast<uint32_t>(partitions.size());

    return stats;
}

void ReplayRecorder::AppendUint64(uint64_t aValue)
{
    char buf[32];

    snprintf(buf, sizeof(buf), "%llu", static_cast<unsigned long long>(aValue));
    mLineBuffer.append(buf);
}

void ReplayRecorder::AppendInt64(int64_t aValue)
{
    char buf[32];

    snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(aValue));
    mLineBuffer.append(buf);
}

void ReplayRecorder::AppendDouble(double aValue)
{
    char buf[32];

    snprintf(buf, sizeof(buf), "%.7g", SanitizeDouble(aValue));
    mLineBuffer.append(buf);
}

void ReplayRecorder::AppendBool(bool aValue) { mLineBuffer.append(aValue ? "true" : "false"); }

void ReplayRecorder::AppendJsonString(const char *aStr)
{
    mLineBuffer.push_back('"');

    if (aStr != nullptr)
    {
        while (*aStr != '\0')
        {
            unsigned char ch = static_cast<unsigned char>(*aStr++);

            switch (ch)
            {
            case '"':
                mLineBuffer.append("\\\"");
                break;
            case '\\':
                mLineBuffer.append("\\\\");
                break;
            case '\b':
                mLineBuffer.append("\\b");
                break;
            case '\f':
                mLineBuffer.append("\\f");
                break;
            case '\n':
                mLineBuffer.append("\\n");
                break;
            case '\r':
                mLineBuffer.append("\\r");
                break;
            case '\t':
                mLineBuffer.append("\\t");
                break;
            default:
                if (ch < 0x20)
                {
                    char buf[8];

                    snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(ch));
                    mLineBuffer.append(buf);
                }
                else if (ch >= 0x80)
                {
                    const unsigned char *bytes  = reinterpret_cast<const unsigned char *>(aStr - 1);
                    size_t               seqLen = ValidUtf8SequenceLength(bytes);

                    if (seqLen > 0)
                    {
                        mLineBuffer.append(aStr - 1, seqLen);
                        aStr += seqLen - 1;
                    }
                    else
                    {
                        mLineBuffer.append("\\ufffd");
                    }
                }
                else
                {
                    mLineBuffer.push_back(static_cast<char>(ch));
                }
                break;
            }
        }
    }

    mLineBuffer.push_back('"');
}

void ReplayRecorder::AppendNodeJson(const CachedNode &aNode)
{
    mLineBuffer.append("{\"id\":");
    AppendUint64(aNode.mId);
    mLineBuffer.append(",\"x\":");
    AppendDouble(aNode.mX);
    mLineBuffer.append(",\"y\":");
    AppendDouble(aNode.mY);
    mLineBuffer.append(",\"z\":");
    AppendDouble(aNode.mZ);
    mLineBuffer.append(",\"role\":");
    AppendJsonString(VizRoleToString(aNode.mRole));
    mLineBuffer.append(",\"rloc16\":");
    AppendUint64(aNode.mRloc16);
    mLineBuffer.append(",\"ext_addr\":");
    AppendJsonString(aNode.mExtAddr.c_str());
    mLineBuffer.append(",\"partition_id\":");
    AppendUint64(aNode.mPartitionId);
    mLineBuffer.append(",\"parent_id\":");
    AppendUint64(aNode.mParentId);
    mLineBuffer.append(",\"radio_range\":");
    AppendDouble(aNode.mRadioRange);
    mLineBuffer.append(",\"failed\":");
    AppendBool(aNode.mFailed);
    mLineBuffer.append(",\"kind\":\"inproc\"");

    if (!aNode.mLabel.empty())
    {
        mLineBuffer.append(",\"label\":");
        AppendJsonString(aNode.mLabel.c_str());
    }

    mLineBuffer.push_back('}');
}

void ReplayRecorder::AppendLinkJson(const LinkKey &aKey, const CachedLink &aLink)
{
    mLineBuffer.append("{\"src\":");
    AppendUint64(aKey.mSrc);
    mLineBuffer.append(",\"dst\":");
    AppendUint64(aKey.mDst);
    mLineBuffer.append(",\"kind\":");
    AppendJsonString(LinkKindToString(aKey.mKind));

    if (aLink.mHasRssi)
    {
        mLineBuffer.append(",\"rssi_dbm\":");
        AppendInt64(aLink.mRssiDbm);
    }

    if (aLink.mHasLqi)
    {
        mLineBuffer.append(",\"lqi\":");
        AppendUint64(Min<uint8_t>(aLink.mLqi, kMaxLqi));
    }

    mLineBuffer.push_back('}');
}

void ReplayRecorder::AppendStatsJson(const NodeStats &aStats)
{
    mLineBuffer.append("{\"total\":");
    AppendUint64(aStats.mTotal);
    mLineBuffer.append(",\"leaders\":");
    AppendUint64(aStats.mLeaders);
    mLineBuffer.append(",\"routers\":");
    AppendUint64(aStats.mRouters);
    mLineBuffer.append(",\"children\":");
    AppendUint64(aStats.mChildren);
    mLineBuffer.append(",\"detached\":");
    AppendUint64(aStats.mDetached);
    mLineBuffer.append(",\"disabled\":");
    AppendUint64(aStats.mDisabled);
    mLineBuffer.append(",\"failed\":");
    AppendUint64(aStats.mFailed);
    mLineBuffer.append(",\"partitions\":");
    AppendUint64(aStats.mPartitions);
    mLineBuffer.push_back('}');
}

Error ReplayRecorder::WriteLine(void)
{
    Error  error = kErrorNone;
    size_t len;

    VerifyOrExit(mFile != nullptr, error = kErrorInvalidState);

    mLineBuffer.push_back('\n');
    len = mLineBuffer.size();

    VerifyOrExit((fwrite(mLineBuffer.data(), 1, len, mFile) == len) && (fflush(mFile) == 0), error = kErrorFailed);
    mEventCount++;

exit:
    if (error == kErrorFailed)
    {
        Close();
    }

    return error;
}

void ReplayRecorder::EmitSnapshot(void)
{
    NodeStats stats;
    bool      first;

    VerifyOrExit(mFile != nullptr);

    stats = ComputeStats();

    mLineBuffer.clear();
    mLineBuffer.append("{\"v\":1,\"type\":\"event.snapshot\",\"ts_us\":");
    AppendUint64(Core::Get().GetNowMicro64());
    mLineBuffer.append(",\"engine\":\"nexus\",\"speed\":0,\"paused\":false,\"rf_model\":");
    AppendJsonString(PresetToString(Core::Get().GetRadioModel().GetPreset()));

    mLineBuffer.append(",\"nodes\":[");
    first = true;

    for (const auto &entry : mNodes)
    {
        if (!first)
        {
            mLineBuffer.push_back(',');
        }

        AppendNodeJson(entry.second);
        first = false;
    }

    mLineBuffer.append("],\"links\":[");
    first = true;

    for (const auto &entry : mLinks)
    {
        if (!first)
        {
            mLineBuffer.push_back(',');
        }

        AppendLinkJson(entry.first, entry.second);
        first = false;
    }

    mLineBuffer.append("],\"stats\":");
    AppendStatsJson(stats);
    mLineBuffer.push_back('}');

    IgnoreError(WriteLine());

exit:
    return;
}

void ReplayRecorder::EmitStats(uint64_t aTimestampUs)
{
    NodeStats stats;

    VerifyOrExit(mFile != nullptr);

    stats = ComputeStats();

    mLineBuffer.clear();
    mLineBuffer.append("{\"v\":1,\"type\":\"event.stats\",\"ts_us\":");
    AppendUint64(aTimestampUs);
    mLineBuffer.append(",\"stats\":");
    AppendStatsJson(stats);
    mLineBuffer.push_back('}');

    IgnoreError(WriteLine());

exit:
    return;
}

void ReplayRecorder::EmitBatchDiffAndStats(const std::vector<CachedNode>                     &aUpsertNodes,
                                           const std::vector<uint32_t>                       &aRemoveNodes,
                                           const std::vector<std::pair<LinkKey, CachedLink>> &aUpsertLinks,
                                           const std::vector<LinkKey>                        &aRemoveLinks)
{
    uint64_t nowUs;

    VerifyOrExit(mFile != nullptr);
    VerifyOrExit(!aUpsertNodes.empty() || !aRemoveNodes.empty() || !aUpsertLinks.empty() || !aRemoveLinks.empty());

    nowUs = Core::Get().GetNowMicro64();

    mLineBuffer.clear();
    mLineBuffer.append("{\"v\":1,\"type\":\"event.batch_diff\",\"ts_us\":");
    AppendUint64(nowUs);

    if (!aUpsertNodes.empty())
    {
        mLineBuffer.append(",\"upsert_nodes\":[");

        for (size_t i = 0; i < aUpsertNodes.size(); i++)
        {
            if (i > 0)
            {
                mLineBuffer.push_back(',');
            }

            AppendNodeJson(aUpsertNodes[i]);
        }

        mLineBuffer.push_back(']');
    }

    if (!aRemoveNodes.empty())
    {
        mLineBuffer.append(",\"remove_nodes\":[");

        for (size_t i = 0; i < aRemoveNodes.size(); i++)
        {
            if (i > 0)
            {
                mLineBuffer.push_back(',');
            }

            AppendUint64(aRemoveNodes[i]);
        }

        mLineBuffer.push_back(']');
    }

    if (!aUpsertLinks.empty())
    {
        mLineBuffer.append(",\"upsert_links\":[");

        for (size_t i = 0; i < aUpsertLinks.size(); i++)
        {
            if (i > 0)
            {
                mLineBuffer.push_back(',');
            }

            AppendLinkJson(aUpsertLinks[i].first, aUpsertLinks[i].second);
        }

        mLineBuffer.push_back(']');
    }

    if (!aRemoveLinks.empty())
    {
        mLineBuffer.append(",\"remove_links\":[");

        for (size_t i = 0; i < aRemoveLinks.size(); i++)
        {
            if (i > 0)
            {
                mLineBuffer.push_back(',');
            }

            mLineBuffer.append("{\"src\":");
            AppendUint64(aRemoveLinks[i].mSrc);
            mLineBuffer.append(",\"dst\":");
            AppendUint64(aRemoveLinks[i].mDst);
            mLineBuffer.append(",\"kind\":");
            AppendJsonString(LinkKindToString(aRemoveLinks[i].mKind));
            mLineBuffer.push_back('}');
        }

        mLineBuffer.push_back(']');
    }

    mLineBuffer.push_back('}');

    SuccessOrExit(WriteLine());

    EmitStats(nowUs);

exit:
    return;
}

bool ReplayRecorder::HasRouterLink(uint32_t aFirstVizId, uint32_t aSecondVizId) const
{
    LinkKey routerKey = {Min(aFirstVizId, aSecondVizId), Max(aFirstVizId, aSecondVizId), LinkKind::kRouter};

    return mLinks.find(routerKey) != mLinks.end();
}

void ReplayRecorder::RemoveLinkIfPresent(const LinkKey &aKey, std::vector<LinkKey> &aRemoveLinks)
{
    auto it = mLinks.find(aKey);

    if (it != mLinks.end())
    {
        aRemoveLinks.push_back(aKey);
        mLinks.erase(it);
    }
}

void ReplayRecorder::UpsertRouterLink(uint32_t                                     aVizSrc,
                                      uint32_t                                     aVizDst,
                                      const Node                                  &aSrcNode,
                                      Node                                        &aDstNode,
                                      const Router                                &aRouter,
                                      std::vector<std::pair<LinkKey, CachedLink>> &aUpsertLinks,
                                      std::vector<LinkKey>                        &aRemoveLinks)
{
    const Router *canonicalRouter = &aRouter;
    LinkKey       key             = {Min(aVizSrc, aVizDst), Max(aVizSrc, aVizDst), LinkKind::kRouter};
    const LinkKey superseded[]    = {
        {aVizSrc, aVizDst, LinkKind::kChild},    {aVizDst, aVizSrc, LinkKind::kChild},
        {aVizSrc, aVizDst, LinkKind::kParent},   {aVizDst, aVizSrc, LinkKind::kParent},
        {aVizSrc, aVizDst, LinkKind::kNeighbor}, {aVizDst, aVizSrc, LinkKind::kNeighbor},
    };
    CachedLink link;

    // Prefer the lower-ID endpoint's metrics for undirected router links so both directions and `DumpState()` stay
    // consistent.
    if ((aVizSrc > aVizDst) && aDstNode.Get<Mle::Mle>().IsRouterOrLeader())
    {
        const Router *peerRouter =
            aDstNode.Get<RouterTable>().FindRouter(aSrcNode.Get<Mac::Mac>().GetExtAddress(), Router::kInStateValid);

        if (peerRouter != nullptr)
        {
            canonicalRouter = peerRouter;
        }
    }

    link = CaptureNeighborLink(*canonicalRouter);

    for (const LinkKey &oldKey : superseded)
    {
        RemoveLinkIfPresent(oldKey, aRemoveLinks);
    }

    {
        auto it = mLinks.find(key);

        if ((it == mLinks.end()) || !(it->second == link))
        {
            mLinks[key] = link;
            aUpsertLinks.emplace_back(key, link);
        }
    }
}

void ReplayRecorder::OnNodeStateChanged(Node *aNode)
{
    CachedNode                                  curNode;
    uint32_t                                    vizId;
    Mle::DeviceRole                             role;
    bool                                        hasParentLink = false;
    LinkKey                                     parentLinkKey = {0, 0, LinkKind::kParent};
    CachedLink                                  parentLink;
    std::vector<CachedNode>                     upsertNodes;
    std::vector<uint32_t>                       removeNodes;
    std::vector<std::pair<LinkKey, CachedLink>> upsertLinks;
    std::vector<LinkKey>                        removeLinks;

    VerifyOrExit((mFile != nullptr) && (aNode != nullptr) && IsValidNodeId(aNode->GetId()));

    curNode = CaptureNode(*aNode);
    vizId   = curNode.mId;
    role    = aNode->Get<Mle::Mle>().GetRole();

    {
        auto it = mNodes.find(vizId);

        if ((it == mNodes.end()) || !(it->second == curNode))
        {
            mNodes[vizId] = curNode;
            upsertNodes.push_back(curNode);
        }
    }

    if ((role == Mle::kRoleChild) && (curNode.mParentId != 0) && aNode->Get<Mle::Mle>().GetParent().IsStateValid())
    {
        hasParentLink = true;
        parentLinkKey = {vizId, curNode.mParentId, LinkKind::kParent};
        parentLink    = CaptureNeighborLink(aNode->Get<Mle::Mle>().GetParent());
    }

    for (auto it = mLinks.begin(); it != mLinks.end();)
    {
        bool remove = false;

        if ((role == Mle::kRoleDisabled) || (role == Mle::kRoleDetached))
        {
            remove = (it->first.mSrc == vizId) || ((it->first.mKind == LinkKind::kRouter) && (it->first.mDst == vizId));
        }
        else if (role == Mle::kRoleChild)
        {
            if ((it->first.mSrc == vizId) && (it->first.mKind == LinkKind::kChild))
            {
                remove = true;
            }
            else if ((it->first.mKind == LinkKind::kRouter) && ((it->first.mSrc == vizId) || (it->first.mDst == vizId)))
            {
                remove = true;
            }
            else if ((it->first.mSrc == vizId) && (it->first.mKind == LinkKind::kParent) &&
                     (!hasParentLink || (it->first.mDst != parentLinkKey.mDst)))
            {
                remove = true;
            }
            else if ((it->first.mSrc == vizId) && (it->first.mKind == LinkKind::kNeighbor) &&
                     (!aNode->Get<Mle::Mle>().IsFullThreadDevice() ||
                      (hasParentLink && (it->first.mDst == parentLinkKey.mDst))))
            {
                remove = true;
            }
        }
        else if ((it->first.mSrc == vizId) &&
                 ((it->first.mKind == LinkKind::kParent) || (it->first.mKind == LinkKind::kNeighbor)))
        {
            remove = true;
        }

        if (remove)
        {
            removeLinks.push_back(it->first);
            it = mLinks.erase(it);
        }
        else
        {
            ++it;
        }
    }

    if (hasParentLink)
    {
        auto it = mLinks.find(parentLinkKey);

        if ((it == mLinks.end()) || !(it->second == parentLink))
        {
            mLinks[parentLinkKey] = parentLink;
            upsertLinks.emplace_back(parentLinkKey, parentLink);
        }
    }
    else if ((role == Mle::kRoleRouter) || (role == Mle::kRoleLeader))
    {
        for (const Router &router : aNode->Get<RouterTable>())
        {
            Node *peerNode;

            if (!router.IsStateValid())
            {
                continue;
            }

            peerNode = Core::Get().FindNodeByExtAddress(router.GetExtAddress());

            if ((peerNode != nullptr) && (peerNode != aNode) && IsValidNodeId(peerNode->GetId()))
            {
                UpsertRouterLink(vizId, ToVizNodeId(peerNode->GetId()), *aNode, *peerNode, router, upsertLinks,
                                 removeLinks);
            }
        }
    }

    EmitBatchDiffAndStats(upsertNodes, removeNodes, upsertLinks, removeLinks);

exit:
    return;
}

void ReplayRecorder::OnNodeRemoved(uint32_t aNodeId)
{
    uint32_t                                    vizId;
    std::vector<CachedNode>                     upsertNodes;
    std::vector<uint32_t>                       removeNodes;
    std::vector<std::pair<LinkKey, CachedLink>> upsertLinks;
    std::vector<LinkKey>                        removeLinks;

    VerifyOrExit((mFile != nullptr) && IsValidNodeId(aNodeId));

    vizId = ToVizNodeId(aNodeId);

    if (mNodes.erase(vizId) > 0)
    {
        removeNodes.push_back(vizId);
    }

    for (auto it = mLinks.begin(); it != mLinks.end();)
    {
        if ((it->first.mSrc == vizId) || (it->first.mDst == vizId))
        {
            removeLinks.push_back(it->first);
            it = mLinks.erase(it);
        }
        else
        {
            ++it;
        }
    }

    EmitBatchDiffAndStats(upsertNodes, removeNodes, upsertLinks, removeLinks);

exit:
    return;
}

void ReplayRecorder::OnLinkUpdate(uint32_t aSrcId, uint32_t aDstId, bool aIsActive)
{
    uint32_t                                    vizSrc;
    uint32_t                                    vizDst;
    uint32_t                                    u;
    uint32_t                                    v;
    std::vector<CachedNode>                     upsertNodes;
    std::vector<uint32_t>                       removeNodes;
    std::vector<std::pair<LinkKey, CachedLink>> upsertLinks;
    std::vector<LinkKey>                        removeLinks;

    VerifyOrExit((mFile != nullptr) && IsValidNodeId(aSrcId) && IsValidNodeId(aDstId) && (aSrcId != aDstId));

    vizSrc = ToVizNodeId(aSrcId);
    vizDst = ToVizNodeId(aDstId);
    u      = Min(vizSrc, vizDst);
    v      = Max(vizSrc, vizDst);

    if (!aIsActive)
    {
        const LinkKey keysToRemove[] = {
            {vizSrc, vizDst, LinkKind::kParent},
            {vizSrc, vizDst, LinkKind::kChild},
            {vizSrc, vizDst, LinkKind::kNeighbor},
            {u, v, LinkKind::kRouter},
        };

        for (const LinkKey &key : keysToRemove)
        {
            RemoveLinkIfPresent(key, removeLinks);
        }
    }
    else
    {
        Node      *srcNode = Core::Get().FindNodeById(aSrcId);
        Node      *dstNode = Core::Get().FindNodeById(aDstId);
        LinkKey    key     = {vizSrc, vizDst, LinkKind::kNeighbor};
        CachedLink link;
        bool       handled = false;

        if ((srcNode != nullptr) && (dstNode != nullptr))
        {
            const Mle::Mle        &srcMle     = srcNode->Get<Mle::Mle>();
            const Mac::ExtAddress &dstExtAddr = dstNode->Get<Mac::Mac>().GetExtAddress();

            if (srcMle.IsChild())
            {
                if (srcMle.GetParent().IsStateValid() && (srcMle.GetParent().GetExtAddress() == dstExtAddr))
                {
                    key  = {vizSrc, vizDst, LinkKind::kParent};
                    link = CaptureNeighborLink(srcMle.GetParent());
                    RemoveLinkIfPresent({vizSrc, vizDst, LinkKind::kNeighbor}, removeLinks);
                }
                else if (srcMle.IsFullThreadDevice())
                {
                    const Router *router = srcNode->Get<RouterTable>().FindRouter(dstExtAddr, Router::kInStateValid);

                    if (router != nullptr)
                    {
                        key  = {vizSrc, vizDst, LinkKind::kNeighbor};
                        link = CaptureNeighborLink(*router);
                    }
                }
            }
            else if (srcMle.IsRouterOrLeader())
            {
                const Router *router = srcNode->Get<RouterTable>().FindRouter(dstExtAddr, Router::kInStateValid);

                if (router != nullptr)
                {
                    UpsertRouterLink(vizSrc, vizDst, *srcNode, *dstNode, *router, upsertLinks, removeLinks);
                    handled = true;
                }
                else
                {
                    const Child *child =
                        srcNode->Get<ChildTable>().FindChild(dstExtAddr, Child::kInStateValidOrRestoring);

                    if (child != nullptr)
                    {
                        key  = {vizSrc, vizDst, LinkKind::kChild};
                        link = CaptureNeighborLink(*child);
                        RemoveLinkIfPresent({vizSrc, vizDst, LinkKind::kNeighbor}, removeLinks);
                    }
                }
            }
        }

        if (!handled)
        {
            auto it = mLinks.find(key);

            if ((it == mLinks.end()) || !(it->second == link))
            {
                mLinks[key] = link;
                upsertLinks.emplace_back(key, link);
            }
        }
    }

    EmitBatchDiffAndStats(upsertNodes, removeNodes, upsertLinks, removeLinks);

exit:
    return;
}

void ReplayRecorder::OnPacketEvent(const PacketEvent &aEvent)
{
    char summary[32];

    VerifyOrExit((mFile != nullptr) && IsValidNodeId(aEvent.mSenderId));

    FormatPacketSummary(aEvent, summary, sizeof(summary));

    mLineBuffer.clear();
    mLineBuffer.append("{\"v\":1,\"type\":\"event.packet\",\"ts_us\":");
    AppendUint64(aEvent.mTimestampUs);
    mLineBuffer.append(",\"src\":");
    AppendUint64(ToVizNodeId(aEvent.mSenderId));
    mLineBuffer.append(",\"dst\":");
    AppendUint64(ToVizOptionalNodeId(aEvent.mDestinationId));
    mLineBuffer.append(",\"channel\":");
    AppendUint64(aEvent.mChannel);
    mLineBuffer.append(",\"duration_us\":");
    AppendUint64(aEvent.mDurationUs);
    mLineBuffer.append(",\"rssi_dbm\":");
    AppendInt64(aEvent.mTxPowerDbm);
    mLineBuffer.append(",\"frame_len\":");
    AppendUint64(aEvent.mLength);
    mLineBuffer.append(",\"protocol\":");
    AppendJsonString(aEvent.mIsAck ? "802.15.4-ACK" : "802.15.4");
    mLineBuffer.append(",\"summary\":");
    AppendJsonString(summary);
    mLineBuffer.push_back('}');

    IgnoreError(WriteLine());

exit:
    return;
}

void ReplayRecorder::OnClearEvents(void)
{
    mNodes.clear();
    mLinks.clear();

    VerifyOrExit(mFile != nullptr);

    EmitSnapshot();

exit:
    return;
}

void ReplayRecorder::OnHeartbeat(uint64_t aTimestampUs)
{
    VerifyOrExit(mFile != nullptr);

    mLineBuffer.clear();
    mLineBuffer.append("{\"v\":1,\"type\":\"event.heartbeat\",\"ts_us\":");
    AppendUint64(aTimestampUs);
    mLineBuffer.append(",\"speed\":0,\"paused\":false}");

    IgnoreError(WriteLine());

exit:
    return;
}

void ReplayRecorder::DumpState(void)
{
    std::map<uint32_t, Node *> nodesByVizId;

    VerifyOrExit(mFile != nullptr);

    mNodes.clear();
    mLinks.clear();

    for (Node &node : Core::Get().GetNodes())
    {
        if (IsValidNodeId(node.GetId()))
        {
            nodesByVizId[ToVizNodeId(node.GetId())] = &node;
        }
    }

    for (const auto &entry : nodesByVizId)
    {
        uint32_t        vizId = entry.first;
        Node           *node  = entry.second;
        const Mle::Mle &mle   = node->Get<Mle::Mle>();

        mNodes[vizId] = CaptureNode(*node);

        if (mle.IsRouterOrLeader())
        {
            for (const Router &router : node->Get<RouterTable>())
            {
                Node *peerNode;

                if (!router.IsStateValid())
                {
                    continue;
                }

                peerNode = Core::Get().FindNodeByExtAddress(router.GetExtAddress());

                if ((peerNode != nullptr) && (peerNode != node) && IsValidNodeId(peerNode->GetId()))
                {
                    uint32_t vizPeer = ToVizNodeId(peerNode->GetId());
                    LinkKey  key     = {Min(vizId, vizPeer), Max(vizId, vizPeer), LinkKind::kRouter};

                    mLinks.emplace(key, CaptureNeighborLink(router));
                }
            }
        }
    }

    for (const auto &entry : nodesByVizId)
    {
        uint32_t        vizId = entry.first;
        Node           *node  = entry.second;
        const Mle::Mle &mle   = node->Get<Mle::Mle>();

        if (mle.IsChild())
        {
            uint32_t vizParent = 0;

            if (mle.GetParent().IsStateValid())
            {
                Node *parentNode = Core::Get().FindNodeByExtAddress(mle.GetParent().GetExtAddress());

                if ((parentNode != nullptr) && (parentNode != node) && IsValidNodeId(parentNode->GetId()))
                {
                    vizParent = ToVizNodeId(parentNode->GetId());

                    if (!HasRouterLink(vizId, vizParent))
                    {
                        LinkKey key = {vizId, vizParent, LinkKind::kParent};

                        mLinks[key] = CaptureNeighborLink(mle.GetParent());
                    }
                }
            }

            if (mle.IsFullThreadDevice())
            {
                for (const Router &router : node->Get<RouterTable>())
                {
                    Node *peerNode;

                    if (!router.IsStateValid())
                    {
                        continue;
                    }

                    peerNode = Core::Get().FindNodeByExtAddress(router.GetExtAddress());

                    if ((peerNode != nullptr) && (peerNode != node) && IsValidNodeId(peerNode->GetId()))
                    {
                        uint32_t vizPeer = ToVizNodeId(peerNode->GetId());

                        if ((vizPeer != vizParent) && !HasRouterLink(vizId, vizPeer))
                        {
                            LinkKey key = {vizId, vizPeer, LinkKind::kNeighbor};

                            mLinks[key] = CaptureNeighborLink(router);
                        }
                    }
                }
            }
        }
        else if (mle.IsRouterOrLeader())
        {
            for (const Child &child : node->Get<ChildTable>().Iterate(Child::kInStateValidOrRestoring))
            {
                Node *childNode = Core::Get().FindNodeByExtAddress(child.GetExtAddress());

                if ((childNode != nullptr) && (childNode != node) && IsValidNodeId(childNode->GetId()))
                {
                    uint32_t vizChild = ToVizNodeId(childNode->GetId());

                    if (!HasRouterLink(vizId, vizChild))
                    {
                        LinkKey childKey = {vizId, vizChild, LinkKind::kChild};

                        mLinks[childKey] = CaptureNeighborLink(child);
                    }
                }
            }
        }
    }

    EmitSnapshot();

exit:
    return;
}

#else // __EMSCRIPTEN__

ReplayRecorder::ReplayRecorder(void) = default;

ReplayRecorder::~ReplayRecorder(void) = default;

Error ReplayRecorder::Open(const char *) { return kErrorNotImplemented; }

void ReplayRecorder::Close(void) {}

bool ReplayRecorder::IsOpen(void) const { return false; }

uint64_t ReplayRecorder::GetEventCount(void) const { return 0; }

void ReplayRecorder::OnNodeStateChanged(Node *) {}

void ReplayRecorder::OnNodeRemoved(uint32_t) {}

void ReplayRecorder::OnLinkUpdate(uint32_t, uint32_t, bool) {}

void ReplayRecorder::OnPacketEvent(const PacketEvent &) {}

void ReplayRecorder::OnClearEvents(void) {}

void ReplayRecorder::OnHeartbeat(uint64_t) {}

void ReplayRecorder::DumpState(void) {}

bool ReplayRecorder::IsConnected(void) const { return false; }

#endif // __EMSCRIPTEN__

} // namespace Nexus
} // namespace ot
