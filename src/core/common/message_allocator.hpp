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

/**
 * @file
 *   This file includes definitions for the message allocator.
 */

#ifndef OT_CORE_COMMON_MESSAGE_ALLOCATOR_HPP_
#define OT_CORE_COMMON_MESSAGE_ALLOCATOR_HPP_

#include "openthread-core-config.h"

#include "common/code_utils.hpp"
#include "common/debug.hpp"
#include "common/message.hpp"
#include "common/owned_ptr.hpp"
#include "common/type_traits.hpp"
#include "net/ip6_headers.hpp"

namespace ot {

/**
 * @addtogroup core-message
 *
 * @brief
 *   This module includes definitions for the message allocator base class.
 *
 * @{
 */

/**
 * Defines constants for the reserved header sizes for different message types.
 */
struct ReservedHeaderSize
{
    /**
     * The reserved header size for an IPv6 message.
     */
    static constexpr uint16_t kIp6Message = sizeof(Ip6::Header) + sizeof(Ip6::HopByHopHeader) + sizeof(Ip6::MplOption);

    /**
     * The reserved header size for a UDP/IPv6 message
     */
    static constexpr uint16_t kUdpMessage = kIp6Message + sizeof(Ip6::UdpHeader);

    /**
     * The reserved header size for an ICMPv6 message.
     */
    static constexpr uint16_t kIcmp6Message = kIp6Message + sizeof(Ip6::Icmp6Header);

    /**
     * The reserved header size for a CoAP message.
     */
    static constexpr uint16_t kCoapMessage = kUdpMessage;
};

/**
 * Defines a `MessageAllocator` object which provides `NewMessage` methods with a fixed reserved header size.
 *
 * Users of this class should follow CRTP-style inheritance, i.e., the `Type` class itself should publicly inherit
 * from `MessageAllocator<Type, kReservedHeader>`.
 *
 * @tparam Type               The type of the class that inherits from this one (CRTP).
 * @tparam kReservedHeader    The number of header bytes to reserve.
 * @tparam kType              The `Message::Type` value to use for the allocated message.
 * @tparam MessageType        The allocated message's type. MUST be sub-class of `ot::Message` (e.g. `Coap::Message`).
 */
template <typename Type,
          uint16_t      kReservedHeader,
          Message::Type kType  = Message::kTypeIp6,
          typename MessageType = ot::Message>
class MessageAllocator
{
public:
    /**
     * Allocates a new message with default settings (link security enabled and `kPriorityNormal`) and the
     * `kReservedHeader` reserved header size.
     *
     * @param[out] aMessage   An `OwnedPtr` to return the newly allocated message.
     *
     * @retval kErrorNone     Successfully allocated the message.
     * @retval kErrorNoBufs   Insufficient available buffers to allocate the message.
     */
    Error NewMessage(OwnedPtr<MessageType> &aMessage)
    {
        Error error;

        if constexpr (TypeTraits::IsSame<MessageType, Message>::kValue)
        {
            error = GetMessagePool().Allocate(kType, kReservedHeader, aMessage);
        }
        else
        {
            error = AllocateInto(aMessage, Message::Settings::GetDefault());
        }

        return error;
    }

    /**
     * Allocates a new message with given settings and the `kReservedHeader` reserved header size.
     *
     * @param[in]  aSettings  The message settings.
     * @param[out] aMessage   An `OwnedPtr` to return the newly allocated message.
     *
     * @retval kErrorNone         Successfully allocated the message.
     * @retval kErrorNoBufs       Insufficient available buffers to allocate the message.
     * @retval kErrorInvalidArgs  The priority in @p aSettings is invalid.
     */
    Error NewMessage(const Message::Settings &aSettings, OwnedPtr<MessageType> &aMessage)
    {
        Error error;

        if constexpr (TypeTraits::IsSame<MessageType, Message>::kValue)
        {
            error = GetMessagePool().Allocate(kType, kReservedHeader, aSettings, aMessage);
        }
        else
        {
            error = AllocateInto(aMessage, aSettings);
        }

        return error;
    }

    /**
     * Allocates a new message with given link security setting and default priority (`kPriorityNormal`) and
     * the `kReservedHeader` reserved header size.
     *
     * @param[in] aLinkSecurityEnabled  Whether to enable link security.
     * @param[out] aMessage             An `OwnedPtr` to return the newly allocated message.
     *
     * @retval kErrorNone     Successfully allocated the message.
     * @retval kErrorNoBufs   Insufficient available buffers to allocate the message.
     */
    Error NewMessageWithLinkSecurity(bool aLinkSecurityEnabled, OwnedPtr<MessageType> &aMessage)
    {
        return NewMessage(
            Message::Settings(aLinkSecurityEnabled ? kWithLinkSecurity : kNoLinkSecurity, Message::kPriorityNormal),
            aMessage);
    }

    /**
     * Allocates a new message with link security enabled and `kPriorityNet` and the `kReservedHeader` reserved header
     * size.
     *
     * @param[out] aMessage   An `OwnedPtr` to return the newly allocated message.
     *
     * @retval kErrorNone     Successfully allocated the message.
     * @retval kErrorNoBufs   Insufficient available buffers to allocate the message.
     */
    Error NewNetPriorityMessage(OwnedPtr<MessageType> &aMessage)
    {
        return NewMessage(Message::Settings(Message::kPriorityNet), aMessage);
    }

    /**
     * Creates a copy of a given message.
     *
     * The new message will be allocated with the `kReservedHeader` reserved header size.
     *
     * @param[in]  aMessage   The message to copy.
     * @param[out] aClone     An `OwnedPtr` to return the cloned message.
     *
     * @retval kErrorNone     Successfully cloned the message.
     * @retval kErrorNoBufs   Insufficient available buffers to clone the message.
     */
    Error CloneMessage(const MessageType &aMessage, OwnedPtr<MessageType> &aClone)
    {
        return CloneInto(aClone, aMessage, aMessage.GetLength());
    }

    /**
     * Creates a copy of a given message without a footer.
     *
     * The new message will be allocated with the `kReservedHeader` reserved header size.
     *
     * @param[in]  aMessage       The message to copy.
     * @param[in]  aFooterLength  The size of the footer to omit from the cloned message.
     * @param[out] aClone         An `OwnedPtr` to return the cloned message.
     *
     * @retval kErrorNone     Successfully cloned the message.
     * @retval kErrorNoBufs   Insufficient available buffers to clone the message.
     */
    Error CloneMessageWithoutFooter(const MessageType &aMessage, uint16_t aFooterLength, OwnedPtr<MessageType> &aClone)
    {
        return CloneInto(aClone, aMessage, aMessage.GetLength() - aFooterLength);
    }

    /**
     * Creates a copy of a given message without a given footer type.
     *
     * The new message will be allocated with the `kReservedHeader` reserved header size.
     *
     * @tparam FooterType     The footer type to omit from the cloned message.
     *
     * @param[in]  aMessage   The message to copy.
     * @param[out] aClone     An `OwnedPtr` to return the cloned message.
     *
     * @retval kErrorNone     Successfully cloned the message.
     * @retval kErrorNoBufs   Insufficient available buffers to clone the message.
     */
    template <typename FooterType> Error CloneMessageWithout(const MessageType &aMessage, OwnedPtr<MessageType> &aClone)
    {
        static_assert(!TypeTraits::IsPointer<FooterType>::kValue, "FooterType must not be a pointer");

        return CloneInto(aClone, aMessage, aMessage.GetLength() - sizeof(FooterType));
    }

protected:
    MessageAllocator(void) = default;

private:
    MessagePool &GetMessagePool(void) { return static_cast<Type *>(this)->template Get<MessagePool>(); }

    Error AllocateInto(OwnedPtr<MessageType> &aMessage, const Message::Settings &aSettings)
    {
        Error    error;
        Message *rawMessage;

        // Free first so any held buffers return to `MessagePool` before allocating.
        aMessage.Free();

        // Limit `message` lifetime so `~OwnedPtr()` is elided after `Release()`.
        {
            OwnedPtr<Message> message;

            error      = GetMessagePool().Allocate(kType, kReservedHeader, aSettings, message);
            rawMessage = message.Release();
        }

        if (error == kErrorNone)
        {
            OT_ASSERT(rawMessage != nullptr);
            aMessage.Reset(static_cast<MessageType *>(rawMessage));
        }

        return error;
    }

    static Error SetOwnedPtr(OwnedPtr<MessageType> &aMessagePtr, Message *aMessage)
    {
        aMessagePtr.Reset(static_cast<MessageType *>(aMessage));
        return (aMessage != nullptr) ? kErrorNone : kErrorNoBufs;
    }

    static Error CloneInto(OwnedPtr<MessageType> &aClone, const MessageType &aMessage, uint16_t aLength)
    {
        Error error;

        if constexpr (TypeTraits::IsSame<MessageType, Message>::kValue)
        {
            error = aMessage.Clone(aLength, kReservedHeader, aClone);
        }
        else
        {
            Message *clonePtr;

            // Free first (when not self-cloning) so held buffers return to `MessagePool` before allocating.
            if (aClone != &aMessage)
            {
                aClone.Free();
            }

            {
                OwnedPtr<Message> clone;

                IgnoreError(aMessage.Clone(aLength, kReservedHeader, clone));
                clonePtr = clone.Release();
            }

            error = SetOwnedPtr(aClone, clonePtr);
        }

        return error;
    }
};

/**
 * @}
 */

} // namespace ot

#endif // OT_CORE_COMMON_MESSAGE_ALLOCATOR_HPP_
