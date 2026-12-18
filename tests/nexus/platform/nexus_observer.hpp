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
 *   This file includes definitions for the Nexus simulation observer.
 */

#ifndef OT_NEXUS_PLATFORM_NEXUS_OBSERVER_HPP_
#define OT_NEXUS_PLATFORM_NEXUS_OBSERVER_HPP_

#include "openthread-core-config.h"

#include <stdint.h>

#include <openthread/platform/logging.h>
#include <openthread/platform/toolchain.h>

#include "common/linked_list.hpp"

namespace ot {
namespace Nexus {

class Node;

/**
 * Represents an observer for the Nexus simulation.
 *
 * This class defines the interface for receiving simulation events from the Nexus core.
 */
class Observer : public LinkedListEntry<Observer>
{
public:
    /**
     * Represents a transmitted radio packet event observed on the simulated medium.
     */
    struct PacketEvent
    {
        uint64_t       mTimestampUs;   ///< TX SFD timestamp in microseconds.
        uint32_t       mSenderId;      ///< Sender node ID.
        uint32_t       mDestinationId; ///< Destination node ID, or `0xffff` for broadcast/unresolved.
        uint8_t        mChannel;       ///< IEEE 802.15.4 channel number.
        uint64_t       mDurationUs;    ///< Frame air-time duration in microseconds.
        int8_t         mTxPowerDbm;    ///< Transmit power in dBm.
        const uint8_t *mData;          ///< Pointer to PSDU frame bytes (valid only during `OnPacketEvent()`).
        uint16_t       mLength;        ///< Length of PSDU frame in bytes.
        bool           mIsAck;         ///< `true` if this packet is an Imm-ACK or Enh-ACK frame.
    };

    virtual ~Observer(void) = default;

    /**
     * This method is called when a node state has changed.
     *
     * @param[in] aNode  A pointer to the node whose state has changed.
     */
    virtual void OnNodeStateChanged(Node *aNode) = 0;

    /**
     * This method is called when a simulated node has been removed.
     *
     * @param[in] aNodeId  The ID of the removed node.
     */
    virtual void OnNodeRemoved(uint32_t aNodeId) { OT_UNUSED_VARIABLE(aNodeId); }

    /**
     * This method is called when a link state between two nodes has been updated.
     *
     * @param[in] aSrcId    The source node ID.
     * @param[in] aDstId    The destination node ID.
     * @param[in] aIsActive TRUE if the link is active, FALSE otherwise.
     */
    virtual void OnLinkUpdate(uint32_t aSrcId, uint32_t aDstId, bool aIsActive) = 0;

    /**
     * This method is called when a packet event occurs.
     *
     * @param[in] aEvent  The observed packet event metadata and PSDU payload.
     */
    virtual void OnPacketEvent(const PacketEvent &aEvent) = 0;

    /**
     * This method is called to clear all events.
     */
    virtual void OnClearEvents(void) = 0;

    /**
     * This method is called to notify a heartbeat with current simulation time.
     *
     * @param[in] aTimestampUs  The current simulation time in microseconds.
     */
    virtual void OnHeartbeat(uint64_t aTimestampUs) = 0;

    /**
     * This method is called when a simulated node outputs a log line.
     *
     * @param[in] aNodeId    The ID of the node that emitted the log line.
     * @param[in] aLogLevel  The OpenThread log level of the log line.
     * @param[in] aLogLine   A pointer to the null-terminated log line (valid only during `OnLogOutput()`).
     */
    virtual void OnLogOutput(uint32_t aNodeId, otLogLevel aLogLevel, const char *aLogLine)
    {
        OT_UNUSED_VARIABLE(aNodeId);
        OT_UNUSED_VARIABLE(aLogLevel);
        OT_UNUSED_VARIABLE(aLogLine);
    }

    /**
     * This method is called to dump the current simulation state.
     */
    virtual void DumpState(void) = 0;

    /**
     * This method indicates whether or not the observer is connected.
     *
     * @retval TRUE   If the observer is connected.
     * @retval FALSE  If the observer is not connected.
     */
    virtual bool IsConnected(void) const = 0;

private:
    friend class LinkedListEntry<Observer>;
    Observer *mNext;
};

} // namespace Nexus
} // namespace ot

#endif // OT_NEXUS_PLATFORM_NEXUS_OBSERVER_HPP_
