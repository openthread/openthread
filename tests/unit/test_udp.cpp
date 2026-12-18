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

#include <openthread/config.h>

#include <string.h>

#include <openthread/platform/crypto.h>
#include <openthread/platform/entropy.h>
#if OPENTHREAD_CONFIG_PLATFORM_UDP_ENABLE
#include <openthread/platform/udp.h>
#endif

#include "common/code_utils.hpp"
#include "instance/instance.hpp"
#include "net/udp6.hpp"
#include "thread/tmf.hpp"

#include "test_platform.h"
#include "test_util.hpp"

namespace ot {

static constexpr uint16_t kDynamicPortMin = 49152;
static constexpr uint16_t kDynamicPortMax = 65535;

static bool IsValidEphemeralPort(uint16_t aPort)
{
    return (aPort >= kDynamicPortMin) && (aPort <= kDynamicPortMax) && (aPort != Tmf::kUdpPort) &&
           ((aPort < OPENTHREAD_CONFIG_SRP_SERVER_UDP_PORT_MIN) || (aPort > OPENTHREAD_CONFIG_SRP_SERVER_UDP_PORT_MAX));
}

static bool     sCryptoRandomMockEnabled = false;
static otError  sCryptoRandomError       = OT_ERROR_NONE;
static uint16_t sCryptoRandomPort        = 0;
static uint16_t sCryptoRandomCalls       = 0;

static void ResetCryptoRandomMock(void)
{
    sCryptoRandomMockEnabled = false;
    sCryptoRandomError       = OT_ERROR_NONE;
    sCryptoRandomPort        = 0;
    sCryptoRandomCalls       = 0;
}

extern "C" otError otPlatCryptoRandomGet(uint8_t *aBuffer, uint16_t aSize)
{
    otError error = OT_ERROR_NONE;

    VerifyOrExit(sCryptoRandomMockEnabled, error = otPlatEntropyGet(aBuffer, aSize));

    sCryptoRandomCalls++;

    VerifyOrExit(sCryptoRandomError == OT_ERROR_NONE, error = sCryptoRandomError);
    VerifyOrExit(aSize == sizeof(uint16_t), error = otPlatEntropyGet(aBuffer, aSize));

    {
        uint16_t randomValue;

        VerifyOrQuit((sCryptoRandomPort >= kDynamicPortMin) && (sCryptoRandomPort <= kDynamicPortMax));
        randomValue = static_cast<uint16_t>(sCryptoRandomPort - kDynamicPortMin);
        memcpy(aBuffer, &randomValue, sizeof(randomValue));
    }

exit:
    return error;
}

#if OPENTHREAD_CONFIG_PLATFORM_UDP_ENABLE

static bool     sPlatUdpBindMockEnabled   = false;
static uint16_t sPlatUdpBindCalls         = 0;
static uint16_t sPlatUdpBindFailCount     = 0;
static bool     sPlatUdpBindAlwaysFail    = false;
static uint16_t sPlatUdpBindLastBoundPort = 0;

extern "C" otError otPlatUdpBind(otUdpSocket *aUdpSocket)
{
    otError error = OT_ERROR_NONE;

    VerifyOrExit(sPlatUdpBindMockEnabled);

    sPlatUdpBindCalls++;
    sPlatUdpBindLastBoundPort = aUdpSocket->mSockName.mPort;

    VerifyOrQuit(IsValidEphemeralPort(aUdpSocket->mSockName.mPort));

    VerifyOrExit(!sPlatUdpBindAlwaysFail, error = OT_ERROR_FAILED);

    if (sPlatUdpBindFailCount > 0)
    {
        sPlatUdpBindFailCount--;
        ExitNow(error = OT_ERROR_FAILED);
    }

exit:
    return error;
}

#endif // OPENTHREAD_CONFIG_PLATFORM_UDP_ENABLE

class UnitTester
{
public:
    static void HandleUdpReceive(void *aContext, otMessage *aMessage, const otMessageInfo *aMessageInfo)
    {
        OT_UNUSED_VARIABLE(aContext);
        OT_UNUSED_VARIABLE(aMessage);
        OT_UNUSED_VARIABLE(aMessageInfo);
    }

    static void TestEphemeralPortAllocation(void)
    {
        static constexpr uint16_t kNumPortSamples = 64;
        static constexpr uint16_t kNumSockets     = 16;

        Instance              *instance;
        Ip6::Udp              *udp;
        Ip6::Udp::SocketHandle sockets[kNumSockets];
        uint16_t               ports[kNumPortSamples];
        uint16_t               boundPorts[kNumSockets];
        bool                   allSequential = true;

        printf("TestEphemeralPortAllocation()\n");

        ResetCryptoRandomMock();

        instance = static_cast<Instance *>(testInitInstance());
        VerifyOrQuit(instance != nullptr);

        udp = &instance->Get<Ip6::Udp>();

        // Open and bind multiple sockets to ephemeral ports (port 0) and verify distinct, valid ports.
        for (uint16_t i = 0; i < kNumSockets; i++)
        {
            SuccessOrQuit(udp->Open(sockets[i], Ip6::kNetifThreadInternal, HandleUdpReceive, nullptr));
            SuccessOrQuit(udp->Bind(sockets[i], Ip6::SockAddr(0)));

            boundPorts[i] = sockets[i].GetSockName().GetPort();
            VerifyOrQuit(IsValidEphemeralPort(boundPorts[i]));
            VerifyOrQuit(udp->IsPortInUse(boundPorts[i]));

            for (uint16_t j = 0; j < i; j++)
            {
                VerifyOrQuit(boundPorts[i] != boundPorts[j]);
            }

            if ((i > 0) && (boundPorts[i] != static_cast<uint16_t>(boundPorts[i - 1] + 1)))
            {
                allSequential = false;
            }
        }

        VerifyOrQuit(!allSequential);

        // Verify GetEphemeralPort() avoids reserved and in-use ports and is not sequential.
        allSequential = true;

        for (uint16_t i = 0; i < kNumPortSamples; i++)
        {
            ports[i] = udp->GetEphemeralPort();
            VerifyOrQuit(IsValidEphemeralPort(ports[i]));
            VerifyOrQuit(!udp->IsPortInUse(ports[i]));

            if ((i > 0) && (ports[i] != static_cast<uint16_t>(ports[i - 1] + 1)))
            {
                allSequential = false;
            }
        }

        VerifyOrQuit(!allSequential);

        for (uint16_t i = 0; i < kNumSockets; i++)
        {
            SuccessOrQuit(udp->Close(sockets[i]));
            VerifyOrQuit(!udp->IsPortInUse(boundPorts[i]));
        }

        testFreeInstance(instance);
    }

    static void TestDeterministicEphemeralPortSelection(void)
    {
        static constexpr uint16_t kInUsePort          = 50000;
        static constexpr uint16_t kNumFallbackSamples = 16;

        Instance              *instance;
        Ip6::Udp              *udp;
        Ip6::Udp::SocketHandle occupiedSocket1;
        Ip6::Udp::SocketHandle occupiedSocket2;
        Ip6::Udp::SocketHandle maxPortSocket;
        Ip6::Udp::SocketHandle minPortSocket;
        Ip6::Udp::SocketHandle testSocket;

        printf("TestDeterministicEphemeralPortSelection()\n");

        VerifyOrQuit(IsValidEphemeralPort(kInUsePort));
        VerifyOrQuit(IsValidEphemeralPort(kInUsePort + 1));
        VerifyOrQuit(IsValidEphemeralPort(kInUsePort + 2));

        ResetCryptoRandomMock();

        instance = static_cast<Instance *>(testInitInstance());
        VerifyOrQuit(instance != nullptr);

        udp = &instance->Get<Ip6::Udp>();

        // 1. Skip reserved TMF port and SRP server port range with a single RNG call.
        {
            ResetCryptoRandomMock();
            sCryptoRandomMockEnabled = true;
            sCryptoRandomPort        = Tmf::kUdpPort;

            VerifyOrQuit(udp->GetEphemeralPort() == static_cast<uint16_t>(Tmf::kUdpPort + 1));
            VerifyOrQuit(sCryptoRandomCalls == 1);

            sCryptoRandomCalls = 0;
            sCryptoRandomPort  = OPENTHREAD_CONFIG_SRP_SERVER_UDP_PORT_MIN;

            VerifyOrQuit(udp->GetEphemeralPort() ==
                         static_cast<uint16_t>(OPENTHREAD_CONFIG_SRP_SERVER_UDP_PORT_MAX + 1));
            VerifyOrQuit(sCryptoRandomCalls == 1);
        }

        // 2. Skip consecutive in-use ports with a single RNG call.
        SuccessOrQuit(udp->Open(occupiedSocket1, Ip6::kNetifThreadInternal, HandleUdpReceive, nullptr));
        SuccessOrQuit(udp->Bind(occupiedSocket1, Ip6::SockAddr(kInUsePort)));
        SuccessOrQuit(udp->Open(occupiedSocket2, Ip6::kNetifThreadInternal, HandleUdpReceive, nullptr));
        SuccessOrQuit(udp->Bind(occupiedSocket2, Ip6::SockAddr(kInUsePort + 1)));
        VerifyOrQuit(udp->IsPortInUse(kInUsePort));
        VerifyOrQuit(udp->IsPortInUse(kInUsePort + 1));

        {
            ResetCryptoRandomMock();
            sCryptoRandomMockEnabled = true;
            sCryptoRandomPort        = kInUsePort;

            VerifyOrQuit(udp->GetEphemeralPort() == static_cast<uint16_t>(kInUsePort + 2));
            VerifyOrQuit(sCryptoRandomCalls == 1);
        }

        // 3. Wrap around from kDynamicPortMax to kDynamicPortMin when top ports are occupied.
        SuccessOrQuit(udp->Open(maxPortSocket, Ip6::kNetifThreadInternal, HandleUdpReceive, nullptr));
        SuccessOrQuit(udp->Bind(maxPortSocket, Ip6::SockAddr(kDynamicPortMax)));

        {
            ResetCryptoRandomMock();
            sCryptoRandomMockEnabled = true;
            sCryptoRandomPort        = kDynamicPortMax;

            VerifyOrQuit(udp->GetEphemeralPort() == kDynamicPortMin);
            VerifyOrQuit(sCryptoRandomCalls == 1);
        }

        SuccessOrQuit(udp->Open(minPortSocket, Ip6::kNetifThreadInternal, HandleUdpReceive, nullptr));
        SuccessOrQuit(udp->Bind(minPortSocket, Ip6::SockAddr(kDynamicPortMin)));

        {
            ResetCryptoRandomMock();
            sCryptoRandomMockEnabled = true;
            sCryptoRandomPort        = kDynamicPortMax;

            VerifyOrQuit(udp->GetEphemeralPort() == static_cast<uint16_t>(kDynamicPortMin + 1));
            VerifyOrQuit(sCryptoRandomCalls == 1);
        }

        // 4. Fall back to Random::NonCrypto when crypto RNG fails.
        SuccessOrQuit(udp->Open(testSocket, Ip6::kNetifThreadInternal, HandleUdpReceive, nullptr));

        {
            ResetCryptoRandomMock();
            sCryptoRandomMockEnabled = true;
            sCryptoRandomError       = OT_ERROR_FAILED;

            for (uint16_t i = 0; i < kNumFallbackSamples; i++)
            {
                uint16_t port = udp->GetEphemeralPort();

                VerifyOrQuit(IsValidEphemeralPort(port));
                VerifyOrQuit(!udp->IsPortInUse(port));
            }

            VerifyOrQuit(sCryptoRandomCalls == kNumFallbackSamples);

            SuccessOrQuit(udp->Bind(testSocket, Ip6::SockAddr(0)));
            VerifyOrQuit(testSocket.IsBound());
            VerifyOrQuit(IsValidEphemeralPort(testSocket.GetSockName().GetPort()));
            VerifyOrQuit(testSocket.GetSockName().GetPort() != kInUsePort);
            VerifyOrQuit(testSocket.GetSockName().GetPort() != kInUsePort + 1);
            VerifyOrQuit(testSocket.GetSockName().GetPort() != kDynamicPortMax);
            VerifyOrQuit(testSocket.GetSockName().GetPort() != kDynamicPortMin);
        }

        ResetCryptoRandomMock();

        SuccessOrQuit(udp->Close(testSocket));
        SuccessOrQuit(udp->Close(minPortSocket));
        SuccessOrQuit(udp->Close(maxPortSocket));
        SuccessOrQuit(udp->Close(occupiedSocket2));
        SuccessOrQuit(udp->Close(occupiedSocket1));

        testFreeInstance(instance);
    }

#if OPENTHREAD_CONFIG_PLATFORM_UDP_ENABLE
    static void TestPlatformUdpBindRetry(void)
    {
        static constexpr uint16_t kTransientFailures       = 3;
        static constexpr uint16_t kMaxEphemeralPortRetries = 128;

        Instance *instance;

        printf("TestPlatformUdpBindRetry()\n");

        ResetCryptoRandomMock();

        instance = static_cast<Instance *>(testInitInstance());
        VerifyOrQuit(instance != nullptr);

        // Verify transient platform bind failures retry and succeed.
        {
            Ip6::Udp::Socket socket(*instance, HandleUdpReceive, nullptr);

            sPlatUdpBindMockEnabled   = true;
            sPlatUdpBindCalls         = 0;
            sPlatUdpBindFailCount     = kTransientFailures;
            sPlatUdpBindAlwaysFail    = false;
            sPlatUdpBindLastBoundPort = 0;

            SuccessOrQuit(socket.Open(Ip6::kNetifThreadHost));
            SuccessOrQuit(socket.Bind(0));

            VerifyOrQuit(sPlatUdpBindCalls == kTransientFailures + 1);
            VerifyOrQuit(socket.IsBound());
            VerifyOrQuit(socket.GetSockName().GetPort() == sPlatUdpBindLastBoundPort);
            VerifyOrQuit(IsValidEphemeralPort(socket.GetSockName().GetPort()));

            SuccessOrQuit(socket.Close());
        }

        // Verify persistent platform bind failures terminate cleanly after bounded retries.
        {
            Ip6::Udp::Socket socket(*instance, HandleUdpReceive, nullptr);

            sPlatUdpBindMockEnabled   = true;
            sPlatUdpBindCalls         = 0;
            sPlatUdpBindFailCount     = 0;
            sPlatUdpBindAlwaysFail    = true;
            sPlatUdpBindLastBoundPort = 0;

            SuccessOrQuit(socket.Open(Ip6::kNetifThreadHost));
            VerifyOrQuit(socket.Bind(0) == kErrorFailed);

            VerifyOrQuit(sPlatUdpBindCalls == kMaxEphemeralPortRetries);
            VerifyOrQuit(!socket.IsBound());
            VerifyOrQuit(socket.GetSockName().GetPort() == 0);

            SuccessOrQuit(socket.Close());
        }

        sPlatUdpBindMockEnabled = false;
        sPlatUdpBindAlwaysFail  = false;

        testFreeInstance(instance);
    }
#endif // OPENTHREAD_CONFIG_PLATFORM_UDP_ENABLE
};

} // namespace ot

int main(void)
{
    ot::UnitTester::TestEphemeralPortAllocation();
    ot::UnitTester::TestDeterministicEphemeralPortSelection();
#if OPENTHREAD_CONFIG_PLATFORM_UDP_ENABLE
    ot::UnitTester::TestPlatformUdpBindRetry();
#endif

    printf("All tests passed\n");
    return 0;
}
