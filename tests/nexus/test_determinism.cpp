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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <openthread/platform/entropy.h>

#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"
#include "platform/nexus_prng.hpp"

namespace ot {
namespace Nexus {

static constexpr uint32_t kFormNetworkTime    = 13 * 1000;
static constexpr uint32_t kAttachToRouterTime = 200 * 1000;
static constexpr uint32_t kAttachAsChildTime  = 5 * 1000;

struct NetworkSnapshot
{
    Mac::ExtAddress mLeaderExtAddr;
    Mac::ExtAddress mRouterExtAddr;
    Mac::ExtAddress mChildExtAddr;
    NetworkKey      mNetworkKey;
    uint16_t        mLeaderRloc16;
    uint16_t        mRouterRloc16;
    uint16_t        mChildRloc16;
};

static void TestPrngDeterminism(void)
{
    static constexpr uint64_t kTestSeeds[]     = {0, 1, 42, 0x123456789abcdef0ULL};
    static constexpr uint16_t kFillLengths[]   = {1, 7, 8, 13, 32};
    static constexpr uint64_t kExpectedSeed1[] = {
        0xb3f2af6d0fc710c5ULL,
        0x853b559647364ceaULL,
        0x92f89756082a4514ULL,
    };
    static constexpr uint8_t kExpectedFillSeed1[] = {0xc5, 0x10, 0xc7, 0x0f, 0x6d, 0xaf, 0xf2, 0xb3, 0xea, 0x4c};

    Prng defaultPrng;
    Prng explicitDefaultPrng(Prng::kDefaultSeed);

    for (uint64_t expected : kExpectedSeed1)
    {
        uint64_t valDefault  = defaultPrng.NextU64();
        uint64_t valExplicit = explicitDefaultPrng.NextU64();

        VerifyOrQuit(valDefault == expected);
        VerifyOrQuit(valExplicit == expected);
    }

    {
        Prng    prng(Prng::kDefaultSeed);
        uint8_t bytes[sizeof(kExpectedFillSeed1)];

        prng.Fill(bytes, sizeof(bytes));
        VerifyOrQuit(memcmp(bytes, kExpectedFillSeed1, sizeof(bytes)) == 0);
    }

    for (uint64_t seed : kTestSeeds)
    {
        Prng    prngA(seed);
        Prng    prngB(seed);
        uint8_t bufA[32];
        uint8_t bufB[32];

        for (uint8_t i = 0; i < 16; i++)
        {
            VerifyOrQuit(prngA.NextU64() == prngB.NextU64());
            VerifyOrQuit(prngA.NextU32() == prngB.NextU32());
        }

        prngA.Fill(nullptr, 0);
        prngA.Fill(bufA, 0);
        VerifyOrQuit(prngA.NextU64() == prngB.NextU64());

        for (uint16_t length : kFillLengths)
        {
            prngA.Fill(bufA, length);
            prngB.Fill(bufB, length);
            VerifyOrQuit(memcmp(bufA, bufB, length) == 0);
        }

        prngA.Seed(seed);
        prngB.Seed(seed);

        {
            uint64_t expected = prngA.NextU64();
            uint8_t  bytes[sizeof(uint64_t)];

            prngB.Fill(bytes, sizeof(bytes));

            for (uint8_t i = 0; i < sizeof(uint64_t); i++)
            {
                VerifyOrQuit(bytes[i] == static_cast<uint8_t>(expected >> (i * 8)));
            }
        }
    }

    {
        Prng prng0(0);
        Prng prng1(1);
        Prng prng2(2);

        VerifyOrQuit(prng0.NextU64() != prng1.NextU64());
        VerifyOrQuit(prng1.NextU64() != prng2.NextU64());
    }
}

static void TestEntropyDeterminism(void)
{
    static constexpr uint64_t kSeedA      = 12345;
    static constexpr uint64_t kSeedB      = 67890;
    static constexpr uint16_t kBufferSize = 64;

    uint8_t seqA1[kBufferSize];
    uint8_t seqA2[kBufferSize];
    uint8_t seqA3[kBufferSize];
    uint8_t seqB[kBufferSize];

    {
        Core    nexus;
        uint8_t initial1[kBufferSize];
        uint8_t initial2[kBufferSize];

        VerifyOrQuit(otPlatEntropyGet(nullptr, 16) == OT_ERROR_INVALID_ARGS);
        VerifyOrQuit(otPlatEntropyGet(nullptr, 0) == OT_ERROR_INVALID_ARGS);

        SuccessOrQuit(otPlatEntropyGet(initial1, 0));
        SuccessOrQuit(otPlatEntropyGet(initial1, sizeof(initial1)));
        nexus.Reset();
        SuccessOrQuit(otPlatEntropyGet(initial2, sizeof(initial2)));
        VerifyOrQuit(memcmp(initial1, initial2, sizeof(initial1)) == 0);

        nexus.SetRandomSeed(kSeedA);
        VerifyOrQuit(nexus.GetRandomSeed() == kSeedA);
        SuccessOrQuit(otPlatEntropyGet(seqA1, sizeof(seqA1)));

        nexus.Reset();
        VerifyOrQuit(nexus.GetRandomSeed() == kSeedA);
        SuccessOrQuit(otPlatEntropyGet(seqA2, sizeof(seqA2)));
        VerifyOrQuit(memcmp(seqA1, seqA2, sizeof(seqA1)) == 0);

        nexus.SetRandomSeed(kSeedB);
        VerifyOrQuit(nexus.GetRandomSeed() == kSeedB);
        SuccessOrQuit(otPlatEntropyGet(seqB, sizeof(seqB)));
        VerifyOrQuit(memcmp(seqA1, seqB, sizeof(seqA1)) != 0);
    }

    {
        Core nexus;

        nexus.SetRandomSeed(kSeedA);
        SuccessOrQuit(otPlatEntropyGet(seqA3, sizeof(seqA3)));
        VerifyOrQuit(memcmp(seqA1, seqA3, sizeof(seqA1)) == 0);
    }
}

#if defined(__unix__) || defined(__APPLE__)
static void TestSeedEnvVar(void)
{
    struct TestCase
    {
        const char *mEnvValue;
        uint64_t    mExpectedSeed;
    };

    static constexpr TestCase kTestCases[] = {
        {nullptr, Core::kDefaultRandomSeed},
        {"", Core::kDefaultRandomSeed},
        {"0", 0},
        {"42", 42},
        {"18446744073709551615", 0xffffffffffffffffULL},
        {"0x123456789abcdef0", 0x123456789abcdef0ULL},
        {"0X123456789ABCDEF0", 0x123456789abcdef0ULL},
    };

    const char *origSeedEnv = getenv("OT_NEXUS_SEED");
    String<64>  savedSeedEnv;
    bool        hadOrigSeed = (origSeedEnv != nullptr);

    if (hadOrigSeed)
    {
        savedSeedEnv.Append("%s", origSeedEnv);
    }

    for (const TestCase &testCase : kTestCases)
    {
        if (testCase.mEnvValue == nullptr)
        {
            VerifyOrQuit(unsetenv("OT_NEXUS_SEED") == 0);
        }
        else
        {
            VerifyOrQuit(setenv("OT_NEXUS_SEED", testCase.mEnvValue, 1) == 0);
        }

        {
            Core nexus;

            VerifyOrQuit(nexus.GetRandomSeed() == testCase.mExpectedSeed);
        }
    }

    VerifyOrQuit(setenv("OT_NEXUS_SEED", "random", 1) == 0);
    {
        Core    nexus;
        uint8_t seq1[32];
        uint8_t seq2[32];

        SuccessOrQuit(otPlatEntropyGet(seq1, sizeof(seq1)));
        nexus.Reset();
        SuccessOrQuit(otPlatEntropyGet(seq2, sizeof(seq2)));
        VerifyOrQuit(memcmp(seq1, seq2, sizeof(seq1)) == 0);
    }

    if (hadOrigSeed)
    {
        VerifyOrQuit(setenv("OT_NEXUS_SEED", savedSeedEnv.AsCString(), 1) == 0);
    }
    else
    {
        VerifyOrQuit(unsetenv("OT_NEXUS_SEED") == 0);
    }
}
#endif // defined(__unix__) || defined(__APPLE__)

static void RunNetworkAndCapture(Core &aNexus, NetworkSnapshot &aSnapshot)
{
    Node &leader = aNexus.CreateNode();
    Node &router = aNexus.CreateNode();
    Node &child  = aNexus.CreateNode();

    aNexus.AdvanceTime(0);

    leader.Form();
    aNexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    router.Join(leader, Node::kAsFtd);
    aNexus.AdvanceTime(kAttachToRouterTime);
    VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());

    child.Join(leader, Node::kAsMed);
    aNexus.AdvanceTime(kAttachAsChildTime);
    VerifyOrQuit(child.Get<Mle::Mle>().IsChild());

    aSnapshot.mLeaderExtAddr = leader.Get<Mac::Mac>().GetExtAddress();
    aSnapshot.mRouterExtAddr = router.Get<Mac::Mac>().GetExtAddress();
    aSnapshot.mChildExtAddr  = child.Get<Mac::Mac>().GetExtAddress();
    leader.Get<KeyManager>().GetNetworkKey(aSnapshot.mNetworkKey);
    aSnapshot.mLeaderRloc16 = leader.Get<Mle::Mle>().GetRloc16();
    aSnapshot.mRouterRloc16 = router.Get<Mle::Mle>().GetRloc16();
    aSnapshot.mChildRloc16  = child.Get<Mle::Mle>().GetRloc16();
}

static void TestNetworkDeterminism(void)
{
    static constexpr uint64_t kAlternateSeed = 99;

    Core            nexus;
    NetworkSnapshot run1;
    NetworkSnapshot run2;
    NetworkSnapshot runAlt;

    nexus.SetRandomSeed(Core::kDefaultRandomSeed);
    RunNetworkAndCapture(nexus, run1);

    nexus.Reset();
    RunNetworkAndCapture(nexus, run2);

    VerifyOrQuit(run1.mLeaderExtAddr == run2.mLeaderExtAddr);
    VerifyOrQuit(run1.mRouterExtAddr == run2.mRouterExtAddr);
    VerifyOrQuit(run1.mChildExtAddr == run2.mChildExtAddr);
    VerifyOrQuit(run1.mNetworkKey == run2.mNetworkKey);
    VerifyOrQuit(run1.mLeaderRloc16 == run2.mLeaderRloc16);
    VerifyOrQuit(run1.mRouterRloc16 == run2.mRouterRloc16);
    VerifyOrQuit(run1.mChildRloc16 == run2.mChildRloc16);

    nexus.SetRandomSeed(kAlternateSeed);
    nexus.Reset();
    RunNetworkAndCapture(nexus, runAlt);

    VerifyOrQuit(run1.mNetworkKey != runAlt.mNetworkKey);
    VerifyOrQuit(run1.mLeaderExtAddr != runAlt.mLeaderExtAddr);
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestPrngDeterminism();
    ot::Nexus::TestEntropyDeterminism();
#if defined(__unix__) || defined(__APPLE__)
    ot::Nexus::TestSeedEnvVar();
#endif
    ot::Nexus::TestNetworkDeterminism();
    printf("All tests passed\n");
    return 0;
}
