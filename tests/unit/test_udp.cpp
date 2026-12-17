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

#if OPENTHREAD_CONFIG_PLATFORM_UDP_ENABLE
#include <openthread/platform/udp.h>
#endif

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

#if OPENTHREAD_CONFIG_PLATFORM_UDP_ENABLE

static bool     sPlatUdpBindMockEnabled   = false;
static uint16_t sPlatUdpBindCalls         = 0;
static uint16_t sPlatUdpBindFailCount     = 0;
static bool     sPlatUdpBindAlwaysFail    = false;
static uint16_t sPlatUdpBindLastBoundPort = 0;

extern "C" otError otPlatUdpBind(otUdpSocket *aUdpSocket)
{
    if (!sPlatUdpBindMockEnabled)
    {
        return OT_ERROR_NONE;
    }

    sPlatUdpBindCalls++;
    sPlatUdpBindLastBoundPort = aUdpSocket->mSockName.mPort;

    VerifyOrQuit(IsValidEphemeralPort(aUdpSocket->mSockName.mPort));

    if (sPlatUdpBindAlwaysFail)
    {
        return OT_ERROR_FAILED;
    }

    if (sPlatUdpBindFailCount > 0)
    {
        sPlatUdpBindFailCount--;
        return OT_ERROR_FAILED;
    }

    return OT_ERROR_NONE;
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

        Instance *instance;
        Ip6::Udp *udp;
        uint16_t  ports[kNumPortSamples];
        uint16_t  boundPorts[kNumSockets];
        bool      allSequential = true;

        printf("TestEphemeralPortAllocation()\n");

        instance = static_cast<Instance *>(testInitInstance());
        VerifyOrQuit(instance != nullptr);

        udp = &instance->Get<Ip6::Udp>();

        // Open and bind multiple sockets to ephemeral ports (port 0) and verify distinct, valid ports.
        {
            Ip6::Udp::Socket sockets[kNumSockets] = {
                Ip6::Udp::Socket(*instance, HandleUdpReceive, nullptr),
                Ip6::Udp::Socket(*instance, HandleUdpReceive, nullptr),
                Ip6::Udp::Socket(*instance, HandleUdpReceive, nullptr),
                Ip6::Udp::Socket(*instance, HandleUdpReceive, nullptr),
                Ip6::Udp::Socket(*instance, HandleUdpReceive, nullptr),
                Ip6::Udp::Socket(*instance, HandleUdpReceive, nullptr),
                Ip6::Udp::Socket(*instance, HandleUdpReceive, nullptr),
                Ip6::Udp::Socket(*instance, HandleUdpReceive, nullptr),
                Ip6::Udp::Socket(*instance, HandleUdpReceive, nullptr),
                Ip6::Udp::Socket(*instance, HandleUdpReceive, nullptr),
                Ip6::Udp::Socket(*instance, HandleUdpReceive, nullptr),
                Ip6::Udp::Socket(*instance, HandleUdpReceive, nullptr),
                Ip6::Udp::Socket(*instance, HandleUdpReceive, nullptr),
                Ip6::Udp::Socket(*instance, HandleUdpReceive, nullptr),
                Ip6::Udp::Socket(*instance, HandleUdpReceive, nullptr),
                Ip6::Udp::Socket(*instance, HandleUdpReceive, nullptr),
            };

            for (uint16_t i = 0; i < kNumSockets; i++)
            {
                SuccessOrQuit(sockets[i].Open(Ip6::kNetifThreadInternal));
                SuccessOrQuit(sockets[i].Bind(0));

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
                SuccessOrQuit(sockets[i].Close());
                VerifyOrQuit(!udp->IsPortInUse(boundPorts[i]));
            }
        }

        testFreeInstance(instance);
    }

#if OPENTHREAD_CONFIG_PLATFORM_UDP_ENABLE
    static void TestPlatformUdpBindRetry(void)
    {
        static constexpr uint16_t kTransientFailures = 3;
        static constexpr uint16_t kMaxBindAttempts   = 128;

        Instance *instance;

        printf("TestPlatformUdpBindRetry()\n");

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

            VerifyOrQuit(sPlatUdpBindCalls == kMaxBindAttempts);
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
#if OPENTHREAD_CONFIG_PLATFORM_UDP_ENABLE
    ot::UnitTester::TestPlatformUdpBindRetry();
#endif

    printf("All tests passed\n");
    return 0;
}
