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
 *   This file includes definitions for Thread Direct Link.
 */

#ifndef OT_CORE_THREAD_DIRECT_TD_LINK_HPP_
#define OT_CORE_THREAD_DIRECT_TD_LINK_HPP_

#include "openthread-core-config.h"

#if OT_CONFIG_THREAD_DIRECT_ENABLE

#include <openthread/thread_direct.h>

#include "common/as_core_type.hpp"
#include "common/clearable.hpp"
#include "common/heap_allocatable.hpp"
#include "common/linked_list.hpp"
#include "common/locator.hpp"
#include "common/non_copyable.hpp"
#include "common/pool.hpp"
#include "thread_direct/td_types.hpp"

//----------------------------------------------------------------------------------------------------------------------

struct otThreadDirectLink
{
};

namespace ot {
namespace ThreadDirect {

class KeyManager;
class LinkManager;

/**
 * Represents a Thread Direct Link between two peers.
 */
class Link : public otThreadDirectLink,
             public InstanceLocatorInit,
             public LinkedListEntry<Link>,
#if OPENTHREAD_CONFIG_TD_LINK_USE_HEAP_ENABLE
             public Heap::Allocatable<Link>,
#endif
             private NonCopyable
{
    friend class LinkedList<Link>;
    friend class LinkedListEntry<Link>;
    friend class LinkManager;

public:
    /**
     * Represents the configuration for a `Link`.
     */
    class Config : public otThreadDirectLinkConfig, public Clearable<Config>
    {
    };

private:
    void Init(Instance &aInstance, Key &aKey);
    bool Matches(const Key &aKey) const { return mKey == &aKey; }

    Link *mNext;
    Key  *mKey;
};

/**
 * Manages active Thread Direct Links.
 */
class LinkManager : public InstanceLocator, private NonCopyable
{
    friend class ot::Instance;
    friend class Link;
    friend class KeyManager;

public:
    /**
     * Represents the linked list of active Thread Direct Links.
     */
    typedef LinkedList<Link> LinkList;

    /**
     * Initializes the `LinkManager` object.
     *
     * @param[in] aInstance  A reference to the OpenThread instance.
     */
    explicit LinkManager(Instance &aInstance);

#if OPENTHREAD_CONFIG_TD_LINK_USE_HEAP_ENABLE
    /**
     * Destroys the `LinkManager` object and frees any heap-allocated `Link` entries.
     */
    ~LinkManager(void);
#endif

    /**
     * Gets the list of active Thread Direct Links.
     *
     * @returns A constant reference to the `LinkList`.
     */
    const LinkList &GetLinkList(void) const { return mLinks; }

    /**
     * Gets the list of active Thread Direct Links.
     *
     * @returns A reference to the `LinkList`.
     */
    LinkList &GetLinkList(void) { return mLinks; }

private:
    static constexpr uint16_t kMaxLinks = OPENTHREAD_CONFIG_TD_MAX_LINKS;

    [[nodiscard]] Link *AllocateLink(void);
    void                FreeLink(Link &aLink);
    void                HandleKeyUnregistered(Key &aKey);

    LinkedList<Link> mLinks;
#if !OPENTHREAD_CONFIG_TD_LINK_USE_HEAP_ENABLE
    Pool<Link, kMaxLinks> mPool;
#endif
};

} // namespace ThreadDirect

DefineCoreType(otThreadDirectLink, ThreadDirect::Link);
DefineCoreType(otThreadDirectLinkConfig, ThreadDirect::Link::Config);

} // namespace ot

#endif // OT_CONFIG_THREAD_DIRECT_ENABLE

#endif // OT_CORE_THREAD_DIRECT_TD_LINK_HPP_
