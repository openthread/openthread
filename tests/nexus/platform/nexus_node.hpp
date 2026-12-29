/*
 *  Copyright (c) 2024, The OpenThread Authors.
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

#ifndef OT_NEXUS_PLATFORM_NEXUS_NODE_HPP_
#define OT_NEXUS_PLATFORM_NEXUS_NODE_HPP_

#include <string>

#include "cli/cli.hpp"
#include "instance/instance.hpp"

#include "nexus_alarm.hpp"
#include "nexus_core.hpp"
#include "nexus_dns.hpp"
#include "nexus_infra_if.hpp"
#include "nexus_logging.hpp"
#include "nexus_mdns.hpp"
#include "nexus_radio.hpp"
#include "nexus_settings.hpp"
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
#include "nexus_tcp.hpp"
#endif
#include "nexus_trel.hpp"
#include "nexus_udp.hpp"
#include "nexus_utils.hpp"

namespace ot {
namespace Nexus {

class Platform
{
    friend class Core;

public:
    Radio       mRadio;
    Alarm       mAlarmMilli;
    Alarm       mAlarmMicro;
    Logging     mLogging;
    Mdns        mMdns;
    UpstreamDns mUpstreamDns;
    InfraIf     mInfraIf;
    Udp         mUdp;
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    Tcp mTcp;
#endif
    Settings mSettings;
#if OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
    Trel mTrel;
#endif
    bool mPendingTasklet;
    bool mPendingReset;

protected:
    explicit Platform(Instance &aInstance)
        : mUpstreamDns(aInstance)
        , mInfraIf(aInstance)
        , mUdp(aInstance)
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
        , mTcp(aInstance)
#endif
        , mPendingTasklet(false)
        , mPendingReset(false)
        , mPowered(true)
        , mHasPendingAction(false)
#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
        , mIndexedExtAddr(0)
        , mHasIndexedExtAddr(false)
#endif
    {
    }

    bool mPowered;
    bool mHasPendingAction;
#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    uint64_t mIndexedExtAddr;
    bool     mHasIndexedExtAddr;
#endif
};

class Node : public Platform, public Heap::Allocatable<Node>, public LinkedListEntry<Node>, public Instance
{
    friend class Core;
    friend class Heap::Allocatable<Node>;

public:
    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Helper methods - tests

    enum JoinMode : uint8_t
    {
        kAsFtd,
        kAsFed,
        kAsMed,
        kAsSed,                // Request stable netdata (default for SED)
        kAsSedWithFullNetData, // Request full netdata as SED
    };

    enum AddressNetif : uint8_t // Used in `const Ip6::Address &aAddress, AddressNetif aNetif)`
    {
        kThreadNetifAddress,
        kInfraNetifAddress,
        kAnyNetifAddress,
    };

    void Reset(void);

    /**
     * Sets the power state of the node.
     *
     * Powering off abruptly halts the node without graceful Thread detach by canceling pending alarms, scheduled
     * transmissions, energy scans, tasklets, and infrastructure interface packets, and disabling the radio. Powering
     * back on performs a cold boot via `Reset()`, preserving persisted `Settings` and node properties.
     *
     * Calling this method with the node's current power state is a no-op.
     *
     * @param[in] aPowered  `true` to power on the node, `false` to abruptly power it off.
     */
    void SetPowered(bool aPowered);

    /**
     * Indicates whether the node is currently powered on.
     *
     * @retval TRUE   The node is powered on.
     * @retval FALSE  The node is powered off.
     */
    bool IsPowered(void) const { return mPowered; }

    void Form(void);
    void Join(Node &aNode, JoinMode aJoinMode = kAsFtd);
    void AllowList(Node &aNode);
    void UnallowList(Node &aNode);
    void SendEchoRequest(const Ip6::Address &aDestination,
                         uint16_t            aIdentifier  = 0,
                         uint16_t            aPayloadSize = 0,
                         uint8_t             aHopLimit    = 64,
                         const Ip6::Address *aSrcAddress  = nullptr);

    /**
     * Injects a raw IPv6 packet directly into this node's OpenThread IPv6 stack as if received on the Thread network
     * interface.
     *
     * Locally addressed TCP, UDP, and ICMPv6 packets are delivered directly to OpenThread's transport handlers.
     * Malformed packets are rejected gracefully with an error status instead of asserting.
     *
     * @param[in] aBytes   A pointer to the raw IPv6 packet bytes.
     * @param[in] aLength  The length of @p aBytes in bytes.
     *
     * @retval kErrorNone          Successfully processed the injected IPv6 datagram.
     * @retval kErrorInvalidState  The node is not powered on.
     * @retval kErrorInvalidArgs   @p aBytes is `nullptr`, @p aLength is smaller than `sizeof(Ip6::Header)`, or the
     *                             IPv6 version field is not `6`.
     * @retval kErrorNoBufs        Insufficient message buffers to allocate the packet.
     * @retval kErrorParse         The injected IPv6 or transport header is malformed.
     * @retval kErrorDrop          The packet was dropped by OpenThread IPv6 or transport validation (for example,
     *                             invalid checksum or disallowed address).
     */
    Error InjectIp6(const uint8_t *aBytes, uint16_t aLength);

    const Ip6::Address &FindMatchingAddress(const char *aPrefix);
    const Ip6::Address &FindGlobalAddress(void);

    bool Matches(const Ip6::Address &aAddress, AddressNetif aNetif) const;
    bool Matches(uint32_t aId) const { return GetInstance().GetId() == aId; }
    bool Matches(const Mac::ExtAddress &aExtAddress) const { return Get<Mac::Mac>().GetExtAddress() == aExtAddress; }

    const char *GetExtendedRoleString(void) const;

#if OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
    void GetTrelSockAddr(Ip6::SockAddr &aSockAddr) const;
#endif

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Node Properties

    uint32_t    GetId(void) const { return GetInstance().GetId(); }
    void        SetName(const char *aName);
    void        SetName(const char *aPrefix, uint16_t aIndex);
    const char *GetName(void) const { return mName.AsCString(); }
    void        SetPosition(float aX, float aY, float aZ = 0.0f);
    float       GetPositionX(void) const { return mX; }
    float       GetPositionY(void) const { return mY; }
    float       GetPositionZ(void) const { return mZ; }

    /**
     * Sets the hard radio range limit for transmissions from this node.
     *
     * Setting a non-positive or non-finite value disables the hard range cutoff (stored as `0.0f`), so
     * receiver sensitivity alone determines packet delivery.
     *
     * @param[in] aRadioRange  The maximum transmission range, or `<= 0.0f` for unbounded range.
     */
    void SetRadioRange(float aRadioRange);

    /**
     * Returns the configured hard radio range limit (`0.0f` means unbounded).
     *
     * @returns The radio range limit.
     */
    float    GetRadioRange(void) const { return mRadioRange; }
    uint32_t GetLastParentId(void) const { return mLastParentId; }
    void     SetLastParentId(uint32_t aId) { mLastParentId = aId; }

    /**
     * Returns the monotonically increasing reset and power-off generation counter for this node.
     *
     * @returns The node reset generation counter.
     */
    uint64_t GetResetCount(void) const { return mResetCount; }

    /**
     * Returns the unique creation token for this node instance.
     *
     * @returns The node instance token.
     */
    uint64_t GetInstanceToken(void) const { return mInstanceToken; }

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Helper methods - Access OpenThread Core components

    template <typename Type> Type       &Get(void) { return Instance::Get<Type>(); }
    template <typename Type> const Type &Get(void) const { return AsConst(AsNonConst(this)->Get<Type>()); }

    Instance       &GetInstance(void) { return *this; }
    const Instance &GetInstance(void) const { return *this; }

    static Node &From(otInstance *aInstance)
    {
        Instance *instance = static_cast<Instance *>(aInstance);
        return *static_cast<Node *>(instance);
    }

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Helper methods - Callbacks

    static void HandleIp6Receive(otMessage *aMessage, void *aContext);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // CLI

    class CliOutputLine
    {
        friend class Node;

    public:
        CliOutputLine(void) = default;
        CliOutputLine(const CliOutputLine &aOther) { SuccessOrQuit(mLine.Set(aOther.mLine)); }
        CliOutputLine(CliOutputLine &&aOther) { mLine.TakeFrom(aOther.mLine.Move()); }
        CliOutputLine &operator=(const CliOutputLine &aOther);
        CliOutputLine &operator=(CliOutputLine &&aOther);

        const char *GetLine(void) const { return mLine.AsCString(); }

        bool Matches(const char *aLine) const { return StringMatch(GetLine(), aLine); }
        bool StartsWith(const char *aSubString) const { return StringStartsWith(GetLine(), aSubString); }
        bool EndsWith(const char *aSubString) const { return StringEndsWith(GetLine(), aSubString); }
        bool IsDone(void) const { return Matches("Done"); }

    private:
        Heap::String mLine;
    };

    typedef Heap::Array<CliOutputLine, 8> CliOutputArray;

    void InputCli(const char *aFormat, ...) OT_TOOL_PRINTF_STYLE_FORMAT_ARG_CHECK(2, 3);

    /**
     * Feeds a raw CLI command line to this node's CLI interpreter without `printf` formatting.
     *
     * Unlike `InputCli()`, this method copies @p aLine verbatim without interpreting `%` format specifiers and does
     * not clear buffered `GetCliOutputLines()` output before executing the command.
     *
     * @param[in] aLine  A pointer to a null-terminated CLI command string.
     *
     * @retval kErrorNone          Successfully passed @p aLine to the CLI interpreter.
     * @retval kErrorInvalidState  The node is not powered on.
     * @retval kErrorInvalidArgs   @p aLine is `nullptr`.
     * @retval kErrorNoBufs        @p aLine length is greater than or equal to `OPENTHREAD_CONFIG_CLI_MAX_LINE_LENGTH`.
     */
    Error InputCliLine(const char *aLine);

    /**
     * Sets a custom CLI output callback for this node.
     *
     * When @p aCallback is non-null, all CLI output produced by this node (both synchronous command output and
     * asynchronous CLI output) is forwarded directly to @p aCallback instead of being buffered in
     * `GetCliOutputLines()`. Setting @p aCallback to `nullptr` restores the default line-buffering behavior.
     *
     * The registered callback and context are preserved across `Node::Reset()` and power cycles.
     *
     * @param[in] aCallback  A pointer to the CLI output callback, or `nullptr` to restore default buffering.
     * @param[in] aContext   A pointer to application-specific context passed to @p aCallback.
     */
    void SetCliOutputCallback(otCliOutputCallback aCallback, void *aContext = nullptr);

    void ClearCliOutput(void)
    {
        mCliOutputLines.Free();
        mCliCurOutputLine.clear();
    }

    const CliOutputArray &GetCliOutputLines(void) { return mCliOutputLines; }
    bool                  IsCliOutputSuccess(void);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Platform components

    using Platform::mAlarmMicro;
    using Platform::mAlarmMilli;
    using Platform::mInfraIf;
    using Platform::mLogging;
    using Platform::mMdns;
    using Platform::mPendingTasklet;
    using Platform::mRadio;
    using Platform::mSettings;
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    using Platform::mTcp;
#endif
    using Platform::mUdp;
    using Platform::mUpstreamDns;
#if OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
    using Platform::mTrel;
#endif

    Node *mNext;

private:
    Node(void);
    ~Node(void);
    void SetKeyRefOffset(void);
    void HandleIp6Receive(OwnedPtr<Message> aMessagePtr);
    void PrepareCliForTeardown(void);

    static int HandleCliOutput(void *aContext, const char *aFormat, va_list aArguments)
        OT_TOOL_PRINTF_STYLE_FORMAT_ARG_CHECK(2, 0);
    int HandleCliOutput(const char *aFormat, va_list aArguments) OT_TOOL_PRINTF_STYLE_FORMAT_ARG_CHECK(2, 0);

    CliOutputArray      mCliOutputLines;
    std::string         mCliCurOutputLine;
    otCliOutputCallback mCliOutputCallback;
    void               *mCliOutputContext;
    bool                mSuppressCliOutput;
    Cli::Interpreter    mCliInterpreter;

    String<32> mName;
    float      mX;
    float      mY;
    float      mZ;
    float      mRadioRange;
    uint32_t   mLastParentId;
    uint32_t   mKeyRefIndex;
    uint64_t   mResetCount;
    uint64_t   mInstanceToken;
};

inline Node &AsNode(otInstance *aInstance) { return Node::From(aInstance); }

void AllowLinkBetween(Node &aFirstNode, Node &aSecondNode);
void UnallowLinkBetween(Node &aFirstNode, Node &aSecondNode);

} // namespace Nexus

template <> inline Nexus::Node    &Instance::Get(void) { return Nexus::AsNode(this); }
template <> inline Nexus::InfraIf &Instance::Get(void) { return static_cast<Nexus::Node *>(this)->mInfraIf; }
template <> inline Nexus::Udp     &Instance::Get(void) { return static_cast<Nexus::Node *>(this)->mUdp; }
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
template <> inline Nexus::Tcp &Instance::Get(void) { return static_cast<Nexus::Node *>(this)->mTcp; }
#endif
template <> inline Nexus::Trel        &Instance::Get(void) { return static_cast<Nexus::Node *>(this)->mTrel; }
template <> inline Nexus::Mdns        &Instance::Get(void) { return static_cast<Nexus::Node *>(this)->mMdns; }
template <> inline Nexus::UpstreamDns &Instance::Get(void) { return static_cast<Nexus::Node *>(this)->mUpstreamDns; }

} // namespace ot

#endif // OT_NEXUS_PLATFORM_NEXUS_NODE_HPP_
