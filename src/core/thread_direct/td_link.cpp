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
 *   This file implements Thread Direct Link.
 */

#include "td_link.hpp"

#if OT_CONFIG_THREAD_DIRECT_ENABLE

#include "instance/instance.hpp"

namespace ot {
namespace ThreadDirect {

//---------------------------------------------------------------------------------------------------------------------
// Link

void Link::Init(Instance &aInstance, Key &aKey)
{
    InstanceLocatorInit::Init(aInstance);

    mNext = nullptr;
    mKey  = &aKey;
}

//---------------------------------------------------------------------------------------------------------------------
// LinkManager

LinkManager::LinkManager(Instance &aInstance)
    : InstanceLocator(aInstance)
{
}

#if OPENTHREAD_CONFIG_TD_LINK_USE_HEAP_ENABLE
LinkManager::~LinkManager(void)
{
    Link *link;

    while ((link = mLinks.Pop()) != nullptr)
    {
        link->Free();
    }
}
#endif

Link *LinkManager::AllocateLink(void)
{
    Link *link;

#if OPENTHREAD_CONFIG_TD_LINK_USE_HEAP_ENABLE
    if ((kMaxLinks != 0) && (mLinks.CountAllEntries() >= kMaxLinks))
    {
        link = nullptr;
    }
    else
    {
        link = Link::Allocate();
    }
#else
    link = mPool.Allocate();
#endif

    return link;
}

void LinkManager::FreeLink(Link &aLink)
{
#if OPENTHREAD_CONFIG_TD_LINK_USE_HEAP_ENABLE
    aLink.Free();
#else
    mPool.Free(aLink);
#endif
}

void LinkManager::HandleKeyUnregistered(Key &aKey)
{
    Link *link;

    while ((link = mLinks.RemoveMatching(aKey)) != nullptr)
    {
        FreeLink(*link);
    }
}

} // namespace ThreadDirect
} // namespace ot

#endif // OT_CONFIG_THREAD_DIRECT_ENABLE
