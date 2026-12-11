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

#if !defined(__EMSCRIPTEN__) && (defined(__unix__) || defined(__APPLE__))
#include <unistd.h>

#include <string>
#endif

#include "common/code_utils.hpp"
#include "common/encoding.hpp"
#include "lib/pcapng/pcapng.hpp"
#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"

namespace ot {
namespace Nexus {

#ifndef __EMSCRIPTEN__

static constexpr uint32_t kFormNetworkTime   = 13 * 1000;
static constexpr uint32_t kAttachAsChildTime = 10 * 1000;
static constexpr uint16_t kEchoIdentifier    = 0x5678;
static constexpr uint16_t kEchoPayloadSize   = 16;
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

        static constexpr char kTemplate[] = "/tmp/nexus_test_pcap_XXXXXX";

        int fd;

        memcpy(mPath, kTemplate, sizeof(kTemplate));
        fd = mkstemp(mPath);
        VerifyOrQuit(fd >= 0);
        VerifyOrQuit(close(fd) == 0);
#else
        snprintf(mPath, sizeof(mPath), "nexus_test_pcap_%lu.pcapng", ToUlong(aIndex));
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

static void VerifyPcapngFile(const char *aFilename,
                             uint64_t    aExpectedFrameCount,
                             bool        aRequireIeee802154 = false,
                             bool        aRequireEthernet   = false)
{
    static constexpr uint32_t kBlockTypeSectionHeader        = 0x0a0d0d0a;
    static constexpr uint32_t kBlockTypeInterfaceDescription = 0x00000001;
    static constexpr uint32_t kBlockTypeEnhancedPacket       = 0x00000006;
    static constexpr uint32_t kByteOrderMagic                = 0x1a2b3c4d;
    static constexpr uint32_t kMinBlockLength                = 12;
    static constexpr uint32_t kInterfaceIdIeee802154         = 0;
    static constexpr uint32_t kInterfaceIdEthernet           = 1;

    FILE    *file;
    uint8_t  shb[Pcapng::Encoder::kSectionHeaderBlockSize];
    uint8_t  blockHeader[8];
    uint32_t idbCount        = 0;
    uint64_t epbCount        = 0;
    uint64_t ieee802154Count = 0;
    uint64_t ethernetCount   = 0;

    file = fopen(aFilename, "rb");
    VerifyOrQuit(file != nullptr);

    VerifyOrQuit(fread(shb, 1, sizeof(shb), file) == sizeof(shb));
    VerifyOrQuit(LittleEndian::ReadUint32(shb) == kBlockTypeSectionHeader);
    VerifyOrQuit(LittleEndian::ReadUint32(shb + 4) == sizeof(shb));
    VerifyOrQuit(LittleEndian::ReadUint32(shb + 8) == kByteOrderMagic);
    VerifyOrQuit(LittleEndian::ReadUint32(shb + sizeof(shb) - sizeof(uint32_t)) == sizeof(shb));

    for (;;)
    {
        size_t   bytesRead = fread(blockHeader, 1, sizeof(blockHeader), file);
        uint32_t blockType;
        uint32_t blockLength;
        uint8_t  trailer[4];
        long     bodyLength;

        if (bytesRead == 0)
        {
            break;
        }

        VerifyOrQuit(bytesRead == sizeof(blockHeader));

        blockType   = LittleEndian::ReadUint32(blockHeader);
        blockLength = LittleEndian::ReadUint32(blockHeader + 4);
        VerifyOrQuit((blockLength >= kMinBlockLength) && (blockLength <= Pcapng::Encoder::kMaxEthernetFrameBlockSize) &&
                     ((blockLength % sizeof(uint32_t)) == 0));

        bodyLength = static_cast<long>(blockLength - sizeof(blockHeader) - sizeof(trailer));

        if (blockType == kBlockTypeEnhancedPacket)
        {
            uint8_t  interfaceIdBuf[4];
            uint32_t interfaceId;

            VerifyOrQuit(bodyLength >= static_cast<long>(sizeof(interfaceIdBuf)));
            VerifyOrQuit(fread(interfaceIdBuf, 1, sizeof(interfaceIdBuf), file) == sizeof(interfaceIdBuf));
            bodyLength -= static_cast<long>(sizeof(interfaceIdBuf));

            interfaceId = LittleEndian::ReadUint32(interfaceIdBuf);

            if (interfaceId == kInterfaceIdIeee802154)
            {
                ieee802154Count++;
            }
            else if (interfaceId == kInterfaceIdEthernet)
            {
                ethernetCount++;
            }
            else
            {
                VerifyOrQuit(false);
            }

            epbCount++;
        }
        else if (blockType == kBlockTypeInterfaceDescription)
        {
            uint8_t  linkTypeBuf[2];
            uint16_t linkType;

            VerifyOrQuit(idbCount < 2);
            VerifyOrQuit(bodyLength >= static_cast<long>(sizeof(linkTypeBuf)));
            VerifyOrQuit(fread(linkTypeBuf, 1, sizeof(linkTypeBuf), file) == sizeof(linkTypeBuf));
            bodyLength -= static_cast<long>(sizeof(linkTypeBuf));

            linkType = LittleEndian::ReadUint16(linkTypeBuf);
            VerifyOrQuit(linkType == ((idbCount == 0) ? Pcapng::kLinkTypeIeee802154Tap : Pcapng::kLinkTypeEthernet));
            idbCount++;
        }
        else
        {
            VerifyOrQuit(false);
        }

        VerifyOrQuit(fseek(file, bodyLength, SEEK_CUR) == 0);
        VerifyOrQuit(fread(trailer, 1, sizeof(trailer), file) == sizeof(trailer));
        VerifyOrQuit(LittleEndian::ReadUint32(trailer) == blockLength);
    }

    VerifyOrQuit(feof(file) != 0);
    VerifyOrQuit(ferror(file) == 0);
    VerifyOrQuit(idbCount == 2);
    VerifyOrQuit(epbCount == aExpectedFrameCount);

    if (aRequireIeee802154)
    {
        VerifyOrQuit(ieee802154Count > 0);
    }

    if (aRequireEthernet)
    {
        VerifyOrQuit(ethernetCount > 0);
    }

    VerifyOrQuit(fclose(file) == 0);
}

static void TestPcapRuntime(void)
{
#if defined(__unix__) || defined(__APPLE__)
    EnvVarGuard envGuard("OT_NEXUS_PCAP_FILE");
#endif
    TempFile file1(1);
    TempFile file2(2);
    TempFile file3(3);
    uint64_t countAfterRadio;
    uint64_t capturedCount1;
    uint64_t capturedCount2;
    uint64_t capturedCount3;

#if defined(__unix__) || defined(__APPLE__)
    VerifyOrQuit(unsetenv("OT_NEXUS_PCAP_FILE") == 0);
#endif

    {
        Core  nexus;
        Node &leader = nexus.CreateNode();
        Node &child  = nexus.CreateNode();

        Log("---------------------------------------------------------------------------------------");
        Log("TestPcapRuntime");

        VerifyOrQuit(!nexus.IsPcapOpen());
        VerifyOrQuit(nexus.GetPcapFrameCount() == 0);

        VerifyOrQuit(nexus.StartPcap(nullptr) == kErrorInvalidArgs);
        VerifyOrQuit(!nexus.IsPcapOpen());
        VerifyOrQuit(nexus.GetPcapFrameCount() == 0);

        VerifyOrQuit(nexus.StartPcap("") == kErrorInvalidArgs);
        VerifyOrQuit(!nexus.IsPcapOpen());
        VerifyOrQuit(nexus.GetPcapFrameCount() == 0);

        VerifyOrQuit(nexus.StartPcap("/nonexistent_nexus_pcap_dir/capture.pcapng") == kErrorFailed);
        VerifyOrQuit(!nexus.IsPcapOpen());
        VerifyOrQuit(nexus.GetPcapFrameCount() == 0);

        nexus.StopPcap();
        VerifyOrQuit(!nexus.IsPcapOpen());

        SuccessOrQuit(nexus.StartPcap(file1.GetPath()));
        VerifyOrQuit(nexus.IsPcapOpen());
        VerifyOrQuit(nexus.GetPcapFrameCount() == 0);

        VerifyOrQuit(nexus.StartPcap(nullptr) == kErrorInvalidArgs);
        VerifyOrQuit(nexus.StartPcap("") == kErrorInvalidArgs);
        VerifyOrQuit(nexus.IsPcapOpen());

        nexus.AdvanceTime(0);

#if !OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE && OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
        for (Node &node : nexus.GetNodes())
        {
            SuccessOrQuit(node.Get<Dns::Multicast::Core>().SetEnabled(true, kInfraIfIndex));
        }
#endif

        leader.Form();
        nexus.AdvanceTime(kFormNetworkTime);
        VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

        child.Join(leader, Node::kAsMed);
        nexus.AdvanceTime(kAttachAsChildTime);
        VerifyOrQuit(child.Get<Mle::Mle>().IsChild());

        nexus.SendAndVerifyEchoRequest(child, leader.Get<Mle::Mle>().GetMeshLocalEid());

        VerifyOrQuit(nexus.IsPcapOpen());
        countAfterRadio = nexus.GetPcapFrameCount();
        VerifyOrQuit(countAfterRadio > 0);

        leader.mInfraIf.SendEchoRequest(leader.mInfraIf.GetLinkLocalAddress(), child.mInfraIf.GetLinkLocalAddress(),
                                        kEchoIdentifier, kEchoPayloadSize);
        nexus.AdvanceTime(0);

        capturedCount1 = nexus.GetPcapFrameCount();
        VerifyOrQuit(capturedCount1 > countAfterRadio);

        VerifyOrQuit(nexus.StartPcap(nullptr) == kErrorInvalidArgs);
        VerifyOrQuit(nexus.StartPcap("") == kErrorInvalidArgs);
        VerifyOrQuit(nexus.IsPcapOpen());
        VerifyOrQuit(nexus.GetPcapFrameCount() == capturedCount1);

        nexus.StopPcap();
        VerifyOrQuit(!nexus.IsPcapOpen());
        VerifyOrQuit(nexus.GetPcapFrameCount() == capturedCount1);

        VerifyOrQuit(nexus.StartPcap(nullptr) == kErrorInvalidArgs);
        VerifyOrQuit(nexus.StartPcap("") == kErrorInvalidArgs);
        VerifyOrQuit(!nexus.IsPcapOpen());
        VerifyOrQuit(nexus.GetPcapFrameCount() == capturedCount1);

        nexus.SendAndVerifyEchoRequest(child, leader.Get<Mle::Mle>().GetMeshLocalEid());
        VerifyOrQuit(!nexus.IsPcapOpen());
        VerifyOrQuit(nexus.GetPcapFrameCount() == capturedCount1);

        VerifyPcapngFile(file1.GetPath(), capturedCount1,
                         /* aRequireIeee802154 */ OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE != 0,
                         /* aRequireEthernet */ true);

        SuccessOrQuit(nexus.StartPcap(file2.GetPath()));
        VerifyOrQuit(nexus.IsPcapOpen());
        VerifyOrQuit(nexus.GetPcapFrameCount() == 0);

        nexus.SendAndVerifyEchoRequest(child, leader.Get<Mle::Mle>().GetMeshLocalEid());
        capturedCount2 = nexus.GetPcapFrameCount();
        VerifyOrQuit(capturedCount2 > 0);

        SuccessOrQuit(nexus.StartPcap(file3.GetPath()));
        VerifyOrQuit(nexus.IsPcapOpen());
        VerifyOrQuit(nexus.GetPcapFrameCount() == 0);
        VerifyPcapngFile(file2.GetPath(), capturedCount2,
                         /* aRequireIeee802154 */ OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE != 0);

        nexus.SendAndVerifyEchoRequest(child, leader.Get<Mle::Mle>().GetMeshLocalEid());
        capturedCount3 = nexus.GetPcapFrameCount();
        VerifyOrQuit(capturedCount3 > 0);

        VerifyOrQuit(nexus.StartPcap("/nonexistent_nexus_pcap_dir/capture.pcapng") == kErrorFailed);
        VerifyOrQuit(!nexus.IsPcapOpen());
        VerifyOrQuit(nexus.GetPcapFrameCount() == 0);
        VerifyPcapngFile(file3.GetPath(), capturedCount3,
                         /* aRequireIeee802154 */ OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE != 0);
    }
}

#if defined(__unix__) || defined(__APPLE__)
static void TestPcapEnvVar(void)
{
    EnvVarGuard envGuard("OT_NEXUS_PCAP_FILE");
    TempFile    envFile(4);
    uint64_t    capturedCount;

    VerifyOrQuit(setenv("OT_NEXUS_PCAP_FILE", envFile.GetPath(), 1) == 0);

    {
        Core  nexus;
        Node &leader = nexus.CreateNode();

        Log("---------------------------------------------------------------------------------------");
        Log("TestPcapEnvVar");

        VerifyOrQuit(nexus.IsPcapOpen());
        VerifyOrQuit(nexus.GetPcapFrameCount() == 0);

        nexus.AdvanceTime(0);

#if !OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE && OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
        SuccessOrQuit(leader.Get<Dns::Multicast::Core>().SetEnabled(true, kInfraIfIndex));
#endif

        leader.Form();
        nexus.AdvanceTime(kFormNetworkTime);
        VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

        capturedCount = nexus.GetPcapFrameCount();
        VerifyOrQuit(capturedCount > 0);
    }

    VerifyPcapngFile(envFile.GetPath(), capturedCount,
                     /* aRequireIeee802154 */ OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE != 0);

    VerifyOrQuit(setenv("OT_NEXUS_PCAP_FILE", "/nonexistent_nexus_pcap_dir/capture.pcapng", 1) == 0);

    {
        Core nexus;

        VerifyOrQuit(!nexus.IsPcapOpen());
        VerifyOrQuit(nexus.GetPcapFrameCount() == 0);
    }
}
#endif // defined(__unix__) || defined(__APPLE__)

#else // __EMSCRIPTEN__

static void TestPcapEmscripten(void)
{
    Core nexus;

    VerifyOrQuit(!nexus.IsPcapOpen());
    VerifyOrQuit(nexus.GetPcapFrameCount() == 0);
    VerifyOrQuit(nexus.StartPcap("test.pcapng") == kErrorNotImplemented);
    VerifyOrQuit(!nexus.IsPcapOpen());
    VerifyOrQuit(nexus.GetPcapFrameCount() == 0);
    nexus.StopPcap();
}

#endif // __EMSCRIPTEN__

} // namespace Nexus
} // namespace ot

int main(void)
{
#ifndef __EMSCRIPTEN__
    ot::Nexus::TestPcapRuntime();
#if defined(__unix__) || defined(__APPLE__)
    ot::Nexus::TestPcapEnvVar();
#endif
#else
    ot::Nexus::TestPcapEmscripten();
#endif
    printf("All tests passed\n");
    return 0;
}
