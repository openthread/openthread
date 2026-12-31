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

#include <openthread/ip6.h>
#include <openthread/tasklet.h>

#include "common/clearable.hpp"
#include "common/message.hpp"
#include "common/message_allocator.hpp"
#include "common/owned_ptr.hpp"
#include "instance/instance.hpp"
#include "net/checksum.hpp"
#include "net/dns_types.hpp"
#include "net/icmp6.hpp"
#include "net/ip6.hpp"
#include "net/udp6.hpp"

#include "test_platform.h"
#include "test_util.hpp"

namespace ot {

class UnitTester
{
public:
    static void TestUdpSocketOwnedPtr(void)
    {
        struct Footer
        {
            uint32_t mValue;
        };

        static constexpr uint16_t kTestPort  = 12345;
        static const uint8_t      kPayload[] = {0xde, 0xad, 0xbe, 0xef, 0x11, 0x22, 0x33, 0x44};

        Instance      *instance;
        otNetifAddress netifAddress;
        UdpRxContext   rxContext = {kPayload, sizeof(kPayload), 0};
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        uint16_t initialFreeBuffers;
#endif

        printf("TestUdpSocketOwnedPtr()\n");

        instance = static_cast<Instance *>(testInitInstance());
        VerifyOrQuit(instance != nullptr);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        initialFreeBuffers = instance->Get<MessagePool>().GetFreeBufferCount();
#endif

        {
            Ip6::Udp::Socket  socket(*instance, HandleTestUdpReceive, &rxContext);
            OwnedPtr<Message> message;
            OwnedPtr<Message> clone;
            Message::Settings settings(kNoLinkSecurity, Message::kPriorityHigh);
            Footer            footer = {0x12345678};
            Ip6::MessageInfo  messageInfo;

            SuccessOrQuit(socket.NewMessage(message));
            VerifyOrQuit(message != nullptr);
            VerifyOrQuit(message->GetReserved() == ReservedHeaderSize::kUdpMessage);
            VerifyOrQuit(message->GetPriority() == Message::kPriorityNormal);
            VerifyOrQuit(message->IsLinkSecurityEnabled());

            SuccessOrQuit(socket.NewMessage(settings, message));
            VerifyOrQuit(message != nullptr);
            VerifyOrQuit(message->GetReserved() == ReservedHeaderSize::kUdpMessage);
            VerifyOrQuit(message->GetPriority() == Message::kPriorityHigh);
            VerifyOrQuit(!message->IsLinkSecurityEnabled());

            SuccessOrQuit(socket.NewNetPriorityMessage(message));
            VerifyOrQuit(message != nullptr);
            VerifyOrQuit(message->GetReserved() == ReservedHeaderSize::kUdpMessage);
            VerifyOrQuit(message->GetPriority() == Message::kPriorityNet);
            VerifyOrQuit(message->IsLinkSecurityEnabled());

            SuccessOrQuit(message->Append(kPayload));
            SuccessOrQuit(message->Append(footer));

            SuccessOrQuit(socket.CloneMessage(*message, clone));
            VerifyOrQuit(clone != nullptr);
            VerifyOrQuit(clone->GetReserved() == ReservedHeaderSize::kUdpMessage);
            VerifyOrQuit(clone->GetLength() == sizeof(kPayload) + sizeof(footer));
            VerifyOrQuit(clone->Compare(0, kPayload));

            SuccessOrQuit(socket.CloneMessageWithoutFooter(*message, sizeof(footer), clone));
            VerifyOrQuit(clone != nullptr);
            VerifyOrQuit(clone->GetReserved() == ReservedHeaderSize::kUdpMessage);
            VerifyOrQuit(clone->GetLength() == sizeof(kPayload));
            VerifyOrQuit(clone->Compare(0, kPayload));

            SuccessOrQuit(socket.CloneMessageWithout<Footer>(*message, clone));
            VerifyOrQuit(clone != nullptr);
            VerifyOrQuit(clone->GetReserved() == ReservedHeaderSize::kUdpMessage);
            VerifyOrQuit(clone->GetLength() == sizeof(kPayload));
            VerifyOrQuit(clone->Compare(0, kPayload));

            SuccessOrQuit(clone->Append(footer));
            SuccessOrQuit(socket.CloneMessageWithout<Footer>(*clone, clone));
            VerifyOrQuit(clone != nullptr);
            VerifyOrQuit(clone->GetLength() == sizeof(kPayload));
            VerifyOrQuit(clone->Compare(0, kPayload));

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
            {
                MessageQueue poolExhaustionQueue;

                SuccessOrQuit(socket.CloneMessage(*message, clone));

                ExhaustMessagePool(*instance, poolExhaustionQueue);

                // Cloning into a non-aliased `OwnedPtr` frees its existing buffer first.
                SuccessOrQuit(socket.CloneMessage(*message, clone));
                VerifyOrQuit(clone != nullptr);
                VerifyOrQuit(clone->GetLength() == sizeof(kPayload) + sizeof(footer));
                VerifyOrQuit(clone->Compare(0, kPayload));

                clone.Free();
                ExhaustMessagePool(*instance, poolExhaustionQueue);

                VerifyOrQuit(socket.CloneMessage(*message, clone) == kErrorNoBufs);
                VerifyOrQuit(clone == nullptr);

                VerifyOrQuit(socket.CloneMessageWithoutFooter(*message, sizeof(footer), clone) == kErrorNoBufs);
                VerifyOrQuit(clone == nullptr);

                VerifyOrQuit(socket.CloneMessageWithout<Footer>(*message, clone) == kErrorNoBufs);
                VerifyOrQuit(clone == nullptr);

                // Re-allocating into a non-null `OwnedPtr` frees its existing buffer first.
                SuccessOrQuit(socket.NewMessage(message));
                VerifyOrQuit(message != nullptr);
                VerifyOrQuit(message->GetReserved() == ReservedHeaderSize::kUdpMessage);
                VerifyOrQuit(message->GetPriority() == Message::kPriorityNormal);
                VerifyOrQuit(message->IsLinkSecurityEnabled());

                ExhaustMessagePool(*instance, poolExhaustionQueue);

                SuccessOrQuit(socket.NewMessage(settings, message));
                VerifyOrQuit(message != nullptr);
                VerifyOrQuit(message->GetReserved() == ReservedHeaderSize::kUdpMessage);
                VerifyOrQuit(message->GetPriority() == Message::kPriorityHigh);
                VerifyOrQuit(!message->IsLinkSecurityEnabled());

                ExhaustMessagePool(*instance, poolExhaustionQueue);

                SuccessOrQuit(socket.NewNetPriorityMessage(message));
                VerifyOrQuit(message != nullptr);
                VerifyOrQuit(message->GetReserved() == ReservedHeaderSize::kUdpMessage);
                VerifyOrQuit(message->GetPriority() == Message::kPriorityNet);
                VerifyOrQuit(message->IsLinkSecurityEnabled());

                ExhaustMessagePool(*instance, poolExhaustionQueue);

                // Self-aliased cloning on OOM frees the existing message and sets the pointer to null.
                VerifyOrQuit(socket.CloneMessage(*message, message) == kErrorNoBufs);
                VerifyOrQuit(message == nullptr);

                ExhaustMessagePool(*instance, poolExhaustionQueue);

                VerifyOrQuit(socket.NewMessage(message) == kErrorNoBufs);
                VerifyOrQuit(message == nullptr);

                VerifyOrQuit(socket.NewMessage(settings, message) == kErrorNoBufs);
                VerifyOrQuit(message == nullptr);

                VerifyOrQuit(socket.NewNetPriorityMessage(message) == kErrorNoBufs);
                VerifyOrQuit(message == nullptr);

                poolExhaustionQueue.DequeueAndFreeAll();
            }
#endif // !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT

            message.Free();
            clone.Free();

            SuccessOrQuit(socket.Open(Ip6::kNetifThreadInternal));
            SuccessOrQuit(socket.Bind(kTestPort));

            SuccessOrQuit(socket.NewMessage(message));
            SuccessOrQuit(message->Append(kPayload));
            VerifyOrQuit(socket.SendTo(message.PassOwnership(), messageInfo) == kErrorInvalidArgs);
            VerifyOrQuit(message == nullptr);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
            VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
#endif

            ClearAllBytes(netifAddress);
            SuccessOrQuit(AsCoreType(&netifAddress.mAddress).FromString("2001:db8::1"));
            netifAddress.mPrefixLength = OT_IP6_PREFIX_BITSIZE;
            netifAddress.mPreferred    = true;
            netifAddress.mValid        = true;
            SuccessOrQuit(otIp6AddUnicastAddress(instance, &netifAddress));

            SuccessOrQuit(socket.NewMessage(message));
            SuccessOrQuit(message->Append(kPayload));
            messageInfo.SetSockAddr(AsCoreType(&netifAddress.mAddress));
            messageInfo.SetPeerAddr(AsCoreType(&netifAddress.mAddress));
            messageInfo.SetPeerPort(kTestPort);

            SuccessOrQuit(socket.SendTo(message.PassOwnership(), messageInfo));
            VerifyOrQuit(message == nullptr);

            while (otTaskletsArePending(instance))
            {
                otTaskletsProcess(instance);
            }

            VerifyOrQuit(rxContext.mCount == 1);

            SuccessOrQuit(socket.Close());
        }

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
#endif

        testFreeInstance(instance);
    }

    static void TestIp6SendOwnedPtr(void)
    {
        static constexpr uint16_t kTestPort   = 12345;
        static constexpr uint16_t kTestIcmpId = 0x1234;
        static const uint8_t      kPayload[]  = {0xca, 0xfe, 0xba, 0xbe, 0x55, 0x66, 0x77, 0x88};

        Instance      *instance;
        otNetifAddress netifAddress;
        UdpRxContext   udpRxContext  = {kPayload, sizeof(kPayload), 0};
        IcmpRxContext  icmpRxContext = {kPayload, sizeof(kPayload), kTestIcmpId, 0, 0};
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        uint16_t initialFreeBuffers;
#endif

        printf("TestIp6SendOwnedPtr()\n");

        instance = static_cast<Instance *>(testInitInstance());
        VerifyOrQuit(instance != nullptr);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        initialFreeBuffers = instance->Get<MessagePool>().GetFreeBufferCount();
#endif

        {
            Ip6::Udp::Socket   socket(*instance, HandleTestUdpReceive, &udpRxContext);
            Ip6::Icmp::Handler icmpHandler(HandleTestIcmpReceive, &icmpRxContext);
            OwnedPtr<Message>  message;
            Ip6::MessageInfo   messageInfo;
            Ip6::Header        ip6Header;
            Ip6::UdpHeader     udpHeader;

            ClearAllBytes(netifAddress);
            SuccessOrQuit(AsCoreType(&netifAddress.mAddress).FromString("2001:db8::1"));
            netifAddress.mPrefixLength = OT_IP6_PREFIX_BITSIZE;
            netifAddress.mPreferred    = true;
            netifAddress.mValid        = true;

            messageInfo.SetPeerAddr(AsCoreType(&netifAddress.mAddress));

            SuccessOrQuit(instance->Get<Ip6::Ip6>().NewMessage(message));
            VerifyOrQuit(message != nullptr);
            VerifyOrQuit(message->GetReserved() == ReservedHeaderSize::kIp6Message);
            SuccessOrQuit(message->Append(kPayload));
            VerifyOrQuit(instance->Get<Ip6::Ip6>().SendDatagram(message.PassOwnership(), messageInfo,
                                                                Ip6::kProtoNone) == kErrorInvalidSourceAddress);
            VerifyOrQuit(message == nullptr);

            SuccessOrQuit(instance->Get<Ip6::Icmp>().NewMessage(message));
            VerifyOrQuit(message != nullptr);
            VerifyOrQuit(message->GetReserved() == ReservedHeaderSize::kIcmp6Message);
            SuccessOrQuit(message->Append(kPayload));
            VerifyOrQuit(instance->Get<Ip6::Icmp>().SendEchoRequest(message.PassOwnership(), messageInfo,
                                                                    kTestIcmpId) == kErrorInvalidSourceAddress);
            VerifyOrQuit(message == nullptr);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
            VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
#endif

            SuccessOrQuit(otIp6AddUnicastAddress(instance, &netifAddress));
            SuccessOrQuit(socket.Open(Ip6::kNetifThreadInternal));
            SuccessOrQuit(socket.Bind(kTestPort));
            SuccessOrQuit(instance->Get<Ip6::Icmp>().RegisterHandler(icmpHandler));

            messageInfo.SetSockAddr(AsCoreType(&netifAddress.mAddress));
            messageInfo.SetSockPort(kTestPort);
            messageInfo.SetPeerPort(Dns::kMdnsPort);

            SuccessOrQuit(instance->Get<Ip6::Udp>().NewMessage(message));
            VerifyOrQuit(message != nullptr);
            VerifyOrQuit(message->GetReserved() == ReservedHeaderSize::kUdpMessage);
            SuccessOrQuit(message->Append(kPayload));
            VerifyOrQuit(instance->Get<Ip6::Udp>().SendDatagram(message.PassOwnership(), messageInfo) == kErrorDrop);
            VerifyOrQuit(message == nullptr);

            udpHeader.SetSourcePort(kTestPort);
            udpHeader.SetDestinationPort(Dns::kMdnsPort);
            udpHeader.SetLength(sizeof(udpHeader) + sizeof(kPayload));
            udpHeader.SetChecksum(0);

            SuccessOrQuit(instance->Get<Ip6::Ip6>().NewMessage(message));
            SuccessOrQuit(message->Append(udpHeader));
            SuccessOrQuit(message->Append(kPayload));
            VerifyOrQuit(instance->Get<Ip6::Ip6>().SendDatagram(message.PassOwnership(), messageInfo, Ip6::kProtoUdp) ==
                         kErrorDrop);
            VerifyOrQuit(message == nullptr);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
            VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
#endif

#if !OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE
            SuccessOrQuit(instance->Get<Ip6::Ip6>().NewMessage(message));
            SuccessOrQuit(message->SetLength(Ip6::kMaxDatagramLength));
            SuccessOrQuit(
                instance->Get<Ip6::Ip6>().SendDatagram(message.PassOwnership(), messageInfo, Ip6::kProtoNone));
            VerifyOrQuit(message == nullptr);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
            VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
#endif
#elif !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
            {
                MessageQueue poolExhaustionQueue;

                SuccessOrQuit(instance->Get<Ip6::Ip6>().NewMessage(message));
                SuccessOrQuit(message->SetLength(Ip6::kMaxDatagramLength));
                ExhaustMessagePool(*instance, poolExhaustionQueue);

                VerifyOrQuit(instance->Get<Ip6::Ip6>().SendDatagram(message.PassOwnership(), messageInfo,
                                                                    Ip6::kProtoNone) == kErrorNoBufs);
                VerifyOrQuit(message == nullptr);

                poolExhaustionQueue.DequeueAndFreeAll();
                VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
            }
#endif // !OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE

            messageInfo.SetPeerPort(kTestPort);
            udpHeader.SetDestinationPort(kTestPort);

            SuccessOrQuit(instance->Get<Ip6::Ip6>().NewMessage(message));
            SuccessOrQuit(message->Append(udpHeader));
            SuccessOrQuit(message->Append(kPayload));
            SuccessOrQuit(instance->Get<Ip6::Ip6>().SendDatagram(message.PassOwnership(), messageInfo, Ip6::kProtoUdp));
            VerifyOrQuit(message == nullptr);

            SuccessOrQuit(instance->Get<Ip6::Udp>().NewMessage(message));
            SuccessOrQuit(message->Append(kPayload));
            SuccessOrQuit(instance->Get<Ip6::Udp>().SendDatagram(message.PassOwnership(), messageInfo));
            VerifyOrQuit(message == nullptr);

            SuccessOrQuit(instance->Get<Ip6::Icmp>().NewMessage(message));
            SuccessOrQuit(message->Append(kPayload));
            SuccessOrQuit(
                instance->Get<Ip6::Icmp>().SendEchoRequest(message.PassOwnership(), messageInfo, kTestIcmpId));
            VerifyOrQuit(message == nullptr);

            while (otTaskletsArePending(instance))
            {
                otTaskletsProcess(instance);
            }

            VerifyOrQuit(udpRxContext.mCount == 2);
            VerifyOrQuit(icmpRxContext.mRequestCount == 1);
            VerifyOrQuit(icmpRxContext.mReplyCount == 1);

            SuccessOrQuit(instance->Get<Ip6::Ip6>().NewMessage(message));
            message->SetOrigin(Message::kOriginThreadNetif);
            VerifyOrQuit(instance->Get<Ip6::Ip6>().SendRaw(message.PassOwnership()) == kErrorInvalidArgs);
            VerifyOrQuit(message == nullptr);

            SuccessOrQuit(instance->Get<Ip6::Ip6>().NewMessage(message));
            VerifyOrQuit(instance->Get<Ip6::Ip6>().SendRaw(message.PassOwnership()) == kErrorParse);
            VerifyOrQuit(message == nullptr);

            SuccessOrQuit(instance->Get<Ip6::Ip6>().NewMessage(message));
            VerifyOrQuit(instance->Get<Ip6::Ip6>().HandleDatagram(message.PassOwnership(), /* aIsReassembled */ false,
                                                                  /* aRecursionDepth */ 5) == kErrorDrop);
            VerifyOrQuit(message == nullptr);

            SuccessOrQuit(instance->Get<Ip6::Ip6>().NewMessage(message));
            VerifyOrQuit(instance->Get<Ip6::Ip6>().HandleDatagram(message.PassOwnership()) == kErrorParse);
            VerifyOrQuit(message == nullptr);

#if OPENTHREAD_CONFIG_IP6_TESTING_API_ENABLE
            SuccessOrQuit(instance->Get<Ip6::Ip6>().NewMessage(message));
            VerifyOrQuit(instance->Get<Ip6::Ip6>().HandleDatagramWithoutRxHook(message.PassOwnership()) == kErrorParse);
            VerifyOrQuit(message == nullptr);
#endif

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
            VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
#endif

            ip6Header.Clear();
            ip6Header.InitVersionTrafficClassFlow();
            ip6Header.SetPayloadLength(sizeof(udpHeader) + sizeof(kPayload));
            ip6Header.SetNextHeader(Ip6::kProtoUdp);
            ip6Header.SetHopLimit(64);
            ip6Header.SetSource(AsCoreType(&netifAddress.mAddress));
            ip6Header.SetDestination(AsCoreType(&netifAddress.mAddress));

            SuccessOrQuit(instance->Get<Ip6::Ip6>().NewMessage(message));
            SuccessOrQuit(message->Append(ip6Header));
            SuccessOrQuit(message->Append(udpHeader));
            SuccessOrQuit(message->Append(kPayload));
            message->SetOffset(sizeof(ip6Header));
            Checksum::UpdateMessageChecksum(*message, ip6Header.GetSource(), ip6Header.GetDestination(),
                                            Ip6::kProtoUdp);
            message->SetOffset(0);
            SuccessOrQuit(instance->Get<Ip6::Ip6>().SendRaw(message.PassOwnership()));
            VerifyOrQuit(message == nullptr);
            VerifyOrQuit(udpRxContext.mCount == 3);

            SuccessOrQuit(instance->Get<Ip6::Ip6>().NewMessage(message));
            SuccessOrQuit(message->Append(ip6Header));
            SuccessOrQuit(message->Append(udpHeader));
            SuccessOrQuit(message->Append(kPayload));
            message->SetOffset(sizeof(ip6Header));
            Checksum::UpdateMessageChecksum(*message, ip6Header.GetSource(), ip6Header.GetDestination(),
                                            Ip6::kProtoUdp);
            message->SetOffset(0);
            SuccessOrQuit(instance->Get<Ip6::Ip6>().HandleDatagram(message.PassOwnership()));
            VerifyOrQuit(message == nullptr);
            VerifyOrQuit(udpRxContext.mCount == 4);

#if OPENTHREAD_CONFIG_IP6_TESTING_API_ENABLE
            SuccessOrQuit(instance->Get<Ip6::Ip6>().NewMessage(message));
            SuccessOrQuit(message->Append(ip6Header));
            SuccessOrQuit(message->Append(udpHeader));
            SuccessOrQuit(message->Append(kPayload));
            message->SetOffset(sizeof(ip6Header));
            Checksum::UpdateMessageChecksum(*message, ip6Header.GetSource(), ip6Header.GetDestination(),
                                            Ip6::kProtoUdp);
            message->SetOffset(0);
            SuccessOrQuit(instance->Get<Ip6::Ip6>().HandleDatagramWithoutRxHook(message.PassOwnership()));
            VerifyOrQuit(message == nullptr);
            VerifyOrQuit(udpRxContext.mCount == 5);
#endif

            SuccessOrQuit(instance->Get<Ip6::Icmp>().UnregisterHandler(icmpHandler));
            SuccessOrQuit(socket.Close());
        }

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
#endif

        testFreeInstance(instance);
    }

private:
    struct UdpRxContext
    {
        const uint8_t *mPayload;
        uint16_t       mLength;
        uint16_t       mCount;
    };

    struct IcmpRxContext
    {
        const uint8_t *mPayload;
        uint16_t       mLength;
        uint16_t       mId;
        uint16_t       mRequestCount;
        uint16_t       mReplyCount;
    };

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
    static void ExhaustMessagePool(Instance &aInstance, MessageQueue &aQueue)
    {
        OwnedPtr<Message> message;

        while (aInstance.Get<MessagePool>().Allocate(Message::kTypeOther, message) == kErrorNone)
        {
            aQueue.Enqueue(message.PassOwnership());
        }

        VerifyOrQuit(aInstance.Get<MessagePool>().GetFreeBufferCount() == 0);
    }
#endif

    static void HandleTestUdpReceive(void *aContext, otMessage *aMessage, const otMessageInfo *aMessageInfo)
    {
        OT_UNUSED_VARIABLE(aMessageInfo);

        UdpRxContext *context = static_cast<UdpRxContext *>(aContext);

        VerifyOrQuit(AsCoreType(aMessage).GetLength() == context->mLength);
        VerifyOrQuit(AsCoreType(aMessage).CompareBytes(0, context->mPayload, context->mLength));
        context->mCount++;
    }

    static void HandleTestIcmpReceive(void                *aContext,
                                      otMessage           *aMessage,
                                      const otMessageInfo *aMessageInfo,
                                      const otIcmp6Header *aIcmpHeader)
    {
        OT_UNUSED_VARIABLE(aMessageInfo);

        IcmpRxContext          *context = static_cast<IcmpRxContext *>(aContext);
        const Message          &message = AsCoreType(aMessage);
        const Ip6::Icmp6Header &header  = AsCoreType(aIcmpHeader);

        VerifyOrQuit(header.GetId() == context->mId);
        VerifyOrQuit(message.DetermineLengthAfterOffset() == context->mLength);
        VerifyOrQuit(message.CompareBytes(message.GetOffset(), context->mPayload, context->mLength));

        switch (header.GetType())
        {
        case Ip6::Icmp6Header::kTypeEchoRequest:
            context->mRequestCount++;
            break;
        case Ip6::Icmp6Header::kTypeEchoReply:
            context->mReplyCount++;
            break;
        default:
            VerifyOrQuit(false);
        }
    }
};

void TestNewMessageFromData(void)
{
    static const uint8_t kPayload[] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70, 0x80};

    struct Datagram
    {
        Ip6::Header mHeader;
        uint8_t     mPayload[sizeof(kPayload)];
    };

    static_assert(sizeof(Datagram) == sizeof(Ip6::Header) + sizeof(kPayload), "Datagram must have no padding");

    Instance *instance;
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
    uint16_t initialFreeBuffers;
#endif

    printf("TestNewMessageFromData()\n");

    instance = static_cast<Instance *>(testInitInstance());
    VerifyOrQuit(instance != nullptr);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
    initialFreeBuffers = instance->Get<MessagePool>().GetFreeBufferCount();
#endif

    {
        Datagram          datagram;
        OwnedPtr<Message> message;
        const uint8_t    *datagramBytes = reinterpret_cast<const uint8_t *>(&datagram);
        otMessage        *rawMessage;
        otMessageSettings otSettings;

        ClearAllBytes(datagram);
        datagram.mHeader.InitVersionTrafficClassFlow();
        datagram.mHeader.SetPayloadLength(sizeof(kPayload));
        datagram.mHeader.SetNextHeader(Ip6::kProtoNone);
        datagram.mHeader.SetHopLimit(Ip6::kDefaultHopLimit);
        SuccessOrQuit(datagram.mHeader.GetSource().FromString("2001:db8::1"));
        SuccessOrQuit(datagram.mHeader.GetDestination().FromString("2001:db8::2"));

        memcpy(datagram.mPayload, kPayload, sizeof(kPayload));

        message = instance->Get<Ip6::Ip6>().NewMessageFromData(datagramBytes, sizeof(datagram),
                                                               Message::Settings::GetDefault());
        VerifyOrQuit(message != nullptr);
        VerifyOrQuit(message->GetType() == Message::kTypeIp6);
        VerifyOrQuit(message->GetOffset() == 0);
        VerifyOrQuit(message->GetLength() == sizeof(datagram));
        VerifyOrQuit(message->CompareBytes(0, datagramBytes, sizeof(datagram)));
        VerifyOrQuit(message->GetPriority() == Message::kPriorityNormal);
        VerifyOrQuit(message->IsLinkSecurityEnabled());

        datagram.mHeader.SetDscp(Ip6::kDscpCs4);
        message = instance->Get<Ip6::Ip6>().NewMessageFromData(
            datagramBytes, sizeof(datagram), Message::Settings(kNoLinkSecurity, Message::kPriorityLow));
        VerifyOrQuit(message != nullptr);
        VerifyOrQuit(message->GetType() == Message::kTypeIp6);
        VerifyOrQuit(message->GetLength() == sizeof(datagram));
        VerifyOrQuit(message->CompareBytes(0, datagramBytes, sizeof(datagram)));
        VerifyOrQuit(message->GetPriority() == Message::kPriorityHigh);
        VerifyOrQuit(!message->IsLinkSecurityEnabled());

        datagram.mHeader.SetDscp(Ip6::kDscpCs1);
        message = instance->Get<Ip6::Ip6>().NewMessageFromData(
            datagramBytes, sizeof(datagram), Message::Settings(kWithLinkSecurity, Message::kPriorityHigh));
        VerifyOrQuit(message != nullptr);
        VerifyOrQuit(message->GetPriority() == Message::kPriorityLow);
        VerifyOrQuit(message->IsLinkSecurityEnabled());

        datagram.mHeader.SetDscp(Ip6::kDscpCs0);
        datagram.mHeader.SetPayloadLength(0);
        message = instance->Get<Ip6::Ip6>().NewMessageFromData(datagramBytes, sizeof(Ip6::Header),
                                                               Message::Settings::GetDefault());
        VerifyOrQuit(message != nullptr);
        VerifyOrQuit(message->GetLength() == sizeof(Ip6::Header));
        VerifyOrQuit(message->CompareBytes(0, datagramBytes, sizeof(Ip6::Header)));

        message.Free();

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
#endif

        datagram.mHeader.SetPayloadLength(sizeof(kPayload));

        message = instance->Get<Ip6::Ip6>().NewMessageFromData(nullptr, 0, Message::Settings::GetDefault());
        VerifyOrQuit(message == nullptr);

        message =
            instance->Get<Ip6::Ip6>().NewMessageFromData(nullptr, sizeof(datagram), Message::Settings::GetDefault());
        VerifyOrQuit(message == nullptr);

        message = instance->Get<Ip6::Ip6>().NewMessageFromData(datagramBytes, 0, Message::Settings::GetDefault());
        VerifyOrQuit(message == nullptr);

        message = instance->Get<Ip6::Ip6>().NewMessageFromData(datagramBytes, sizeof(Ip6::Header) - 1,
                                                               Message::Settings::GetDefault());
        VerifyOrQuit(message == nullptr);

        datagram.mHeader.SetPayloadLength(sizeof(kPayload) - 1);
        message = instance->Get<Ip6::Ip6>().NewMessageFromData(datagramBytes, sizeof(datagram),
                                                               Message::Settings::GetDefault());
        VerifyOrQuit(message == nullptr);

        datagram.mHeader.SetPayloadLength(sizeof(kPayload) + 1);
        message = instance->Get<Ip6::Ip6>().NewMessageFromData(datagramBytes, sizeof(datagram),
                                                               Message::Settings::GetDefault());
        VerifyOrQuit(message == nullptr);

        datagram.mHeader.SetPayloadLength(0xffff);
        message = instance->Get<Ip6::Ip6>().NewMessageFromData(datagramBytes, sizeof(datagram),
                                                               Message::Settings::GetDefault());
        VerifyOrQuit(message == nullptr);

        datagram.mHeader.SetPayloadLength(sizeof(kPayload));
        datagram.mHeader.SetVerionTrafficClassFlow(0x40000000);
        message = instance->Get<Ip6::Ip6>().NewMessageFromData(datagramBytes, sizeof(datagram),
                                                               Message::Settings::GetDefault());
        VerifyOrQuit(message == nullptr);

        datagram.mHeader.InitVersionTrafficClassFlow();

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);

        {
            static constexpr uint16_t kLargePayloadLength = Ip6::kMaxDatagramLength - sizeof(Ip6::Header);

            struct LargeDatagram
            {
                Ip6::Header mHeader;
                uint8_t     mPayload[kLargePayloadLength];
            };

            static_assert(sizeof(LargeDatagram) == Ip6::kMaxDatagramLength, "LargeDatagram must have no padding");

            LargeDatagram     largeDatagram;
            const uint8_t    *largeDatagramBytes = reinterpret_cast<const uint8_t *>(&largeDatagram);
            MessageQueue      poolExhaustionQueue;
            OwnedPtr<Message> temp;

            ClearAllBytes(largeDatagram);
            largeDatagram.mHeader = datagram.mHeader;
            largeDatagram.mHeader.SetPayloadLength(kLargePayloadLength);

            for (uint16_t i = 0; i < kLargePayloadLength; i++)
            {
                largeDatagram.mPayload[i] = static_cast<uint8_t>(i);
            }

            while (instance->Get<MessagePool>().Allocate(Message::kTypeOther, temp) == kErrorNone)
            {
                poolExhaustionQueue.Enqueue(temp.PassOwnership());
            }

            VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == 0);

            message = instance->Get<Ip6::Ip6>().NewMessageFromData(datagramBytes, sizeof(datagram),
                                                                   Message::Settings::GetDefault());
            VerifyOrQuit(message == nullptr);
            VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == 0);

            if constexpr (sizeof(largeDatagram) > Buffer::kSize)
            {
                VerifyOrQuit(poolExhaustionQueue.GetHead() != nullptr);
                poolExhaustionQueue.DequeueAndFree(*poolExhaustionQueue.GetHead());
                VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == 1);

                message = instance->Get<Ip6::Ip6>().NewMessageFromData(largeDatagramBytes, sizeof(largeDatagram),
                                                                       Message::Settings::GetDefault());
                VerifyOrQuit(message == nullptr);
                VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == 1);
            }

            if constexpr (sizeof(largeDatagram) > Buffer::kSize * 2)
            {
                VerifyOrQuit(poolExhaustionQueue.GetHead() != nullptr);
                poolExhaustionQueue.DequeueAndFree(*poolExhaustionQueue.GetHead());
                VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == 2);

                message = instance->Get<Ip6::Ip6>().NewMessageFromData(largeDatagramBytes, sizeof(largeDatagram),
                                                                       Message::Settings::GetDefault());
                VerifyOrQuit(message == nullptr);
                VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == 2);
            }

            poolExhaustionQueue.DequeueAndFreeAll();
            VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);

            message = instance->Get<Ip6::Ip6>().NewMessageFromData(largeDatagramBytes, sizeof(largeDatagram),
                                                                   Message::Settings::GetDefault());
            VerifyOrQuit(message != nullptr);
            VerifyOrQuit(message->GetLength() == sizeof(largeDatagram));
            VerifyOrQuit(message->CompareBytes(0, largeDatagramBytes, sizeof(largeDatagram)));
            message.Free();
            VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
        }
#endif // !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT

        datagram.mHeader.SetDscp(Ip6::kDscpCs4);

        rawMessage = otIp6NewMessageFromBuffer(instance, datagramBytes, sizeof(datagram), nullptr);
        VerifyOrQuit(rawMessage != nullptr);
        VerifyOrQuit(AsCoreType(rawMessage).GetType() == Message::kTypeIp6);
        VerifyOrQuit(AsCoreType(rawMessage).GetLength() == sizeof(datagram));
        VerifyOrQuit(AsCoreType(rawMessage).CompareBytes(0, datagramBytes, sizeof(datagram)));
        VerifyOrQuit(AsCoreType(rawMessage).GetPriority() == Message::kPriorityHigh);
        VerifyOrQuit(AsCoreType(rawMessage).IsLinkSecurityEnabled());
        otMessageFree(rawMessage);

        otSettings.mLinkSecurityEnabled = false;
        otSettings.mPriority            = OT_MESSAGE_PRIORITY_LOW;
        rawMessage = otIp6NewMessageFromBuffer(instance, datagramBytes, sizeof(datagram), &otSettings);
        VerifyOrQuit(rawMessage != nullptr);
        VerifyOrQuit(AsCoreType(rawMessage).GetPriority() == Message::kPriorityHigh);
        VerifyOrQuit(!AsCoreType(rawMessage).IsLinkSecurityEnabled());
        otMessageFree(rawMessage);

        VerifyOrQuit(otIp6NewMessageFromBuffer(instance, nullptr, 0, nullptr) == nullptr);
    }

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
    VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
#endif

    testFreeInstance(instance);
}

} // namespace ot

int main(void)
{
    ot::UnitTester::TestUdpSocketOwnedPtr();
    ot::UnitTester::TestIp6SendOwnedPtr();
    ot::TestNewMessageFromData();

    printf("All tests passed\n");
    return 0;
}
