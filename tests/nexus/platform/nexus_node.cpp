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

#include "nexus_node.hpp"

#include <cmath>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "nexus_utils.hpp"

namespace ot {
namespace Nexus {

//----------------------------------------------------------------------------------------------------------------------

Node::Node(void)
    : Platform(static_cast<Instance &>(*this))
    , mCliOutputCallback(nullptr)
    , mCliOutputContext(nullptr)
    , mSuppressCliOutput(true)
    , mCliInterpreter(static_cast<Instance *>(this), HandleCliOutput, this)
    , mX(0.0f)
    , mY(0.0f)
    , mZ(0.0f)
    , mRadioRange(0.0f)
    , mLastParentId(0xffff)
    , mKeyRefIndex(0)
    , mResetCount(0)
    , mInstanceToken(0)
{
    mCliInterpreter.SetPromptConfig(false);
    mSuppressCliOutput = false;
}

Node::~Node(void)
{
    PrepareCliForTeardown();
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    mTcp.Reset();
#endif
#if OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE
    // Keys live in the process-wide PSA key store, so they are removed together with the node.
    Get<KeyManager>().DestroyTemporaryKeys();
    Get<KeyManager>().DestroyPersistentKeys();
#if OT_CONFIG_THREAD_DIRECT_ENABLE
    Get<ThreadDirect::KeyManager>().UnregisterAllKeys();
#endif
#endif
}

void Node::PrepareCliForTeardown(void)
{
    mSuppressCliOutput = true;
    mCliInterpreter.SetEmittingCommandOutput(false);
#if OPENTHREAD_CONFIG_DNS_CLIENT_ENABLE
    Get<Dns::Client>().Stop();
#endif
}

void Node::SetKeyRefOffset(void)
{
#if OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE
    // Persistent keys live in a single process-wide PSA key store, so each node needs its own `KeyRef` range.
    Get<Crypto::Storage::KeyRefManager>().SetKeyRefExtraOffset(Crypto::Storage::KeyRefManager::kKeyRefExtraOffset *
                                                               mKeyRefIndex);
#endif
}

void Node::Reset(void)
{
    Instance *instance = &GetInstance();
    uint32_t  id       = GetId();

    mPowered = false;
    mResetCount++;

#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    Core::Get().RemoveNodeExtAddress(*this);
#endif
    mInfraIf.Reset();
    mRadio.Reset();
    mAlarmMilli.Reset();
    mAlarmMicro.Reset();
    mMdns.Reset();
    mUpstreamDns.Reset();
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    mTcp.Reset();
#endif
    mPendingTasklet = false;
    mPendingReset   = false;
    mLastParentId   = 0xffff;
    Core::Get().ClearPendingAction(*this);
    Core::Get().CancelImpairmentEventsForNode(id);

#if OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
    mTrel.Reset();
#endif

    UpdateActiveInstance(instance);
    PrepareCliForTeardown();
    mCliInterpreter.Finalize();
#if OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE
    // Volatile keys live in the process-wide PSA key store and would otherwise outlive the node's reboot.
    instance->Get<KeyManager>().DestroyTemporaryKeys();
#endif
    instance->~Instance();

    mPowered = true;
    instance = new (instance) Instance();
    instance->SetId(id);
    SetKeyRefOffset();
    instance->AfterInit();

    new (&mCliInterpreter) Cli::Interpreter(instance, HandleCliOutput, this);
    mCliInterpreter.SetPromptConfig(false);
    mCliCurOutputLine.clear();
    mSuppressCliOutput = false;

    instance->Get<Ip6::Ip6>().SetReceiveCallback(Node::HandleIp6Receive, this);
    Core::Get().SyncThreadIp6RxHook(*this);

    instance->Get<NeighborTable>().RegisterCallback(&Core::HandleNeighborTableChanged);
    SuccessOrQuit(instance->Get<Notifier>().RegisterCallback(&Core::HandleStateChanged, this));

    Core::Get().NotifyNodeStateChanged(*this);
}

void Node::SetPowered(bool aPowered)
{
    VerifyOrExit(mPowered != aPowered);

    if (aPowered)
    {
        Reset();
    }
    else
    {
        mPowered = false;
        mResetCount++;
        mRadio.mDisableCount++;
        mInfraIf.Reset();
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
        mTcp.Reset();
#endif
        mAlarmMilli.Reset();
        mAlarmMicro.Reset();
        mRadio.CancelScheduledTx();
        mRadio.CancelEnergyScan();
        mRadio.CancelTimedTx();
        mRadio.CancelPendingAcks();
        mRadio.mState   = Radio::kStateDisabled;
        mPendingTasklet = false;
        mPendingReset   = false;
        Core::Get().ClearPendingAction(*this);
        Core::Get().CancelImpairmentEventsForNode(GetId());
        Core::Get().NotifyNodeStateChanged(*this);
    }

exit:
    return;
}

void Node::Form(void)
{
    MeshCoP::Dataset::Info datasetInfo;

    SuccessOrQuit(datasetInfo.GenerateRandom(*this));
    Get<MeshCoP::ActiveDatasetManager>().SaveLocal(datasetInfo);

    Get<ThreadNetif>().Up();
    SuccessOrQuit(Get<Mle::Mle>().Start());
}

void Node::Join(Node &aNode, JoinMode aJoinMode)
{
    MeshCoP::Dataset dataset;
    uint8_t          mode = 0;

    switch (aJoinMode)
    {
    case kAsFed:
        SuccessOrQuit(Get<Mle::Mle>().SetRouterEligible(false));
        [[fallthrough]];

    case kAsFtd:
        mode = Mle::DeviceMode::kModeRxOnWhenIdle | Mle::DeviceMode::kModeFullThreadDevice |
               Mle::DeviceMode::kModeFullNetworkData;
        break;
    case kAsMed:
        mode = Mle::DeviceMode::kModeRxOnWhenIdle | Mle::DeviceMode::kModeFullNetworkData;
        break;
    case kAsSedWithFullNetData:
        mode = Mle::DeviceMode::kModeFullNetworkData;
        break;
    case kAsSed:
        break;
    }

    SuccessOrQuit(Get<Mle::Mle>().SetDeviceMode(Mle::DeviceMode(mode)));

    SuccessOrQuit(aNode.Get<MeshCoP::ActiveDatasetManager>().Read(dataset));
    Get<MeshCoP::ActiveDatasetManager>().SaveLocal(dataset);

    Get<ThreadNetif>().Up();
    SuccessOrQuit(Get<Mle::Mle>().Start());
}

void Node::AllowList(Node &aNode)
{
    SuccessOrQuit(Get<Mac::Filter>().AddAddress(aNode.Get<Mac::Mac>().GetExtAddress()));
    Get<Mac::Filter>().SetMode(Mac::Filter::kModeAllowlist);
}

void Node::UnallowList(Node &aNode) { Get<Mac::Filter>().RemoveAddress(aNode.Get<Mac::Mac>().GetExtAddress()); }

void Node::SendEchoRequest(const Ip6::Address &aDestination,
                           uint16_t            aIdentifier,
                           uint16_t            aPayloadSize,
                           uint8_t             aHopLimit,
                           const Ip6::Address *aSrcAddress)
{
    OwnedPtr<Message> message;
    Ip6::MessageInfo  messageInfo;

    SuccessOrQuit(Get<Ip6::Icmp>().NewMessage(message));

    SuccessOrQuit(message->SetLength(aPayloadSize));

    messageInfo.SetPeerAddr(aDestination);
    messageInfo.SetHopLimit(aHopLimit);
    messageInfo.mAllowZeroHopLimit = true;

    if (aSrcAddress != nullptr)
    {
        messageInfo.SetSockAddr(*aSrcAddress);
    }

    SuccessOrQuit(Get<Ip6::Icmp>().SendEchoRequest(message.PassOwnership(), messageInfo, aIdentifier));
}

Error Node::InjectIp6(const uint8_t *aBytes, uint16_t aLength)
{
    Error             error = kErrorNone;
    Ip6::Header       header;
    OwnedPtr<Message> messagePtr;
    Message::Settings settings(Message::kPriorityNormal);
    uint32_t          nodeId = GetId();

    VerifyOrExit(IsPowered(), error = kErrorInvalidState);
    VerifyOrExit((aBytes != nullptr) && (aLength >= sizeof(Ip6::Header)), error = kErrorInvalidArgs);

    memcpy(&header, aBytes, sizeof(header));
    VerifyOrExit(header.IsVersion6(), error = kErrorInvalidArgs);

    UpdateActiveInstance(&GetInstance());

    settings.mPriority = Ip6::Ip6::DscpToPriority(header.GetDscp());
    SuccessOrExit(error = Get<MessagePool>().Allocate(Message::kTypeIp6, /* aReserveHeader */ 0, settings, messagePtr));
    messagePtr->SetOrigin(Message::kOriginThreadNetif);
    SuccessOrExit(error = messagePtr->AppendBytes(aBytes, aLength));

#if OPENTHREAD_CONFIG_IP6_TESTING_API_ENABLE
    error = Get<Ip6::Ip6>().HandleDatagramWithoutRxHook(messagePtr.PassOwnership());
#else
    error = Get<Ip6::Ip6>().HandleDatagram(messagePtr.PassOwnership());
#endif

    if ((Core::Get().FindNodeById(nodeId) != nullptr) && IsPowered())
    {
        Core::Get().MarkPendingAction(*this);
    }

exit:
    return error;
}

void Node::SetName(const char *aName)
{
    mName.Clear().Append("%s", (aName != nullptr) ? aName : "");
    Core::Get().NotifyObserversNodeStateChanged(*this);
}

void Node::SetName(const char *aPrefix, uint16_t aIndex)
{
    mName.Clear().Append("%s_%u", (aPrefix != nullptr) ? aPrefix : "", aIndex);
    Core::Get().NotifyObserversNodeStateChanged(*this);
}

void Node::SetPosition(float aX, float aY, float aZ)
{
    mX = aX;
    mY = aY;
    mZ = aZ;

    Core::Get().UpdateNodePosition(*this);
    Core::Get().NotifyObserversNodeStateChanged(*this);
}

void Node::SetRadioRange(float aRadioRange)
{
    mRadioRange = (std::isfinite(aRadioRange) && (aRadioRange > 0.0f)) ? aRadioRange : 0.0f;
    Core::Get().NotifyObserversNodeStateChanged(*this);
}

void Node::HandleIp6Receive(otMessage *aMessage, void *aContext)
{
    OwnedPtr<Message> messagePtr(AsCoreTypePtr(aMessage));

    static_cast<Node *>(aContext)->HandleIp6Receive(messagePtr.PassOwnership());
}

void Node::HandleIp6Receive(OwnedPtr<Message> aMessagePtr)
{
    Ip6::Header header;

    VerifyOrExit(aMessagePtr != nullptr);
    SuccessOrExit(header.ParseFrom(*aMessagePtr));

    // Forward packets to InfraIf if they are intended for the backbone.
    // We avoid forwarding link-local and realm-local scope packets.

    VerifyOrExit(mInfraIf.IsInitialized());

    VerifyOrExit(header.GetHopLimit() > 1);
    header.SetHopLimit(header.GetHopLimit() - 1);
    aMessagePtr->Write(0, header);

    VerifyOrExit(header.GetDestination().GetScope() > Ip6::Address::kRealmLocalScope);

    if (header.GetDestination().IsMulticast())
    {
        VerifyOrExit(Get<BackboneRouter::Local>().IsPrimary());
    }

    VerifyOrExit(!header.GetSource().IsLinkLocalUnicastOrMulticast());
    VerifyOrExit(!Get<Mle::Mle>().IsMeshLocalAddress(header.GetSource()));
    VerifyOrExit(Get<NetworkData::Leader>().IsOnMesh(header.GetSource()));

    mInfraIf.SendIp6(header, aMessagePtr.PassOwnership());

exit:
    return;
}

#if OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
void Node::GetTrelSockAddr(Ip6::SockAddr &aSockAddr) const
{
    aSockAddr.SetAddress(mInfraIf.GetLinkLocalAddress());
    aSockAddr.SetPort(mTrel.mUdpPort);
}
#endif

const Ip6::Address &Node::FindMatchingAddress(const char *aPrefix)
{
    Ip6::Prefix         prefix;
    const Ip6::Address *matchedAddress = nullptr;

    SuccessOrQuit(prefix.FromString(aPrefix));

    for (const Ip6::Netif::UnicastAddress &unicastAddress : Get<ThreadNetif>().GetUnicastAddresses())
    {
        if (unicastAddress.GetAddress().MatchesPrefix(prefix))
        {
            matchedAddress = &unicastAddress.GetAddress();
            break;
        }
    }

    VerifyOrQuit(matchedAddress != nullptr, "no matching address found");

    return *matchedAddress;
}

const Ip6::Address &Node::FindGlobalAddress(void)
{
    const Ip6::Address *matchedAddress = nullptr;

    for (const Ip6::Netif::UnicastAddress &unicastAddress : Get<ThreadNetif>().GetUnicastAddresses())
    {
        const Ip6::Address &address = unicastAddress.GetAddress();

        if (address.GetScope() == Ip6::Address::kGlobalScope && !Get<Mle::Mle>().IsMeshLocalAddress(address))
        {
            matchedAddress = &address;
            break;
        }
    }

    VerifyOrQuit(matchedAddress != nullptr, "no global address found");

    return *matchedAddress;
}

bool Node::Matches(const Ip6::Address &aAddress, AddressNetif aNetif) const
{
    bool matches = false;

    switch (aNetif)
    {
    case kThreadNetifAddress:
        matches = Get<ThreadNetif>().HasUnicastAddress(aAddress);
        break;

    case kInfraNetifAddress:
        matches = mInfraIf.HasAddress(aAddress);
        break;

    case kAnyNetifAddress:
        matches = Get<ThreadNetif>().HasUnicastAddress(aAddress) || mInfraIf.HasAddress(aAddress);
        break;
    }

    return matches;
}

const char *Node::GetExtendedRoleString(void) const
{
    const char     *roleStr;
    Mle::DeviceRole role = Get<Mle::Mle>().GetRole();

    switch (role)
    {
    case Mle::kRoleDisabled:
        roleStr = "Disabled";
        break;
    case Mle::kRoleDetached:
        roleStr = "Detached";
        break;
    case Mle::kRoleLeader:
        roleStr = "Leader";
        break;
    case Mle::kRoleRouter:
        roleStr = "Router";
        break;
    case Mle::kRoleChild:
        if (Get<Mle::Mle>().IsFullThreadDevice())
        {
            roleStr = Get<Mle::Mle>().IsRouterRoleAllowed() ? "REED" : "FED";
        }
        else
        {
            roleStr = Get<Mle::Mle>().IsRxOnWhenIdle() ? "MED" : "SED";
        }
        break;
    default:
        roleStr = "Unknown";
        break;
    }

    return roleStr;
}

//- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
// Cli

Node::CliOutputLine &Node::CliOutputLine::operator=(const CliOutputLine &aOther)
{
    SuccessOrQuit(mLine.Set(aOther.mLine));
    return *this;
}

Node::CliOutputLine &Node::CliOutputLine::operator=(CliOutputLine &&aOther)
{
    mLine.TakeFrom(aOther.mLine.Move());
    return *this;
}

void Node::InputCli(const char *aFormat, ...)
{
    va_list      args;
    char         command[OPENTHREAD_CONFIG_CLI_MAX_LINE_LENGTH];
    StringWriter writer(command, sizeof(command));

    VerifyOrExit(IsPowered() && (aFormat != nullptr));

    va_start(args, aFormat);
    writer.AppendVarArgs(aFormat, args);
    va_end(args);

    VerifyOrExit(!writer.IsTruncated());

    ClearCliOutput();
    UpdateActiveInstance(&GetInstance());
    mCliInterpreter.ProcessLine(command);

exit:
    return;
}

Error Node::InputCliLine(const char *aLine)
{
    Error    error = kErrorNone;
    char     command[OPENTHREAD_CONFIG_CLI_MAX_LINE_LENGTH];
    uint16_t length;

    VerifyOrExit(IsPowered(), error = kErrorInvalidState);
    VerifyOrExit(aLine != nullptr, error = kErrorInvalidArgs);

    length = StringLength(aLine, sizeof(command));
    VerifyOrExit(length < sizeof(command), error = kErrorNoBufs);

    memcpy(command, aLine, length + 1);

    UpdateActiveInstance(&GetInstance());
    mCliInterpreter.ProcessLine(command);

exit:
    return error;
}

void Node::SetCliOutputCallback(otCliOutputCallback aCallback, void *aContext)
{
    mCliOutputCallback = aCallback;
    mCliOutputContext  = (aCallback != nullptr) ? aContext : nullptr;
    mCliCurOutputLine.clear();
}

int Node::HandleCliOutput(void *aContext, const char *aFormat, va_list aArguments)
{
    return static_cast<Node *>(aContext)->HandleCliOutput(aFormat, aArguments);
}

int Node::HandleCliOutput(const char *aFormat, va_list aArguments)
{
    static constexpr size_t kInitialBufferSize = 256;

    int         length = 0;
    char        stackBuffer[kInitialBufferSize];
    std::string heapBuffer;
    const char *formatted;
    int         written;
    va_list     argsCopy;
    size_t      formattedLength;
    size_t      lineStart = 0;

    VerifyOrExit(!mSuppressCliOutput);

    if (mCliOutputCallback != nullptr)
    {
        ExitNow(length = mCliOutputCallback(mCliOutputContext, aFormat, aArguments));
    }

    va_copy(argsCopy, aArguments);
    written = vsnprintf(stackBuffer, sizeof(stackBuffer), aFormat, argsCopy);
    va_end(argsCopy);

    VerifyOrExit(written >= 0, length = written);

    if (static_cast<size_t>(written) < sizeof(stackBuffer))
    {
        formatted       = stackBuffer;
        formattedLength = static_cast<size_t>(written);
    }
    else
    {
        heapBuffer.resize(static_cast<size_t>(written) + 1);
        written = vsnprintf(&heapBuffer[0], heapBuffer.size(), aFormat, aArguments);
        VerifyOrExit(written >= 0, length = written);

        formatted       = heapBuffer.c_str();
        formattedLength = Min<size_t>(static_cast<size_t>(written), heapBuffer.size() - 1);
    }

    length = static_cast<int>(formattedLength);
    mCliCurOutputLine.append(formatted, formattedLength);

    while (true)
    {
        size_t         newlinePos = mCliCurOutputLine.find('\n', lineStart);
        size_t         lineEnd;
        CliOutputLine *lineEntry;

        if (newlinePos == std::string::npos)
        {
            break;
        }

        lineEnd = newlinePos;

        if ((lineEnd > lineStart) && (mCliCurOutputLine[lineEnd - 1] == '\r'))
        {
            lineEnd--;
        }

        lineEntry = mCliOutputLines.PushBack();
        VerifyOrQuit(lineEntry != nullptr);

        SuccessOrQuit(lineEntry->mLine.Set(mCliCurOutputLine.substr(lineStart, lineEnd - lineStart).c_str()));

        lineStart = newlinePos + 1;
    }

    if (lineStart > 0)
    {
        mCliCurOutputLine.erase(0, lineStart);
    }

exit:
    return length;
}

bool Node::IsCliOutputSuccess(void)
{
    bool isSuccess = false;

    VerifyOrExit(mCliOutputLines.GetLength() > 0);
    VerifyOrExit(mCliOutputLines.Back()->IsDone());
    isSuccess = true;

exit:
    return isSuccess;
}

//----------------------------------------------------------------------------------------------------------------------

void AllowLinkBetween(Node &aFirstNode, Node &aSecondNode)
{
    aFirstNode.AllowList(aSecondNode);
    aSecondNode.AllowList(aFirstNode);
}

void UnallowLinkBetween(Node &aFirstNode, Node &aSecondNode)
{
    aFirstNode.UnallowList(aSecondNode);
    aSecondNode.UnallowList(aFirstNode);
}

} // namespace Nexus
} // namespace ot
