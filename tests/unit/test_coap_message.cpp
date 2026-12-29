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

#include "instance/instance.hpp"

#include "test_platform.h"
#include "test_util.hpp"

namespace ot {

class UnitTester
{
public:
    static void TestCoapMessage(void)
    {
        Instance                          *instance;
        OwnedPtr<Message>                  rawMessage;
        Coap::Message                     *message;
        Coap::HeaderInfo                   headerInfo;
        Coap::Token                        readToken;
        Coap::Token                        token;
        Coap::Option::Iterator             iterator;
        uint8_t                            tokenLength;
        uint16_t                           length;
        Ip6::MessageInfo                   messageInfo;
        Coap::Message::UriPathStringBuffer uriBuffer;

        printf("TestCoapMessage()\n");

        instance = static_cast<Instance *>(testInitInstance());
        VerifyOrQuit(instance != nullptr);

        SuccessOrQuit(instance->Get<MessagePool>().Allocate(Message::kTypeOther, rawMessage));
        message = AsCoapMessagePtr(rawMessage.Get());

        //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

        SuccessOrQuit(message->Init(Coap::kTypeNonConfirmable, Coap::kCodePut));

        SuccessOrQuit(message->ParseHeaderInfo(headerInfo));
        VerifyOrQuit(headerInfo.GetType() == Coap::kTypeNonConfirmable);
        VerifyOrQuit(headerInfo.GetCode() == Coap::kCodePut);
        VerifyOrQuit(headerInfo.GetMessageId() == 0);
        VerifyOrQuit(headerInfo.GetToken().GetLength() == 0);

        VerifyOrQuit(message->ReadType() == Coap::kTypeNonConfirmable);
        VerifyOrQuit(message->ReadCode() == Coap::kCodePut);
        VerifyOrQuit(message->ReadMessageId() == 0);

        SuccessOrQuit(message->ReadTokenLength(tokenLength));
        VerifyOrQuit(tokenLength == 0);

        SuccessOrQuit(message->ReadToken(readToken));
        VerifyOrQuit(readToken.GetLength() == 0);

        SuccessOrQuit(iterator.Init(*message));
        VerifyOrQuit(iterator.IsDone());
        VerifyOrQuit(!iterator.HasPayloadMarker());
        VerifyOrQuit(iterator.GetPayloadMessageOffset() == message->GetLength());

        {
            Coap::Msg msg(*message, messageInfo);

            SuccessOrQuit(msg.ParseHeaderAndOptions(Coap::Msg::kRemovePayloadMarkerIfNoPayload));

            VerifyOrQuit(msg.GetType() == Coap::kTypeNonConfirmable);
            VerifyOrQuit(msg.GetCode() == Coap::kCodePut);
            VerifyOrQuit(msg.GetMessageId() == 0);
            VerifyOrQuit(msg.GetToken().GetLength() == 0);

            VerifyOrQuit(msg.mMessage.GetOffset() == msg.mMessage.GetLength());
        }

        // AppendPayloadMaker

        SuccessOrQuit(message->AppendPayloadMarker());
        VerifyOrQuit(message->GetOffset() == message->GetLength());

        SuccessOrQuit(iterator.Init(*message));
        VerifyOrQuit(iterator.IsDone());
        VerifyOrQuit(iterator.HasPayloadMarker());
        VerifyOrQuit(iterator.GetPayloadMessageOffset() == message->GetLength());

        {
            Coap::Msg msg(*message, messageInfo);

            VerifyOrQuit(msg.ParseHeaderAndOptions(Coap::Msg::kRejectIfNoPayloadWithPayloadMarker) != kErrorNone);
        }

        // AppendPayloadMaker again should not make any changes

        length = message->GetLength();
        SuccessOrQuit(message->AppendPayloadMarker());
        VerifyOrQuit(message->GetLength() == length);
        VerifyOrQuit(message->GetOffset() == length);

        // Ensure payload marker is removed since we have no payload

        {
            Coap::Msg msg(*message, messageInfo);

            SuccessOrQuit(msg.ParseHeaderAndOptions(Coap::Msg::kRemovePayloadMarkerIfNoPayload));

            VerifyOrQuit(msg.GetType() == Coap::kTypeNonConfirmable);
            VerifyOrQuit(msg.GetCode() == Coap::kCodePut);
            VerifyOrQuit(msg.GetMessageId() == 0);
            VerifyOrQuit(msg.GetToken().GetLength() == 0);

            VerifyOrQuit(msg.mMessage.GetOffset() == msg.mMessage.GetLength());
        }

        SuccessOrQuit(iterator.Init(*message));
        VerifyOrQuit(iterator.IsDone());
        VerifyOrQuit(!iterator.HasPayloadMarker());
        VerifyOrQuit(iterator.GetPayloadMessageOffset() == message->GetLength());

        SuccessOrQuit(message->Append<uint8_t>(0xaa));
        VerifyOrQuit(iterator.Init(*message) != kErrorNone);

        //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

        SuccessOrQuit(message->Init(Coap::kTypeConfirmable, Coap::kCodePost, 0x1234));

        SuccessOrQuit(message->ParseHeaderInfo(headerInfo));
        VerifyOrQuit(headerInfo.GetType() == Coap::kTypeConfirmable);
        VerifyOrQuit(headerInfo.GetCode() == Coap::kCodePost);
        VerifyOrQuit(headerInfo.GetMessageId() == 0x1234);
        VerifyOrQuit(headerInfo.GetToken().GetLength() == 0);

        VerifyOrQuit(message->ReadType() == Coap::kTypeConfirmable);
        VerifyOrQuit(message->ReadCode() == Coap::kCodePost);
        VerifyOrQuit(message->ReadMessageId() == 0x1234);

        SuccessOrQuit(message->ReadTokenLength(tokenLength));
        VerifyOrQuit(tokenLength == 0);

        SuccessOrQuit(message->ReadToken(readToken));
        VerifyOrQuit(readToken.GetLength() == 0);

        SuccessOrQuit(iterator.Init(*message));
        VerifyOrQuit(iterator.IsDone());
        VerifyOrQuit(!iterator.HasPayloadMarker());
        VerifyOrQuit(iterator.GetPayloadMessageOffset() == message->GetLength());

        {
            Coap::Msg msg(*message, messageInfo);

            SuccessOrQuit(msg.ParseHeaderAndOptions(Coap::Msg::kRemovePayloadMarkerIfNoPayload));

            VerifyOrQuit(msg.GetType() == Coap::kTypeConfirmable);
            VerifyOrQuit(msg.GetCode() == Coap::kCodePost);
            VerifyOrQuit(msg.GetMessageId() == 0x1234);
            VerifyOrQuit(msg.GetToken().GetLength() == 0);

            VerifyOrQuit(msg.mMessage.GetOffset() == msg.mMessage.GetLength());
        }

        // Write Token

        token.mLength = 2;
        token.m8[0]   = 0x11;
        token.m8[1]   = 0x22;

        SuccessOrQuit(message->WriteToken(token));

        SuccessOrQuit(message->ParseHeaderInfo(headerInfo));
        VerifyOrQuit(headerInfo.GetType() == Coap::kTypeConfirmable);
        VerifyOrQuit(headerInfo.GetCode() == Coap::kCodePost);
        VerifyOrQuit(headerInfo.GetMessageId() == 0x1234);
        VerifyOrQuit(headerInfo.GetToken().GetLength() == 2);

        SuccessOrQuit(message->ReadToken(readToken));
        VerifyOrQuit(readToken.GetLength() == 2);
        VerifyOrQuit(readToken == token);

        SuccessOrQuit(iterator.Init(*message));
        VerifyOrQuit(iterator.IsDone());
        VerifyOrQuit(!iterator.HasPayloadMarker());
        VerifyOrQuit(iterator.GetPayloadMessageOffset() == message->GetLength());

        {
            Coap::Msg msg(*message, messageInfo);

            SuccessOrQuit(msg.ParseHeaderAndOptions(Coap::Msg::kRemovePayloadMarkerIfNoPayload));

            VerifyOrQuit(msg.GetType() == Coap::kTypeConfirmable);
            VerifyOrQuit(msg.GetCode() == Coap::kCodePost);
            VerifyOrQuit(msg.GetMessageId() == 0x1234);
            VerifyOrQuit(msg.GetToken().GetLength() == 2);
            VerifyOrQuit(msg.GetToken() == token);

            VerifyOrQuit(msg.mMessage.GetOffset() == msg.mMessage.GetLength());
        }

        // Append URI-Path Option

        SuccessOrQuit(message->AppendUriPathOptions("uri"));

        SuccessOrQuit(message->ParseHeaderInfo(headerInfo));
        VerifyOrQuit(headerInfo.GetType() == Coap::kTypeConfirmable);
        VerifyOrQuit(headerInfo.GetCode() == Coap::kCodePost);
        VerifyOrQuit(headerInfo.GetMessageId() == 0x1234);
        VerifyOrQuit(headerInfo.GetToken().GetLength() == 2);

        SuccessOrQuit(iterator.Init(*message));

        VerifyOrQuit(!iterator.IsDone());
        VerifyOrQuit(iterator.GetOption() != nullptr);
        VerifyOrQuit(iterator.GetOption()->GetNumber() == Coap::kOptionUriPath);
        VerifyOrQuit(iterator.GetOption()->GetLength() == 3);

        SuccessOrQuit(iterator.Advance());
        VerifyOrQuit(iterator.IsDone());
        VerifyOrQuit(!iterator.HasPayloadMarker());
        VerifyOrQuit(iterator.GetPayloadMessageOffset() == message->GetLength());

        SuccessOrQuit(message->AppendPayloadMarker());

        SuccessOrQuit(iterator.Init(*message));
        VerifyOrQuit(!iterator.IsDone());
        SuccessOrQuit(iterator.Advance());
        VerifyOrQuit(iterator.IsDone());
        VerifyOrQuit(iterator.HasPayloadMarker());
        VerifyOrQuit(iterator.GetPayloadMessageOffset() == message->GetLength());

        // Append some payload after marker

        length = message->GetLength();
        SuccessOrQuit(message->Append<uint8_t>(0xef));

        SuccessOrQuit(iterator.Init(*message));
        VerifyOrQuit(!iterator.IsDone());
        SuccessOrQuit(iterator.Advance());
        VerifyOrQuit(iterator.IsDone());
        VerifyOrQuit(iterator.HasPayloadMarker());
        VerifyOrQuit(iterator.GetPayloadMessageOffset() == length);

        {
            Coap::Msg msg(*message, messageInfo);

            SuccessOrQuit(msg.ParseHeaderAndOptions(Coap::Msg::kRemovePayloadMarkerIfNoPayload));

            VerifyOrQuit(msg.GetType() == Coap::kTypeConfirmable);
            VerifyOrQuit(msg.GetCode() == Coap::kCodePost);
            VerifyOrQuit(msg.GetMessageId() == 0x1234);
            VerifyOrQuit(msg.GetToken().GetLength() == 2);
            VerifyOrQuit(msg.GetToken() == token);

            VerifyOrQuit(msg.mMessage.GetOffset() == length);
        }

        // Re-write Token

        token.mLength = 2;
        token.m8[0]   = 0x33;
        token.m8[1]   = 0x44;

        SuccessOrQuit(message->WriteToken(token));

        SuccessOrQuit(message->ParseHeaderInfo(headerInfo));
        VerifyOrQuit(headerInfo.GetType() == Coap::kTypeConfirmable);
        VerifyOrQuit(headerInfo.GetCode() == Coap::kCodePost);
        VerifyOrQuit(headerInfo.GetMessageId() == 0x1234);
        VerifyOrQuit(headerInfo.GetToken().GetLength() == 2);

        SuccessOrQuit(message->ReadToken(readToken));
        VerifyOrQuit(readToken.GetLength() == 2);
        VerifyOrQuit(readToken == token);

        {
            Coap::Msg msg(*message, messageInfo);

            SuccessOrQuit(msg.ParseHeaderAndOptions(Coap::Msg::kRemovePayloadMarkerIfNoPayload));

            VerifyOrQuit(msg.GetType() == Coap::kTypeConfirmable);
            VerifyOrQuit(msg.GetCode() == Coap::kCodePost);
            VerifyOrQuit(msg.GetMessageId() == 0x1234);
            VerifyOrQuit(msg.GetToken().GetLength() == 2);
            VerifyOrQuit(msg.GetToken() == token);

            VerifyOrQuit(msg.mMessage.GetOffset() == length);
        }

        // Re-write token - changing token length afterwards is not allowed

        token.mLength = 3;
        token.m8[2]   = 0x55;

        VerifyOrQuit(message->WriteToken(token) != kErrorNone);

        SuccessOrQuit(message->ParseHeaderInfo(headerInfo));
        VerifyOrQuit(headerInfo.GetToken().GetLength() == 2);

        token.mLength = 2;

        SuccessOrQuit(message->ReadToken(readToken));
        VerifyOrQuit(readToken.GetLength() == 2);
        VerifyOrQuit(readToken == token);

        //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

        SuccessOrQuit(message->Init(Coap::kTypeConfirmable, Coap::kCodeGet, kUriCommissionerSet));

        SuccessOrQuit(message->ParseHeaderInfo(headerInfo));
        VerifyOrQuit(headerInfo.GetType() == Coap::kTypeConfirmable);
        VerifyOrQuit(headerInfo.GetCode() == Coap::kCodeGet);
        VerifyOrQuit(headerInfo.GetMessageId() == 0);
        VerifyOrQuit(headerInfo.GetToken().GetLength() == Coap::Token::kDefaultLength);

        VerifyOrQuit(message->ReadType() == Coap::kTypeConfirmable);
        VerifyOrQuit(message->ReadCode() == Coap::kCodeGet);
        VerifyOrQuit(message->ReadMessageId() == 0);

        SuccessOrQuit(message->ReadTokenLength(tokenLength));
        VerifyOrQuit(tokenLength == Coap::Token::kDefaultLength);

        SuccessOrQuit(iterator.Init(*message));

        VerifyOrQuit(!iterator.IsDone());
        VerifyOrQuit(iterator.GetOption() != nullptr);
        VerifyOrQuit(iterator.GetOption()->GetNumber() == Coap::kOptionUriPath);

        SuccessOrQuit(iterator.Advance());
        VerifyOrQuit(!iterator.IsDone());
        VerifyOrQuit(iterator.GetOption() != nullptr);
        VerifyOrQuit(iterator.GetOption()->GetNumber() == Coap::kOptionUriPath);

        SuccessOrQuit(iterator.Advance());
        VerifyOrQuit(iterator.IsDone());
        VerifyOrQuit(!iterator.HasPayloadMarker());
        VerifyOrQuit(iterator.GetPayloadMessageOffset() == message->GetLength());

        SuccessOrQuit(message->ReadUriPathOptions(uriBuffer));
        VerifyOrQuit(StringMatch(uriBuffer, PathForUri(kUriCommissionerSet)));

        {
            Coap::Msg msg(*message, messageInfo);

            SuccessOrQuit(msg.ParseHeaderAndOptions(Coap::Msg::kRemovePayloadMarkerIfNoPayload));

            VerifyOrQuit(msg.GetType() == Coap::kTypeConfirmable);
            VerifyOrQuit(msg.GetCode() == Coap::kCodeGet);
            VerifyOrQuit(msg.GetMessageId() == 0);
            VerifyOrQuit(msg.GetToken().GetLength() == 2);

            VerifyOrQuit(msg.mMessage.GetOffset() == msg.mMessage.GetLength());
        }

        // Re-write code, type, and message ID

        message->WriteType(Coap::kTypeNonConfirmable);
        message->WriteCode(Coap::kCodePost);
        message->WriteMessageId(0x9876);

        SuccessOrQuit(message->ParseHeaderInfo(headerInfo));
        VerifyOrQuit(headerInfo.GetType() == Coap::kTypeNonConfirmable);
        VerifyOrQuit(headerInfo.GetCode() == Coap::kCodePost);
        VerifyOrQuit(headerInfo.GetMessageId() == 0x9876);

        {
            Coap::Msg msg(*message, messageInfo);

            SuccessOrQuit(msg.ParseHeaderAndOptions(Coap::Msg::kRemovePayloadMarkerIfNoPayload));

            VerifyOrQuit(msg.GetType() == Coap::kTypeNonConfirmable);
            VerifyOrQuit(msg.GetCode() == Coap::kCodePost);
            VerifyOrQuit(msg.GetMessageId() == 0x9876);
            VerifyOrQuit(msg.GetToken().GetLength() == 2);

            VerifyOrQuit(msg.mMessage.GetOffset() == msg.mMessage.GetLength());

            // Msg::UpdateType()

            msg.UpdateType(Coap::kTypeConfirmable);

            VerifyOrQuit(msg.GetType() == Coap::kTypeConfirmable);
            VerifyOrQuit(msg.GetCode() == Coap::kCodePost);
            VerifyOrQuit(msg.GetMessageId() == 0x9876);

            VerifyOrQuit(message->ReadType() == Coap::kTypeConfirmable);

            // Msg::UpdateMessageId()

            msg.UpdateMessageId(0xabcd);

            VerifyOrQuit(msg.GetType() == Coap::kTypeConfirmable);
            VerifyOrQuit(msg.GetCode() == Coap::kCodePost);
            VerifyOrQuit(msg.GetMessageId() == 0xabcd);

            VerifyOrQuit(message->ReadMessageId() == 0xabcd);
        }

        rawMessage.Free();
        testFreeInstance(instance);
    }

    static void TestCoapMessageOwnedPtr(void)
    {
        Instance *instance;
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        uint16_t initialFreeBuffers;
#endif

        printf("TestCoapMessageOwnedPtr()\n");

        instance = static_cast<Instance *>(testInitInstance());
        VerifyOrQuit(instance != nullptr);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        initialFreeBuffers = instance->Get<MessagePool>().GetFreeBufferCount();
#endif

        {
            static const uint8_t kPayload[] = {0x01, 0x02, 0x03, 0x04};

            struct Footer
            {
                uint32_t mValue;
            };

            Coap::CoapBase         &coap = instance->Get<Tmf::Agent>();
            OwnedPtr<Coap::Message> message;
            OwnedPtr<Coap::Message> clone;
            Message::Settings       settings(kNoLinkSecurity, Message::kPriorityHigh);
            Message::Settings       invalidSettings(kWithLinkSecurity,
                                                    static_cast<Message::Priority>(Message::kNumPriorities));
            Footer                  footer{0x12345678};

            SuccessOrQuit(coap.NewMessage(message));
            VerifyOrQuit(message != nullptr);
            VerifyOrQuit(message->GetReserved() == ReservedHeaderSize::kCoapMessage);
            VerifyOrQuit(message->GetPriority() == Message::kPriorityNormal);
            VerifyOrQuit(message->IsLinkSecurityEnabled());

            SuccessOrQuit(coap.NewMessage(settings, message));
            VerifyOrQuit(message != nullptr);
            VerifyOrQuit(message->GetReserved() == ReservedHeaderSize::kCoapMessage);
            VerifyOrQuit(message->GetPriority() == Message::kPriorityHigh);
            VerifyOrQuit(!message->IsLinkSecurityEnabled());

            VerifyOrQuit(coap.NewMessage(invalidSettings, message) == kErrorInvalidArgs);
            VerifyOrQuit(message == nullptr);

            SuccessOrQuit(coap.NewNetPriorityMessage(message));
            VerifyOrQuit(message != nullptr);
            VerifyOrQuit(message->GetReserved() == ReservedHeaderSize::kCoapMessage);
            VerifyOrQuit(message->GetPriority() == Message::kPriorityNet);
            VerifyOrQuit(message->IsLinkSecurityEnabled());

            SuccessOrQuit(message->Append(kPayload));
            SuccessOrQuit(message->Append(footer));

            SuccessOrQuit(coap.CloneMessage(*message, clone));
            VerifyOrQuit(clone != nullptr);
            VerifyOrQuit(clone->GetReserved() == ReservedHeaderSize::kCoapMessage);
            VerifyOrQuit(clone->GetLength() == sizeof(kPayload) + sizeof(footer));
            VerifyOrQuit(clone->Compare(0, kPayload));

            SuccessOrQuit(coap.CloneMessageWithoutFooter(*message, sizeof(footer), clone));
            VerifyOrQuit(clone != nullptr);
            VerifyOrQuit(clone->GetReserved() == ReservedHeaderSize::kCoapMessage);
            VerifyOrQuit(clone->GetLength() == sizeof(kPayload));
            VerifyOrQuit(clone->Compare(0, kPayload));

            SuccessOrQuit(coap.CloneMessageWithout<Footer>(*message, clone));
            VerifyOrQuit(clone != nullptr);
            VerifyOrQuit(clone->GetReserved() == ReservedHeaderSize::kCoapMessage);
            VerifyOrQuit(clone->GetLength() == sizeof(kPayload));
            VerifyOrQuit(clone->Compare(0, kPayload));

            SuccessOrQuit(clone->Append(footer));
            SuccessOrQuit(coap.CloneMessageWithout<Footer>(*clone, clone));
            VerifyOrQuit(clone != nullptr);
            VerifyOrQuit(clone->GetLength() == sizeof(kPayload));
            VerifyOrQuit(clone->Compare(0, kPayload));

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
            {
                MessageQueue poolExhaustionQueue;

                SuccessOrQuit(coap.CloneMessage(*message, clone));

                ExhaustMessagePool(*instance, poolExhaustionQueue);

                SuccessOrQuit(coap.CloneMessage(*message, clone));
                VerifyOrQuit(clone != nullptr);
                VerifyOrQuit(clone->GetLength() == sizeof(kPayload) + sizeof(footer));
                VerifyOrQuit(clone->Compare(0, kPayload));

                clone.Free();
                ExhaustMessagePool(*instance, poolExhaustionQueue);

                VerifyOrQuit(coap.CloneMessage(*message, clone) == kErrorNoBufs);
                VerifyOrQuit(clone == nullptr);

                VerifyOrQuit(coap.CloneMessageWithoutFooter(*message, sizeof(footer), clone) == kErrorNoBufs);
                VerifyOrQuit(clone == nullptr);

                VerifyOrQuit(coap.CloneMessageWithout<Footer>(*message, clone) == kErrorNoBufs);
                VerifyOrQuit(clone == nullptr);

                SuccessOrQuit(message->Init(Coap::kTypeConfirmable, Coap::kCodeGet));
                ExhaustMessagePool(*instance, poolExhaustionQueue);

                SuccessOrQuit(coap.NewMessage(message));
                VerifyOrQuit(message != nullptr);
                VerifyOrQuit(message->GetLength() == 0);
                VerifyOrQuit(message->GetReserved() == ReservedHeaderSize::kCoapMessage);
                VerifyOrQuit(message->GetPriority() == Message::kPriorityNormal);
                VerifyOrQuit(message->IsLinkSecurityEnabled());

                ExhaustMessagePool(*instance, poolExhaustionQueue);

                SuccessOrQuit(coap.NewMessage(settings, message));
                VerifyOrQuit(message != nullptr);
                VerifyOrQuit(message->GetLength() == 0);
                VerifyOrQuit(message->GetReserved() == ReservedHeaderSize::kCoapMessage);
                VerifyOrQuit(message->GetPriority() == Message::kPriorityHigh);
                VerifyOrQuit(!message->IsLinkSecurityEnabled());

                ExhaustMessagePool(*instance, poolExhaustionQueue);

                SuccessOrQuit(coap.NewNetPriorityMessage(message));
                VerifyOrQuit(message != nullptr);
                VerifyOrQuit(message->GetLength() == 0);
                VerifyOrQuit(message->GetReserved() == ReservedHeaderSize::kCoapMessage);
                VerifyOrQuit(message->GetPriority() == Message::kPriorityNet);
                VerifyOrQuit(message->IsLinkSecurityEnabled());

                ExhaustMessagePool(*instance, poolExhaustionQueue);

                VerifyOrQuit(coap.CloneMessage(*message, message) == kErrorNoBufs);
                VerifyOrQuit(message == nullptr);

                ExhaustMessagePool(*instance, poolExhaustionQueue);

                VerifyOrQuit(coap.NewMessage(message) == kErrorNoBufs);
                VerifyOrQuit(message == nullptr);

                VerifyOrQuit(coap.NewMessage(settings, message) == kErrorNoBufs);
                VerifyOrQuit(message == nullptr);

                VerifyOrQuit(coap.NewNetPriorityMessage(message) == kErrorNoBufs);
                VerifyOrQuit(message == nullptr);

                VerifyOrQuit(coap.NewMessage(invalidSettings, message) == kErrorInvalidArgs);
                VerifyOrQuit(message == nullptr);

                poolExhaustionQueue.DequeueAndFreeAll();
            }
#endif // !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        }

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
#endif

        testFreeInstance(instance);
    }

    static void TestCoapMessageQueueOwnedPtr(void)
    {
        Instance *instance;
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        uint16_t initialFreeBuffers;
#endif

        printf("TestCoapMessageQueueOwnedPtr()\n");

        instance = static_cast<Instance *>(testInitInstance());
        VerifyOrQuit(instance != nullptr);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        initialFreeBuffers = instance->Get<MessagePool>().GetFreeBufferCount();
#endif

        {
            Coap::CoapBase         &coap = instance->Get<Tmf::Agent>();
            Coap::MessageQueue      queue;
            OwnedPtr<Coap::Message> msg0;
            OwnedPtr<Coap::Message> msg1;
            OwnedPtr<Coap::Message> msg2;
            OwnedPtr<Coap::Message> msg3;
            Coap::Message          *ptr0;
            Coap::Message          *ptr1;
            Coap::Message          *ptr2;
            Coap::Message          *ptr3;
            Coap::Message          *expected[4];
            uint8_t                 index = 0;

            SuccessOrQuit(coap.NewMessage(msg0));
            SuccessOrQuit(coap.NewMessage(msg1));
            SuccessOrQuit(coap.NewMessage(msg2));
            SuccessOrQuit(coap.NewMessage(msg3));

            ptr0 = msg0.Get();
            ptr1 = msg1.Get();
            ptr2 = msg2.Get();
            ptr3 = msg3.Get();

            queue.Enqueue(msg0.PassOwnership());
            VerifyOrQuit(msg0 == nullptr);
            VerifyOrQuit(queue.GetHead() == ptr0);
            VerifyOrQuit(ptr0->GetNext() == nullptr);

            queue.Enqueue(msg1.PassOwnership(), Coap::MessageQueue::kQueuePositionTail);
            VerifyOrQuit(msg1 == nullptr);
            VerifyOrQuit(queue.GetHead() == ptr0);
            VerifyOrQuit(ptr0->GetNext() == ptr1);
            VerifyOrQuit(ptr1->GetNext() == nullptr);

            queue.Enqueue(msg2.PassOwnership(), Coap::MessageQueue::kQueuePositionHead);
            VerifyOrQuit(msg2 == nullptr);
            VerifyOrQuit(queue.GetHead() == ptr2);
            VerifyOrQuit(ptr2->GetNext() == ptr0);
            VerifyOrQuit(ptr0->GetNext() == ptr1);
            VerifyOrQuit(ptr1->GetNext() == nullptr);

            queue.Enqueue(msg3.PassOwnership());
            VerifyOrQuit(msg3 == nullptr);

            expected[0] = ptr2;
            expected[1] = ptr0;
            expected[2] = ptr1;
            expected[3] = ptr3;

            for (Coap::Message &message : queue)
            {
                VerifyOrQuit(index < GetArrayLength(expected));
                VerifyOrQuit(&message == expected[index++]);
            }

            VerifyOrQuit(index == GetArrayLength(expected));

            queue.DequeueAndFreeAll();
            VerifyOrQuit(queue.IsEmpty());
            VerifyOrQuit(queue.GetHead() == nullptr);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
            VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
#endif

            SuccessOrQuit(coap.NewMessage(msg0));
            ptr0 = msg0.Get();

            queue.Enqueue(msg0.PassOwnership(), Coap::MessageQueue::kQueuePositionHead);
            VerifyOrQuit(msg0 == nullptr);
            VerifyOrQuit(queue.GetHead() == ptr0);
            VerifyOrQuit(ptr0->GetNext() == nullptr);

            queue.DequeueAndFreeAll();
            VerifyOrQuit(queue.IsEmpty());
        }

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
#endif

        testFreeInstance(instance);
    }

    static void TestCoapMessageErrorCleanup(void)
    {
        Instance               *instance;
        Coap::CoapBase         *coap;
        OwnedPtr<Coap::Message> message;
        Ip6::MessageInfo        messageInfo;
        MessageQueue::Info      queueInfo;
        uint16_t                freeBuffers;

        printf("TestCoapMessageErrorCleanup()\n");

        instance = static_cast<Instance *>(testInitInstance());
        VerifyOrQuit(instance != nullptr);

        coap = &instance->Get<Tmf::Agent>();

        SuccessOrQuit(coap->NewMessage(message));
        SuccessOrQuit(message->Init(Coap::kTypeConfirmable, Coap::kCodeGet));

        freeBuffers = instance->Get<MessagePool>().GetFreeBufferCount();

        {
            Coap::Msg rxMsg(*message, messageInfo);

            SuccessOrQuit(rxMsg.ParseHeaderAndOptions(Coap::Msg::kRemovePayloadMarkerIfNoPayload));
            VerifyOrQuit(coap->SendEmptyMessage(Coap::kTypeReset, rxMsg) == kErrorInvalidState);
            VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == freeBuffers);

            // Confirmable request caches ACK response in ResponseCache before Transmit() fails.
            VerifyOrQuit(coap->SendResponse(Coap::kCodeChanged, rxMsg) == kErrorInvalidState);
            coap->GetRequestAndCachedResponsesQueueInfo(queueInfo);
            VerifyOrQuit(queueInfo.mNumMessages == 1);
            coap->ClearAllRequestsAndResponses();
            coap->GetRequestAndCachedResponsesQueueInfo(queueInfo);
            VerifyOrQuit(queueInfo.mNumMessages == 0);
            VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == freeBuffers);

            // Non-confirmable request does not cache response.
            rxMsg.UpdateType(Coap::kTypeNonConfirmable);
            VerifyOrQuit(coap->SendResponse(Coap::kCodeChanged, rxMsg) == kErrorInvalidState);
            VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == freeBuffers);
        }

        message.Free();
        testFreeInstance(instance);
    }

    static void TestCoapSendOwnedPtr(void)
    {
        Instance *instance;
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        uint16_t initialFreeBuffers;
#endif

        printf("TestCoapSendOwnedPtr()\n");

        instance = static_cast<Instance *>(testInitInstance());
        VerifyOrQuit(instance != nullptr);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        initialFreeBuffers = instance->Get<MessagePool>().GetFreeBufferCount();
#endif

        {
            TestCoap                coap(*instance);
            Ip6::MessageInfo        messageInfo;
            SendTestContext         context;
            OwnedPtr<Coap::Message> message;

            ClearAllBytes(context);

            SuccessOrQuit(coap.NewMessage(message));
            message->RegisterTxCallback(HandleMessageFreed, &context);
            VerifyOrQuit(coap.SendMessage(message.PassOwnership(), messageInfo) == kErrorParse);
            VerifyOrQuit(message == nullptr);
            VerifyOrQuit(context.mFreedCount == 1);

            SuccessOrQuit(coap.NewMessage(message));
            message->RegisterTxCallback(HandleMessageFreed, &context);
            VerifyOrQuit(coap.SendMessage(message.PassOwnership(), messageInfo, HandleResponse, &context) ==
                         kErrorParse);
            VerifyOrQuit(message == nullptr);
            VerifyOrQuit(context.mFreedCount == 2);
            VerifyOrQuit(context.mResponseCount == 0);

            coap.mTransmitError = kErrorNoBufs;

            SuccessOrQuit(coap.NewMessage(message));
            SuccessOrQuit(message->Init(Coap::kTypeNonConfirmable, Coap::kCodePost));
            message->RegisterTxCallback(HandleMessageFreed, &context);
            VerifyOrQuit(coap.SendMessage(message.PassOwnership(), messageInfo) == kErrorNoBufs);
            VerifyOrQuit(message == nullptr);
            VerifyOrQuit(context.mFreedCount == 3);

            SuccessOrQuit(coap.NewMessage(message));
            SuccessOrQuit(message->Init(Coap::kTypeConfirmable, Coap::kCodePost));
            message->RegisterTxCallback(HandleMessageFreed, &context);
            VerifyOrQuit(coap.SendMessage(message.PassOwnership(), messageInfo, HandleResponse, &context) ==
                         kErrorNoBufs);
            VerifyOrQuit(message == nullptr);
            VerifyOrQuit(context.mFreedCount == 4);
            VerifyOrQuit(context.mResponseCount == 0);
            VerifyOrQuit(coap.mTransmitCount == 0);

            coap.mTransmitError = kErrorNone;

            SuccessOrQuit(coap.NewMessage(message));
            SuccessOrQuit(message->Init(Coap::kTypeNonConfirmable, Coap::kCodePost));
            message->RegisterTxCallback(HandleMessageFreed, &context);
            SuccessOrQuit(coap.SendMessage(message.PassOwnership(), messageInfo));
            VerifyOrQuit(message == nullptr);
            VerifyOrQuit(coap.mTransmitCount == 1);
            VerifyOrQuit(context.mFreedCount == 4);
            coap.mTransmittedMessages.DequeueAndFreeAll();
            VerifyOrQuit(context.mFreedCount == 5);

            SuccessOrQuit(coap.NewMessage(message));
            SuccessOrQuit(message->Init(Coap::kTypeConfirmable, Coap::kCodePost));
            message->RegisterTxCallback(HandleMessageFreed, &context);
            SuccessOrQuit(coap.SendMessage(message.PassOwnership(), messageInfo, HandleResponse, &context));
            VerifyOrQuit(message == nullptr);
            VerifyOrQuit(coap.mTransmitCount == 2);
            VerifyOrQuit(context.mFreedCount == 5);
            coap.mTransmittedMessages.DequeueAndFreeAll();
            VerifyOrQuit(context.mFreedCount == 6);

            coap.ClearAllRequestsAndResponses();
            VerifyOrQuit(context.mResponseCount == 1);
            VerifyOrQuit(context.mLastResponseError == kErrorAbort);
        }

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
#endif

        testFreeInstance(instance);
    }

#if OPENTHREAD_CONFIG_COAP_API_ENABLE
    static void TestCoapSendResponseApiFailure(void)
    {
        Instance          *instance;
        otMessage         *message;
        Ip6::MessageInfo   messageInfo;
        otCoapTxParameters txParams;
        SendTestContext    context;
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        uint16_t initialFreeBuffers;
#endif

        printf("TestCoapSendResponseApiFailure()\n");

        instance = static_cast<Instance *>(testInitInstance());
        VerifyOrQuit(instance != nullptr);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        initialFreeBuffers = instance->Get<MessagePool>().GetFreeBufferCount();
#endif

        ClearAllBytes(context);

        message = otCoapNewMessage(instance, nullptr);
        VerifyOrQuit(message != nullptr);
        AsCoreType(message).RegisterTxCallback(HandleMessageFreed, &context);

        VerifyOrQuit(otCoapSendResponseWithParameters(instance, message, &messageInfo, nullptr) == OT_ERROR_PARSE);
        VerifyOrQuit(context.mFreedCount == 0);

        SuccessOrQuit(otCoapMessageInit(message, OT_COAP_TYPE_NON_CONFIRMABLE, OT_COAP_CODE_CHANGED));

        txParams.mAckTimeout                 = OT_COAP_MIN_ACK_TIMEOUT;
        txParams.mAckRandomFactorNumerator   = 3;
        txParams.mAckRandomFactorDenominator = 2;
        txParams.mMaxRetransmit              = OT_COAP_MAX_RETRANSMIT + 1;

        VerifyOrQuit(otCoapSendResponseWithParameters(instance, message, &messageInfo, &txParams) ==
                     OT_ERROR_INVALID_ARGS);
        VerifyOrQuit(context.mFreedCount == 0);

        VerifyOrQuit(otCoapSendResponseWithParameters(instance, message, &messageInfo, nullptr) ==
                     OT_ERROR_INVALID_STATE);
        VerifyOrQuit(context.mFreedCount == 0);

        AsCoreType(message).SetOrigin(Message::kOriginThreadNetif);
        VerifyOrQuit(otCoapSendResponse(instance, message, &messageInfo) == OT_ERROR_INVALID_ARGS);
        VerifyOrQuit(context.mFreedCount == 0);

        otMessageFree(message);
        VerifyOrQuit(context.mFreedCount == 1);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
#endif

        testFreeInstance(instance);
    }
#endif // OPENTHREAD_CONFIG_COAP_API_ENABLE

#if OPENTHREAD_CONFIG_COAP_BLOCKWISE_TRANSFER_ENABLE
    static void TestCoapBlockwisePrepareNextBlockRequest(void)
    {
        Instance                     *instance;
        Coap::CoapBase               *coap;
        OwnedPtr<Coap::Message>       oldMessage;
        OwnedPtr<Coap::Message>       nextMessage;
        Ip6::MessageInfo              messageInfo;
        Coap::TxParameters            txParams = Coap::TxParameters::GetDefault();
        Coap::CoapBase::SendCallbacks callbacks;
        Coap::CoapBase::Request       requestOld;
        Coap::BlockInfo               blockInfo;
        Coap::BlockInfo               readBlockInfo;
        uint16_t                      freeBuffers;
        bool                          loopbackToHost;

        printf("TestCoapBlockwisePrepareNextBlockRequest()\n");

        instance = static_cast<Instance *>(testInitInstance());
        VerifyOrQuit(instance != nullptr);

        coap        = &instance->Get<Tmf::Agent>();
        freeBuffers = instance->Get<MessagePool>().GetFreeBufferCount();

        callbacks.Clear();
        requestOld.Clear();

        SuccessOrQuit(coap->NewMessage(oldMessage));

        loopbackToHost = !oldMessage->IsLoopbackToHostAllowed();
        oldMessage->SetLinkSecurityEnabled(false);
        SuccessOrQuit(oldMessage->SetPriority(Message::kPriorityHigh));
        oldMessage->SetLoopbackToHostAllowed(loopbackToHost);
        oldMessage->SetOrigin(Message::kOriginHostUntrusted);
        oldMessage->SetSubType(Message::kSubTypeJoinerEntrust);

        SuccessOrQuit(oldMessage->Init(Coap::kTypeConfirmable, Coap::kCodePut));
        SuccessOrQuit(oldMessage->WriteRandomToken(Coap::Token::kDefaultLength));
        SuccessOrQuit(oldMessage->AppendUriPathOptions("test"));

        blockInfo.mBlockNumber = 0;
        blockInfo.mBlockSzx    = Coap::kBlockSzx16;
        blockInfo.mMoreBlocks  = true;
        SuccessOrQuit(oldMessage->AppendBlockOption(Coap::kOptionBlock1, blockInfo));

        {
            Coap::Msg txMsg(*oldMessage, messageInfo);

            SuccessOrQuit(txMsg.ParseHeaderAndOptions(Coap::Msg::kRemovePayloadMarkerIfNoPayload));
            SuccessOrQuit(coap->mPendingRequests.Add(txMsg, txParams, callbacks, requestOld));
        }

        SuccessOrQuit(coap->NewMessage(nextMessage));
        VerifyOrQuit(nextMessage->IsLinkSecurityEnabled());
        VerifyOrQuit(nextMessage->IsLoopbackToHostAllowed() != loopbackToHost);

        blockInfo.mBlockNumber = 1;
        blockInfo.mMoreBlocks  = false;
        SuccessOrQuit(coap->PrepareNextBlockRequest(Coap::kOptionBlock1, requestOld, *nextMessage, blockInfo));

        VerifyOrQuit(!nextMessage->IsLinkSecurityEnabled());
        VerifyOrQuit(nextMessage->GetPriority() == Message::kPriorityHigh);
        VerifyOrQuit(nextMessage->IsLoopbackToHostAllowed() == loopbackToHost);
        VerifyOrQuit(nextMessage->GetOrigin() == Message::kOriginHostUntrusted);
        VerifyOrQuit(nextMessage->GetSubType() == Message::kSubTypeJoinerEntrust);
        VerifyOrQuit(nextMessage->HasSameTokenAs(requestOld.GetMessage()));
        SuccessOrQuit(nextMessage->ReadBlockOptionValues(Coap::kOptionBlock1, readBlockInfo));
        VerifyOrQuit(readBlockInfo.mBlockNumber == 1);
        VerifyOrQuit(readBlockInfo.mBlockSzx == Coap::kBlockSzx16);
        VerifyOrQuit(!readBlockInfo.mMoreBlocks);

        coap->mPendingRequests.Remove(requestOld);
        oldMessage.Free();
        nextMessage.Free();

        VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == freeBuffers);
        testFreeInstance(instance);
    }

    static Error EmptyBlockTransmitHook(void     *aContext,
                                        uint8_t  *aBlock,
                                        uint32_t  aPosition,
                                        uint16_t *aBlockLength,
                                        bool     *aMore)
    {
        OT_UNUSED_VARIABLE(aContext);
        OT_UNUSED_VARIABLE(aBlock);
        OT_UNUSED_VARIABLE(aPosition);

        *aBlockLength = 0;
        *aMore        = false;

        return kErrorNone;
    }

    static Error NonEmptyBlockTransmitHook(void     *aContext,
                                           uint8_t  *aBlock,
                                           uint32_t  aPosition,
                                           uint16_t *aBlockLength,
                                           bool     *aMore)
    {
        OT_UNUSED_VARIABLE(aContext);
        OT_UNUSED_VARIABLE(aPosition);

        static const uint8_t kData[] = {0x11, 0x22, 0x33, 0x44};

        VerifyOrQuit(*aBlockLength >= sizeof(kData));
        memcpy(aBlock, kData, sizeof(kData));
        *aBlockLength = sizeof(kData);
        *aMore        = false;

        return kErrorNone;
    }

    static Error OversizedBlockTransmitHook(void     *aContext,
                                            uint8_t  *aBlock,
                                            uint32_t  aPosition,
                                            uint16_t *aBlockLength,
                                            bool     *aMore)
    {
        OT_UNUSED_VARIABLE(aContext);
        OT_UNUSED_VARIABLE(aBlock);
        OT_UNUSED_VARIABLE(aPosition);

        (*aBlockLength)++;
        *aMore = false;

        return kErrorNone;
    }

    static void TestCoapBlockwiseEmptyBlockPayloadMarker(void)
    {
        Instance                     *instance;
        Coap::CoapBase               *coap;
        OwnedPtr<Coap::Message>       message;
        Ip6::MessageInfo              messageInfo;
        Coap::CoapBase::SendCallbacks callbacks;
        Coap::BlockInfo               blockInfo;
        uint16_t                      freeBuffers;

        printf("TestCoapBlockwiseEmptyBlockPayloadMarker()\n");

        instance = static_cast<Instance *>(testInitInstance());
        VerifyOrQuit(instance != nullptr);

        coap        = &instance->Get<Tmf::Agent>();
        freeBuffers = instance->Get<MessagePool>().GetFreeBufferCount();

        blockInfo.mBlockNumber = 0;
        blockInfo.mBlockSzx    = Coap::kBlockSzx16;
        blockInfo.mMoreBlocks  = false;

        // Block1 request with 0-byte block from transmit hook must not emit 0xFF payload marker.
        SuccessOrQuit(coap->NewMessage(message));
        SuccessOrQuit(message->Init(Coap::kTypeConfirmable, Coap::kCodePut));
        SuccessOrQuit(message->AppendUriPathOptions("test"));
        SuccessOrQuit(message->AppendBlockOption(Coap::kOptionBlock1, blockInfo));
        SuccessOrQuit(message->AppendPayloadMarker());

        callbacks.Clear();
        callbacks.mBlockwiseTransmitHook = &EmptyBlockTransmitHook;

        {
            Coap::Msg txMsg(*message, messageInfo);

            SuccessOrQuit(txMsg.ParseHeaderAndOptions(Coap::Msg::kRemovePayloadMarkerIfNoPayload));
            SuccessOrQuit(coap->ProcessBlockwiseSend(txMsg, callbacks));
            SuccessOrQuit(txMsg.ParseHeaderAndOptions(Coap::Msg::kRejectIfNoPayloadWithPayloadMarker));
            VerifyOrQuit(message->DetermineLengthAfterOffset() == 0);
        }

        // Block2 ACK response with 0-byte block from transmit hook must not emit 0xFF payload marker.
        SuccessOrQuit(coap->NewMessage(message));
        SuccessOrQuit(message->Init(Coap::kTypeAck, Coap::kCodeContent, 0x1234));
        SuccessOrQuit(message->AppendBlockOption(Coap::kOptionBlock2, blockInfo));
        SuccessOrQuit(message->AppendPayloadMarker());

        {
            Coap::Msg txMsg(*message, messageInfo);

            SuccessOrQuit(txMsg.ParseHeaderAndOptions(Coap::Msg::kRemovePayloadMarkerIfNoPayload));
            SuccessOrQuit(coap->ProcessBlockwiseSend(txMsg, callbacks));
            SuccessOrQuit(txMsg.ParseHeaderAndOptions(Coap::Msg::kRejectIfNoPayloadWithPayloadMarker));
            VerifyOrQuit(message->DetermineLengthAfterOffset() == 0);
        }

        // Non-empty block from transmit hook must emit 0xFF payload marker and payload bytes.
        SuccessOrQuit(coap->NewMessage(message));
        SuccessOrQuit(message->Init(Coap::kTypeAck, Coap::kCodeContent, 0x1234));
        SuccessOrQuit(message->AppendBlockOption(Coap::kOptionBlock2, blockInfo));

        callbacks.mBlockwiseTransmitHook = &NonEmptyBlockTransmitHook;

        {
            Coap::Msg txMsg(*message, messageInfo);

            SuccessOrQuit(txMsg.ParseHeaderAndOptions(Coap::Msg::kRemovePayloadMarkerIfNoPayload));
            SuccessOrQuit(coap->ProcessBlockwiseSend(txMsg, callbacks));
            SuccessOrQuit(txMsg.ParseHeaderAndOptions(Coap::Msg::kRejectIfNoPayloadWithPayloadMarker));
            VerifyOrQuit(message->DetermineLengthAfterOffset() == 4);
        }

        // Oversized block returned by transmit hook must be rejected with kErrorInvalidArgs.
        SuccessOrQuit(coap->NewMessage(message));
        SuccessOrQuit(message->Init(Coap::kTypeConfirmable, Coap::kCodePut));
        SuccessOrQuit(message->AppendUriPathOptions("test"));
        SuccessOrQuit(message->AppendBlockOption(Coap::kOptionBlock1, blockInfo));

        callbacks.mBlockwiseTransmitHook = &OversizedBlockTransmitHook;

        {
            Coap::Msg txMsg(*message, messageInfo);

            SuccessOrQuit(txMsg.ParseHeaderAndOptions(Coap::Msg::kRemovePayloadMarkerIfNoPayload));
            VerifyOrQuit(coap->ProcessBlockwiseSend(txMsg, callbacks) == kErrorInvalidArgs);
        }

        message.Free();
        coap->ClearAllRequestsAndResponses();
        VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == freeBuffers);
        testFreeInstance(instance);
    }
#endif // OPENTHREAD_CONFIG_COAP_BLOCKWISE_TRANSFER_ENABLE

private:
    class TestCoap : public Coap::CoapBase
    {
    public:
        explicit TestCoap(Instance &aInstance)
            : Coap::CoapBase(aInstance, Transmit)
            , mTransmitError(kErrorNone)
            , mTransmitCount(0)
        {
        }

        Error        mTransmitError;
        uint32_t     mTransmitCount;
        MessageQueue mTransmittedMessages;

    private:
        static Error Transmit(Coap::CoapBase &aCoapBase, Message &aMessage, const Ip6::MessageInfo &aMessageInfo)
        {
            OT_UNUSED_VARIABLE(aMessageInfo);

            TestCoap &coap = static_cast<TestCoap &>(aCoapBase);

            if (coap.mTransmitError == kErrorNone)
            {
                coap.mTransmitCount++;
                coap.mTransmittedMessages.Enqueue(aMessage);
            }

            return coap.mTransmitError;
        }
    };

    struct SendTestContext
    {
        uint32_t mFreedCount;
        uint32_t mResponseCount;
        Error    mLastResponseError;
    };

    static void HandleMessageFreed(const otMessage *aMessage, otError aError, void *aContext)
    {
        OT_UNUSED_VARIABLE(aMessage);

        VerifyOrQuit((aError == kErrorNone) || (aError == kErrorDrop));
        static_cast<SendTestContext *>(aContext)->mFreedCount++;
    }

    static void HandleResponse(void *aContext, Coap::Msg *aMsg, Error aResult)
    {
        OT_UNUSED_VARIABLE(aMsg);

        SendTestContext *context = static_cast<SendTestContext *>(aContext);

        context->mResponseCount++;
        context->mLastResponseError = aResult;
    }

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
};

} // namespace ot

int main(void)
{
    ot::UnitTester::TestCoapMessage();
    ot::UnitTester::TestCoapMessageOwnedPtr();
    ot::UnitTester::TestCoapMessageQueueOwnedPtr();
    ot::UnitTester::TestCoapMessageErrorCleanup();
    ot::UnitTester::TestCoapSendOwnedPtr();
#if OPENTHREAD_CONFIG_COAP_API_ENABLE
    ot::UnitTester::TestCoapSendResponseApiFailure();
#endif
#if OPENTHREAD_CONFIG_COAP_BLOCKWISE_TRANSFER_ENABLE
    ot::UnitTester::TestCoapBlockwisePrepareNextBlockRequest();
    ot::UnitTester::TestCoapBlockwiseEmptyBlockPayloadMarker();
#endif
    printf("All tests passed\n");
    return 0;
}
