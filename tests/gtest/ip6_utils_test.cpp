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

#include <gtest/gtest.h>

#include "posix/platform/ip6_utils.hpp"

namespace {

using namespace ot::Posix::Ip6Utils;

otIp6Prefix MakePrefix(const char *aPrefixString)
{
    otIp6Prefix prefix{};

    EXPECT_EQ(otIp6PrefixFromString(aPrefixString, &prefix), OT_ERROR_NONE);
    return prefix;
}

TEST(Ip6Utils, DoIp6PrefixesOverlapIdenticalAndContained)
{
    const otIp6Prefix defaultRoute = MakePrefix("::/0");
    const otIp6Prefix p48          = MakePrefix("2001:db8:1::/48");
    const otIp6Prefix p64          = MakePrefix("2001:db8:1:2::/64");
    const otIp6Prefix p128         = MakePrefix("2001:db8:1:2::1/128");

    EXPECT_TRUE(DoIp6PrefixesOverlap(p64, p64));
    EXPECT_TRUE(DoIp6PrefixesOverlap(p48, p64));
    EXPECT_TRUE(DoIp6PrefixesOverlap(p64, p48));
    EXPECT_TRUE(DoIp6PrefixesOverlap(p64, p128));
    EXPECT_TRUE(DoIp6PrefixesOverlap(p128, p64));
    EXPECT_TRUE(DoIp6PrefixesOverlap(defaultRoute, p64));
    EXPECT_TRUE(DoIp6PrefixesOverlap(p64, defaultRoute));
}

TEST(Ip6Utils, DoIp6PrefixesOverlapDisjointAndTrailingHostBits)
{
    const otIp6Prefix a = MakePrefix("2001:db8:1::/48");
    const otIp6Prefix b = MakePrefix("2001:db8:2::/48");
    const otIp6Prefix c = MakePrefix("fd00:1234::/64");
    const otIp6Prefix d = MakePrefix("fd00:1235::/64");

    EXPECT_FALSE(DoIp6PrefixesOverlap(a, b));
    EXPECT_FALSE(DoIp6PrefixesOverlap(c, d));

    // Trailing host bits beyond `mLength` must not change overlap detection.
    otIp6Prefix dirtyA = MakePrefix("2001:db8:1:ffff::1/48");
    otIp6Prefix subA   = MakePrefix("2001:db8:1:0001::/64");
    EXPECT_TRUE(DoIp6PrefixesOverlap(dirtyA, subA));
    EXPECT_FALSE(DoIp6PrefixesOverlap(dirtyA, b));
}

TEST(Ip6Utils, IsIp6PrefixCoveredByMatchesEqualAndSubPrefixesOnly)
{
    const otIp6Prefix meshLocal   = MakePrefix("fd11:2233:4455::/64");
    const otIp6Prefix subPrefix80 = MakePrefix("fd11:2233:4455:0:1234::/80");
    const otIp6Prefix host128     = MakePrefix("fd11:2233:4455::1/128");
    const otIp6Prefix sibling64   = MakePrefix("fd11:2233:4456::/64");
    const otIp6Prefix ulaRoute    = MakePrefix("fc00::/7");
    const otIp6Prefix defaultRt   = MakePrefix("::/0");

    EXPECT_TRUE(IsIp6PrefixCoveredBy(meshLocal, meshLocal));
    EXPECT_TRUE(IsIp6PrefixCoveredBy(subPrefix80, meshLocal));
    EXPECT_TRUE(IsIp6PrefixCoveredBy(host128, meshLocal));

    // Broader covering routes (fc00::/7, ::/0) and disjoint prefixes are not covered by the /64 mesh-local prefix.
    EXPECT_FALSE(IsIp6PrefixCoveredBy(ulaRoute, meshLocal));
    EXPECT_FALSE(IsIp6PrefixCoveredBy(defaultRt, meshLocal));
    EXPECT_FALSE(IsIp6PrefixCoveredBy(sibling64, meshLocal));
}

TEST(Ip6Utils, IsValidExternalRoutePrefixAcceptsRoutableAndDefault)
{
    EXPECT_TRUE(IsValidExternalRoutePrefix(MakePrefix("::/0")));
    EXPECT_TRUE(IsValidExternalRoutePrefix(MakePrefix("2000::/3")));
    EXPECT_TRUE(IsValidExternalRoutePrefix(MakePrefix("2001:db8::/32")));
    EXPECT_TRUE(IsValidExternalRoutePrefix(MakePrefix("2001:db8:1::/64")));
    EXPECT_TRUE(IsValidExternalRoutePrefix(MakePrefix("fc00::/7")));
    EXPECT_TRUE(IsValidExternalRoutePrefix(MakePrefix("fd00:1234::/64")));
    EXPECT_TRUE(IsValidExternalRoutePrefix(MakePrefix("fd00:1234::/96")));
    EXPECT_TRUE(IsValidExternalRoutePrefix(MakePrefix("64:ff9b::/96")));
    EXPECT_TRUE(IsValidExternalRoutePrefix(MakePrefix("64:ff9b:1::/48")));
}

TEST(Ip6Utils, IsValidExternalRoutePrefixRejectsNonRoutableAndMalformed)
{
    EXPECT_FALSE(IsValidExternalRoutePrefix(MakePrefix("fe80::/10")));
    EXPECT_FALSE(IsValidExternalRoutePrefix(MakePrefix("fe80::/64")));
    EXPECT_FALSE(IsValidExternalRoutePrefix(MakePrefix("fe00::/7")));
    EXPECT_FALSE(IsValidExternalRoutePrefix(MakePrefix("ff00::/8")));
    EXPECT_FALSE(IsValidExternalRoutePrefix(MakePrefix("ff02::/16")));
    EXPECT_FALSE(IsValidExternalRoutePrefix(MakePrefix("ff0e::/16")));
    EXPECT_FALSE(IsValidExternalRoutePrefix(MakePrefix("::1/128")));
    EXPECT_FALSE(IsValidExternalRoutePrefix(MakePrefix("::/128")));
    EXPECT_FALSE(IsValidExternalRoutePrefix(MakePrefix("::/64")));
    EXPECT_FALSE(IsValidExternalRoutePrefix(MakePrefix("::/1")));
    EXPECT_FALSE(IsValidExternalRoutePrefix(MakePrefix("8000::/1")));
    EXPECT_FALSE(IsValidExternalRoutePrefix(MakePrefix("::ffff:0:0/96")));
    EXPECT_FALSE(IsValidExternalRoutePrefix(MakePrefix("::ffff:192.0.2.1/128")));

    otIp6Prefix invalidLen = MakePrefix("2001:db8::/64");
    invalidLen.mLength     = 129;
    EXPECT_FALSE(IsValidExternalRoutePrefix(invalidLen));
}

} // namespace
