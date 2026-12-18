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
 *   This file includes definitions for the Nexus JSONL replay recorder.
 */

#ifndef OT_NEXUS_PLATFORM_NEXUS_REPLAY_HPP_
#define OT_NEXUS_PLATFORM_NEXUS_REPLAY_HPP_

#include "openthread-core-config.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "nexus_observer.hpp"
#include "common/error.hpp"
#include "common/non_copyable.hpp"

namespace ot {

class Neighbor;
class Router;

namespace Nexus {

/**
 * Implements a zero-dependency write-only JSONL replay recorder conforming to `viz_rpc_v1`.
 *
 * Emits single-line JSON objects (`event.snapshot`, `event.batch_diff`, `event.packet`, `event.stats`,
 * `event.heartbeat`) with 1-based visualization node IDs so recorded files can be loaded directly by `ot-ns`.
 */
class ReplayRecorder : public Observer, private NonCopyable
{
public:
    /**
     * Initializes the replay recorder in the closed state.
     */
    ReplayRecorder(void);

    /**
     * Destroys the replay recorder and closes any open replay file.
     */
    ~ReplayRecorder(void) override;

    /**
     * Opens a JSONL replay file for writing.
     *
     * If @p aFilename is non-null and non-empty, any previously open replay file is closed first and the recorded
     * event counter and cached topology state are reset.
     *
     * @param[in] aFilename  The replay file path to open.
     *
     * @retval kErrorNone            Successfully opened the replay file.
     * @retval kErrorInvalidArgs     @p aFilename is `nullptr` or empty.
     * @retval kErrorFailed          Failed to open the file for writing.
     * @retval kErrorNotImplemented  Replay recording is not supported on this platform.
     */
    Error Open(const char *aFilename);

    /**
     * Flushes and closes the replay file, if open.
     *
     * The recorded event counter is preserved after closing.
     */
    void Close(void);

    /**
     * Indicates whether a replay file is currently open.
     *
     * @retval TRUE   A replay file is open.
     * @retval FALSE  No replay file is open.
     */
    bool IsOpen(void) const;

    /**
     * Returns the number of JSONL event lines written to the current or most recent replay file.
     *
     * @returns The recorded event count.
     */
    uint64_t GetEventCount(void) const;

    // Observer overrides
    void OnNodeStateChanged(Node *aNode) override;
    void OnNodeRemoved(uint32_t aNodeId) override;
    void OnLinkUpdate(uint32_t aSrcId, uint32_t aDstId, bool aIsActive) override;
    void OnPacketEvent(const PacketEvent &aEvent) override;
    void OnClearEvents(void) override;
    void OnHeartbeat(uint64_t aTimestampUs) override;
    void DumpState(void) override;
    bool IsConnected(void) const override;

private:
#ifndef __EMSCRIPTEN__
    static constexpr size_t  kMaxLabelLength     = 32;
    static constexpr size_t  kInitialLineBufSize = 512;
    static constexpr uint8_t kMaxLqi             = 3;

    enum class VizNodeRole : uint8_t
    {
        kDisabled,
        kDetached,
        kLeader,
        kRouter,
        kReed,
        kFed,
        kMed,
        kSed,
    };

    enum class LinkKind : uint8_t
    {
        kParent,
        kRouter,
        kChild,
        kNeighbor,
    };

    struct CachedNode
    {
        uint32_t    mId          = 0;
        double      mX           = 0.0;
        double      mY           = 0.0;
        double      mZ           = 0.0;
        VizNodeRole mRole        = VizNodeRole::kDisabled;
        uint16_t    mRloc16      = 0xfffe;
        uint32_t    mPartitionId = 0;
        uint32_t    mParentId    = 0;
        double      mRadioRange  = 0.0;
        bool        mFailed      = false;
        std::string mExtAddr;
        std::string mLabel;

        bool operator==(const CachedNode &aOther) const;
    };

    struct LinkKey
    {
        uint32_t mSrc;
        uint32_t mDst;
        LinkKind mKind;

        bool operator<(const LinkKey &aOther) const;
    };

    struct CachedLink
    {
        int8_t  mRssiDbm = 0;
        uint8_t mLqi     = 0;
        bool    mHasRssi = false;
        bool    mHasLqi  = false;

        bool operator==(const CachedLink &aOther) const;
    };

    struct NodeStats
    {
        uint32_t mTotal      = 0;
        uint32_t mLeaders    = 0;
        uint32_t mRouters    = 0;
        uint32_t mChildren   = 0;
        uint32_t mDetached   = 0;
        uint32_t mDisabled   = 0;
        uint32_t mFailed     = 0;
        uint32_t mPartitions = 0;
    };

    static bool        IsValidNodeId(uint32_t aNodeId);
    static uint32_t    ToVizNodeId(uint32_t aNodeId);
    static uint32_t    ToVizOptionalNodeId(uint32_t aNodeId);
    static double      SanitizeDouble(double aValue);
    static double      SanitizeNonNegativeDouble(double aValue);
    static VizNodeRole GetVizRole(const Node &aNode);
    static const char *VizRoleToString(VizNodeRole aRole);
    static const char *LinkKindToString(LinkKind aKind);
    static CachedNode  CaptureNode(Node &aNode);
    static CachedLink  CaptureNeighborLink(const Neighbor &aNeighbor);
    static void        FormatPacketSummary(const PacketEvent &aEvent, char *aBuf, size_t aBufSize);

    NodeStats ComputeStats(void) const;
    void      AppendUint64(uint64_t aValue);
    void      AppendInt64(int64_t aValue);
    void      AppendDouble(double aValue);
    void      AppendBool(bool aValue);
    void      AppendJsonString(const char *aStr);
    void      AppendNodeJson(const CachedNode &aNode);
    void      AppendLinkJson(const LinkKey &aKey, const CachedLink &aLink);
    void      AppendStatsJson(const NodeStats &aStats);
    bool      HasRouterLink(uint32_t aFirstVizId, uint32_t aSecondVizId) const;
    void      RemoveLinkIfPresent(const LinkKey &aKey, std::vector<LinkKey> &aRemoveLinks);
    void      UpsertRouterLink(uint32_t                                     aVizSrc,
                               uint32_t                                     aVizDst,
                               const Node                                  &aSrcNode,
                               Node                                        &aDstNode,
                               const Router                                &aRouter,
                               std::vector<std::pair<LinkKey, CachedLink>> &aUpsertLinks,
                               std::vector<LinkKey>                        &aRemoveLinks);
    Error     WriteLine(void);
    void      EmitSnapshot(void);
    void      EmitStats(uint64_t aTimestampUs);
    void      EmitBatchDiffAndStats(const std::vector<CachedNode>                     &aUpsertNodes,
                                    const std::vector<uint32_t>                       &aRemoveNodes,
                                    const std::vector<std::pair<LinkKey, CachedLink>> &aUpsertLinks,
                                    const std::vector<LinkKey>                        &aRemoveLinks);

    FILE                          *mFile       = nullptr;
    uint64_t                       mEventCount = 0;
    std::string                    mLineBuffer;
    std::map<uint32_t, CachedNode> mNodes;
    std::map<LinkKey, CachedLink>  mLinks;
#endif // !__EMSCRIPTEN__
};

} // namespace Nexus
} // namespace ot

#endif // OT_NEXUS_PLATFORM_NEXUS_REPLAY_HPP_
