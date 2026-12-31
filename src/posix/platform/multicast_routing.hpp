/*
 *  Copyright (c) 2020, The OpenThread Authors.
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

#ifndef OT_POSIX_PLATFORM_MULTICAST_ROUTING_HPP_
#define OT_POSIX_PLATFORM_MULTICAST_ROUTING_HPP_

#include "openthread-posix-config.h"

#if OPENTHREAD_POSIX_CONFIG_BACKBONE_ROUTER_MULTICAST_ROUTING_ENABLE

#include <stdio.h>
#include <stdlib.h>

#include <openthread/backbone_router_ftd.h>
#include <openthread/openthread-system.h>

#include "logger.hpp"
#include "mainloop.hpp"
#ifndef __linux__
#include "bpf_tap.hpp"
#include "multicast_forwarding.hpp"
#endif
#include "platform-posix.h"
#include "core/common/non_copyable.hpp"
#include "core/net/ip6_address.hpp"
#include "lib/url/url.hpp"

namespace ot {
namespace Posix {

class MulticastRoutingManager : public Mainloop::Source, public Logger<MulticastRoutingManager>, private NonCopyable
{
public:
    static constexpr char kLogModuleName[] = "McastRtMgr";

    explicit MulticastRoutingManager();

    bool IsEnabled(void) const { return mState == kStateEnabled; }
    void SetUp(void);
    void TearDown(void);
    void Update(Mainloop::Context &aContext) override;
    void Process(const Mainloop::Context &aContext) override;
    void HandleStateChange(otInstance *aInstance, otChangedFlags aFlags);

private:
    static constexpr uint32_t kMinRetryIntervalMs = 100;
    static constexpr uint32_t kMaxRetryIntervalMs = 5000;

    enum State : uint8_t
    {
        kStateDisabled,
        kStateEnabling,
        kStateEnabled,
    };

    void Enable(void);
    void Disable(void);
    void Add(const Ip6::Address &aAddress);
    void Remove(const Ip6::Address &aAddress);
    void UpdateMldReport(const Ip6::Address &aAddress, bool isAdd);
    bool HasMulticastListener(const Ip6::Address &aAddress) const;

    static void HandleBackboneMulticastListenerEvent(void                                  *aContext,
                                                     otBackboneRouterMulticastListenerEvent aEvent,
                                                     const otIp6Address                    *aAddress);
    void        HandleBackboneMulticastListenerEvent(otBackboneRouterMulticastListenerEvent aEvent,
                                                     const Ip6::Address                    &aAddress);

#ifdef __linux__
    // The kernel forwards (MRT6); this class maintains its forwarding cache.

    static constexpr uint16_t kMulticastForwardingCacheExpireTimeout    = 300;
    static constexpr uint16_t kMulticastForwardingCacheExpiringInterval = 60;
    static constexpr uint16_t kMulticastForwardingCacheTableSize =
        OPENTHREAD_POSIX_CONFIG_MAX_MULTICAST_FORWARDING_CACHE_TABLE;

    enum MifIndex : uint8_t
    {
        kMifIndexNone     = 0xff,
        kMifIndexThread   = 0,
        kMifIndexBackbone = 1,
    };

    class MulticastForwardingCache
    {
        friend class MulticastRoutingManager;

    private:
        MulticastForwardingCache()
            : mIif(kMifIndexNone)
        {
        }

        bool IsValid() const { return mIif != kMifIndexNone; }
        void Set(MifIndex aIif, MifIndex aOif);
        void Set(const Ip6::Address &aSrcAddr, const Ip6::Address &aGroupAddr, MifIndex aIif, MifIndex aOif);
        void Erase(void) { mIif = kMifIndexNone; }
        void SetValidPktCnt(unsigned long aValidPktCnt);

        Ip6::Address  mSrcAddr;
        Ip6::Address  mGroupAddr;
        uint64_t      mLastUseTime;
        unsigned long mValidPktCnt;
        MifIndex      mIif;
        MifIndex      mOif;
    };

    otError InitMulticastRouterSock(void);
    void    FinalizeMulticastRouterSock(void);
    void    ProcessMulticastRouterMessages(void);
    otError AddMulticastForwardingCache(const Ip6::Address &aSrcAddr, const Ip6::Address &aGroupAddr, MifIndex aIif);
    void    SaveMulticastForwardingCache(const Ip6::Address &aSrcAddr,
                                         const Ip6::Address &aGroupAddr,
                                         MifIndex            aIif,
                                         MifIndex            aOif);
    void    UnblockInboundMulticastForwardingCache(const Ip6::Address &aGroupAddr);
    void    RemoveInboundMulticastForwardingCache(const Ip6::Address &aGroupAddr);
    void    ExpireMulticastForwardingCache(void);
    bool    UpdateMulticastRouteInfo(MulticastForwardingCache &aMfc) const;
    void    RemoveMulticastForwardingCache(MulticastForwardingCache &aMfc) const;
    static const char *MifIndexToString(MifIndex aMif);
    void               DumpMulticastForwardingCache(void) const;

    MulticastForwardingCache mMulticastForwardingCacheTable[kMulticastForwardingCacheTableSize];
    uint64_t                 mLastExpireTime;
#else
    // No kernel multicast routing: this class forwards, between a packet tap on the Thread interface and one on the
    // infrastructure interface.

    static constexpr uint16_t kMaxFrameSize      = 1518;
    static constexpr uint32_t kReportIntervalSec = 300;

    // Thread group traffic is a few packets per second at most; these limits leave headroom while keeping a storm on
    // either side well below what a mesh can absorb. Into the mesh is tighter: every packet sent there is flooded (MPL)
    // to every router.
    static constexpr MulticastForwarding::RateLimiter::Config kThreadToBackboneLimits = {
        /* mPerGroupRatePerSecond */ 20,
        /* mPerGroupBurst */ 40,
        /* mTotalRatePerSecond */ 100,
        /* mTotalBurst */ 200,
    };

    static constexpr MulticastForwarding::RateLimiter::Config kBackboneToThreadLimits = {
        /* mPerGroupRatePerSecond */ 10,
        /* mPerGroupBurst */ 20,
        /* mTotalRatePerSecond */ 30,
        /* mTotalBurst */ 60,
    };

    struct Counters
    {
        uint32_t mReceived;
        uint32_t mForwarded;
        uint32_t mRejected;
        uint32_t mNoListener;
        uint32_t mDuplicates;
        uint32_t mRateLimited;
        uint32_t mErrors;
    };

    otError InitMulticastRouterSock(void);
    void    FinalizeMulticastRouterSock(void);
    otError OpenThreadTap(void);
    otError OpenBackboneTap(void);
    otError ReadBackboneMac(void);
    void    HandleThreadPacket(const uint8_t *aPacket, uint16_t aLength);
    void    HandleBackbonePacket(const uint8_t *aPacket, uint16_t aLength);
    void    MarkCountersChanged(void);
    void    ReportCounters(void);

    static void HandleThreadFrame(void *aContext, const uint8_t *aFrame, uint16_t aLength);
    static void HandleBackboneFrame(void *aContext, const uint8_t *aFrame, uint16_t aLength);
    static void ReportCounters(const char *aDirection, const Counters &aCounters);

    BpfTap                           mThreadTap;
    BpfTap                           mBackboneTap;
    uint8_t                          mBackboneMac[MulticastForwarding::kMacSize];
    MulticastForwarding::DedupCache  mDedupCache;
    MulticastForwarding::RateLimiter mThreadToBackboneLimiter;
    MulticastForwarding::RateLimiter mBackboneToThreadLimiter;
    Counters                         mThreadToBackbone;
    Counters                         mBackboneToThread;
    uint64_t                         mNextReportTime;
    bool                             mCountersChanged;
#endif // __linux__

    int      mMulticastRouterSock;
    State    mState;
    uint32_t mRetryIntervalMs;
    uint64_t mNextRetryTime;
};

} // namespace Posix
} // namespace ot

#endif // OPENTHREAD_POSIX_CONFIG_BACKBONE_ROUTER_MULTICAST_ROUTING_ENABLE

#endif // OT_POSIX_PLATFORM_MULTICAST_ROUTING_HPP_
