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
 * @brief
 *  This file defines the OpenThread Thread Direct Wake Initiator APIs.
 */

#ifndef OPENTHREAD_THREAD_DIRECT_INITIATOR_H_
#define OPENTHREAD_THREAD_DIRECT_INITIATOR_H_

#include <stdbool.h>
#include <stdint.h>

#include <openthread/error.h>
#include <openthread/instance.h>
#include <openthread/thread_direct.h>
#include <openthread/platform/radio.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @addtogroup api-thread-direct-initiator
 *
 * @brief
 *   This module includes functions and definitions for Thread Direct (TD) Wake Initiator.
 *
 *   The APIs in this module require Thread Direct Wake Initiator functionality to be enabled via
 *   `OPENTHREAD_CONFIG_TD_WAKE_INITIATOR_ENABLE`.
 *
 * @note
 *   The Thread Direct Wake Initiator APIs are provisional and work in progress. Not all functions are fully
 *   implemented yet, and the API definitions may change in future revisions.
 *
 * @{
 */

#define OT_THREAD_DIRECT_INITIATOR_CHANNEL 20         ///< Default Wake radio channel (channel 20, page 0).
#define OT_THREAD_DIRECT_INITIATOR_INTERVAL 7500      ///< Default Wake Interval in microseconds (7.5 ms).
#define OT_THREAD_DIRECT_INITIATOR_DURATION 1090000   ///< Default Wake Duration in microseconds (1090 ms).
#define OT_THREAD_DIRECT_INITIATOR_RENDEZVOUS_TIME 15 ///< Default Rendezvous Time (9.375 ms).
#define OT_THREAD_DIRECT_INITIATOR_RETRY_INTERVAL 3   ///< Default Retry Interval (7.5 ms).
#define OT_THREAD_DIRECT_INITIATOR_RETRY_COUNT 8      ///< Default Retry Count (8 retries).

/**
 * An opaque type representing an active Thread Direct Wake Initiator session in OpenThread.
 *
 * Multiple `otThreadDirectInitiator` instances may be active concurrently (up to platform/configuration limits).
 *
 * Lifetime of an `otThreadDirectInitiator`:
 * - Created and started via `otThreadDirectInitiatorStart()`.
 * - Remains valid while transmitting Wake frames and while draining any remaining advertised Connection Windows
 *   after the last transmitted Wake frame.
 * - Automatically freed immediately after `otThreadDirectInitiatorDoneCallback` is invoked, or immediately when
 *   `otThreadDirectInitiatorStop()` is called. Once freed, the pointer is no longer valid and MUST NOT be used.
 */
typedef struct otThreadDirectInitiator otThreadDirectInitiator;

/**
 * Pointer to a function called when an `otThreadDirectInitiator` finishes.
 *
 * This callback is invoked at most once at the end of the initiator's lifetime (it is not invoked if the caller
 * explicitly calls `otThreadDirectInitiatorStop()`). Upon return from this callback, @p aInitiator is automatically
 * freed and MUST NOT be used afterward. There is no need to call `otThreadDirectInitiatorStop()` on @p aInitiator from
 * within this callback (doing so is a harmless no-op).
 *
 * Possible values for @p aError are:
 * - `OT_ERROR_NONE`: The initiator completed all Wake frame transmissions and listened in all advertised Connection
 *   Windows.
 * - `OT_ERROR_ABORT`: The initiator was aborted before completion because its associated `otThreadDirectKey` was
 *   unregistered (via `otThreadDirectUnregisterKey()` or `otThreadDirectUnregisterAllKeys()`).
 *
 * @param[in] aInitiator  The `otThreadDirectInitiator` that finished.
 * @param[in] aError      `OT_ERROR_NONE` on normal completion, or `OT_ERROR_ABORT` if aborted.
 * @param[in] aContext    The user context pointer (`mDoneCallbackContext` in `otThreadDirectInitiatorConfig`).
 */
typedef void (*otThreadDirectInitiatorDoneCallback)(otThreadDirectInitiator *aInitiator,
                                                    otError                  aError,
                                                    void                    *aContext);

/**
 * Pointer to a function that is called when a valid Thread Direct Link Request frame is received by an
 * `otThreadDirectInitiator` during one of its Connection Windows.
 *
 * Inside this callback (or afterward while @p aInitiator remains active), the caller can call
 * `otThreadDirectInitiatorGetRequestInfo()` to retrieve details of the received Link Request, and
 * `otThreadDirectInitiatorEstablishLink()` to accept the request and initiate establishment of a Thread Direct Link.
 * The caller MAY also call `otThreadDirectInitiatorStop()` from within this callback to stop and free @p aInitiator.
 *
 * OpenThread retains only the most recently received Link Request for @p aInitiator (a subsequent Link Request
 * replaces the previously stored one), so the caller SHOULD process the request promptly.
 *
 * @param[in] aInitiator  The `otThreadDirectInitiator` that received the Link Request.
 * @param[in] aContext    The user context pointer (`mRequestCallbackContext` in `otThreadDirectInitiatorConfig`).
 */
typedef void (*otThreadDirectInitiatorRequestCallback)(otThreadDirectInitiator *aInitiator, void *aContext);

/**
 * Represents the configuration parameters for starting an `otThreadDirectInitiator`.
 *
 * To ensure forward compatibility as new fields may be added in future revisions, the caller MUST zero-initialize
 * (`memset` to zero) this structure before setting its fields.
 *
 * For `mWakeChannel`, setting it to `0` selects the spec-mandated default (`OT_THREAD_DIRECT_INITIATOR_CHANNEL`).
 * Specifying a value other than `0` or the spec-mandated default makes the operation non-compliant with the
 * specification and is intended for testing purposes only. Callers SHOULD either leave `mWakeChannel` set to `0` or
 * set it to `OT_THREAD_DIRECT_INITIATOR_CHANNEL`.
 *
 * For `mWakeInterval`, `mWakeDuration`, and `mRendezvousTime`, setting a field to `0` selects its specification
 * default (`OT_THREAD_DIRECT_INITIATOR_INTERVAL`, `OT_THREAD_DIRECT_INITIATOR_DURATION`, and
 * `OT_THREAD_DIRECT_INITIATOR_RENDEZVOUS_TIME`, respectively). `mWakeInterval` MUST NOT exceed 600 seconds.
 *
 * For Connection Parameters (`mHasConnParams`, `mRetryInterval`, and `mRetryCount`):
 * - When `mHasConnParams` is `FALSE` (default), `mRetryInterval` and `mRetryCount` are ignored and the specification
 *   defaults (`OT_THREAD_DIRECT_INITIATOR_RETRY_INTERVAL` and `OT_THREAD_DIRECT_INITIATOR_RETRY_COUNT`) are used.
 * - When `mHasConnParams` is `TRUE`, `mRetryInterval` (`1..16`, or `0` for default) and `mRetryCount` (`0..15`) are
 *   used as configured (allowing `mRetryCount` to be `0` for a single Connection Window with no retries).
 *
 * For `mLinkChannel`, `0` omits the optional Channel field from the Wake Command payload (indicating that Connection
 * Windows use the same channel as `mWakeChannel`).
 *
 * For destination addressing:
 * - When `mIsUnicast` is `FALSE` (default), Wake frames are broadcast. If `mIncludePanId` is `FALSE`, the
 *   Destination Address is omitted from the MAC header. If `mIncludePanId` is `TRUE`, the Destination Address is set
 *   to the 16-bit broadcast address (`0xffff`).
 * - When `mIsUnicast` is `TRUE`, Wake frames are unicast to `mDstExtAddress`.
 * - When `mIncludePanId` is `TRUE`, the device's configured MAC PAN ID is included as the Destination PAN ID in the
 *   Wake frame MAC header. When `FALSE` (default), Destination PAN ID is omitted.
 *
 * `mKey` MUST be a non-`NULL` pointer to a registered `otThreadDirectKey` (used to secure transmitted Wake frames
 * using MAC Key ID Mode 2 and MIC-32). If `mKey` is `NULL` or invalid, `otThreadDirectInitiatorStart()` fails and
 * returns `NULL`.
 *
 * The `mStartTime` field optionally controls when Wake frame transmissions begin (in radio clock
 * `otPlatRadioGetNow()`):
 * - When `mStartTime` is `0` (recommended for typical use), Wake frame transmissions start as soon as possible when
 *   `otThreadDirectInitiatorStart()` is called.
 * - When `mStartTime` is non-zero, it specifies the target start time (end of SFD) for the periodic Wake frames
 *   (allowing the caller to align Wake transmissions with radio availability or coexistence schedules). If `mStartTime`
 *   is in the past, it is adjusted forward by adding multiples of `mWakeInterval` to determine the upcoming Wake frame
 *   time at or after the current radio time. Future `mStartTime` values MUST NOT exceed 10 minutes ahead of the
 *   current radio time, otherwise `otThreadDirectInitiatorStart()` fails and returns `NULL`.
 */
typedef struct otThreadDirectInitiatorConfig
{
    otThreadDirectKey *mKey; ///< Registered TD key to use.

    /**
     * Callback invoked when the initiator finishes (can be `NULL`).
     *
     * Invoked at most once at the end of the initiator's lifetime with `OT_ERROR_NONE` upon normal completion or
     * `OT_ERROR_ABORT` if aborted (for example, when its associated key is unregistered). Not invoked if the initiator
     * is explicitly stopped via `otThreadDirectInitiatorStop()`.
     */
    otThreadDirectInitiatorDoneCallback mDoneCallback;
    void                               *mDoneCallbackContext; ///< Context pointer passed to `mDoneCallback`.

    /**
     * Callback invoked when a valid Thread Direct Link Request frame is received (can be `NULL`).
     */
    otThreadDirectInitiatorRequestCallback mRequestCallback;
    void                                  *mRequestCallbackContext; ///< Context pointer passed to `mRequestCallback`.

    bool          mIsUnicast;      ///< `TRUE` for unicast to `mDstExtAddress`, `FALSE` for broadcast.
    bool          mIncludePanId;   ///< `TRUE` to include device's MAC PAN ID.
    bool          mHasConnParams;  ///< `TRUE` to use custom `mRetryInterval` and `mRetryCount`.
    uint8_t       mWakeChannel;    ///< Wake radio channel (`0` for default channel).
    uint8_t       mLinkChannel;    ///< Operational channel for Connection Windows (`0` to omit).
    uint8_t       mRendezvousTime; ///< Rendezvous Time in units of 625 microseconds (`0` for default 15).
    uint8_t       mRetryInterval;  ///< Retry Interval in units of 2.5 ms (`1..16`, `0` for default 3).
    uint8_t       mRetryCount;     ///< Retry Count (`0..15`) for Connection Windows.
    uint32_t      mWakeInterval;   ///< Wake Interval in microseconds (max 600 seconds, `0` for default 7500).
    uint32_t      mWakeDuration;   ///< Wake Duration in microseconds (`0` for default 1090000).
    otRadioTime64 mStartTime;      ///< Target start radio time in microseconds (`0` to start immediately).
    otExtAddress  mDstExtAddress;  ///< Target Extended Address (used when `mIsUnicast` is `TRUE`).
} otThreadDirectInitiatorConfig;

/**
 * Represents information about a received Thread Direct Link Request frame.
 *
 * @note This structure is preliminary and additional fields may be added in future revisions.
 */
typedef struct otThreadDirectInitiatorRequestInfo
{
    otRadioTime64 mRxTimestamp; ///< The RX timestamp (in radio clock time) of the Link Request frame.
    otExtAddress  mExtAddress;  ///< The Extended MAC Address of the peer that sent the Link Request.
} otThreadDirectInitiatorRequestInfo;

/**
 * Represents an iterator for iterating through active `otThreadDirectInitiator` instances.
 *
 * Use `otThreadDirectInitiatorInitIterator()` to initialize the iterator before using it with
 * `otThreadDirectInitiatorGetNext()`.
 *
 * The caller MUST NOT access or update the fields in this struct. It is intended for OpenThread internal use only.
 */
typedef struct otThreadDirectInitiatorIterator
{
    void *mPtr;
} otThreadDirectInitiatorIterator;

/**
 * Creates and starts a new Thread Direct Wake Initiator with the given configuration.
 *
 * Wake frames are transmitted without CSMA-CA/CCA and without requesting MAC acknowledgments at the configured
 * `mWakeInterval`. After each Wake frame (and continuing after the Wake transmission phase ends), the initiator
 * listens for incoming Thread Direct Link Requests during the advertised Connection Windows.
 *
 * The caller MUST zero-initialize (`memset` to zero) @p aConfig before populating its fields to ensure forward
 * compatibility with future revisions. OpenThread copies the contents of @p aConfig, so the structure does not need
 * to persist after this function returns.
 *
 * @param[in] aInstance  The OpenThread instance.
 * @param[in] aConfig    The initiator configuration.
 *
 * @returns A pointer to the newly created `otThreadDirectInitiator`, or `NULL` if it could not be created or started
 *          (for example, invalid parameters in @p aConfig, radio does not support scheduled TX, or maximum concurrent
 *          initiators reached).
 */
otThreadDirectInitiator *otThreadDirectInitiatorStart(otInstance                          *aInstance,
                                                      const otThreadDirectInitiatorConfig *aConfig);

/**
 * Immediately stops and frees an active `otThreadDirectInitiator`.
 *
 * Immediately stops any Wake frame transmissions and cancels all remaining Connection Windows. No further callbacks
 * (including `mDoneCallback` and `mRequestCallback`) are invoked for @p aInitiator. Upon return from this function,
 * @p aInitiator is freed and MUST NOT be used again.
 *
 * This function can be called at any time, including from within `otThreadDirectInitiatorRequestCallback`. There is no
 * need to call it on the finished initiator from within `otThreadDirectInitiatorDoneCallback` (doing so is a harmless
 * no-op).
 *
 * @param[in] aInitiator  The active `otThreadDirectInitiator` to stop and free.
 */
void otThreadDirectInitiatorStop(otThreadDirectInitiator *aInitiator);

/**
 * Gets the OpenThread instance associated with an active `otThreadDirectInitiator`.
 *
 * @param[in] aInitiator  The active `otThreadDirectInitiator`.
 *
 * @returns A pointer to the `otInstance` associated with @p aInitiator.
 */
otInstance *otThreadDirectInitiatorGetInstance(otThreadDirectInitiator *aInitiator);

/**
 * Gets the information for the most recently received Thread Direct Link Request frame on an active
 * `otThreadDirectInitiator`.
 *
 * This function can be called from within `otThreadDirectInitiatorRequestCallback` or afterward while @p aInitiator
 * remains active. OpenThread retains only the most recently received Link Request for @p aInitiator (any subsequent
 * Link Request replaces the stored information), so the caller SHOULD retrieve and process it promptly.
 *
 * @param[in]  aInitiator    The active `otThreadDirectInitiator` to query.
 * @param[out] aRequestInfo  A pointer to an `otThreadDirectInitiatorRequestInfo` structure to populate.
 *
 * @retval OT_ERROR_NONE       Successfully retrieved the Link Request information in @p aRequestInfo.
 * @retval OT_ERROR_NOT_FOUND  No valid Link Request information is available.
 */
otError otThreadDirectInitiatorGetRequestInfo(const otThreadDirectInitiator      *aInitiator,
                                              otThreadDirectInitiatorRequestInfo *aRequestInfo);

/**
 * Accepts the most recently received Thread Direct Link Request on an active `otThreadDirectInitiator` and initiates
 * establishment of a Thread Direct Link (`otThreadDirectLink`).
 *
 * This function can be called from within `otThreadDirectInitiatorRequestCallback` or afterward while @p aInitiator
 * remains active, and acts on the latest Link Request reported via `otThreadDirectInitiatorRequestCallback` (and
 * inspectable via `otThreadDirectInitiatorGetRequestInfo()`). This function returns `NULL` if the request cannot be
 * accepted (for example, if no Link Request has been received yet, the latest Link Request was already accepted, or a
 * link could not be allocated/started).
 *
 * The caller MUST zero-initialize (`memset` to zero) @p aLinkConfig before populating its fields. OpenThread copies
 * @p aLinkConfig, so it does not need to persist after this call returns.
 *
 * @note Thread Direct Link establishment is preliminary and subject to update in future revisions.
 *
 * @param[in] aInitiator   The active `otThreadDirectInitiator`.
 * @param[in] aLinkConfig  The configuration for the new Thread Direct Link.
 *
 * @returns A pointer to the newly created `otThreadDirectLink`, or `NULL` if the request could not be accepted.
 */
otThreadDirectLink *otThreadDirectInitiatorEstablishLink(otThreadDirectInitiator        *aInitiator,
                                                         const otThreadDirectLinkConfig *aLinkConfig);

/**
 * Initializes an `otThreadDirectInitiatorIterator` to iterate over active `otThreadDirectInitiator` instances.
 *
 * An iterator MUST be initialized before it is used with `otThreadDirectInitiatorGetNext()`. An iterator can be
 * initialized again to restart iteration from the beginning of the list.
 *
 * @param[in]  aInstance  The OpenThread instance.
 * @param[out] aIterator  The iterator to initialize.
 */
void otThreadDirectInitiatorInitIterator(otInstance *aInstance, otThreadDirectInitiatorIterator *aIterator);

/**
 * Iterates through active `otThreadDirectInitiator` instances and returns the next entry.
 *
 * @param[in,out] aIterator  The iterator. MUST be initialized via `otThreadDirectInitiatorInitIterator()`.
 *
 * @returns A pointer to the next active `otThreadDirectInitiator`, or `NULL` if the end of the list is reached.
 */
otThreadDirectInitiator *otThreadDirectInitiatorGetNext(otThreadDirectInitiatorIterator *aIterator);

/**
 * @}
 */

#ifdef __cplusplus
} // extern "C"
#endif

#endif // OPENTHREAD_THREAD_DIRECT_INITIATOR_H_
