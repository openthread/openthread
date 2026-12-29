/*
 *  Copyright (c) 2021, The OpenThread Authors.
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
 *   This file includes definitions for a singly linked list which owns its entries and frees them upon destruction of
 *   the list.
 */

#ifndef OT_CORE_COMMON_OWNING_LIST_HPP_
#define OT_CORE_COMMON_OWNING_LIST_HPP_

#include "openthread-core-config.h"

#include "common/const_cast.hpp"
#include "common/debug.hpp"
#include "common/linked_list.hpp"
#include "common/non_copyable.hpp"
#include "common/owned_ptr.hpp"

namespace ot {

/**
 * Represents a singly linked list which owns its entries and frees them upon destruction of the
 * list.
 */
template <typename Type> class OwningList : public LinkedList<Type>, private NonCopyable
{
public:
    /**
     * This is the default constructor for `OwningList`
     */
    OwningList(void) = default;

    /**
     * This is the destructor for `OwningList`.
     *
     * On destruction, all existing entries in the list are freed.
     */
    ~OwningList(void) { Free(); }

    /**
     * Clears the list and frees all existing entries in it.
     */
    void Free(void)
    {
        while (!Pop().IsNull())
        {
        }
    }

    /**
     * Clears the list and frees all existing entries in it.
     */
    void Clear(void) { Free(); }

    using LinkedList<Type>::Push;

    /**
     * Pushes an entry at the head of the linked list.
     *
     * Transfers ownership of the entry to the list. @p aEntry MUST NOT be null. After this call, @p aEntry is set to
     * null.
     *
     * @param[in] aEntry  An `OwnedPtr` rvalue reference to the entry to push (always takes ownership).
     */
    void Push(OwnedPtr<Type> &&aEntry)
    {
        OT_ASSERT(aEntry != nullptr);
        LinkedList<Type>::Push(*aEntry.Release());
    }

    using LinkedList<Type>::PushAfterTail;

    /**
     * Pushes an entry after the tail in the linked list.
     *
     * Transfers ownership of the entry to the list. @p aEntry MUST NOT be null. After this call, @p aEntry is set to
     * null.
     *
     * @param[in] aEntry  An `OwnedPtr` rvalue reference to the entry to push (always takes ownership).
     */
    void PushAfterTail(OwnedPtr<Type> &&aEntry)
    {
        OT_ASSERT(aEntry != nullptr);
        LinkedList<Type>::PushAfterTail(*aEntry.Release());
    }

    /**
     * Pops an entry from head of the linked list and return an `OwnedPtr` to it.
     *
     * @note This method does not change the popped entry itself, i.e., the popped entry next pointer stays as before.
     *
     * @returns An `OwnedPtr` to the entry that was popped (set to null if list of empty).
     */
    OwnedPtr<Type> Pop(void) { return OwnedPtr<Type>(LinkedList<Type>::Pop()); }

    /**
     * Removes a given entry from the linked list and returns an `OwnedPtr` to it.
     *
     * Searches the list for @p aEntry, and if found, removes it from the list and transfers ownership to the returned
     * `OwnedPtr`.
     *
     * @note This method does not change the removed entry itself (which is returned in case of success), i.e., the
     * entry next pointer stays as before.
     *
     * @param[in] aEntry  The entry to remove.
     *
     * @returns An `OwnedPtr` to the entry that was removed (set to null if @p aEntry is not in the list).
     */
    [[nodiscard]] OwnedPtr<Type> Remove(const Type &aEntry)
    {
        return OwnedPtr<Type>((LinkedList<Type>::Remove(aEntry) == kErrorNone) ? &AsNonConst(aEntry) : nullptr);
    }

    /**
     * Removes and frees a given entry from the linked list.
     *
     * Searches the list for @p aEntry, and if found, removes and frees it. If @p aEntry is not in the list, no action
     * is taken.
     *
     * @param[in] aEntry  The entry to remove and free.
     *
     * @retval TRUE    The @p aEntry was found, removed, and freed.
     * @retval FALSE   The @p aEntry was not found in the list.
     */
    bool RemoveAndFree(const Type &aEntry)
    {
        bool didRemove = (LinkedList<Type>::Remove(aEntry) == kErrorNone);

        if (didRemove)
        {
            // Free via `OwnedPtr` so types with private `Free()` only need `friend class OwnedPtr`.
            OwnedPtr<Type> ownedEntry(&AsNonConst(aEntry));
        }

        return didRemove;
    }

    /**
     * Removes an entry matching a given set of conditions from the linked list.
     *
     * To check that an entry matches, the `Matches()` method is invoked on each `Type` entry in the list. The
     * `Matches()` method with the same set of `Args` input types should be provided by the `Type` class accordingly:
     *
     *      bool Type::Matches(const Args &...) const
     *
     * @note This method does not change the removed entry itself (which is returned in case of success), i.e., the
     * entry next pointer stays as before.
     *
     * @param[in]  aArgs       The args to pass to `Matches()`.
     *
     * @returns An `OwnedPtr` to the entry that was removed (set to null if there is no matching entry to remove).
     */
    template <typename... Args> OwnedPtr<Type> RemoveMatching(const Args &...aArgs)
    {
        return OwnedPtr<Type>(LinkedList<Type>::RemoveMatching(aArgs...));
    }

    /**
     * Removes all entries in the list matching given set of conditions from the list and adds them to a new list.
     *
     * To check that an entry matches, the `Matches()` method is invoked on each `Type` entry in the list. The
     * `Matches()` method with the same set of `Args` input types should be provided by the `Type` class accordingly:
     *
     *      bool Type::Matches(const Args &...) const
     *
     * The ownership of the removed entries is transferred from the original list to the @p aRemovedList.
     *
     * @param[in] aRemovedList The list to add the removed entries to.
     * @param[in] aArgs       The args to pass to `Matches()`.
     */
    template <typename... Args> void RemoveAllMatching(OwningList &aRemovedList, const Args &...aArgs)
    {
        LinkedList<Type>::RemoveAllMatching(aRemovedList, aArgs...);
    }

    /**
     * Removes and frees all entries in the list matching a given set of conditions.
     *
     * To check that an entry matches, the `Matches()` method is invoked on each `Type` entry in the list. The
     * `Matches()` method with the same set of `Args` input types should be provided by the `Type` class accordingly:
     *
     *      bool Type::Matches(const Args &...) const
     *
     * @param[in] aArgs       The args to pass to `Matches()`.
     *
     * @retval TRUE    At least one matching entry was removed.
     * @retval FALSE   No matching entry was found.
     */
    template <typename... Args> bool RemoveAndFreeAllMatching(const Args &...aArgs)
    {
        OwningList removedList;

        RemoveAllMatching(removedList, aArgs...);
        return !removedList.IsEmpty();
    }

    // Explicitly prevent certain unsafe inherited methods from `LinkedList` from being used.

    Type *PopAfter(Type *aPrevEntry) = delete;
    void  SetHead(Type *aHead)       = delete;
};

} // namespace ot

#endif // OT_CORE_COMMON_OWNING_LIST_HPP_
