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

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <string>

#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"

namespace ot {
namespace Nexus {

void TestCliBasic(void)
{
    // Validate basic CLI commands.

    static constexpr uint16_t kNumRouters = 8;

    Core nexus;

    Node &leader = nexus.CreateNode();
    Node *routers[kNumRouters];

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelNone));

    Log("---------------------------------------------------------------------------------------");
    Log("Initial state");

    VerifyOrQuit(leader.GetCliOutputLines().GetLength() == 0);

    leader.InputCli("state");
    VerifyOrQuit(leader.IsCliOutputSuccess());
    VerifyOrQuit(leader.GetCliOutputLines()[0].Matches("disabled"));

    Log("---------------------------------------------------------------------------------------");
    Log("Form network on `leader`");

    leader.InputCli("dataset init new");
    VerifyOrQuit(leader.IsCliOutputSuccess());

    leader.InputCli("dataset");

    Log("`dataset` command output on `leader`");

    for (const Node::CliOutputLine &line : leader.GetCliOutputLines())
    {
        Log("- %s", line.GetLine());
    }

    leader.InputCli("dataset commit active");
    VerifyOrQuit(leader.IsCliOutputSuccess());

    leader.InputCli("ifconfig up");
    VerifyOrQuit(leader.IsCliOutputSuccess());

    leader.InputCli("thread start");
    VerifyOrQuit(leader.IsCliOutputSuccess());

    nexus.AdvanceTime(2 * Time::kOneMinuteInMsec);

    leader.InputCli("state");
    VerifyOrQuit(leader.IsCliOutputSuccess());
    VerifyOrQuit(leader.GetCliOutputLines()[0].Matches("leader"));

    Log("---------------------------------------------------------------------------------------");
    Log("Join %u routers to same network", kNumRouters);

    for (Node *&router : routers)
    {
        router = &nexus.CreateNode();

        router->InputCli("state");
        VerifyOrQuit(router->IsCliOutputSuccess());
        VerifyOrQuit(router->GetCliOutputLines()[0].Matches("disabled"));

        router->InputCli("dataset clear");

        // Set network key and channel

        leader.InputCli("networkkey");
        VerifyOrQuit(leader.IsCliOutputSuccess());
        router->InputCli("dataset networkkey %s", leader.GetCliOutputLines()[0].GetLine());
        VerifyOrQuit(router->IsCliOutputSuccess());

        leader.InputCli("channel");
        VerifyOrQuit(leader.IsCliOutputSuccess());
        router->InputCli("dataset channel %s", leader.GetCliOutputLines()[0].GetLine());
        VerifyOrQuit(router->IsCliOutputSuccess());

        router->InputCli("dataset commit active");
        VerifyOrQuit(router->IsCliOutputSuccess());

        router->InputCli("ifconfig up");
        VerifyOrQuit(router->IsCliOutputSuccess());

        router->InputCli("thread start");
        VerifyOrQuit(router->IsCliOutputSuccess());

        nexus.AdvanceTime(100 * Time::kOneSecondInMsec);
    }

    Log("---------------------------------------------------------------------------------------");
    Log("Make sure all routers are attached");

    nexus.AdvanceTime(7 * Time::kOneMinuteInMsec);

    for (Node *router : routers)
    {
        router->InputCli("state");
        VerifyOrQuit(router->IsCliOutputSuccess());
        VerifyOrQuit(router->GetCliOutputLines()[0].Matches("router"));
    }

    Log("---------------------------------------------------------------------------------------");
    Log("The neighbor table");

    leader.InputCli("neighbor table");
    VerifyOrQuit(leader.IsCliOutputSuccess());

    for (const Node::CliOutputLine &line : leader.GetCliOutputLines())
    {
        Log("- %s", line.GetLine());
    }

    Log("---------------------------------------------------------------------------------------");
    Log("The router table");

    leader.InputCli("router table");
    VerifyOrQuit(leader.IsCliOutputSuccess());

    for (const Node::CliOutputLine &line : leader.GetCliOutputLines())
    {
        Log("- %s", line.GetLine());
    }

    Log("---------------------------------------------------------------------------------------");
    Log("Check `dns config` with `def` placeholders");

    // Explicitly set every field, using "def" to request the default value
    // for the port, response timeout, max tx attempts, and recursion
    // desired fields, while still setting the service mode and transport
    // protocol explicitly. "def" lets a field be explicitly requested as
    // default while later fields are still set explicitly (previously,
    // leaving a field unspecified also forced every field after it to
    // remain unspecified).
    leader.InputCli("dns config def def def def def def def");
    VerifyOrQuit(leader.IsCliOutputSuccess());

    leader.InputCli("dns config fd00::1 def def def def srv_txt_sep udp");
    VerifyOrQuit(leader.IsCliOutputSuccess());

    leader.InputCli("dns config");
    VerifyOrQuit(leader.IsCliOutputSuccess());

    {
        bool foundResponseTimeout  = false;
        bool foundMaxTxAttempts    = false;
        bool foundRecursionDesired = false;
        bool foundServiceMode      = false;

        for (const Node::CliOutputLine &line : leader.GetCliOutputLines())
        {
            Log("- %s", line.GetLine());

            foundResponseTimeout |= line.Matches("ResponseTimeout: 7000 ms");
            foundMaxTxAttempts |= line.Matches("MaxTxAttempts: 3");
            foundRecursionDesired |= line.Matches("RecursionDesired: yes");
            foundServiceMode |= line.Matches("ServiceMode: srv_txt_sep");
        }

        VerifyOrQuit(foundResponseTimeout);
        VerifyOrQuit(foundMaxTxAttempts);
        VerifyOrQuit(foundRecursionDesired);
        VerifyOrQuit(foundServiceMode);
    }

    Log("---------------------------------------------------------------------------------------");
    Log("Check `dns resolve` accepts `def` for the DNS server IP");

    // Before this, the DNS server IP was one of the parameters that could
    // not be replaced with "def" - specifying it always required a real
    // (parsable) IPv6 (or synthesized IPv4) address. `def` now selects the
    // server address from the current default config (`dns config`), same
    // as it already did for every other parameter, while the port is still
    // set explicitly.
    leader.InputCli("dns resolve example.com def 53");

    // The request is asynchronous (`OT_ERROR_PENDING`), so no output line
    // is produced yet. If `def` were rejected as an invalid IPv6 address
    // (the bug being fixed here), a synchronous "Error 7: InvalidArgs" line
    // would have appeared immediately instead.
    VerifyOrQuit(leader.GetCliOutputLines().GetLength() == 0);

    // Let the query run its course. There is no real DNS server reachable
    // in this topology, so it times out after exhausting all (3) tx
    // attempts, each waiting the full response timeout (7000 ms) - the
    // point here is only that the request was accepted, dispatched, and
    // ran to completion (rather than being rejected as invalid at parse
    // time, or hanging indefinitely on a malformed server address).
    nexus.AdvanceTime(25 * Time::kOneSecondInMsec);

    for (const Node::CliOutputLine &line : leader.GetCliOutputLines())
    {
        Log("- %s", line.GetLine());
    }

    VerifyOrQuit(leader.GetCliOutputLines().GetLength() == 1);
    VerifyOrQuit(leader.GetCliOutputLines()[0].EndsWith("Error 28: ResponseTimeout"));

    Log("---------------------------------------------------------------------------------------");
    Log("Check `factoryreset` while an asynchronous CLI command is pending");

    leader.InputCli("dns browse _test._udp.default.service.arpa");
    VerifyOrQuit(leader.GetCliOutputLines().GetLength() == 0);

    leader.InputCli("factoryreset");
    VerifyOrQuit(leader.IsCliOutputSuccess());

    nexus.AdvanceTime(25 * Time::kOneSecondInMsec);
    VerifyOrQuit(leader.GetCliOutputLines().GetLength() == 1);
    VerifyOrQuit(leader.IsCliOutputSuccess());
    VerifyOrQuit(leader.Get<Mle::Mle>().IsDisabled());

    Log("---------------------------------------------------------------------------------------");
    Log("Check behavior with an invalid CLI command");

    leader.InputCli("invalidcommand");
    VerifyOrQuit(!leader.IsCliOutputSuccess());
    VerifyOrQuit(leader.GetCliOutputLines().GetLength() == 1);
    VerifyOrQuit(leader.GetCliOutputLines()[0].StartsWith("Error "));

    for (const Node::CliOutputLine &line : leader.GetCliOutputLines())
    {
        Log("- %s", line.GetLine());
    }

    Log("---------------------------------------------------------------------------------------");
    Log("Check `udp send -s` with near-max payload length does not overflow message resize");

    leader.InputCli("udp open");
    VerifyOrQuit(leader.IsCliOutputSuccess());

    leader.InputCli("udp send -s 65534");
    VerifyOrQuit(!leader.IsCliOutputSuccess());
    VerifyOrQuit(leader.GetCliOutputLines().GetLength() == 1);
    VerifyOrQuit(leader.GetCliOutputLines()[0].EndsWith("Error 3: NoBufs"));

    leader.InputCli("udp close");
    VerifyOrQuit(leader.IsCliOutputSuccess());
}

struct CliOutputCapture
{
    static int HandleOutput(void *aContext, const char *aFormat, va_list aArguments)
        OT_TOOL_PRINTF_STYLE_FORMAT_ARG_CHECK(2, 0);
    int HandleOutput(const char *aFormat, va_list aArguments) OT_TOOL_PRINTF_STYLE_FORMAT_ARG_CHECK(2, 0);

    void Clear(void)
    {
        mOutput.clear();
        mCallCount = 0;
    }

    std::string mOutput;
    uint32_t    mCallCount = 0;
};

int CliOutputCapture::HandleOutput(void *aContext, const char *aFormat, va_list aArguments)
{
    return static_cast<CliOutputCapture *>(aContext)->HandleOutput(aFormat, aArguments);
}

int CliOutputCapture::HandleOutput(const char *aFormat, va_list aArguments)
{
    char    buffer[512];
    va_list argsCopy;
    int     written;

    va_copy(argsCopy, aArguments);
    written = vsnprintf(buffer, sizeof(buffer), aFormat, argsCopy);
    va_end(argsCopy);

    VerifyOrQuit(written >= 0);

    if (static_cast<size_t>(written) < sizeof(buffer))
    {
        mOutput.append(buffer, static_cast<size_t>(written));
    }
    else
    {
        std::string large(static_cast<size_t>(written) + 1, '\0');

        written = vsnprintf(&large[0], large.size(), aFormat, aArguments);
        VerifyOrQuit(written >= 0);
        mOutput.append(large.c_str(), Min<size_t>(static_cast<size_t>(written), large.size() - 1));
    }

    mCallCount++;

    return written;
}

class CliLogObserver : public Observer
{
public:
    void OnNodeStateChanged(Node *aNode) override { OT_UNUSED_VARIABLE(aNode); }

    void OnLinkUpdate(uint32_t aSrcId, uint32_t aDstId, bool aIsActive) override
    {
        OT_UNUSED_VARIABLE(aSrcId);
        OT_UNUSED_VARIABLE(aDstId);
        OT_UNUSED_VARIABLE(aIsActive);
    }

    void OnPacketEvent(const PacketEvent &aEvent) override { OT_UNUSED_VARIABLE(aEvent); }
    void OnClearEvents(void) override {}
    void OnHeartbeat(uint64_t aTimestampUs) override { OT_UNUSED_VARIABLE(aTimestampUs); }

    void OnLogOutput(uint32_t aNodeId, otLogLevel aLogLevel, const char *aLogLine) override
    {
        OT_UNUSED_VARIABLE(aNodeId);
        OT_UNUSED_VARIABLE(aLogLevel);

        if ((aLogLine != nullptr) && (strstr(aLogLine, "Output: ") != nullptr))
        {
            mCliOutputLogCount++;
        }
    }

    void DumpState(void) override {}
    bool IsConnected(void) const override { return true; }

    uint32_t mCliOutputLogCount = 0;
};

static void TestCliInputLine(void)
{
    static constexpr uint16_t kMaxValidLen = OPENTHREAD_CONFIG_CLI_MAX_LINE_LENGTH - 1;

    Core        nexus;
    Node       &node = nexus.CreateNode();
    std::string maxValidCommand;
    std::string tooLongExact;
    std::string tooLongPlusOne;

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelNone));

    Log("---------------------------------------------------------------------------------------");
    Log("TestCliInputLine");

    SuccessOrQuit(node.InputCliLine("state"));
    VerifyOrQuit(node.IsCliOutputSuccess());
    VerifyOrQuit(node.GetCliOutputLines().GetLength() == 2);
    VerifyOrQuit(node.GetCliOutputLines()[0].Matches("disabled"));

    SuccessOrQuit(node.InputCliLine("state"));
    VerifyOrQuit(node.IsCliOutputSuccess());
    VerifyOrQuit(node.GetCliOutputLines().GetLength() == 4);
    VerifyOrQuit(node.GetCliOutputLines()[2].Matches("disabled"));

    node.ClearCliOutput();
    VerifyOrQuit(node.GetCliOutputLines().GetLength() == 0);

    VerifyOrQuit(node.InputCliLine(nullptr) == kErrorInvalidArgs);
    VerifyOrQuit(node.GetCliOutputLines().GetLength() == 0);

    maxValidCommand.assign(kMaxValidLen - strlen("state"), ' ');
    maxValidCommand.append("state");
    VerifyOrQuit(maxValidCommand.size() == kMaxValidLen);
    VerifyOrQuit(maxValidCommand.size() > 256);

    SuccessOrQuit(node.InputCliLine(maxValidCommand.c_str()));
    VerifyOrQuit(node.IsCliOutputSuccess());
    VerifyOrQuit(node.GetCliOutputLines()[0].Matches("disabled"));

    node.ClearCliOutput();

    tooLongExact.assign(OPENTHREAD_CONFIG_CLI_MAX_LINE_LENGTH - strlen("state"), ' ');
    tooLongExact.append("state");
    VerifyOrQuit(tooLongExact.size() == OPENTHREAD_CONFIG_CLI_MAX_LINE_LENGTH);
    VerifyOrQuit(node.InputCliLine(tooLongExact.c_str()) == kErrorNoBufs);
    VerifyOrQuit(node.GetCliOutputLines().GetLength() == 0);

    tooLongPlusOne = tooLongExact + " ";
    VerifyOrQuit(tooLongPlusOne.size() == OPENTHREAD_CONFIG_CLI_MAX_LINE_LENGTH + 1);
    VerifyOrQuit(node.InputCliLine(tooLongPlusOne.c_str()) == kErrorNoBufs);
    VerifyOrQuit(node.GetCliOutputLines().GetLength() == 0);

    SuccessOrQuit(node.InputCliLine("networkname test%s%d%%"));
    VerifyOrQuit(node.IsCliOutputSuccess());

    node.ClearCliOutput();
    SuccessOrQuit(node.InputCliLine("networkname"));
    VerifyOrQuit(node.IsCliOutputSuccess());
    VerifyOrQuit(node.GetCliOutputLines()[0].Matches("test%s%d%%"));

    node.InputCli("%*sstate", 300, "");
    VerifyOrQuit(node.IsCliOutputSuccess());
    VerifyOrQuit(node.GetCliOutputLines()[0].Matches("disabled"));

    node.ClearCliOutput();
    node.InputCli("%*sstate", OPENTHREAD_CONFIG_CLI_MAX_LINE_LENGTH, "");
    VerifyOrQuit(node.GetCliOutputLines().GetLength() == 0);

    node.SetPowered(false);
    VerifyOrQuit(node.InputCliLine("state") == kErrorInvalidState);
    VerifyOrQuit(node.InputCliLine(nullptr) == kErrorInvalidState);
    node.InputCli("state");
    VerifyOrQuit(node.GetCliOutputLines().GetLength() == 0);

    node.SetPowered(true);
    SuccessOrQuit(node.InputCliLine("state"));
    VerifyOrQuit(node.IsCliOutputSuccess());
    VerifyOrQuit(node.GetCliOutputLines()[0].Matches("disabled"));
}

static void TestCliOutputCallback(void)
{
    static constexpr uint16_t kUdpPort = 12345;

    Core             nexus;
    Node            &leader = nexus.CreateNode();
    Node            &router = nexus.CreateNode();
    CliOutputCapture capture;
    CliLogObserver   logObserver;
    std::string      leaderEidStr;
    String<32>       udpBindCmd;

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelNone));
    nexus.SetLogToStdout(false);
    nexus.AddObserver(logObserver);

    Log("---------------------------------------------------------------------------------------");
    Log("TestCliOutputCallback");

    leader.Form();
    nexus.AdvanceTime(2 * Time::kOneMinuteInMsec);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    router.Join(leader);
    nexus.AdvanceTime(3 * Time::kOneMinuteInMsec);
    VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());

    leaderEidStr = leader.Get<Mle::Mle>().GetMeshLocalEid().ToString().AsCString();

    leader.ClearCliOutput();
    leader.SetCliOutputCallback(&CliOutputCapture::HandleOutput, &capture);

    SuccessOrQuit(leader.InputCliLine("state"));
    VerifyOrQuit(capture.mCallCount > 0);
    VerifyOrQuit(capture.mOutput == "leader\r\nDone\r\n");
    VerifyOrQuit(leader.GetCliOutputLines().GetLength() == 0);

    capture.Clear();
    SuccessOrQuit(leader.InputCliLine("dns config fd00::1 def def def def srv_txt_sep udp"));
    VerifyOrQuit(capture.mOutput == "Done\r\n");

    capture.Clear();
    SuccessOrQuit(leader.InputCliLine("dns resolve example.com def 53"));
    VerifyOrQuit(capture.mOutput.empty());

    nexus.AdvanceTime(25 * Time::kOneSecondInMsec);
    VerifyOrQuit(capture.mOutput.find("Error 28: ResponseTimeout") != std::string::npos);
    VerifyOrQuit(leader.GetCliOutputLines().GetLength() == 0);

    capture.Clear();
    SuccessOrQuit(leader.InputCliLine("udp open"));
    VerifyOrQuit(capture.mOutput == "Done\r\n");

    capture.Clear();
    udpBindCmd.Append("udp bind :: %u", kUdpPort);
    SuccessOrQuit(leader.InputCliLine(udpBindCmd.AsCString()));
    VerifyOrQuit(capture.mOutput == "Done\r\n");

    capture.Clear();
    router.InputCli("udp open");
    VerifyOrQuit(router.IsCliOutputSuccess());
    router.InputCli("udp send %s %u hello_async", leaderEidStr.c_str(), kUdpPort);
    VerifyOrQuit(router.IsCliOutputSuccess());

    nexus.AdvanceTime(2 * Time::kOneSecondInMsec);
    VerifyOrQuit(capture.mOutput.find("11 bytes from ") != std::string::npos);
    VerifyOrQuit(capture.mOutput.find("hello_async") != std::string::npos);
    VerifyOrQuit(leader.GetCliOutputLines().GetLength() == 0);

    capture.Clear();
    SuccessOrQuit(leader.InputCliLine("dns resolve example.com def 53"));
    VerifyOrQuit(capture.mOutput.empty());
    logObserver.mCliOutputLogCount = 0;
    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelInfo));

    leader.Reset();
    VerifyOrQuit(capture.mCallCount == 0);
    VerifyOrQuit(capture.mOutput.empty());
    VerifyOrQuit(logObserver.mCliOutputLogCount == 0);

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelNone));

    SuccessOrQuit(leader.InputCliLine("state"));
    VerifyOrQuit(capture.mOutput == "disabled\r\nDone\r\n");

    capture.Clear();
    leader.SetPowered(false);
    VerifyOrQuit(leader.InputCliLine("state") == kErrorInvalidState);
    VerifyOrQuit(capture.mCallCount == 0);

    leader.SetPowered(true);
    VerifyOrQuit(capture.mCallCount == 0);
    VerifyOrQuit(capture.mOutput.empty());

    SuccessOrQuit(leader.InputCliLine("state"));
    VerifyOrQuit(capture.mOutput == "disabled\r\nDone\r\n");

    capture.Clear();
    leader.ClearCliOutput();
    leader.SetCliOutputCallback(nullptr, nullptr);

    SuccessOrQuit(leader.InputCliLine("state"));
    VerifyOrQuit(capture.mCallCount == 0);
    VerifyOrQuit(leader.IsCliOutputSuccess());
    VerifyOrQuit(leader.GetCliOutputLines().GetLength() == 2);
    VerifyOrQuit(leader.GetCliOutputLines()[0].Matches("disabled"));

    capture.Clear();
    router.SetCliOutputCallback(&CliOutputCapture::HandleOutput, &capture);
    SuccessOrQuit(router.InputCliLine("dns config fd00::1 def def def def srv_txt_sep udp"));
    VerifyOrQuit(capture.mOutput == "Done\r\n");

    capture.Clear();
    SuccessOrQuit(router.InputCliLine("dns resolve example.com def 53"));
    VerifyOrQuit(capture.mOutput.empty());
    logObserver.mCliOutputLogCount = 0;
    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelInfo));

    SuccessOrQuit(nexus.RemoveNode(router.GetId()));
    VerifyOrQuit(capture.mCallCount == 0);
    VerifyOrQuit(capture.mOutput.empty());
    VerifyOrQuit(logObserver.mCliOutputLogCount == 0);

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelNone));
    nexus.RemoveObserver(logObserver);
}

static void TestCliLongOutputLine(void)
{
    static constexpr uint16_t kUdpPort = 12345;

    Core        nexus;
    Node       &leader = nexus.CreateNode();
    Node       &router = nexus.CreateNode();
    std::string leaderEidStr;
    std::string payload230(230, 'a');
    std::string payload320(320, 'b');

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelNone));

    Log("---------------------------------------------------------------------------------------");
    Log("TestCliLongOutputLine");

    leader.Form();
    nexus.AdvanceTime(2 * Time::kOneMinuteInMsec);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    router.Join(leader);
    nexus.AdvanceTime(3 * Time::kOneMinuteInMsec);
    VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());

    leaderEidStr = leader.Get<Mle::Mle>().GetMeshLocalEid().ToString().AsCString();

    leader.InputCli("udp open");
    VerifyOrQuit(leader.IsCliOutputSuccess());
    leader.InputCli("udp bind :: %u", kUdpPort);
    VerifyOrQuit(leader.IsCliOutputSuccess());

    router.InputCli("udp open");
    VerifyOrQuit(router.IsCliOutputSuccess());

    leader.ClearCliOutput();
    router.InputCli("udp send %s %u %s", leaderEidStr.c_str(), kUdpPort, payload230.c_str());
    VerifyOrQuit(router.IsCliOutputSuccess());

    nexus.AdvanceTime(2 * Time::kOneSecondInMsec);
    VerifyOrQuit(leader.GetCliOutputLines().GetLength() == 1);
    VerifyOrQuit(strlen(leader.GetCliOutputLines()[0].GetLine()) > 256);
    VerifyOrQuit(leader.GetCliOutputLines()[0].StartsWith("230 bytes from "));
    VerifyOrQuit(leader.GetCliOutputLines()[0].EndsWith(payload230.c_str()));

    leader.ClearCliOutput();
    router.InputCli("udp send %s %u %s", leaderEidStr.c_str(), kUdpPort, payload320.c_str());
    VerifyOrQuit(router.IsCliOutputSuccess());

    nexus.AdvanceTime(2 * Time::kOneSecondInMsec);
    VerifyOrQuit(leader.GetCliOutputLines().GetLength() == 1);
    VerifyOrQuit(strlen(leader.GetCliOutputLines()[0].GetLine()) > 320);
    VerifyOrQuit(leader.GetCliOutputLines()[0].StartsWith("320 bytes from "));
    VerifyOrQuit(leader.GetCliOutputLines()[0].EndsWith(payload320.c_str()));

    leader.ClearCliOutput();
    router.InputCli("udp send %s %u -x 6162630a6465660d0a676869", leaderEidStr.c_str(), kUdpPort);
    VerifyOrQuit(router.IsCliOutputSuccess());

    nexus.AdvanceTime(2 * Time::kOneSecondInMsec);
    VerifyOrQuit(leader.GetCliOutputLines().GetLength() == 3);
    VerifyOrQuit(leader.GetCliOutputLines()[0].EndsWith("abc"));
    VerifyOrQuit(leader.GetCliOutputLines()[1].Matches("def"));
    VerifyOrQuit(leader.GetCliOutputLines()[2].Matches("ghi"));

    leader.ClearCliOutput();
    VerifyOrQuit(leader.GetCliOutputLines().GetLength() == 0);
}

#if OPENTHREAD_CONFIG_TCP_ENABLE && OPENTHREAD_CONFIG_CLI_TCP_ENABLE && OPENTHREAD_CONFIG_TLS_ENABLE
static void TestCliTcpTlsCleanup(void)
{
    static constexpr uint16_t kTcpPort = 30000;

    Core             nexus;
    Node            &leader = nexus.CreateNode();
    Node            &router = nexus.CreateNode();
    CliOutputCapture capture;
    std::string      leaderEidStr;

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelNone));

    Log("---------------------------------------------------------------------------------------");
    Log("TestCliTcpTlsCleanup");

    leader.Form();
    nexus.AdvanceTime(2 * Time::kOneMinuteInMsec);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    router.Join(leader);
    nexus.AdvanceTime(3 * Time::kOneMinuteInMsec);
    VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());

    leaderEidStr = leader.Get<Mle::Mle>().GetMeshLocalEid().ToString().AsCString();

    leader.InputCli("tcp init tls");
    VerifyOrQuit(leader.IsCliOutputSuccess());
    leader.InputCli("tcp listen :: %u", kTcpPort);
    VerifyOrQuit(leader.IsCliOutputSuccess());

    router.InputCli("tcp init tls");
    VerifyOrQuit(router.IsCliOutputSuccess());
    router.ClearCliOutput();
    router.InputCli("tcp connect %s %u", leaderEidStr.c_str(), kTcpPort);
    VerifyOrQuit(router.IsCliOutputSuccess());

    nexus.AdvanceTime(10 * Time::kOneSecondInMsec);

    {
        bool handshakeComplete = false;

        for (const Node::CliOutputLine &line : router.GetCliOutputLines())
        {
            handshakeComplete |= line.Matches("TLS Handshake Complete");
        }

        VerifyOrQuit(handshakeComplete);
    }

    leader.SetCliOutputCallback(&CliOutputCapture::HandleOutput, &capture);
    capture.Clear();
    leader.Reset();
    VerifyOrQuit(capture.mCallCount == 0);
    leader.SetCliOutputCallback(nullptr, nullptr);

    leader.InputCli("tcp init tls");
    VerifyOrQuit(leader.IsCliOutputSuccess());

#if OPENTHREAD_CONFIG_CLI_STATIC_INTERPRETER_ENABLE
    {
        char initCmd[] = "tcp init tls";
        char connectCmd[128];

        leader.Form();
        nexus.AdvanceTime(2 * Time::kOneMinuteInMsec);
        VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

        router.Reset();
        router.Join(leader);
        nexus.AdvanceTime(3 * Time::kOneMinuteInMsec);
        VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());

        leaderEidStr = leader.Get<Mle::Mle>().GetMeshLocalEid().ToString().AsCString();

        leader.InputCli("tcp listen :: %u", kTcpPort);
        VerifyOrQuit(leader.IsCliOutputSuccess());

        capture.Clear();
        otCliInit(&router.GetInstance(), &CliOutputCapture::HandleOutput, &capture);
        VerifyOrQuit(Cli::Interpreter::IsInitialized());

        otCliInputLine(initCmd);
        VerifyOrQuit(capture.mOutput.find("Done\r\n") != std::string::npos);

        capture.Clear();
        snprintf(connectCmd, sizeof(connectCmd), "tcp connect %s %u", leaderEidStr.c_str(), kTcpPort);
        otCliInputLine(connectCmd);
        VerifyOrQuit(capture.mOutput.find("Done\r\n") != std::string::npos);

        nexus.AdvanceTime(10 * Time::kOneSecondInMsec);
        VerifyOrQuit(capture.mOutput.find("TLS Handshake Complete") != std::string::npos);

        capture.Clear();
        otCliInterpreterFinalize(otCliGetStaticInterpreter());
        VerifyOrQuit(!Cli::Interpreter::IsInitialized());
        VerifyOrQuit(capture.mCallCount == 0);

        {
            char reinitCmd[] = "tcp init tls";

            capture.Clear();
            otCliInit(&router.GetInstance(), &CliOutputCapture::HandleOutput, &capture);
            VerifyOrQuit(Cli::Interpreter::IsInitialized());

            otCliInputLine(reinitCmd);
            VerifyOrQuit(capture.mOutput.find("Done\r\n") != std::string::npos);

            otCliInterpreterFinalize(otCliGetStaticInterpreter());
            VerifyOrQuit(!Cli::Interpreter::IsInitialized());
        }
    }
#endif
}
#endif // OPENTHREAD_CONFIG_TCP_ENABLE && OPENTHREAD_CONFIG_CLI_TCP_ENABLE && OPENTHREAD_CONFIG_TLS_ENABLE

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestCliBasic();
    ot::Nexus::TestCliInputLine();
    ot::Nexus::TestCliOutputCallback();
    ot::Nexus::TestCliLongOutputLine();
#if OPENTHREAD_CONFIG_TCP_ENABLE && OPENTHREAD_CONFIG_CLI_TCP_ENABLE && OPENTHREAD_CONFIG_TLS_ENABLE
    ot::Nexus::TestCliTcpTlsCleanup();
#endif
    printf("All tests passed\n");
    return 0;
}
