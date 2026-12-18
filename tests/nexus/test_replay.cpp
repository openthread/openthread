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

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#if !defined(__EMSCRIPTEN__) && (defined(__unix__) || defined(__APPLE__))
#include <unistd.h>
#endif

#include "common/code_utils.hpp"
#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"
#include "platform/nexus_replay.hpp"

namespace ot {
namespace Nexus {

#ifndef __EMSCRIPTEN__

static constexpr uint32_t kFormNetworkTime    = 13 * 1000;
static constexpr uint32_t kAttachAsChildTime  = 10 * 1000;
static constexpr uint32_t kAttachToRouterTime = 200 * 1000;
#if !OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE && OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
static constexpr uint32_t kInfraIfIndex = 1;
#endif

class TempFile
{
public:
    explicit TempFile(uint32_t aIndex)
    {
#if defined(__unix__) || defined(__APPLE__)
        OT_UNUSED_VARIABLE(aIndex);

        static constexpr char kTemplate[] = "/tmp/nexus_test_replay_XXXXXX";

        int fd;

        memcpy(mPath, kTemplate, sizeof(kTemplate));
        fd = mkstemp(mPath);
        VerifyOrQuit(fd >= 0);
        VerifyOrQuit(close(fd) == 0);
#else
        snprintf(mPath, sizeof(mPath), "nexus_test_replay_%lu.jsonl", ToUlong(aIndex));
#endif
    }

    ~TempFile(void) { IgnoreReturnValue(remove(mPath)); }

    const char *GetPath(void) const { return mPath; }

private:
    char mPath[64];
};

#if defined(__unix__) || defined(__APPLE__)
class EnvVarGuard
{
public:
    explicit EnvVarGuard(const char *aName)
        : mName(aName)
        , mHadOrig(false)
    {
        const char *orig = getenv(mName);

        if (orig != nullptr)
        {
            mHadOrig   = true;
            mOrigValue = orig;
        }
    }

    ~EnvVarGuard(void)
    {
        if (mHadOrig)
        {
            VerifyOrQuit(setenv(mName, mOrigValue.c_str(), 1) == 0);
        }
        else
        {
            VerifyOrQuit(unsetenv(mName) == 0);
        }
    }

private:
    const char *mName;
    std::string mOrigValue;
    bool        mHadOrig;
};
#endif // defined(__unix__) || defined(__APPLE__)

static void EnableTrelMdnsIfNeeded(Node &aNode)
{
#if !OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE && OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
    SuccessOrQuit(aNode.Get<Dns::Multicast::Core>().SetEnabled(true, kInfraIfIndex));
#else
    OT_UNUSED_VARIABLE(aNode);
#endif
}

class JsonValidator
{
public:
    static bool IsValidObject(const std::string &aLine)
    {
        JsonValidator parser(aLine);
        bool          valid = false;

        parser.SkipWhitespace();
        VerifyOrExit(parser.ParseObject());
        parser.SkipWhitespace();
        VerifyOrExit(parser.mPos == parser.mLen);
        valid = true;

    exit:
        return valid;
    }

private:
    explicit JsonValidator(const std::string &aInput)
        : mStr(aInput.c_str())
        , mLen(aInput.size())
        , mPos(0)
    {
    }

    void SkipWhitespace(void)
    {
        while ((mPos < mLen) && ((mStr[mPos] == ' ') || (mStr[mPos] == '\t') || (mStr[mPos] == '\r')))
        {
            mPos++;
        }
    }

    bool ParseValue(void)
    {
        bool ok = false;

        SkipWhitespace();
        VerifyOrExit(mPos < mLen);

        switch (mStr[mPos])
        {
        case '{':
            ok = ParseObject();
            break;
        case '[':
            ok = ParseArray();
            break;
        case '"':
            ok = ParseString();
            break;
        case 't':
            ok = ConsumeLiteral("true");
            break;
        case 'f':
            ok = ConsumeLiteral("false");
            break;
        case 'n':
            ok = ConsumeLiteral("null");
            break;
        default:
            ok = ParseNumber();
            break;
        }

    exit:
        return ok;
    }

    bool ConsumeLiteral(const char *aLit)
    {
        size_t litLen = strlen(aLit);
        bool   ok     = false;

        VerifyOrExit((mPos + litLen <= mLen) && (memcmp(mStr + mPos, aLit, litLen) == 0));
        mPos += litLen;
        ok = true;

    exit:
        return ok;
    }

    bool ParseString(void)
    {
        bool ok = false;

        VerifyOrExit((mPos < mLen) && (mStr[mPos] == '"'));
        mPos++;

        while (mPos < mLen)
        {
            unsigned char ch = static_cast<unsigned char>(mStr[mPos++]);

            if (ch == '"')
            {
                ok = true;
                ExitNow();
            }

            VerifyOrExit(ch >= 0x20);

            if (ch == '\\')
            {
                char esc;

                VerifyOrExit(mPos < mLen);
                esc = mStr[mPos++];

                if (esc == 'u')
                {
                    VerifyOrExit(mPos + 4 <= mLen);

                    for (size_t i = 0; i < 4; i++)
                    {
                        VerifyOrExit(std::isxdigit(static_cast<unsigned char>(mStr[mPos + i])) != 0);
                    }

                    mPos += 4;
                }
                else
                {
                    VerifyOrExit((esc == '"') || (esc == '\\') || (esc == '/') || (esc == 'b') || (esc == 'f') ||
                                 (esc == 'n') || (esc == 'r') || (esc == 't'));
                }
            }
        }

    exit:
        return ok;
    }

    bool ParseNumber(void)
    {
        bool ok = false;

        if ((mPos < mLen) && (mStr[mPos] == '-'))
        {
            mPos++;
        }

        VerifyOrExit(mPos < mLen);

        if (mStr[mPos] == '0')
        {
            mPos++;
        }
        else
        {
            VerifyOrExit((mStr[mPos] >= '1') && (mStr[mPos] <= '9'));

            while ((mPos < mLen) && (mStr[mPos] >= '0') && (mStr[mPos] <= '9'))
            {
                mPos++;
            }
        }

        if ((mPos < mLen) && (mStr[mPos] == '.'))
        {
            mPos++;
            VerifyOrExit((mPos < mLen) && (mStr[mPos] >= '0') && (mStr[mPos] <= '9'));

            while ((mPos < mLen) && (mStr[mPos] >= '0') && (mStr[mPos] <= '9'))
            {
                mPos++;
            }
        }

        if ((mPos < mLen) && ((mStr[mPos] == 'e') || (mStr[mPos] == 'E')))
        {
            mPos++;

            if ((mPos < mLen) && ((mStr[mPos] == '+') || (mStr[mPos] == '-')))
            {
                mPos++;
            }

            VerifyOrExit((mPos < mLen) && (mStr[mPos] >= '0') && (mStr[mPos] <= '9'));

            while ((mPos < mLen) && (mStr[mPos] >= '0') && (mStr[mPos] <= '9'))
            {
                mPos++;
            }
        }

        ok = true;

    exit:
        return ok;
    }

    bool ParseArray(void)
    {
        bool ok = false;

        VerifyOrExit((mPos < mLen) && (mStr[mPos] == '['));
        mPos++;
        SkipWhitespace();

        if ((mPos < mLen) && (mStr[mPos] == ']'))
        {
            mPos++;
            ok = true;
            ExitNow();
        }

        for (;;)
        {
            VerifyOrExit(ParseValue());
            SkipWhitespace();
            VerifyOrExit(mPos < mLen);

            if (mStr[mPos] == ']')
            {
                mPos++;
                ok = true;
                ExitNow();
            }

            VerifyOrExit(mStr[mPos] == ',');
            mPos++;
        }

    exit:
        return ok;
    }

    bool ParseObject(void)
    {
        bool ok = false;

        VerifyOrExit((mPos < mLen) && (mStr[mPos] == '{'));
        mPos++;
        SkipWhitespace();

        if ((mPos < mLen) && (mStr[mPos] == '}'))
        {
            mPos++;
            ok = true;
            ExitNow();
        }

        for (;;)
        {
            SkipWhitespace();
            VerifyOrExit(ParseString());
            SkipWhitespace();
            VerifyOrExit((mPos < mLen) && (mStr[mPos] == ':'));
            mPos++;
            VerifyOrExit(ParseValue());
            SkipWhitespace();
            VerifyOrExit(mPos < mLen);

            if (mStr[mPos] == '}')
            {
                mPos++;
                ok = true;
                ExitNow();
            }

            VerifyOrExit(mStr[mPos] == ',');
            mPos++;
        }

    exit:
        return ok;
    }

    const char *mStr;
    size_t      mLen;
    size_t      mPos;
};

static std::vector<std::string> ReadJsonlLines(const char *aFilename, uint64_t aExpectedCount)
{
    FILE                    *file = fopen(aFilename, "rb");
    std::string              content;
    std::vector<std::string> lines;
    char                     buf[1024];
    size_t                   bytesRead;
    size_t                   start = 0;

    VerifyOrQuit(file != nullptr);

    while ((bytesRead = fread(buf, 1, sizeof(buf), file)) > 0)
    {
        content.append(buf, bytesRead);
    }

    VerifyOrQuit(ferror(file) == 0);
    VerifyOrQuit(fclose(file) == 0);

    if (!content.empty())
    {
        VerifyOrQuit(content.back() == '\n');
    }

    while (start < content.size())
    {
        size_t      nl = content.find('\n', start);
        std::string line;

        VerifyOrQuit(nl != std::string::npos);
        line = content.substr(start, nl - start);
        VerifyOrQuit(!line.empty());
        VerifyOrQuit(JsonValidator::IsValidObject(line));
        VerifyOrQuit(line.find("\"v\":1") != std::string::npos);
        VerifyOrQuit(line.find("\"type\":\"event.") != std::string::npos);
        VerifyOrQuit(line.find("\"ts_us\":") != std::string::npos);
        lines.push_back(std::move(line));
        start = nl + 1;
    }

    VerifyOrQuit(lines.size() == aExpectedCount);

    return lines;
}

static uint64_t ExtractUint64Field(const std::string &aLine, const char *aKey)
{
    std::string pattern = std::string("\"") + aKey + "\":";
    size_t      pos     = aLine.find(pattern);
    uint64_t    val     = 0;

    VerifyOrQuit(pos != std::string::npos);
    pos += pattern.size();
    VerifyOrQuit((pos < aLine.size()) && (aLine[pos] >= '0') && (aLine[pos] <= '9'));

    while ((pos < aLine.size()) && (aLine[pos] >= '0') && (aLine[pos] <= '9'))
    {
        val = (val * 10u) + static_cast<uint64_t>(aLine[pos] - '0');
        pos++;
    }

    return val;
}

static void VerifyMonotonicTimestamps(const std::vector<std::string> &aLines)
{
    uint64_t prevTs = 0;

    for (size_t i = 0; i < aLines.size(); i++)
    {
        uint64_t ts = ExtractUint64Field(aLines[i], "ts_us");

        if (i > 0)
        {
            VerifyOrQuit(ts >= prevTs);
        }

        prevTs = ts;
    }
}

static bool ContainsSubstring(const std::vector<std::string> &aLines, const char *aNeedle)
{
    bool found = false;

    for (const std::string &line : aLines)
    {
        if (line.find(aNeedle) != std::string::npos)
        {
            found = true;
            break;
        }
    }

    return found;
}

static bool ContainsRemoveLink(const std::vector<std::string> &aLines, const char *aLinkJson)
{
    bool found = false;

    for (const std::string &line : aLines)
    {
        size_t pos = line.find("\"remove_links\":[");

        if ((pos != std::string::npos) && (line.find(aLinkJson, pos) != std::string::npos))
        {
            found = true;
            break;
        }
    }

    return found;
}

static void TestReplayLifecycleAndErrors(void)
{
#if defined(__unix__) || defined(__APPLE__)
    EnvVarGuard envGuard("OT_NEXUS_REPLAY_FILE");
#endif
    TempFile file1(1);
    TempFile file2(2);
    TempFile file3(3);
    uint64_t count1;
    uint64_t count2;
    uint64_t count3;

#if defined(__unix__) || defined(__APPLE__)
    VerifyOrQuit(unsetenv("OT_NEXUS_REPLAY_FILE") == 0);
#endif

    {
        Core  nexus;
        Node &node0 = nexus.CreateNode();
        Node &node1 = nexus.CreateNode();

        Log("---------------------------------------------------------------------------------------");
        Log("TestReplayLifecycleAndErrors");

        VerifyOrQuit(!nexus.IsReplayOpen());
        VerifyOrQuit(!nexus.IsUiConnected());
        VerifyOrQuit(nexus.GetReplayEventCount() == 0);

        VerifyOrQuit(nexus.StartReplay(nullptr) == kErrorInvalidArgs);
        VerifyOrQuit(!nexus.IsReplayOpen());
        VerifyOrQuit(nexus.GetReplayEventCount() == 0);

        VerifyOrQuit(nexus.StartReplay("") == kErrorInvalidArgs);
        VerifyOrQuit(!nexus.IsReplayOpen());
        VerifyOrQuit(nexus.GetReplayEventCount() == 0);

        VerifyOrQuit(nexus.StartReplay("/nonexistent_nexus_replay_dir/out.jsonl") == kErrorFailed);
        VerifyOrQuit(!nexus.IsReplayOpen());
        VerifyOrQuit(nexus.GetReplayEventCount() == 0);

        nexus.StopReplay();
        VerifyOrQuit(!nexus.IsReplayOpen());

        node0.SetName("NodeZero");
        node0.SetPosition(10.0f, 20.0f, 1.5f);
        node0.SetRadioRange(50.0f);
        node1.SetName("NodeOne");
        node1.SetPosition(30.0f, 40.0f, 0.0f);

        SuccessOrQuit(nexus.StartReplay(file1.GetPath()));
        VerifyOrQuit(nexus.IsReplayOpen());
        VerifyOrQuit(!nexus.IsUiConnected());
        VerifyOrQuit(nexus.GetReplayEventCount() == 1);

        VerifyOrQuit(nexus.StartReplay(nullptr) == kErrorInvalidArgs);
        VerifyOrQuit(nexus.StartReplay("") == kErrorInvalidArgs);
        VerifyOrQuit(nexus.IsReplayOpen());
        VerifyOrQuit(nexus.GetReplayEventCount() == 1);

        nexus.AdvanceTime(100);
        nexus.NotifyHeartbeat();
        VerifyOrQuit(nexus.GetReplayEventCount() == 2);

        count1 = nexus.GetReplayEventCount();

        nexus.StopReplay();
        VerifyOrQuit(!nexus.IsReplayOpen());
        VerifyOrQuit(nexus.GetReplayEventCount() == count1);

        nexus.NotifyHeartbeat();
        VerifyOrQuit(nexus.GetReplayEventCount() == count1);

        {
            std::vector<std::string> lines = ReadJsonlLines(file1.GetPath(), count1);

            VerifyMonotonicTimestamps(lines);
            VerifyOrQuit(lines[0].find("\"type\":\"event.snapshot\"") != std::string::npos);
            VerifyOrQuit(lines[0].find("\"engine\":\"nexus\"") != std::string::npos);
            VerifyOrQuit(lines[0].find("\"rf_model\":\"InstantDefault\"") != std::string::npos);
            VerifyOrQuit(lines[0].find("\"id\":1") != std::string::npos);
            VerifyOrQuit(lines[0].find("\"id\":2") != std::string::npos);
            VerifyOrQuit(lines[0].find("\"id\":0") == std::string::npos);
            VerifyOrQuit(lines[0].find("\"label\":\"NodeZero\"") != std::string::npos);
            VerifyOrQuit(lines[0].find("\"label\":\"NodeOne\"") != std::string::npos);
            VerifyOrQuit(lines[0].find("\"radio_range\":50") != std::string::npos);
            VerifyOrQuit(lines[0].find("\"total\":2") != std::string::npos);
            VerifyOrQuit(lines[1].find("\"type\":\"event.heartbeat\"") != std::string::npos);
            VerifyOrQuit(lines[1].find("\"ts_us\":100000") != std::string::npos);
            VerifyOrQuit(lines[1].find("\"speed\":0,\"paused\":false") != std::string::npos);
        }

        SuccessOrQuit(nexus.StartReplay(file2.GetPath()));
        VerifyOrQuit(nexus.IsReplayOpen());
        VerifyOrQuit(nexus.GetReplayEventCount() == 1);
        count2 = nexus.GetReplayEventCount();

        SuccessOrQuit(nexus.StartReplay(file3.GetPath()));
        VerifyOrQuit(nexus.IsReplayOpen());
        VerifyOrQuit(nexus.GetReplayEventCount() == 1);
        count3 = nexus.GetReplayEventCount();
        ReadJsonlLines(file2.GetPath(), count2);

        VerifyOrQuit(nexus.StartReplay("/nonexistent_nexus_replay_dir/out.jsonl") == kErrorFailed);
        VerifyOrQuit(!nexus.IsReplayOpen());
        VerifyOrQuit(nexus.GetReplayEventCount() == 0);
        ReadJsonlLines(file3.GetPath(), count3);
    }
}

static void TestReplayEscapingSanitizationAndPresets(void)
{
#if defined(__unix__) || defined(__APPLE__)
    EnvVarGuard envGuard("OT_NEXUS_REPLAY_FILE");
    VerifyOrQuit(unsetenv("OT_NEXUS_REPLAY_FILE") == 0);
#endif
    TempFile file(4);
    uint64_t eventCount;

    {
        Core  nexus;
        Node &specialNode = nexus.CreateNode();
        Node &longNode    = nexus.CreateNode();
        Node &utf8Node    = nexus.CreateNode();

        Log("---------------------------------------------------------------------------------------");
        Log("TestReplayEscapingSanitizationAndPresets");

        SuccessOrQuit(nexus.StartReplay(file.GetPath()));

        specialNode.SetName("A\"B\\C\tD\nE\rF\bG\fH\x01\x1f");
        specialNode.SetPosition(std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                                -std::numeric_limits<float>::infinity());

        longNode.SetName("0123456789012345678901234567890123456789extra");
        longNode.SetPosition(-0.0f, 12.5f, -3.25f);

        utf8Node.SetName("caf\xc3\xa9_\xff\xfe\xc3");

        nexus.GetRadioModel().SetPreset(RadioModel::kIdeal);
        nexus.NotifyDumpState();
        nexus.GetRadioModel().SetPreset(RadioModel::kIdealRssi);
        nexus.NotifyDumpState();
        nexus.GetRadioModel().SetPreset(RadioModel::kMutualInterference);
        nexus.NotifyDumpState();
        nexus.GetRadioModel().SetPreset(RadioModel::kMidisc);
        nexus.NotifyDumpState();
        nexus.GetRadioModel().SetPreset(RadioModel::kOutdoor);
        nexus.NotifyDumpState();

        eventCount = nexus.GetReplayEventCount();
        nexus.StopReplay();
    }

    {
        std::vector<std::string> lines = ReadJsonlLines(file.GetPath(), eventCount);

        VerifyMonotonicTimestamps(lines);
        VerifyOrQuit(ContainsSubstring(lines, "\"label\":\"A\\\"B\\\\C\\tD\\nE\\rF\\bG\\fH\\u0001\\u001f\""));
        VerifyOrQuit(ContainsSubstring(lines, "\"label\":\"0123456789012345678901234567890\""));
        VerifyOrQuit(ContainsSubstring(lines, "\"label\":\"caf\xc3\xa9_\\ufffd\\ufffd\\ufffd\""));
        VerifyOrQuit(!ContainsSubstring(lines, "extra"));
        VerifyOrQuit(!ContainsSubstring(lines, "nan"));
        VerifyOrQuit(!ContainsSubstring(lines, "inf"));
        VerifyOrQuit(!ContainsSubstring(lines, "-0,"));
        VerifyOrQuit(ContainsSubstring(lines, "\"rf_model\":\"Ideal\""));
        VerifyOrQuit(ContainsSubstring(lines, "\"rf_model\":\"IdealRssi\""));
        VerifyOrQuit(ContainsSubstring(lines, "\"rf_model\":\"MutualInterference\""));
        VerifyOrQuit(ContainsSubstring(lines, "\"rf_model\":\"Midisc\""));
        VerifyOrQuit(ContainsSubstring(lines, "\"rf_model\":\"Outdoor\""));
    }
}

static void TestReplayDirectObserverAndReset(void)
{
#if defined(__unix__) || defined(__APPLE__)
    EnvVarGuard envGuard("OT_NEXUS_REPLAY_FILE");
    VerifyOrQuit(unsetenv("OT_NEXUS_REPLAY_FILE") == 0);
#endif
    TempFile file(5);
    uint64_t eventCount;

    {
        Core           nexus;
        ReplayRecorder recorder;
        Node          &node0          = nexus.CreateNode();
        Node          &node1          = nexus.CreateNode();
        uint8_t        dataFrame[6]   = {0x41, 0x88, 42, 0xcd, 0xab, 0x00};
        uint8_t        ackFrame[5]    = {0x02, 0x00, 42, 0x00, 0x00};
        uint8_t        enhAckNoSeq[5] = {0x02, 0x21, 0x00, 0x00, 0x00};
        uint8_t        beaconFrame[5] = {0x00, 0x80, 7, 0x00, 0x00};
        uint8_t        cmdFrame[5]    = {0x03, 0x88, 9, 0x00, 0x00};

        Log("---------------------------------------------------------------------------------------");
        Log("TestReplayDirectObserverAndReset");

        VerifyOrQuit(!recorder.IsOpen());
        VerifyOrQuit(!recorder.IsConnected());
        recorder.OnNodeStateChanged(&node0);
        recorder.OnNodeRemoved(node0.GetId());
        recorder.OnLinkUpdate(node0.GetId(), node1.GetId(), true);
        recorder.OnHeartbeat(100);
        recorder.DumpState();
        recorder.OnClearEvents();
        VerifyOrQuit(recorder.GetEventCount() == 0);

        SuccessOrQuit(recorder.Open(file.GetPath()));
        VerifyOrQuit(recorder.IsOpen());
        VerifyOrQuit(!recorder.IsConnected());

        recorder.DumpState();

        recorder.OnLinkUpdate(node0.GetId(), node1.GetId(), true);
        recorder.OnLinkUpdate(node0.GetId(), node1.GetId(), true);
        recorder.OnLinkUpdate(node0.GetId(), node1.GetId(), false);
        recorder.OnLinkUpdate(node0.GetId(), node1.GetId(), false);

        recorder.OnLinkUpdate(kInvalidNodeId, node1.GetId(), true);
        recorder.OnLinkUpdate(node0.GetId(), node0.GetId(), true);
        recorder.OnNodeRemoved(kInvalidNodeId);

        {
            Observer::PacketEvent pkt;

            pkt.mTimestampUs   = 1000;
            pkt.mSenderId      = node0.GetId();
            pkt.mDestinationId = node1.GetId();
            pkt.mChannel       = 15;
            pkt.mDurationUs    = 500;
            pkt.mTxPowerDbm    = -5;
            pkt.mData          = dataFrame;
            pkt.mLength        = sizeof(dataFrame);
            pkt.mIsAck         = false;
            recorder.OnPacketEvent(pkt);

            pkt.mTimestampUs   = 1200;
            pkt.mSenderId      = node1.GetId();
            pkt.mDestinationId = node0.GetId();
            pkt.mData          = ackFrame;
            pkt.mLength        = sizeof(ackFrame);
            pkt.mIsAck         = true;
            recorder.OnPacketEvent(pkt);

            pkt.mTimestampUs   = 1400;
            pkt.mSenderId      = node1.GetId();
            pkt.mDestinationId = node0.GetId();
            pkt.mData          = enhAckNoSeq;
            pkt.mLength        = sizeof(enhAckNoSeq);
            pkt.mIsAck         = true;
            recorder.OnPacketEvent(pkt);

            pkt.mTimestampUs   = 1600;
            pkt.mSenderId      = node0.GetId();
            pkt.mDestinationId = kBroadcastNodeId;
            pkt.mData          = beaconFrame;
            pkt.mLength        = sizeof(beaconFrame);
            pkt.mIsAck         = false;
            recorder.OnPacketEvent(pkt);

            pkt.mTimestampUs   = 1800;
            pkt.mSenderId      = node0.GetId();
            pkt.mDestinationId = kInvalidNodeId;
            pkt.mData          = cmdFrame;
            pkt.mLength        = sizeof(cmdFrame);
            pkt.mIsAck         = false;
            recorder.OnPacketEvent(pkt);

            pkt.mTimestampUs   = 2000;
            pkt.mSenderId      = node0.GetId();
            pkt.mDestinationId = kBroadcastNodeId;
            pkt.mData          = nullptr;
            pkt.mLength        = 0;
            pkt.mIsAck         = false;
            recorder.OnPacketEvent(pkt);

            pkt.mSenderId = kInvalidNodeId;
            recorder.OnPacketEvent(pkt);
        }

        recorder.OnHeartbeat(2500);
        eventCount = recorder.GetEventCount();
        recorder.Close();
    }

    {
        std::vector<std::string> lines = ReadJsonlLines(file.GetPath(), eventCount);

        VerifyMonotonicTimestamps(lines);
        VerifyOrQuit(ContainsSubstring(lines, "\"upsert_links\":[{\"src\":1,\"dst\":2,\"kind\":\"neighbor\"}]"));
        VerifyOrQuit(ContainsSubstring(lines, "\"remove_links\":[{\"src\":1,\"dst\":2,\"kind\":\"neighbor\"}]"));
        VerifyOrQuit(ContainsSubstring(
            lines, "\"src\":1,\"dst\":2,\"channel\":15,\"duration_us\":500,\"rssi_dbm\":-5,\"frame_len\":6,"
                   "\"protocol\":\"802.15.4\",\"summary\":\"Data (seq=42)\""));
        VerifyOrQuit(ContainsSubstring(lines, "\"protocol\":\"802.15.4-ACK\",\"summary\":\"ACK (seq=42)\""));
        VerifyOrQuit(ContainsSubstring(lines, "\"protocol\":\"802.15.4-ACK\",\"summary\":\"ACK\""));
        VerifyOrQuit(ContainsSubstring(lines, "\"src\":1,\"dst\":0,"));
        VerifyOrQuit(ContainsSubstring(lines, "\"summary\":\"Beacon (seq=7)\""));
        VerifyOrQuit(ContainsSubstring(lines, "\"summary\":\"Command (seq=9)\""));
        VerifyOrQuit(ContainsSubstring(lines, "\"summary\":\"Frame\""));
        VerifyOrQuit(ContainsSubstring(lines, "\"type\":\"event.heartbeat\",\"ts_us\":2500"));
    }

    {
        TempFile resetFile(6);
        uint64_t resetEventCount;

        {
            Core  nexus;
            Node &n0 = nexus.CreateNode();

            SuccessOrQuit(nexus.StartReplay(resetFile.GetPath()));
            n0.SetName("BeforeReset");
            nexus.AdvanceTime(500);

            nexus.Reset();
            VerifyOrQuit(nexus.IsReplayOpen());

            {
                Node &nNew = nexus.CreateNode();

                nNew.SetName("AfterReset");
                SuccessOrQuit(nexus.RemoveNode(nNew.GetId()));
            }

            SuccessOrQuit(nexus.SetStartTimeUs(5000000ULL));

            {
                Node &nRebased = nexus.CreateNode();

                nRebased.SetName("AfterStartTime");
            }

            resetEventCount = nexus.GetReplayEventCount();
            nexus.StopReplay();
        }

        {
            std::vector<std::string> lines                = ReadJsonlLines(resetFile.GetPath(), resetEventCount);
            bool                     sawResetSnapshot     = false;
            bool                     sawStartTimeSnapshot = false;
            bool                     sawRebasedNode       = false;

            for (size_t i = 1; i < lines.size(); i++)
            {
                if ((lines[i].find("\"type\":\"event.snapshot\"") != std::string::npos) &&
                    (lines[i].find("\"ts_us\":0,") != std::string::npos) &&
                    (lines[i].find("\"nodes\":[],\"links\":[]") != std::string::npos))
                {
                    sawResetSnapshot = true;
                }

                if ((lines[i].find("\"type\":\"event.snapshot\"") != std::string::npos) &&
                    (lines[i].find("\"ts_us\":5000000,") != std::string::npos) &&
                    (lines[i].find("\"nodes\":[],\"links\":[]") != std::string::npos))
                {
                    sawStartTimeSnapshot = true;
                }

                if ((lines[i].find("\"type\":\"event.batch_diff\"") != std::string::npos) &&
                    (lines[i].find("\"ts_us\":5000000,") != std::string::npos) &&
                    (lines[i].find("\"label\":\"AfterStartTime\"") != std::string::npos))
                {
                    sawRebasedNode = true;
                }
            }

            VerifyOrQuit(sawResetSnapshot);
            VerifyOrQuit(sawStartTimeSnapshot);
            VerifyOrQuit(sawRebasedNode);
            VerifyOrQuit(ContainsSubstring(lines, "\"label\":\"AfterReset\""));
        }
    }
}

static void TestReplayEndToEndThreadNetwork(void)
{
#if defined(__unix__) || defined(__APPLE__)
    EnvVarGuard envGuard("OT_NEXUS_REPLAY_FILE");
    VerifyOrQuit(unsetenv("OT_NEXUS_REPLAY_FILE") == 0);
#endif
    TempFile file(7);
    uint64_t eventCount;

    {
        Core     nexus;
        Node    &leader  = nexus.CreateNode();
        Node    &router  = nexus.CreateNode();
        Node    &child   = nexus.CreateNode();
        Node    &reed    = nexus.CreateNode();
        uint32_t childId = child.GetId();

        Log("---------------------------------------------------------------------------------------");
        Log("TestReplayEndToEndThreadNetwork");

        SuccessOrQuit(nexus.StartReplay(file.GetPath()));

        leader.SetName("Leader");
        leader.SetPosition(0.0f, 0.0f, 0.0f);
        router.SetName("Router");
        router.SetPosition(10.0f, 0.0f, 0.0f);
        child.SetName("Child");
        child.SetPosition(20.0f, 0.0f, 0.0f);
        reed.SetName("Reed");
        reed.SetPosition(15.0f, 5.0f, 0.0f);

        nexus.AdvanceTime(0);

        EnableTrelMdnsIfNeeded(leader);
        EnableTrelMdnsIfNeeded(router);
        EnableTrelMdnsIfNeeded(child);
        EnableTrelMdnsIfNeeded(reed);

        leader.Form();
        nexus.AdvanceTime(kFormNetworkTime);
        VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

        router.Join(leader, Node::kAsFtd);
        nexus.AdvanceTime(kAttachToRouterTime);
        VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());

        child.Join(leader, Node::kAsMed);
        nexus.AdvanceTime(kAttachAsChildTime);
        VerifyOrQuit(child.Get<Mle::Mle>().IsChild());

        reed.Join(leader, Node::kAsFtd);
        nexus.AdvanceTime(kAttachToRouterTime);
        VerifyOrQuit(reed.Get<Mle::Mle>().IsRouter());

        nexus.SendAndVerifyEchoRequest(child, leader.Get<Mle::Mle>().GetMeshLocalEid());

        nexus.NotifyDumpState();

        SuccessOrQuit(nexus.SetNodePowered(childId, false));
        VerifyOrQuit(!child.IsPowered());

        SuccessOrQuit(nexus.RemoveNode(childId));
        VerifyOrQuit(nexus.FindNodeById(childId) == nullptr);

        SuccessOrQuit(nexus.SetNodePowered(router.GetId(), false));
        VerifyOrQuit(!router.IsPowered());
        SuccessOrQuit(nexus.SetNodePowered(router.GetId(), true));
        VerifyOrQuit(router.IsPowered());

        nexus.NotifyHeartbeat();

        eventCount = nexus.GetReplayEventCount();
        VerifyOrQuit(eventCount > 5);
    }

    {
        std::vector<std::string> lines = ReadJsonlLines(file.GetPath(), eventCount);

        VerifyMonotonicTimestamps(lines);
        VerifyOrQuit(lines[0].find("\"type\":\"event.snapshot\"") != std::string::npos);
        VerifyOrQuit(ContainsSubstring(lines, "\"type\":\"event.batch_diff\""));
        VerifyOrQuit(ContainsSubstring(lines, "\"type\":\"event.stats\""));
        VerifyOrQuit(ContainsSubstring(lines, "\"type\":\"event.heartbeat\""));
        VerifyOrQuit(ContainsSubstring(lines, "\"role\":\"leader\""));
        VerifyOrQuit(ContainsSubstring(lines, "\"role\":\"router\""));
        VerifyOrQuit(ContainsSubstring(lines, "\"role\":\"med\""));
        VerifyOrQuit(ContainsSubstring(lines, "\"kind\":\"parent\""));
        VerifyOrQuit(ContainsSubstring(lines, "\"kind\":\"child\""));
        VerifyOrQuit(ContainsSubstring(lines, "\"kind\":\"router\""));
        VerifyOrQuit(ContainsSubstring(lines, "\"failed\":true"));
        VerifyOrQuit(ContainsSubstring(lines, "\"failed\":1"));
        VerifyOrQuit(ContainsSubstring(
            lines, "\"stats\":{\"total\":4,\"leaders\":1,\"routers\":2,\"children\":1,\"detached\":0,\"disabled\":0,"
                   "\"failed\":0,\"partitions\":1}"));
        VerifyOrQuit(ContainsSubstring(lines, "\"remove_nodes\":[3]"));
        VerifyOrQuit(ContainsSubstring(lines, "\"remove_links\":["));

#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
        VerifyOrQuit(ContainsSubstring(lines, "\"type\":\"event.packet\""));
        VerifyOrQuit(ContainsSubstring(lines, "\"protocol\":\"802.15.4\""));
        VerifyOrQuit(ContainsSubstring(lines, "\"protocol\":\"802.15.4-ACK\""));
#endif
    }
}

static void TestReplayReedLinkTransitions(void)
{
#if defined(__unix__) || defined(__APPLE__)
    EnvVarGuard envGuard("OT_NEXUS_REPLAY_FILE");
    VerifyOrQuit(unsetenv("OT_NEXUS_REPLAY_FILE") == 0);
#endif
    TempFile file(8);
    uint64_t eventCount;

    {
        Core           nexus;
        ReplayRecorder recorder;
        Node          &leader = nexus.CreateNode();
        Node          &router = nexus.CreateNode();
        Node          &reed   = nexus.CreateNode();

        Log("---------------------------------------------------------------------------------------");
        Log("TestReplayReedLinkTransitions");

        leader.SetPosition(0.0f, 0.0f, 0.0f);
        router.SetPosition(10.0f, 0.0f, 0.0f);
        reed.SetPosition(5.0f, 5.0f, 0.0f);

        nexus.AdvanceTime(0);

        EnableTrelMdnsIfNeeded(leader);
        EnableTrelMdnsIfNeeded(router);
        EnableTrelMdnsIfNeeded(reed);

        leader.Form();
        nexus.AdvanceTime(kFormNetworkTime);
        VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

        router.Join(leader, Node::kAsFtd);
        nexus.AdvanceTime(kAttachToRouterTime);
        VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());

        SuccessOrQuit(recorder.Open(file.GetPath()));
        recorder.DumpState();

        recorder.OnLinkUpdate(reed.GetId(), leader.GetId(), true);
        recorder.OnLinkUpdate(leader.GetId(), reed.GetId(), true);
        recorder.OnLinkUpdate(reed.GetId(), router.GetId(), true);
        recorder.OnLinkUpdate(router.GetId(), reed.GetId(), true);

        nexus.AddObserver(recorder);

        reed.Join(leader, Node::kAsFtd);
        nexus.AdvanceTime(kAttachToRouterTime);
        VerifyOrQuit(reed.Get<Mle::Mle>().IsRouter());

        recorder.DumpState();

        nexus.RemoveObserver(recorder);
        eventCount = recorder.GetEventCount();
        recorder.Close();
    }

    {
        std::vector<std::string> lines = ReadJsonlLines(file.GetPath(), eventCount);

        VerifyMonotonicTimestamps(lines);
        VerifyOrQuit(ContainsRemoveLink(lines, "{\"src\":3,\"dst\":1,\"kind\":\"neighbor\"}"));
        VerifyOrQuit(ContainsRemoveLink(lines, "{\"src\":1,\"dst\":3,\"kind\":\"neighbor\"}"));
        VerifyOrQuit(ContainsRemoveLink(lines, "{\"src\":3,\"dst\":2,\"kind\":\"neighbor\"}"));
        VerifyOrQuit(ContainsRemoveLink(lines, "{\"src\":2,\"dst\":3,\"kind\":\"neighbor\"}"));
        VerifyOrQuit(lines.back().find("\"type\":\"event.snapshot\"") != std::string::npos);
        VerifyOrQuit(lines.back().find("\"kind\":\"neighbor\"") == std::string::npos);
        VerifyOrQuit(lines.back().find("\"kind\":\"parent\"") == std::string::npos);
        VerifyOrQuit(lines.back().find("\"kind\":\"child\"") == std::string::npos);
        VerifyOrQuit(lines.back().find("\"src\":1,\"dst\":2,\"kind\":\"router\"") != std::string::npos);
        VerifyOrQuit(lines.back().find("\"src\":1,\"dst\":3,\"kind\":\"router\"") != std::string::npos);
        VerifyOrQuit(lines.back().find("\"src\":2,\"dst\":3,\"kind\":\"router\"") != std::string::npos);
    }
}

#if defined(__unix__) || defined(__APPLE__)
static void TestReplayEnvVar(void)
{
    EnvVarGuard envGuard("OT_NEXUS_REPLAY_FILE");
    TempFile    envFile(9);
    uint64_t    eventCount;

    VerifyOrQuit(setenv("OT_NEXUS_REPLAY_FILE", envFile.GetPath(), 1) == 0);

    {
        Core  nexus;
        Node &leader = nexus.CreateNode();

        Log("---------------------------------------------------------------------------------------");
        Log("TestReplayEnvVar");

        VerifyOrQuit(nexus.IsReplayOpen());
        VerifyOrQuit(!nexus.IsUiConnected());
        VerifyOrQuit(nexus.GetReplayEventCount() >= 2);

        nexus.AdvanceTime(0);
        EnableTrelMdnsIfNeeded(leader);

        leader.Form();
        nexus.AdvanceTime(kFormNetworkTime);
        VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

        eventCount = nexus.GetReplayEventCount();
        VerifyOrQuit(eventCount > 2);
    }

    {
        std::vector<std::string> lines = ReadJsonlLines(envFile.GetPath(), eventCount);

        VerifyMonotonicTimestamps(lines);
        VerifyOrQuit(lines[0].find("\"type\":\"event.snapshot\"") != std::string::npos);
        VerifyOrQuit(ContainsSubstring(lines, "\"role\":\"leader\""));
    }

    VerifyOrQuit(setenv("OT_NEXUS_REPLAY_FILE", "/nonexistent_nexus_replay_dir/replay.jsonl", 1) == 0);

    {
        Core nexus;

        VerifyOrQuit(!nexus.IsReplayOpen());
        VerifyOrQuit(nexus.GetReplayEventCount() == 0);
    }
}
#endif // defined(__unix__) || defined(__APPLE__)

#else // __EMSCRIPTEN__

static void TestReplayEmscripten(void)
{
    Core nexus;

    VerifyOrQuit(!nexus.IsReplayOpen());
    VerifyOrQuit(nexus.GetReplayEventCount() == 0);
    VerifyOrQuit(nexus.StartReplay("test.jsonl") == kErrorNotImplemented);
    VerifyOrQuit(!nexus.IsReplayOpen());
    VerifyOrQuit(nexus.GetReplayEventCount() == 0);
    nexus.StopReplay();
}

#endif // __EMSCRIPTEN__

} // namespace Nexus
} // namespace ot

int main(void)
{
#ifndef __EMSCRIPTEN__
    ot::Nexus::TestReplayLifecycleAndErrors();
    ot::Nexus::TestReplayEscapingSanitizationAndPresets();
    ot::Nexus::TestReplayDirectObserverAndReset();
    ot::Nexus::TestReplayEndToEndThreadNetwork();
    ot::Nexus::TestReplayReedLinkTransitions();
#if defined(__unix__) || defined(__APPLE__)
    ot::Nexus::TestReplayEnvVar();
#endif
#else
    ot::Nexus::TestReplayEmscripten();
#endif
    printf("All tests passed\n");
    return 0;
}
