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
#include <openthread/tasklet.h>
#include <openthread/thread_direct.h>
#include <openthread/thread_direct_initiator.h>
#include <openthread/thread_direct_listener.h>
#include <openthread/platform/alarm-micro.h>
#include <openthread/platform/alarm-milli.h>
#include <openthread/platform/radio.h>

#include "test_platform.h"
#include "test_util.hpp"

#include "instance/instance.hpp"
#include "thread_direct/td_commands.hpp"

namespace ot {
namespace ThreadDirect {

#if OPENTHREAD_CONFIG_TD_WAKE_INITIATOR_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE

static otRadioCaps   sRadioCaps              = OT_RADIO_CAPS_SCHEDULED_TX;
static otRadioTime64 sRadioNow               = 1000000ULL;
static otRadioFrame  sScheduledTxFrame       = {};
static uint8_t       sScheduledTxPsdu[128]   = {};
static otRadioIeInfo sScheduledTxIeInfo      = {};
static uint32_t      sScheduleTxCount        = 0;
static uint32_t      sCancelScheduledTxCount = 0;
static otRadioTime64 sLastScheduledTxTime    = 0;
static otError       sScheduleTxReturnError  = OT_ERROR_NONE;
static otError       sCancelReturnError      = OT_ERROR_NONE;
static uint32_t      sReceiveAtCount         = 0;
static uint8_t       sLastReceiveAtChannel   = 0;
static uint32_t      sLastReceiveAtStart     = 0;
static uint32_t      sLastReceiveAtDuration  = 0;
static bool          sMicroAlarmRunning      = false;
static uint32_t      sMicroAlarmTime         = 0;
static bool          sMilliAlarmRunning      = false;
static uint32_t      sMilliAlarmTime         = 0;
static uint32_t      sMilliClockOffset       = 0;

extern "C" {

otRadioCaps otPlatRadioGetCaps(otInstance *) { return sRadioCaps; }

uint64_t otPlatRadioGetNow(otInstance *) { return sRadioNow; }

otError otPlatRadioReceiveAt(otInstance *, uint8_t aChannel, uint32_t aStart, uint32_t aDuration)
{
    sReceiveAtCount++;
    sLastReceiveAtChannel  = aChannel;
    sLastReceiveAtStart    = aStart;
    sLastReceiveAtDuration = aDuration;

    return OT_ERROR_NONE;
}

void otPlatAlarmMicroStartAt(otInstance *, uint32_t aT0, uint32_t aDt)
{
    sMicroAlarmRunning = true;
    sMicroAlarmTime    = aT0 + aDt;
}

void otPlatAlarmMicroStop(otInstance *) { sMicroAlarmRunning = false; }

uint32_t otPlatAlarmMicroGetNow(void) { return static_cast<uint32_t>(sRadioNow); }

void otPlatAlarmMilliStartAt(otInstance *, uint32_t aT0, uint32_t aDt)
{
    sMilliAlarmRunning = true;
    sMilliAlarmTime    = aT0 + aDt;
}

void otPlatAlarmMilliStop(otInstance *) { sMilliAlarmRunning = false; }

uint32_t otPlatAlarmMilliGetNow(void)
{
    return static_cast<uint32_t>(sRadioNow / Time::kOneMsecInUsec) + sMilliClockOffset;
}

otRadioFrame *otPlatRadioGetScheduledTxFrame(otInstance *)
{
    return ((sRadioCaps & OT_RADIO_CAPS_SCHEDULED_TX) != 0) ? &sScheduledTxFrame : nullptr;
}

otError otPlatRadioScheduleTx(otInstance *, otRadioTime64 aTxTime)
{
    sScheduleTxCount++;
    sLastScheduledTxTime = aTxTime;

    return sScheduleTxReturnError;
}

otError otPlatRadioCancelScheduledTx(otInstance *)
{
    sCancelScheduledTxCount++;

    return sCancelReturnError;
}

} // extern "C"

class UnitTester
{
public:
    using TimedRx              = Initiator::TimedRx;
    using ConnWindowSearchMode = Initiator::ConnWindowSearchMode;

    static constexpr ConnWindowSearchMode kNextConnWindowAtOrAfter  = Initiator::kNextConnWindowAtOrAfter;
    static constexpr ConnWindowSearchMode kPrevConnWindowAtOrBefore = Initiator::kPrevConnWindowAtOrBefore;

    static constexpr uint32_t kRendezvousTimeUnit    = WakeCommand::RendezvousTimeToUsec(1);
    static constexpr uint32_t kRetryIntervalUnit     = WakeCommand::RetryIntervalToUsec(1);
    static constexpr uint32_t kConnWindowDuration    = Initiator::kConnWindowDuration;
    static constexpr uint32_t kConnWindowEndMargin   = Initiator::kConnWindowEndMargin;
    static constexpr uint32_t kCompletionGracePeriod = Initiator::kCompletionGracePeriod;
    static constexpr uint32_t kTimedRxTimeAhead      = OPENTHREAD_CONFIG_MAC_TIMED_RX_TIME_AHEAD;

    static void SetKeyFrameCounter(Key &aKey, uint32_t aFrameCounter) { aKey.SetFrameCounters(aFrameCounter); }

    static Error DetermineConnWindow(const Initiator     &aInitiator,
                                     ConnWindowSearchMode aMode,
                                     Radio::Time64        aTime,
                                     TimedRx             &aTimedRx)
    {
        return aInitiator.DetermineConnWindow(aMode, aTime, aTimedRx);
    }

    static bool IsExpireTimerRunning(Instance &aInstance)
    {
        return aInstance.Get<InitiatorManager>().mTimer.IsRunning();
    }

    static bool CallProcessRxFrame(Instance &aInstance, Mac::RxFrame &aRxFrame)
    {
        Mac::RxFrame::ParseInfo frameInfo;

        IgnoreError(frameInfo.ParseFrom(aRxFrame, Mac::Frame::kParseFully));

        return aInstance.Get<InitiatorManager>().ProcessRxFrame(frameInfo);
    }
};

//----------------------------------------------------------------------------------------------------------------------

static constexpr Mac::PanId kDevicePanId    = 0x1234;
static constexpr uint8_t    kSrcExtBytes[8] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70, 0x80};
static constexpr uint8_t    kDstExtBytes[8] = {0xa1, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8};

static void ResetPlatformState(otRadioTime64 aNow = 1000000ULL, otRadioCaps aCaps = OT_RADIO_CAPS_SCHEDULED_TX)
{
    sRadioCaps = aCaps;
    sRadioNow  = aNow;

    ClearAllBytes(sScheduledTxFrame);
    ClearAllBytes(sScheduledTxPsdu);
    ClearAllBytes(sScheduledTxIeInfo);
    sScheduledTxFrame.mPsdu                 = sScheduledTxPsdu;
    sScheduledTxFrame.mInfo.mTxInfo.mIeInfo = &sScheduledTxIeInfo;

    sScheduleTxCount        = 0;
    sCancelScheduledTxCount = 0;
    sLastScheduledTxTime    = 0;
    sScheduleTxReturnError  = OT_ERROR_NONE;
    sCancelReturnError      = OT_ERROR_NONE;
    sReceiveAtCount         = 0;
    sLastReceiveAtChannel   = 0;
    sLastReceiveAtStart     = 0;
    sLastReceiveAtDuration  = 0;
    sMicroAlarmRunning      = false;
    sMicroAlarmTime         = 0;
    sMilliAlarmRunning      = false;
    sMilliAlarmTime         = 0;
    sMilliClockOffset       = 0;
}

static void DrainTasklets(Instance *aInstance)
{
    while (otTaskletsArePending(aInstance))
    {
        otTaskletsProcess(aInstance);
    }
}

static Instance *InitTestInstance(void)
{
    Instance       *instance;
    Mac::SubMac    *subMac;
    Mac::ExtAddress srcExtAddr;

    instance = testInitInstance();
    VerifyOrQuit(instance != nullptr);

    subMac = &instance->Get<Mac::SubMac>();
    srcExtAddr.Set(kSrcExtBytes);
    subMac->SetExtAddress(srcExtAddr);
    subMac->SetPanId(kDevicePanId);
    SuccessOrQuit(subMac->Enable());

    DrainTasklets(instance);

    return instance;
}

static otThreadDirectKey *RegisterTestKey(Instance *aInstance, uint8_t aSeed)
{
    otThreadDirectKeyMaterial keyMat;
    otThreadDirectKeyId       keyId;
    otThreadDirectKey        *key;

    ClearAllBytes(keyMat);

    for (uint8_t i = 0; i < sizeof(keyMat.mKeyMaterial.mKey.m8); i++)
    {
        keyMat.mKeyMaterial.mKey.m8[i] = static_cast<uint8_t>(aSeed + i);
    }

    for (uint8_t i = 0; i < sizeof(keyId.m8); i++)
    {
        keyId.m8[i] = static_cast<uint8_t>(0xa0 + aSeed + i);
    }

    key = otThreadDirectRegisterKey(aInstance, &keyMat, &keyId);
    VerifyOrQuit(key != nullptr);

    return key;
}

static void VerifyScheduledWakeFrame(const otThreadDirectInitiatorConfig &aConfig,
                                     const Key                           &aKey,
                                     uint32_t                             aExpectedFrameCounter)
{
    Mac::RxFrame            rxFrame;
    uint8_t                 psduCopy[OT_RADIO_FRAME_MAX_SIZE];
    Mac::RxFrame::ParseInfo rxInfo;
    Mac::ExtAddress         expectedSrcAddr;
    KeyId                   parsedKeyId;
    WakeCommand::Info       cmdInfo;
    uint8_t                 expectedWakeChannel;
    uint8_t                 expectedRendezvousTime;

    expectedWakeChannel = (aConfig.mWakeChannel == 0) ? OT_THREAD_DIRECT_INITIATOR_CHANNEL : aConfig.mWakeChannel;
    expectedRendezvousTime =
        (aConfig.mRendezvousTime == 0) ? OT_THREAD_DIRECT_INITIATOR_RENDEZVOUS_TIME : aConfig.mRendezvousTime;

    // Verify radio TX frame attributes.
    VerifyOrQuit(sScheduledTxFrame.mLength > 0);
    VerifyOrQuit(sScheduledTxFrame.mLength <= sizeof(psduCopy));
    VerifyOrQuit(sScheduledTxFrame.mChannel == expectedWakeChannel);
    VerifyOrQuit(!sScheduledTxFrame.mInfo.mTxInfo.mCsmaCaEnabled);
    VerifyOrQuit(sScheduledTxFrame.mInfo.mTxInfo.mIsSecurityProcessed);
    VerifyOrQuit(sScheduledTxFrame.mInfo.mTxInfo.mIsHeaderUpdated);

    // Copy PSDU into an `RxFrame` and parse it as a receiver would.
    ClearAllBytes(rxFrame);
    memcpy(psduCopy, sScheduledTxFrame.mPsdu, sScheduledTxFrame.mLength);
    rxFrame.mPsdu    = psduCopy;
    rxFrame.mLength  = sScheduledTxFrame.mLength;
    rxFrame.mChannel = sScheduledTxFrame.mChannel;

    SuccessOrQuit(rxInfo.ParseFrom(rxFrame, Mac::Frame::kParseFully));
    VerifyOrQuit(rxInfo.mParsedFully);
    VerifyOrQuit(rxInfo.mType == Mac::Frame::kTypeMacCmd);
    VerifyOrQuit(rxInfo.mVersion == Mac::Frame::kVersion2015);
    VerifyOrQuit(!rxInfo.mIsAckRequest);
    VerifyOrQuit(!rxInfo.mIsSeqNumPresent);
    VerifyOrQuit(rxInfo.mIsSecurityEnabled);
    VerifyOrQuit(rxInfo.mSecurityLevel == Mac::Frame::kSecurityEncMic32);
    VerifyOrQuit(rxInfo.mKeyIdMode == Mac::Frame::kKeyIdMode2);

    // Source PAN ID MUST always be omitted.
    VerifyOrQuit(!rxInfo.mPanIds.IsSourcePresent());

    if (aConfig.mIncludePanId)
    {
        VerifyOrQuit(rxInfo.mPanIds.IsDestinationPresent());
        VerifyOrQuit(rxInfo.mPanIds.GetDestination() == kDevicePanId);
    }
    else
    {
        VerifyOrQuit(!rxInfo.mPanIds.IsDestinationPresent());
    }

    expectedSrcAddr.Set(kSrcExtBytes);
    VerifyOrQuit(rxInfo.mAddrs.mSource.IsExtended());
    VerifyOrQuit(rxInfo.mAddrs.mSource.GetExtended() == expectedSrcAddr);

    if (aConfig.mIsUnicast)
    {
        VerifyOrQuit(rxInfo.mAddrs.mDestination.IsExtended());
        VerifyOrQuit(rxInfo.mAddrs.mDestination.GetExtended() == AsCoreType(&aConfig.mDstExtAddress));
    }
    else if (aConfig.mIncludePanId)
    {
        VerifyOrQuit(rxInfo.mAddrs.mDestination.IsShort());
        VerifyOrQuit(rxInfo.mAddrs.mDestination.GetShort() == Mac::kShortAddrBroadcast);
    }
    else
    {
        VerifyOrQuit(rxInfo.mAddrs.mDestination.IsNone());
    }

    // Verify Key ID and Frame Counter.
    SuccessOrQuit(parsedKeyId.ReadFrom(rxInfo));
    VerifyOrQuit(parsedKeyId == aKey.GetId());
    VerifyOrQuit(rxInfo.mFrameCounter == aExpectedFrameCounter);

    // Verify `mAesKey` was cleared after software AES-CCM.
    VerifyOrQuit(sScheduledTxFrame.mInfo.mTxInfo.mAesKey == nullptr);

    // Decrypt and verify Wake Command payload.
    SuccessOrQuit(rxInfo.ProcessReceiveAesCcm(expectedSrcAddr, aKey.GetKeyMaterial()));
    SuccessOrQuit(cmdInfo.ParseFrom(rxInfo.mPayload));
    VerifyOrQuit(cmdInfo.IsValid());

    VerifyOrQuit(cmdInfo.mHasRendezvousTime == (expectedRendezvousTime != OT_THREAD_DIRECT_INITIATOR_RENDEZVOUS_TIME));
    VerifyOrQuit(cmdInfo.GetRendezvousTime() == expectedRendezvousTime);

    VerifyOrQuit(cmdInfo.mHasConnParams == aConfig.mHasConnParams);
    if (aConfig.mHasConnParams)
    {
        uint8_t expectedRi =
            (aConfig.mRetryInterval == 0) ? OT_THREAD_DIRECT_INITIATOR_RETRY_INTERVAL : aConfig.mRetryInterval;

        VerifyOrQuit(cmdInfo.mRetryInterval == expectedRi);
        VerifyOrQuit(cmdInfo.mRetryCount == aConfig.mRetryCount);
    }

    VerifyOrQuit(cmdInfo.mHasChannel == (aConfig.mLinkChannel != 0));
    if (aConfig.mLinkChannel != 0)
    {
        VerifyOrQuit(cmdInfo.mChannel == aConfig.mLinkChannel);
    }

    VerifyOrQuit(!cmdInfo.mHasActionSelect);
}

//----------------------------------------------------------------------------------------------------------------------

void TestWakeFrameFormatsAndSecurity(void)
{
    struct FrameCase
    {
        bool    mIsUnicast;
        bool    mIncludePanId;
        bool    mHasConnParams;
        uint8_t mWakeChannel;
        uint8_t mLinkChannel;
        uint8_t mRendezvousTime;
        uint8_t mRetryInterval;
        uint8_t mRetryCount;
    };

    static const FrameCase kCases[] = {
        // 1. Broadcast, no PAN ID, all defaults.
        {false, false, false, 0, 0, 0, 0, 0},
        // 2. Broadcast with PAN ID (Row 12: short 0xffff dst + ext src + dst PAN ID only).
        {false, true, false, 20, 15, 25, 0, 0},
        // 3. Unicast without PAN ID (Row 8: ext dst + ext src, no PAN ID) + custom conn params.
        {true, false, true, 11, 0, 10, 5, 12},
        // 4. Unicast with PAN ID (Row 7: ext dst + ext src + dst PAN ID only) + conn params with 0 retries.
        {true, true, true, 26, 22, 200, 0, 0},
    };

    Instance          *instance;
    otThreadDirectKey *key;
    uint32_t           expectedFrameCounter;

    printf("TestWakeFrameFormatsAndSecurity()\n");
    ResetPlatformState();

    instance             = InitTestInstance();
    key                  = RegisterTestKey(instance, 0x10);
    expectedFrameCounter = AsCoreType(key).GetFrameCounter();

    for (const FrameCase &tc : kCases)
    {
        otThreadDirectInitiatorConfig config;
        otThreadDirectInitiator      *initiator;
        uint32_t                      prevScheduleCount = sScheduleTxCount;

        ClearAllBytes(config);
        config.mKey            = key;
        config.mIsUnicast      = tc.mIsUnicast;
        config.mIncludePanId   = tc.mIncludePanId;
        config.mHasConnParams  = tc.mHasConnParams;
        config.mWakeChannel    = tc.mWakeChannel;
        config.mLinkChannel    = tc.mLinkChannel;
        config.mRendezvousTime = tc.mRendezvousTime;
        config.mRetryInterval  = tc.mRetryInterval;
        config.mRetryCount     = tc.mRetryCount;
        memcpy(config.mDstExtAddress.m8, kDstExtBytes, sizeof(kDstExtBytes));

        initiator = otThreadDirectInitiatorStart(instance, &config);
        VerifyOrQuit(initiator != nullptr);

        DrainTasklets(instance);
        VerifyOrQuit(sScheduleTxCount == prevScheduleCount + 1);
        VerifyOrQuit(sLastScheduledTxTime > sRadioNow);

        VerifyScheduledWakeFrame(config, AsCoreType(key), expectedFrameCounter);
        expectedFrameCounter++;
        VerifyOrQuit(AsCoreType(key).GetFrameCounter() == expectedFrameCounter);

        otThreadDirectInitiatorStop(initiator);
        DrainTasklets(instance);
    }

    testFreeInstance(instance);
}

void TestPeriodicSchedulingAndDuration(void)
{
    Instance                     *instance;
    otThreadDirectKey            *key;
    otThreadDirectInitiatorConfig config;
    otThreadDirectInitiator      *initiator;
    uint32_t                      expectedCounter;

    printf("TestPeriodicSchedulingAndDuration()\n");
    ResetPlatformState(1000000ULL);

    instance = InitTestInstance();
    key      = RegisterTestKey(instance, 0x20);

    // 1. Immediate start (`mStartTime == 0`), 3 wake frames (at 1002000, 1009500, 1017000), duration 20000 us.
    ClearAllBytes(config);
    config.mKey          = key;
    config.mWakeInterval = 7500;
    config.mWakeDuration = 20000;

    expectedCounter = AsCoreType(key).GetFrameCounter();

    initiator = otThreadDirectInitiatorStart(instance, &config);
    VerifyOrQuit(initiator != nullptr);
    DrainTasklets(instance);

    VerifyOrQuit(sScheduleTxCount == 1);
    VerifyOrQuit(sLastScheduledTxTime == 1002000ULL);
    VerifyScheduledWakeFrame(config, AsCoreType(key), expectedCounter++);

    // TX 1 completes after normal air time.
    sRadioNow = 1003000ULL;
    otPlatRadioScheduledTxDone(instance, nullptr, OT_ERROR_NONE);
    DrainTasklets(instance);
    VerifyOrQuit(sScheduleTxCount == 2);
    VerifyOrQuit(sLastScheduledTxTime == 1009500ULL);
    VerifyScheduledWakeFrame(config, AsCoreType(key), expectedCounter++);

    // TX 2 gets an early `OT_ERROR_ABORT` while `sRadioNow` is still before `1009500ULL`.
    // Verify it advances by `mWakeInterval` instead of re-scheduling `1009500ULL`.
    sRadioNow = 1009000ULL;
    otPlatRadioScheduledTxDone(instance, nullptr, OT_ERROR_ABORT);
    DrainTasklets(instance);
    VerifyOrQuit(sScheduleTxCount == 3);
    VerifyOrQuit(sLastScheduledTxTime == 1017000ULL);
    VerifyScheduledWakeFrame(config, AsCoreType(key), expectedCounter++);

    // TX 3 completes: next time (1024500) - start (1002000) = 22500 >= 20000, so no further TX is scheduled.
    sRadioNow = 1018000ULL;
    otPlatRadioScheduledTxDone(instance, nullptr, OT_ERROR_NONE);
    DrainTasklets(instance);
    VerifyOrQuit(sScheduleTxCount == 3);

    otThreadDirectInitiatorStop(initiator);
    DrainTasklets(instance);

    // 2. Future `mStartTime` and clock jump skipping multiple missed intervals.
    sRadioNow        = 2000000ULL;
    sScheduleTxCount = 0;

    ClearAllBytes(config);
    config.mKey          = key;
    config.mWakeInterval = 10000;
    config.mWakeDuration = 50000;
    config.mStartTime    = 2005000ULL;

    initiator = otThreadDirectInitiatorStart(instance, &config);
    VerifyOrQuit(initiator != nullptr);
    DrainTasklets(instance);
    VerifyOrQuit(sScheduleTxCount == 1);
    VerifyOrQuit(sLastScheduledTxTime == 2005000ULL);

    // Clock jumps past 2015000 and 2025000 to 2028000 -> next aligned slot is 2035000 (< 2055000).
    sRadioNow = 2028000ULL;
    otPlatRadioScheduledTxDone(instance, nullptr, OT_ERROR_NONE);
    DrainTasklets(instance);
    VerifyOrQuit(sScheduleTxCount == 2);
    VerifyOrQuit(sLastScheduledTxTime == 2035000ULL);

    // Clock jumps past `mWakeStartTime + mWakeDuration` (2055000) -> no more TX scheduled.
    sRadioNow = 2060000ULL;
    otPlatRadioScheduledTxDone(instance, nullptr, OT_ERROR_NONE);
    DrainTasklets(instance);
    VerifyOrQuit(sScheduleTxCount == 2);

    otThreadDirectInitiatorStop(initiator);
    DrainTasklets(instance);

    // 3. Past `mStartTime` phase alignment.
    sRadioNow        = 3000000ULL;
    sScheduleTxCount = 0;

    ClearAllBytes(config);
    config.mKey          = key;
    config.mWakeInterval = 10000;
    config.mWakeDuration = 25000;
    config.mStartTime    = 2973000ULL; // Aligned forward to 3003000.

    initiator = otThreadDirectInitiatorStart(instance, &config);
    VerifyOrQuit(initiator != nullptr);
    DrainTasklets(instance);
    VerifyOrQuit(sScheduleTxCount == 1);
    VerifyOrQuit(sLastScheduledTxTime == 3003000ULL);

    otThreadDirectInitiatorStop(initiator);
    DrainTasklets(instance);

    testFreeInstance(instance);
}

void TestConcurrentInitiatorsAndPreemption(void)
{
    Instance                     *instance;
    otThreadDirectKey            *key1;
    otThreadDirectKey            *key2;
    otThreadDirectInitiatorConfig config1;
    otThreadDirectInitiatorConfig config2;
    otThreadDirectInitiator      *init1;
    otThreadDirectInitiator      *init2;

    printf("TestConcurrentInitiatorsAndPreemption()\n");
    ResetPlatformState(1000000ULL);

    instance = InitTestInstance();
    key1     = RegisterTestKey(instance, 0x30);
    key2     = RegisterTestKey(instance, 0x40);

    // Start `init1` scheduled later at 1010000 (interval 10000, duration 30000 -> 1010000, 1020000, 1030000).
    ClearAllBytes(config1);
    config1.mKey          = key1;
    config1.mWakeChannel  = 20;
    config1.mWakeInterval = 10000;
    config1.mWakeDuration = 30000;
    config1.mStartTime    = 1010000ULL;

    init1 = otThreadDirectInitiatorStart(instance, &config1);
    VerifyOrQuit(init1 != nullptr);
    DrainTasklets(instance);
    VerifyOrQuit(sScheduleTxCount == 1);
    VerifyOrQuit(sLastScheduledTxTime == 1010000ULL);
    VerifyOrQuit(sScheduledTxFrame.mChannel == 20);

    // Start `init2` scheduled earlier at 1004000 (interval 10000, duration 20000 -> 1004000, 1014000).
    // `init2` should preempt `init1`.
    ClearAllBytes(config2);
    config2.mKey          = key2;
    config2.mWakeChannel  = 15;
    config2.mWakeInterval = 10000;
    config2.mWakeDuration = 20000;
    config2.mStartTime    = 1004000ULL;

    init2 = otThreadDirectInitiatorStart(instance, &config2);
    VerifyOrQuit(init2 != nullptr);
    DrainTasklets(instance);
    VerifyOrQuit(sCancelScheduledTxCount == 1);
    VerifyOrQuit(sScheduleTxCount == 2);
    VerifyOrQuit(sLastScheduledTxTime == 1004000ULL);
    VerifyOrQuit(sScheduledTxFrame.mChannel == 15);

    // `init2` TX at 1004000 finishes -> `init1` at 1010000 is next.
    sRadioNow = 1005000ULL;
    otPlatRadioScheduledTxDone(instance, nullptr, OT_ERROR_NONE);
    DrainTasklets(instance);
    VerifyOrQuit(sScheduleTxCount == 3);
    VerifyOrQuit(sLastScheduledTxTime == 1010000ULL);
    VerifyOrQuit(sScheduledTxFrame.mChannel == 20);

    // `init1` TX at 1010000 finishes -> `init2` at 1014000 is next.
    sRadioNow = 1011000ULL;
    otPlatRadioScheduledTxDone(instance, nullptr, OT_ERROR_NONE);
    DrainTasklets(instance);
    VerifyOrQuit(sScheduleTxCount == 4);
    VerifyOrQuit(sLastScheduledTxTime == 1014000ULL);
    VerifyOrQuit(sScheduledTxFrame.mChannel == 15);

    // `init2` TX at 1014000 finishes (`init2` done) -> `init1` at 1020000 is next.
    sRadioNow = 1015000ULL;
    otPlatRadioScheduledTxDone(instance, nullptr, OT_ERROR_NONE);
    DrainTasklets(instance);
    VerifyOrQuit(sScheduleTxCount == 5);
    VerifyOrQuit(sLastScheduledTxTime == 1020000ULL);
    VerifyOrQuit(sScheduledTxFrame.mChannel == 20);

    // While `init1` TX at 1020000 is in flight (`sRadioNow > 1020000`), starting a new initiator must not cancel it.
    sRadioNow = 1020500ULL;
    otThreadDirectInitiatorStop(init2);
    DrainTasklets(instance);

    ClearAllBytes(config2);
    config2.mKey          = key2;
    config2.mWakeChannel  = 18;
    config2.mStartTime    = 1025000ULL;
    config2.mWakeInterval = 10000;
    config2.mWakeDuration = 20000;

    init2 = otThreadDirectInitiatorStart(instance, &config2);
    VerifyOrQuit(init2 != nullptr);
    DrainTasklets(instance);
    VerifyOrQuit(sCancelScheduledTxCount == 1);
    VerifyOrQuit(sScheduleTxCount == 5);
    VerifyOrQuit(sLastScheduledTxTime == 1020000ULL);

    // Once `init1` TX at 1020000 completes, `init2` at 1025000 is scheduled next (and `init1` advanced to 1030000).
    sRadioNow = 1021000ULL;
    otPlatRadioScheduledTxDone(instance, nullptr, OT_ERROR_NONE);
    DrainTasklets(instance);
    VerifyOrQuit(sScheduleTxCount == 6);
    VerifyOrQuit(sLastScheduledTxTime == 1025000ULL);
    VerifyOrQuit(sScheduledTxFrame.mChannel == 18);

    otThreadDirectInitiatorStop(init1);
    otThreadDirectInitiatorStop(init2);
    DrainTasklets(instance);

    testFreeInstance(instance);
}

struct DoneTracker
{
    uint32_t                 mCount;
    otThreadDirectInitiator *mLastInitiator;
    otError                  mLastError;

    void Reset(void)
    {
        mCount         = 0;
        mLastInitiator = nullptr;
        mLastError     = OT_ERROR_NONE;
    }

    static void HandleDone(otThreadDirectInitiator *aInitiator, otError aError, void *aContext)
    {
        DoneTracker *tracker = static_cast<DoneTracker *>(aContext);

        tracker->mCount++;
        tracker->mLastInitiator = aInitiator;
        tracker->mLastError     = aError;
    }
};

void TestStopAndKeyUnregisterCancellation(void)
{
    Instance                     *instance;
    otThreadDirectKey            *key1;
    otThreadDirectKey            *key2;
    otThreadDirectInitiatorConfig config1;
    otThreadDirectInitiatorConfig config2;
    otThreadDirectInitiator      *init1;
    otThreadDirectInitiator      *init2;
    DoneTracker                   tracker;

    printf("TestStopAndKeyUnregisterCancellation()\n");
    ResetPlatformState(1000000ULL);

    instance = InitTestInstance();
    key1     = RegisterTestKey(instance, 0x50);
    key2     = RegisterTestKey(instance, 0x60);

    // 1. Stopping the currently scheduled initiator cancels it and immediately schedules the other initiator.
    ClearAllBytes(config1);
    config1.mKey          = key1;
    config1.mWakeChannel  = 20;
    config1.mWakeInterval = 10000;
    config1.mWakeDuration = 50000;
    config1.mStartTime    = 1005000ULL;

    ClearAllBytes(config2);
    config2.mKey          = key2;
    config2.mWakeChannel  = 25;
    config2.mWakeInterval = 10000;
    config2.mWakeDuration = 50000;
    config2.mStartTime    = 1020000ULL;

    init1 = otThreadDirectInitiatorStart(instance, &config1);
    init2 = otThreadDirectInitiatorStart(instance, &config2);
    VerifyOrQuit(init1 != nullptr);
    VerifyOrQuit(init2 != nullptr);
    DrainTasklets(instance);

    VerifyOrQuit(sScheduleTxCount == 1);
    VerifyOrQuit(sLastScheduledTxTime == 1005000ULL);
    VerifyOrQuit(sScheduledTxFrame.mChannel == 20);

    // Stop `init1` (immediate cancel): should cancel and reschedule `init2`.
    sCancelReturnError = OT_ERROR_NONE;
    otThreadDirectInitiatorStop(init1);
    VerifyOrQuit(sCancelScheduledTxCount == 1);
    DrainTasklets(instance);
    VerifyOrQuit(sScheduleTxCount == 2);
    VerifyOrQuit(sLastScheduledTxTime == 1020000ULL);
    VerifyOrQuit(sScheduledTxFrame.mChannel == 25);

    // 2. Unregistering `key2` while cancel returns `OT_ERROR_BUSY` invokes done callback with `OT_ERROR_ABORT`,
    //    and subsequent `otPlatRadioScheduledTxDone()` does not touch the freed initiator.
    otThreadDirectInitiatorStop(init2);
    DrainTasklets(instance);

    tracker.Reset();
    config2.mDoneCallback        = &DoneTracker::HandleDone;
    config2.mDoneCallbackContext = &tracker;
    config2.mStartTime           = 1030000ULL;

    init2 = otThreadDirectInitiatorStart(instance, &config2);
    VerifyOrQuit(init2 != nullptr);
    DrainTasklets(instance);
    VerifyOrQuit(sScheduleTxCount == 3);
    VerifyOrQuit(sLastScheduledTxTime == 1030000ULL);

    sCancelReturnError = OT_ERROR_BUSY;
    otThreadDirectUnregisterKey(instance, key2);
    VerifyOrQuit(tracker.mCount == 1);
    VerifyOrQuit(tracker.mLastInitiator == init2);
    VerifyOrQuit(tracker.mLastError == OT_ERROR_ABORT);
    VerifyOrQuit(sCancelScheduledTxCount == 3);

    DrainTasklets(instance);

    // Radio finishes the in-flight TX after `init2` was freed: must not crash or reschedule.
    otPlatRadioScheduledTxDone(instance, nullptr, OT_ERROR_NONE);
    DrainTasklets(instance);
    VerifyOrQuit(sScheduleTxCount == 3);

    testFreeInstance(instance);
}

void TestFrameCounterExhaustion(void)
{
    Instance                     *instance;
    otThreadDirectKey            *key1;
    otThreadDirectKey            *key2;
    otThreadDirectInitiatorConfig config1;
    otThreadDirectInitiatorConfig config2;
    otThreadDirectInitiator      *init1;
    otThreadDirectInitiator      *init2;

    printf("TestFrameCounterExhaustion()\n");
    ResetPlatformState(1000000ULL);

    instance = InitTestInstance();
    key1     = RegisterTestKey(instance, 0x70);
    key2     = RegisterTestKey(instance, 0x71);

    // Set frame counter to `0xfffffffe`: one frame should succeed, then `0xffffffff` must not be scheduled.
    UnitTester::SetKeyFrameCounter(AsCoreType(key1), NumericLimits<uint32_t>::kMax - 1);

    ClearAllBytes(config1);
    config1.mKey          = key1;
    config1.mWakeInterval = 7500;
    config1.mWakeDuration = 30000;

    init1 = otThreadDirectInitiatorStart(instance, &config1);
    VerifyOrQuit(init1 != nullptr);
    DrainTasklets(instance);

    VerifyOrQuit(sScheduleTxCount == 1);
    VerifyScheduledWakeFrame(config1, AsCoreType(key1), NumericLimits<uint32_t>::kMax - 1);
    VerifyOrQuit(AsCoreType(key1).GetFrameCounter() == NumericLimits<uint32_t>::kMax);

    // Complete first TX: exhausted initiator must not schedule another TX.
    sRadioNow = 1003000ULL;
    otPlatRadioScheduledTxDone(instance, nullptr, OT_ERROR_NONE);
    DrainTasklets(instance);
    VerifyOrQuit(sScheduleTxCount == 1);

    // A concurrent initiator on another key (starting later) must not be starved by the exhausted initiator.
    ClearAllBytes(config2);
    config2.mKey          = key2;
    config2.mStartTime    = 1010000ULL;
    config2.mWakeInterval = 15000;
    config2.mWakeDuration = 60000;

    init2 = otThreadDirectInitiatorStart(instance, &config2);
    VerifyOrQuit(init2 != nullptr);
    DrainTasklets(instance);

    VerifyOrQuit(sScheduleTxCount == 2);
    VerifyOrQuit(sLastScheduledTxTime == 1010000ULL);
    VerifyScheduledWakeFrame(config2, AsCoreType(key2), 0);

    otThreadDirectInitiatorStop(init1);
    otThreadDirectInitiatorStop(init2);
    DrainTasklets(instance);

    testFreeInstance(instance);

    // Verify `otThreadDirectInitiatorStart()` fails when radio does not support scheduled TX.
    ResetPlatformState(1000000ULL, OT_RADIO_CAPS_NONE);
    instance = InitTestInstance();
    key1     = RegisterTestKey(instance, 0x72);

    ClearAllBytes(config1);
    config1.mKey = key1;
    VerifyOrQuit(otThreadDirectInitiatorStart(instance, &config1) == nullptr);

    testFreeInstance(instance);
}

static Error FindExpectedConnWindowBruteForce(Radio::Time64                    aWakeStartTime,
                                              uint32_t                         aWakeInterval,
                                              uint32_t                         aWakeDuration,
                                              uint8_t                          aRendezvousTime,
                                              uint8_t                          aRetryInterval,
                                              uint8_t                          aRetryCount,
                                              UnitTester::ConnWindowSearchMode aMode,
                                              Radio::Time64                    aTime,
                                              TimeWindow                      &aWindow)
{
    Error         error = kErrorNotFound;
    uint64_t      maxWakeIndex;
    uint64_t      rendezvousOffset;
    uint64_t      retryInterval;
    Radio::Time64 bestStart = 0;
    bool          found     = false;

    aWindow.Clear();

    maxWakeIndex     = (aWakeDuration - 1) / aWakeInterval;
    rendezvousOffset = static_cast<uint64_t>(aRendezvousTime) * UnitTester::kRendezvousTimeUnit;
    retryInterval    = static_cast<uint64_t>(aRetryInterval) * UnitTester::kRetryIntervalUnit;

    for (uint64_t i = 0; i <= maxWakeIndex; i++)
    {
        for (uint8_t k = 0; k <= aRetryCount; k++)
        {
            Radio::Time64 start = aWakeStartTime + i * aWakeInterval + rendezvousOffset + k * retryInterval;
            Radio::Time64 end   = start + UnitTester::kConnWindowDuration;

            switch (aMode)
            {
            case UnitTester::kNextConnWindowAtOrAfter:
                if ((end > aTime) && (!found || (start < bestStart)))
                {
                    bestStart = start;
                    found     = true;
                }
                break;

            case UnitTester::kPrevConnWindowAtOrBefore:
                if ((start <= aTime) && (!found || (start > bestStart)))
                {
                    bestStart = start;
                    found     = true;
                }
                break;
            }
        }
    }

    VerifyOrExit(found);

    aWindow.Init(bestStart, UnitTester::kConnWindowDuration);
    error = kErrorNone;

exit:
    return error;
}

void TestDetermineConnWindow(void)
{
    struct ConnWindowCase
    {
        uint32_t mWakeInterval;
        uint32_t mWakeDuration;
        uint8_t  mRendezvousTime;
        uint8_t  mRetryInterval;
        uint8_t  mRetryCount;
        uint8_t  mLinkChannel;
    };

    static const ConnWindowCase kCases[] = {
        // Default spec parameters (7.5 ms interval, 1.09 s duration, R=15, RI=3, RC=8, same channel).
        {7500, 1090000, 15, 3, 8, 0},
        // Single wake frame, zero retries, default rendezvous time, custom link channel.
        {7500, 1, 0, 1, 0, 15},
        // Exact multiple duration (2 wake frames: i=0 and i=1, not i=2).
        {15000, 30000, 10, 4, 2, 0},
        // Non-multiple RI with gaps between windows (W=7.5 ms, RI=10 ms).
        {7500, 60000, 12, 4, 3, 25},
        // Overlapping windows from RI < kConnWindowDuration (RI=2.5 ms < 3 ms).
        {7500, 100000, 15, 1, 8, 0},
        // Cross-wake overlap that bridges middle of burst, followed by a real gap at the tail (W=5 ms, RI=12.5 ms).
        {5000, 55000, 0, 5, 1, 11},
        // Wake interval <= kConnWindowDuration (W=2 ms <= 3 ms).
        {2000, 25000, 5, 2, 2, 0},
        // CoEx 15 ms wake interval with max RI=16 (40 ms) and max RC=15.
        {15000, 100000, 20, 16, 15, 26},
        // Back-to-back touching windows (W=3 ms == kConnWindowDuration).
        {3000, 15000, 4, 3, 2, 0},
    };

    static const UnitTester::ConnWindowSearchMode kModes[] = {
        UnitTester::kNextConnWindowAtOrAfter,
        UnitTester::kPrevConnWindowAtOrBefore,
    };

    Instance          *instance;
    otThreadDirectKey *key;
    Radio::Time64      startTime = 1000000ULL;

    printf("TestDetermineConnWindow()\n");
    ResetPlatformState(startTime);

    instance = InitTestInstance();
    key      = RegisterTestKey(instance, 0x80);

    for (const ConnWindowCase &tc : kCases)
    {
        otThreadDirectInitiatorConfig config;
        otThreadDirectInitiator      *initiator;
        Radio::Time64                 queryTime;
        uint32_t                      windowCount = 0;
        uint8_t                       effectiveRendezvousTime;
        uint8_t                       expectedChannel;

        sRadioNow = startTime;

        ClearAllBytes(config);
        config.mKey            = key;
        config.mHasConnParams  = true;
        config.mWakeInterval   = tc.mWakeInterval;
        config.mWakeDuration   = tc.mWakeDuration;
        config.mRendezvousTime = tc.mRendezvousTime;
        config.mRetryInterval  = tc.mRetryInterval;
        config.mRetryCount     = tc.mRetryCount;
        config.mLinkChannel    = tc.mLinkChannel;
        config.mStartTime      = startTime;

        effectiveRendezvousTime = AsCoreType(&config).GetRendezvousTime();
        expectedChannel         = AsCoreType(&config).GetLinkChannel();

        initiator = otThreadDirectInitiatorStart(instance, &config);
        VerifyOrQuit(initiator != nullptr);

        // Walk through every distinct window and verify boundary queries in both search modes against the oracle.
        queryTime = 0;

        while (true)
        {
            UnitTester::TimedRx actual;
            TimeWindow          expected;
            Error               actualErr;
            Error               expectedErr;

            actualErr   = UnitTester::DetermineConnWindow(AsCoreType(initiator), UnitTester::kNextConnWindowAtOrAfter,
                                                          queryTime, actual);
            expectedErr = FindExpectedConnWindowBruteForce(startTime, tc.mWakeInterval, tc.mWakeDuration,
                                                           effectiveRendezvousTime, tc.mRetryInterval, tc.mRetryCount,
                                                           UnitTester::kNextConnWindowAtOrAfter, queryTime, expected);

            VerifyOrQuit(actualErr == expectedErr);

            if (actualErr == kErrorNotFound)
            {
                UnitTester::TimedRx prevActual;
                TimeWindow          prevExpected;

                VerifyOrQuit(!actual.IsSpecified());

                // At `queryTime` (after last window ended), `kPrevConnWindowAtOrBefore` must still find the last one.
                SuccessOrQuit(UnitTester::DetermineConnWindow(
                    AsCoreType(initiator), UnitTester::kPrevConnWindowAtOrBefore, queryTime, prevActual));
                SuccessOrQuit(FindExpectedConnWindowBruteForce(
                    startTime, tc.mWakeInterval, tc.mWakeDuration, effectiveRendezvousTime, tc.mRetryInterval,
                    tc.mRetryCount, UnitTester::kPrevConnWindowAtOrBefore, queryTime, prevExpected));
                VerifyOrQuit(prevActual.GetStartTime() == prevExpected.GetStartTime());
                VerifyOrQuit(prevActual.GetDuration() == prevExpected.GetDuration());
                VerifyOrQuit(prevActual.GetChannel() == expectedChannel);
                break;
            }

            VerifyOrQuit(actual.IsSpecified());
            VerifyOrQuit(actual.GetStartTime() == expected.GetStartTime());
            VerifyOrQuit(actual.GetDuration() == expected.GetDuration());
            VerifyOrQuit(actual.GetChannel() == expectedChannel);
            windowCount++;

            // Verify boundary probes around this window in both search modes: start-1, start, start+1, end-1, end.
            {
                Radio::Time64 probes[] = {
                    actual.GetStartTime() - 1, actual.GetStartTime(), actual.GetStartTime() + 1,
                    actual.GetEndTime() - 1,   actual.GetEndTime(),
                };

                for (Radio::Time64 probe : probes)
                {
                    for (UnitTester::ConnWindowSearchMode mode : kModes)
                    {
                        UnitTester::TimedRx probeActual;
                        TimeWindow          probeExpected;
                        Error               probeActualErr;
                        Error               probeExpectedErr;

                        probeActualErr =
                            UnitTester::DetermineConnWindow(AsCoreType(initiator), mode, probe, probeActual);
                        probeExpectedErr = FindExpectedConnWindowBruteForce(
                            startTime, tc.mWakeInterval, tc.mWakeDuration, effectiveRendezvousTime, tc.mRetryInterval,
                            tc.mRetryCount, mode, probe, probeExpected);

                        VerifyOrQuit(probeActualErr == probeExpectedErr);

                        if (probeActualErr == kErrorNone)
                        {
                            VerifyOrQuit(probeActual.IsSpecified());
                            VerifyOrQuit(probeActual.GetStartTime() == probeExpected.GetStartTime());
                            VerifyOrQuit(probeActual.GetDuration() == probeExpected.GetDuration());
                            VerifyOrQuit(probeActual.GetChannel() == expectedChannel);
                        }
                        else
                        {
                            VerifyOrQuit(!probeActual.IsSpecified());
                        }
                    }
                }
            }

            queryTime = actual.GetEndTime();
        }

        VerifyOrQuit(windowCount > 0);

        otThreadDirectInitiatorStop(initiator);
        DrainTasklets(instance);
    }

    // Verify large duration (100 s) in both search modes at boundaries.
    {
        otThreadDirectInitiatorConfig config;
        otThreadDirectInitiator      *initiator;
        UnitTester::TimedRx           win;
        uint64_t                      expectedMaxIndex;
        Radio::Time64                 expectedFirstStart;
        Radio::Time64                 expectedLastStart;
        Radio::Time64                 expectedLastEnd;

        sRadioNow = startTime;

        ClearAllBytes(config);
        config.mKey            = key;
        config.mHasConnParams  = true;
        config.mWakeInterval   = 7500;
        config.mWakeDuration   = 100 * Time::kOneSecondInUsec;
        config.mRendezvousTime = 15;
        config.mRetryInterval  = 3;
        config.mRetryCount     = 8;
        config.mStartTime      = startTime;

        initiator = otThreadDirectInitiatorStart(instance, &config);
        VerifyOrQuit(initiator != nullptr);

        expectedMaxIndex = (config.mWakeDuration - 1) / config.mWakeInterval;
        expectedFirstStart =
            startTime + static_cast<uint64_t>(config.mRendezvousTime) * UnitTester::kRendezvousTimeUnit;
        expectedLastStart =
            expectedFirstStart + expectedMaxIndex * config.mWakeInterval +
            static_cast<uint64_t>(config.mRetryCount) * config.mRetryInterval * UnitTester::kRetryIntervalUnit;
        expectedLastEnd = expectedLastStart + UnitTester::kConnWindowDuration;

        // `kNextConnWindowAtOrAfter`: before first, just before last end, and at last end.
        SuccessOrQuit(UnitTester::DetermineConnWindow(AsCoreType(initiator), UnitTester::kNextConnWindowAtOrAfter,
                                                      startTime, win));
        VerifyOrQuit(win.GetStartTime() == expectedFirstStart);
        VerifyOrQuit(win.GetDuration() == UnitTester::kConnWindowDuration);

        SuccessOrQuit(UnitTester::DetermineConnWindow(AsCoreType(initiator), UnitTester::kNextConnWindowAtOrAfter,
                                                      expectedLastEnd - 1, win));
        VerifyOrQuit(win.GetStartTime() == expectedLastStart);
        VerifyOrQuit(win.GetDuration() == UnitTester::kConnWindowDuration);

        VerifyOrQuit(UnitTester::DetermineConnWindow(AsCoreType(initiator), UnitTester::kNextConnWindowAtOrAfter,
                                                     expectedLastEnd, win) == kErrorNotFound);
        VerifyOrQuit(!win.IsSpecified());

        VerifyOrQuit(UnitTester::DetermineConnWindow(AsCoreType(initiator), UnitTester::kNextConnWindowAtOrAfter,
                                                     Radio::kMaxTime64, win) == kErrorNotFound);
        VerifyOrQuit(!win.IsSpecified());

        // `kPrevConnWindowAtOrBefore`: just before first, at first start, after last end, and at `kMaxTime64`.
        VerifyOrQuit(UnitTester::DetermineConnWindow(AsCoreType(initiator), UnitTester::kPrevConnWindowAtOrBefore,
                                                     expectedFirstStart - 1, win) == kErrorNotFound);
        VerifyOrQuit(!win.IsSpecified());

        SuccessOrQuit(UnitTester::DetermineConnWindow(AsCoreType(initiator), UnitTester::kPrevConnWindowAtOrBefore,
                                                      expectedFirstStart, win));
        VerifyOrQuit(win.GetStartTime() == expectedFirstStart);
        VerifyOrQuit(win.GetDuration() == UnitTester::kConnWindowDuration);

        SuccessOrQuit(UnitTester::DetermineConnWindow(AsCoreType(initiator), UnitTester::kPrevConnWindowAtOrBefore,
                                                      expectedLastEnd + 100000, win));
        VerifyOrQuit(win.GetStartTime() == expectedLastStart);
        VerifyOrQuit(win.GetDuration() == UnitTester::kConnWindowDuration);

        SuccessOrQuit(UnitTester::DetermineConnWindow(AsCoreType(initiator), UnitTester::kPrevConnWindowAtOrBefore,
                                                      Radio::kMaxTime64, win));
        VerifyOrQuit(win.GetStartTime() == expectedLastStart);
        VerifyOrQuit(win.GetDuration() == UnitTester::kConnWindowDuration);

        otThreadDirectInitiatorStop(initiator);
        DrainTasklets(instance);
    }

    testFreeInstance(instance);
}

void TestConnWindowListenSchedulingAndCompletion(void)
{
    Instance                     *instance;
    otThreadDirectKey            *key1;
    otThreadDirectKey            *key2;
    otThreadDirectInitiatorConfig config1;
    otThreadDirectInitiatorConfig config2;
    otThreadDirectInitiator      *init1;
    otThreadDirectInitiator      *init2;
    DoneTracker                   tracker1;
    DoneTracker                   tracker2;
    Radio::Time64                 startTime = 1000000ULL;

    printf("TestConnWindowListenSchedulingAndCompletion()\n");
    ResetPlatformState(startTime, OT_RADIO_CAPS_SCHEDULED_TX | OT_RADIO_CAPS_RECEIVE_TIMING);

    instance = InitTestInstance();
    key1     = RegisterTestKey(instance, 0x90);
    key2     = RegisterTestKey(instance, 0x91);

    // 1. Single initiator: verify all 4 Connection Windows are scheduled in order and completion fires `mDoneCallback`.
    // Wakes at 1000000 and 1015000, R = 16 * 625 = 10000, RI = 4 * 2500 = 10000, RC = 1.
    // Expected Connection Windows: 1010000, 1020000, 1025000, 1035000 (each duration 3000).
    {
        static const Radio::Time64 kExpectedStarts[] = {1010000ULL, 1020000ULL, 1025000ULL, 1035000ULL};

        tracker1.Reset();
        ClearAllBytes(config1);
        config1.mKey                 = key1;
        config1.mDoneCallback        = DoneTracker::HandleDone;
        config1.mDoneCallbackContext = &tracker1;
        config1.mHasConnParams       = true;
        config1.mWakeChannel         = 15;
        config1.mLinkChannel         = 22;
        config1.mStartTime           = startTime;
        config1.mWakeInterval        = 15000;
        config1.mWakeDuration        = 20000;
        config1.mRendezvousTime      = 16;
        config1.mRetryInterval       = 4;
        config1.mRetryCount          = 1;

        init1 = otThreadDirectInitiatorStart(instance, &config1);
        VerifyOrQuit(init1 != nullptr);

        for (Radio::Time64 expectedStart : kExpectedStarts)
        {
            Radio::Time64 expectedEnd = expectedStart + UnitTester::kConnWindowDuration;

            VerifyOrQuit(sLastReceiveAtChannel == 22);
            VerifyOrQuit(sLastReceiveAtStart == static_cast<uint32_t>(expectedStart - UnitTester::kTimedRxTimeAhead));
            VerifyOrQuit(sLastReceiveAtDuration == UnitTester::kConnWindowDuration + UnitTester::kTimedRxTimeAhead);
            VerifyOrQuit(sMicroAlarmRunning);
            VerifyOrQuit(sMicroAlarmTime == static_cast<uint32_t>(expectedEnd));
            VerifyOrQuit(tracker1.mCount == 0);

            sRadioNow = expectedEnd;
            otPlatAlarmMicroFired(instance);
        }

        // All Connection Windows have elapsed: listen timer stopped, initiator remains alive during grace period.
        VerifyOrQuit(!sMicroAlarmRunning);
        VerifyOrQuit(sMilliAlarmRunning);
        VerifyOrQuit(sMilliAlarmTime ==
                     static_cast<uint32_t>((1038000ULL + UnitTester::kCompletionGracePeriod) / Time::kOneMsecInUsec));
        VerifyOrQuit(tracker1.mCount == 0);
        VerifyOrQuit(!instance->Get<InitiatorManager>().GetInitiatorList().IsEmpty());

        // Simulate the milli clock drifting ahead of the radio clock so `HandleTimer()` fires 500 us before the
        // radio deadline: the initiator must remain alive and `mTimer` must re-arm for the remaining 1 ms.
        sRadioNow         = 1038000ULL + UnitTester::kCompletionGracePeriod - 500;
        sMilliClockOffset = 1;
        otPlatAlarmMilliFired(instance);
        VerifyOrQuit(tracker1.mCount == 0);
        VerifyOrQuit(sMilliAlarmRunning);
        VerifyOrQuit(sMilliAlarmTime ==
                     static_cast<uint32_t>((1038000ULL + UnitTester::kCompletionGracePeriod) / Time::kOneMsecInUsec) +
                         sMilliClockOffset);
        VerifyOrQuit(!instance->Get<InitiatorManager>().GetInitiatorList().IsEmpty());

        // Once the radio clock reaches the grace period deadline, `mDoneCallback` fires and the initiator is freed.
        sRadioNow = 1038000ULL + UnitTester::kCompletionGracePeriod;
        otPlatAlarmMilliFired(instance);
        VerifyOrQuit(tracker1.mCount == 1);
        VerifyOrQuit(tracker1.mLastInitiator == init1);
        VerifyOrQuit(tracker1.mLastError == OT_ERROR_NONE);
        VerifyOrQuit(instance->Get<InitiatorManager>().GetInitiatorList().IsEmpty());
        VerifyOrQuit(!UnitTester::IsExpireTimerRunning(*instance));

        sMilliClockOffset = 0;
    }

    // 2. Concurrent initiators: earlier Connection Window preempts, `Stop()` switches back without `mDoneCallback`.
    {
        sRadioNow = 2000000ULL;
        tracker1.Reset();
        tracker2.Reset();

        ClearAllBytes(config1);
        config1.mKey                 = key1;
        config1.mDoneCallback        = DoneTracker::HandleDone;
        config1.mDoneCallbackContext = &tracker1;
        config1.mHasConnParams       = true;
        config1.mLinkChannel         = 20;
        config1.mStartTime           = 2000000ULL;
        config1.mWakeInterval        = 15000;
        config1.mWakeDuration        = 1;
        config1.mRendezvousTime      = 32; // 20000 us -> CW at 2020000..2023000
        config1.mRetryInterval       = 1;
        config1.mRetryCount          = 0;

        init1 = otThreadDirectInitiatorStart(instance, &config1);
        VerifyOrQuit(init1 != nullptr);
        VerifyOrQuit(sLastReceiveAtChannel == 20);
        VerifyOrQuit(sLastReceiveAtStart == static_cast<uint32_t>(2020000ULL - UnitTester::kTimedRxTimeAhead));
        VerifyOrQuit(sMilliAlarmRunning);
        VerifyOrQuit(sMilliAlarmTime ==
                     static_cast<uint32_t>((2023000ULL + UnitTester::kCompletionGracePeriod) / Time::kOneMsecInUsec));

        ClearAllBytes(config2);
        config2.mKey                 = key2;
        config2.mDoneCallback        = DoneTracker::HandleDone;
        config2.mDoneCallbackContext = &tracker2;
        config2.mHasConnParams       = true;
        config2.mLinkChannel         = 24;
        config2.mStartTime           = 2000000ULL;
        config2.mWakeInterval        = 15000;
        config2.mWakeDuration        = 1;
        config2.mRendezvousTime      = 16; // 10000 us -> CW at 2010000..2013000 (earlier than init1)
        config2.mRetryInterval       = 1;
        config2.mRetryCount          = 0;

        init2 = otThreadDirectInitiatorStart(instance, &config2);
        VerifyOrQuit(init2 != nullptr);
        VerifyOrQuit(sLastReceiveAtChannel == 24);
        VerifyOrQuit(sLastReceiveAtStart == static_cast<uint32_t>(2010000ULL - UnitTester::kTimedRxTimeAhead));
        VerifyOrQuit(sMilliAlarmTime ==
                     static_cast<uint32_t>((2013000ULL + UnitTester::kCompletionGracePeriod) / Time::kOneMsecInUsec));

        // Stopping `init2` must immediately restore `init1`'s Connection Window and timer, without `init2`'s callback.
        otThreadDirectInitiatorStop(init2);
        VerifyOrQuit(sLastReceiveAtChannel == 20);
        VerifyOrQuit(sLastReceiveAtStart == static_cast<uint32_t>(2020000ULL - UnitTester::kTimedRxTimeAhead));
        VerifyOrQuit(tracker2.mCount == 0);
        VerifyOrQuit(sMilliAlarmRunning);
        VerifyOrQuit(sMilliAlarmTime ==
                     static_cast<uint32_t>((2023000ULL + UnitTester::kCompletionGracePeriod) / Time::kOneMsecInUsec));

        // Let `init1`'s Connection Window and grace period complete normally.
        sRadioNow = 2023000ULL;
        otPlatAlarmMicroFired(instance);
        VerifyOrQuit(!sMicroAlarmRunning);
        VerifyOrQuit(tracker1.mCount == 0);

        sRadioNow = 2023000ULL + UnitTester::kCompletionGracePeriod;
        otPlatAlarmMilliFired(instance);
        VerifyOrQuit(tracker1.mCount == 1);
        VerifyOrQuit(tracker1.mLastInitiator == init1);
        VerifyOrQuit(tracker1.mLastError == OT_ERROR_NONE);
        VerifyOrQuit(instance->Get<InitiatorManager>().GetInitiatorList().IsEmpty());
        VerifyOrQuit(!UnitTester::IsExpireTimerRunning(*instance));
    }

    // 3. Concurrent initiators expiring naturally at different times (plus harmless `Stop()` inside `mDoneCallback`).
    {
        auto handleDoneWithStop = [](otThreadDirectInitiator *aInitiator, otError aError, void *aContext) {
            DoneTracker::HandleDone(aInitiator, aError, aContext);
            otThreadDirectInitiatorStop(aInitiator);
        };

        sRadioNow = 3000000ULL;
        tracker1.Reset();
        tracker2.Reset();

        ClearAllBytes(config1);
        config1.mKey                 = key1;
        config1.mDoneCallback        = DoneTracker::HandleDone;
        config1.mDoneCallbackContext = &tracker1;
        config1.mHasConnParams       = true;
        config1.mLinkChannel         = 20;
        config1.mStartTime           = 3000000ULL;
        config1.mWakeInterval        = 15000;
        config1.mWakeDuration        = 1;
        config1.mRendezvousTime      = 32; // 20000 us -> CW at 3020000..3023000
        config1.mRetryInterval       = 1;
        config1.mRetryCount          = 0;

        init1 = otThreadDirectInitiatorStart(instance, &config1);
        VerifyOrQuit(init1 != nullptr);

        ClearAllBytes(config2);
        config2.mKey                 = key2;
        config2.mDoneCallback        = handleDoneWithStop;
        config2.mDoneCallbackContext = &tracker2;
        config2.mHasConnParams       = true;
        config2.mLinkChannel         = 24;
        config2.mStartTime           = 3000000ULL;
        config2.mWakeInterval        = 15000;
        config2.mWakeDuration        = 1;
        config2.mRendezvousTime      = 16; // 10000 us -> CW at 3010000..3013000
        config2.mRetryInterval       = 1;
        config2.mRetryCount          = 0;

        init2 = otThreadDirectInitiatorStart(instance, &config2);
        VerifyOrQuit(init2 != nullptr);
        VerifyOrQuit(sMilliAlarmRunning);
        VerifyOrQuit(sMilliAlarmTime ==
                     static_cast<uint32_t>((3013000ULL + UnitTester::kCompletionGracePeriod) / Time::kOneMsecInUsec));

        // First `init2` expires: callback runs (including harmless `Stop()`), timer re-arms for `init1`.
        sRadioNow = 3013000ULL + UnitTester::kCompletionGracePeriod;
        otPlatAlarmMilliFired(instance);
        VerifyOrQuit(tracker2.mCount == 1);
        VerifyOrQuit(tracker2.mLastInitiator == init2);
        VerifyOrQuit(tracker2.mLastError == OT_ERROR_NONE);
        VerifyOrQuit(tracker1.mCount == 0);
        VerifyOrQuit(sMilliAlarmRunning);
        VerifyOrQuit(sMilliAlarmTime ==
                     static_cast<uint32_t>((3023000ULL + UnitTester::kCompletionGracePeriod) / Time::kOneMsecInUsec));

        // Then `init1` expires and stops the timer.
        sRadioNow = 3023000ULL + UnitTester::kCompletionGracePeriod;
        otPlatAlarmMilliFired(instance);
        VerifyOrQuit(tracker1.mCount == 1);
        VerifyOrQuit(tracker1.mLastInitiator == init1);
        VerifyOrQuit(tracker1.mLastError == OT_ERROR_NONE);
        VerifyOrQuit(instance->Get<InitiatorManager>().GetInitiatorList().IsEmpty());
        VerifyOrQuit(!UnitTester::IsExpireTimerRunning(*instance));
    }

    testFreeInstance(instance);
}

#if OPENTHREAD_CONFIG_TD_WAKE_LISTENER_ENABLE || OPENTHREAD_CONFIG_MAC_CSL_RECEIVER_ENABLE
void TestListenSchedulerPriorityArbitration(void)
{
    Instance          *instance;
    otThreadDirectKey *key;
    Radio::Time64      startTime = 1000000ULL;

    printf("TestListenSchedulerPriorityArbitration()\n");
    ResetPlatformState(startTime, OT_RADIO_CAPS_SCHEDULED_TX | OT_RADIO_CAPS_RECEIVE_TIMING);

    instance = InitTestInstance();
    key      = RegisterTestKey(instance, 0x92);

#if OPENTHREAD_CONFIG_TD_WAKE_LISTENER_ENABLE
    // 1. Initiator Connection Window preempts Thread Direct Listener (`kTdInitiatorPriority > kTdListenerPriority`).
    {
        otThreadDirectListenerConfig  listenerConfig;
        otThreadDirectInitiatorConfig initConfig;
        otThreadDirectInitiator      *init;

        sRadioNow = startTime;

        ClearAllBytes(listenerConfig);
        listenerConfig.mChannel   = 15;
        listenerConfig.mStartTime = startTime;
        listenerConfig.mInterval  = 100000;
        listenerConfig.mDuration  = 50000; // Active window 1000000..1050000

        SuccessOrQuit(otThreadDirectListenerStart(instance, &listenerConfig));
        VerifyOrQuit(sLastReceiveAtChannel == 15);
        VerifyOrQuit(sLastReceiveAtStart == static_cast<uint32_t>(startTime - UnitTester::kTimedRxTimeAhead));
        VerifyOrQuit(sLastReceiveAtDuration == 50000 + UnitTester::kTimedRxTimeAhead);
        VerifyOrQuit(sMicroAlarmRunning);
        VerifyOrQuit(sMicroAlarmTime == static_cast<uint32_t>(startTime + 50000));

        // Start an initiator whose Connection Window falls inside the active Listener window (1010000..1013000).
        ClearAllBytes(initConfig);
        initConfig.mKey            = key;
        initConfig.mHasConnParams  = true;
        initConfig.mLinkChannel    = 22;
        initConfig.mStartTime      = startTime;
        initConfig.mWakeInterval   = 15000;
        initConfig.mWakeDuration   = 1;
        initConfig.mRendezvousTime = 16; // 10000 us -> CW at 1010000..1013000
        initConfig.mRetryInterval  = 1;
        initConfig.mRetryCount     = 0;

        init = otThreadDirectInitiatorStart(instance, &initConfig);
        VerifyOrQuit(init != nullptr);

        // Listener remains active until the higher-priority initiator Connection Window starts.
        VerifyOrQuit(sLastReceiveAtChannel == 15);
        VerifyOrQuit(sMicroAlarmRunning);
        VerifyOrQuit(sMicroAlarmTime == static_cast<uint32_t>(1010000ULL - UnitTester::kTimedRxTimeAhead));

        // At Connection Window start, the initiator preempts the active Listener window.
        sRadioNow = 1010000ULL - UnitTester::kTimedRxTimeAhead;
        otPlatAlarmMicroFired(instance);
        VerifyOrQuit(sLastReceiveAtChannel == 22);
        VerifyOrQuit(sLastReceiveAtStart == static_cast<uint32_t>(1010000ULL - UnitTester::kTimedRxTimeAhead));
        VerifyOrQuit(sLastReceiveAtDuration == UnitTester::kConnWindowDuration + UnitTester::kTimedRxTimeAhead);
        VerifyOrQuit(sMicroAlarmRunning);
        VerifyOrQuit(sMicroAlarmTime == 1013000U);

        // Once the Connection Window ends, the Listener window resumes.
        sRadioNow = 1013000ULL;
        otPlatAlarmMicroFired(instance);
        VerifyOrQuit(sLastReceiveAtChannel == 15);
        VerifyOrQuit(sLastReceiveAtStart == static_cast<uint32_t>(startTime - UnitTester::kTimedRxTimeAhead));
        VerifyOrQuit(sMicroAlarmRunning);
        VerifyOrQuit(sMicroAlarmTime == static_cast<uint32_t>(startTime + 50000));

        otThreadDirectInitiatorStop(init);
        otThreadDirectListenerStop(instance);
    }
#endif // OPENTHREAD_CONFIG_TD_WAKE_LISTENER_ENABLE

#if OPENTHREAD_CONFIG_MAC_CSL_RECEIVER_ENABLE
    // 2. CSL window preempts Initiator Connection Window (`kCslPriority > kTdInitiatorPriority`).
    {
        otThreadDirectInitiatorConfig initConfig;
        otThreadDirectInitiator      *init;
        Mac::ExtAddress               peerExtAddr;

        sRadioNow = 2000000ULL;

        ClearAllBytes(initConfig);
        initConfig.mKey            = key;
        initConfig.mHasConnParams  = true;
        initConfig.mLinkChannel    = 22;
        initConfig.mStartTime      = 2000000ULL;
        initConfig.mWakeInterval   = 15000;
        initConfig.mWakeDuration   = 1;
        initConfig.mRendezvousTime = 16; // 10000 us -> CW at 2010000..2013000
        initConfig.mRetryInterval  = 1;
        initConfig.mRetryCount     = 0;

        init = otThreadDirectInitiatorStart(instance, &initConfig);
        VerifyOrQuit(init != nullptr);
        VerifyOrQuit(sLastReceiveAtChannel == 22);
        VerifyOrQuit(sLastReceiveAtStart == static_cast<uint32_t>(2010000ULL - UnitTester::kTimedRxTimeAhead));

        // Move into the active Connection Window and enable CSL on channel 25.
        sRadioNow = 2010000ULL;
        peerExtAddr.Set(kDstExtBytes);
        instance->Get<Mac::SubMac>().SetCslParams(500, 25, 0x1234, peerExtAddr);
        VerifyOrQuit(sLastReceiveAtChannel == 25);

        // Disabling CSL restores the active Connection Window.
        instance->Get<Mac::SubMac>().SetCslParams(0, 0, 0x1234, peerExtAddr);
        VerifyOrQuit(sLastReceiveAtChannel == 22);
        VerifyOrQuit(sLastReceiveAtStart == static_cast<uint32_t>(2010000ULL - UnitTester::kTimedRxTimeAhead));

        otThreadDirectInitiatorStop(init);
    }
#endif // OPENTHREAD_CONFIG_MAC_CSL_RECEIVER_ENABLE

    testFreeInstance(instance);
}
#endif // OPENTHREAD_CONFIG_TD_WAKE_LISTENER_ENABLE || OPENTHREAD_CONFIG_MAC_CSL_RECEIVER_ENABLE

static Mac::ExtAddress MakeExtAddr(const uint8_t aBytes[8])
{
    Mac::ExtAddress addr;

    addr.Set(aBytes);
    return addr;
}

struct RequestTracker
{
    uint32_t                           mCount;
    otThreadDirectInitiator           *mLastInitiator;
    otThreadDirectInitiatorRequestInfo mLastInfo;
    bool                               mStopOnCallback;

    void Reset(void)
    {
        mCount          = 0;
        mLastInitiator  = nullptr;
        mStopOnCallback = false;
        ClearAllBytes(mLastInfo);
    }

    static void HandleRequest(otThreadDirectInitiator *aInitiator, void *aContext)
    {
        RequestTracker *tracker = static_cast<RequestTracker *>(aContext);

        tracker->mCount++;
        tracker->mLastInitiator = aInitiator;
        SuccessOrQuit(otThreadDirectInitiatorGetRequestInfo(aInitiator, &tracker->mLastInfo));

        if (tracker->mStopOnCallback)
        {
            otThreadDirectInitiatorStop(aInitiator);
        }
    }
};

struct LinkRequestFrameConfig
{
    uint8_t                   mChannel;
    Radio::Time64             mTimestamp;
    Mac::Frame::Type          mType;
    Mac::Frame::Version       mVersion;
    bool                      mSuppressSequence;
    bool                      mAckRequest;
    Mac::Frame::SecurityLevel mSecurityLevel;
    Mac::Frame::KeyIdMode     mKeyIdMode;
    bool                      mHasDstPanId;
    bool                      mHasSrcPanId;
    Mac::PanId                mDstPanId;
    Mac::PanId                mSrcPanId;
    Mac::Addresses            mAddrs;
    KeyId                     mKeyId;
    uint32_t                  mFrameCounter;
    Mac::KeyMaterial          mEncryptKey;
    LinkRequestCommand::Info  mCmdInfo;
    bool                      mUseRawPayload;
    const uint8_t            *mRawPayload;
    uint16_t                  mRawPayloadLength;
    bool                      mCorruptMic;

    void InitDefault(const Key &aKey, uint32_t aEchoedFrameCounter, Radio::Time64 aTimestamp, uint8_t aChannel)
    {
        mChannel          = aChannel;
        mTimestamp        = aTimestamp;
        mType             = Mac::Frame::kTypeMacCmd;
        mVersion          = Mac::Frame::kVersion2015;
        mSuppressSequence = false;
        mAckRequest       = true;
        mSecurityLevel    = Mac::Frame::kSecurityEncMic32;
        mKeyIdMode        = Mac::Frame::kKeyIdMode2;
        mHasDstPanId      = false;
        mHasSrcPanId      = false;
        mDstPanId         = kDevicePanId;
        mSrcPanId         = kDevicePanId;

        mAddrs.mSource.SetExtended(MakeExtAddr(kDstExtBytes));
        mAddrs.mDestination.SetExtended(MakeExtAddr(kSrcExtBytes));

        mKeyId            = aKey.GetId();
        mFrameCounter     = 100;
        mEncryptKey       = aKey.GetKeyMaterial();
        mUseRawPayload    = false;
        mRawPayload       = nullptr;
        mRawPayloadLength = 0;
        mCorruptMic       = false;

        mCmdInfo.Clear();
        mCmdInfo.mEchoedFrameCounter = aEchoedFrameCounter;
    }

    void BuildRxFrame(Mac::RxFrame &aRxFrame, uint8_t (&aPsduBuf)[OT_RADIO_FRAME_MAX_SIZE]) const
    {
        static const uint8_t kKeySourceMode3[Mac::Frame::kKeySourceSizeMode3] = {
            0xaa, 0xbb, 0xcc, 0xdd, 0x11, 0x22, 0x33, 0x44,
        };

        Mac::TxFrame                 txFrame;
        Mac::TxFrame::BuildInfo      buildInfo;
        Mac::TxFrame::PayloadBuilder payloadBuilder;
        Mac::TxFrame::ParseInfo      txInfo;
        LinkRequestCommand::Info     cmdInfo = mCmdInfo;

        memset(aPsduBuf, 0, sizeof(aPsduBuf));
        ClearAllBytes(txFrame);

        txFrame.mPsdu = aPsduBuf;
        txFrame.SetChannel(mChannel);
#if OPENTHREAD_CONFIG_MULTI_RADIO
        txFrame.SetRadioType(Radio::kTypeIeee802154);
#endif

        buildInfo.mType             = mType;
        buildInfo.mVersion          = mVersion;
        buildInfo.mAddrs            = mAddrs;
        buildInfo.mSecurityLevel    = mSecurityLevel;
        buildInfo.mKeyIdMode        = mKeyIdMode;
        buildInfo.mSuppressSequence = mSuppressSequence;

        if ((mType == Mac::Frame::kTypeMacCmd) && (mVersion != Mac::Frame::kVersion2015))
        {
            buildInfo.mCommandId = Mac::Frame::kCmdThread;
        }

        if (mHasDstPanId && mHasSrcPanId)
        {
            buildInfo.mPanIds.SetDestination(mDstPanId);
            buildInfo.mPanIds.SetSource(mSrcPanId);
        }
        else if (mHasDstPanId)
        {
            buildInfo.mPanIds.SetDestination(mDstPanId);
        }
        else if (mHasSrcPanId)
        {
            buildInfo.mPanIds.SetSource(mSrcPanId);
        }

        txFrame.PrepareHeaders(buildInfo, payloadBuilder);
        txFrame.SetAckRequest(mAckRequest);

        if (mUseRawPayload)
        {
            SuccessOrQuit(payloadBuilder.AppendBytes(mRawPayload, mRawPayloadLength));
        }
        else
        {
            SuccessOrQuit(cmdInfo.PrepareIn(payloadBuilder, mTimestamp));
        }

        txFrame.FinishPayload(payloadBuilder);

        if (mSecurityLevel != Mac::Frame::kSecurityNone)
        {
            Mac::ExtAddress nonceAddr;

            SuccessOrQuit(txInfo.ParseFrom(txFrame, Mac::Frame::kParseFully));

            if (mKeyIdMode == Mac::Frame::kKeyIdMode2)
            {
                mKeyId.WriteTo(txInfo);
            }
            else if (mKeyIdMode == Mac::Frame::kKeyIdMode1)
            {
                txInfo.WriteKeyIndex(1);
            }
            else if (mKeyIdMode == Mac::Frame::kKeyIdMode3)
            {
                txInfo.WriteKeySource(kKeySourceMode3);
                txInfo.WriteKeyIndex(1);
            }

            txInfo.WriteFrameCounter(mFrameCounter);
            txInfo.SetAesKey(mEncryptKey);

            if (mAddrs.mSource.IsExtended())
            {
                nonceAddr = mAddrs.mSource.GetExtended();
            }
            else
            {
                nonceAddr.Set(kDstExtBytes);
            }

            txInfo.ProcessTransmitAesCcm(nonceAddr);
            txInfo.ClearAesKey();

            if (mCorruptMic)
            {
                aPsduBuf[txFrame.GetLength() - 3] ^= 0xff;
            }
        }

        ClearAllBytes(aRxFrame);
        aRxFrame.mPsdu                    = aPsduBuf;
        aRxFrame.mLength                  = txFrame.GetLength();
        aRxFrame.mChannel                 = mChannel;
        aRxFrame.mInfo.mRxInfo.mTimestamp = mTimestamp;
#if OPENTHREAD_CONFIG_MULTI_RADIO
        aRxFrame.SetRadioType(Radio::kTypeIeee802154);
#endif
    }
};

static void VerifyRxFrameRejectedAndRestored(Instance &aInstance, const LinkRequestFrameConfig &aFrameCfg)
{
    uint8_t      psduBuf[OT_RADIO_FRAME_MAX_SIZE];
    uint8_t      origPsdu[OT_RADIO_FRAME_MAX_SIZE];
    Mac::RxFrame rxFrame;

    aFrameCfg.BuildRxFrame(rxFrame, psduBuf);
    memcpy(origPsdu, psduBuf, rxFrame.GetLength());

    VerifyOrQuit(!UnitTester::CallProcessRxFrame(aInstance, rxFrame));
    VerifyOrQuit(memcmp(psduBuf, origPsdu, rxFrame.GetLength()) == 0);
}

void TestProcessRxLinkRequest(void)
{
    static const uint8_t kOtherPeerBytes[8] = {0xb1, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8};

    Instance                          *instance;
    otThreadDirectKey                 *key1;
    otThreadDirectKey                 *key2;
    otThreadDirectKey                 *key3;
    otThreadDirectInitiatorConfig      config1;
    otThreadDirectInitiatorConfig      config2;
    otThreadDirectInitiator           *init1;
    otThreadDirectInitiator           *init2;
    otThreadDirectInitiatorRequestInfo reqInfo;
    RequestTracker                     tracker1;
    RequestTracker                     tracker2;
    LinkRequestFrameConfig             frameCfg;
    uint8_t                            psduBuf[OT_RADIO_FRAME_MAX_SIZE];
    Mac::RxFrame                       rxFrame;
    Radio::Time64                      startTime = 1000000ULL;
    Radio::Time64                      firstCwStart;
    uint32_t                           firstWakeCounter;

    printf("TestProcessRxLinkRequest()\n");
    ResetPlatformState(startTime, OT_RADIO_CAPS_SCHEDULED_TX | OT_RADIO_CAPS_RECEIVE_TIMING);

    instance = InitTestInstance();
    key1     = RegisterTestKey(instance, 0xa0);
    key2     = RegisterTestKey(instance, 0xb0);

    // Register `key3` with the same `KeyId` as `key1` but different key material.
    {
        otThreadDirectKeyMaterial keyMat3;
        otThreadDirectKeyId       keyId3;

        ClearAllBytes(keyMat3);

        for (uint8_t i = 0; i < sizeof(keyMat3.mKeyMaterial.mKey.m8); i++)
        {
            keyMat3.mKeyMaterial.mKey.m8[i] = static_cast<uint8_t>(0xc0 + i);
        }

        keyId3 = AsCoreType(key1).GetId();
        key3   = otThreadDirectRegisterKey(instance, &keyMat3, &keyId3);
        VerifyOrQuit(key3 != nullptr);
    }

    // 1. No active initiators: valid Link Request frame is rejected (`false`).
    frameCfg.InitDefault(AsCoreType(key1), 0, startTime + 20000, 22);
    VerifyRxFrameRejectedAndRestored(*instance, frameCfg);

    // 2. Start broadcast initiator (`mIncludePanId = false`), check pre-wake and pre-CW rejection, then valid RX.
    tracker1.Reset();
    ClearAllBytes(config1);
    config1.mKey                    = key1;
    config1.mRequestCallback        = RequestTracker::HandleRequest;
    config1.mRequestCallbackContext = &tracker1;
    config1.mHasConnParams          = true;
    config1.mWakeChannel            = 15;
    config1.mLinkChannel            = 22;
    config1.mStartTime              = startTime;
    config1.mWakeInterval           = 15000;
    config1.mWakeDuration           = 30000;
    config1.mRendezvousTime         = 16; // 10000 us -> first CW starts at startTime + 10000
    config1.mRetryInterval          = 4;
    config1.mRetryCount             = 2;

    firstCwStart = startTime + 10000;
    UnitTester::SetKeyFrameCounter(AsCoreType(key1), 50);
    firstWakeCounter = AsCoreType(key1).GetFrameCounter();

    init1 = otThreadDirectInitiatorStart(instance, &config1);
    VerifyOrQuit(init1 != nullptr);
    VerifyOrQuit(otThreadDirectInitiatorGetRequestInfo(init1, &reqInfo) == OT_ERROR_NOT_FOUND);

    // Before first Wake frame is prepared/sent (`mFirstWakeFrameCounter == kMax`), request must be rejected.
    frameCfg.InitDefault(AsCoreType(key1), firstWakeCounter, firstCwStart + 500, 22);
    VerifyRxFrameRejectedAndRestored(*instance, frameCfg);
    VerifyOrQuit(tracker1.mCount == 0);

    // Drain tasklets to prepare/schedule Wake #0 (sets `mFirstWakeFrameCounter = firstWakeCounter`).
    DrainTasklets(instance);
    VerifyOrQuit(sScheduleTxCount == 1);

    // Before first Connection Window (even accounting for `kTimedRxTimeAhead`), request must be rejected.
    frameCfg.InitDefault(AsCoreType(key1), firstWakeCounter, firstCwStart - UnitTester::kTimedRxTimeAhead - 1, 22);
    VerifyRxFrameRejectedAndRestored(*instance, frameCfg);
    VerifyOrQuit(tracker1.mCount == 0);

    // Valid Link Request right at `firstCwStart - kTimedRxTimeAhead` (guard boundary) must be accepted.
    frameCfg.InitDefault(AsCoreType(key1), firstWakeCounter, firstCwStart - UnitTester::kTimedRxTimeAhead, 22);
    frameCfg.mFrameCounter = 100;
    frameCfg.BuildRxFrame(rxFrame, psduBuf);
    VerifyOrQuit(UnitTester::CallProcessRxFrame(*instance, rxFrame));
    VerifyOrQuit(tracker1.mCount == 1);
    VerifyOrQuit(tracker1.mLastInitiator == init1);
    VerifyOrQuit(tracker1.mLastInfo.mRxTimestamp == firstCwStart - UnitTester::kTimedRxTimeAhead);
    VerifyOrQuit(AsCoreType(&tracker1.mLastInfo.mExtAddress) == MakeExtAddr(kDstExtBytes));

    SuccessOrQuit(otThreadDirectInitiatorGetRequestInfo(init1, &reqInfo));
    VerifyOrQuit(reqInfo.mRxTimestamp == firstCwStart - UnitTester::kTimedRxTimeAhead);
    VerifyOrQuit(AsCoreType(&reqInfo.mExtAddress) == MakeExtAddr(kDstExtBytes));

    // 3. Peer List replay protection: same or lower frame counter is consumed (`true`) without invoking callback.
    frameCfg.mFrameCounter = 100;
    frameCfg.BuildRxFrame(rxFrame, psduBuf);
    VerifyOrQuit(UnitTester::CallProcessRxFrame(*instance, rxFrame));
    VerifyOrQuit(tracker1.mCount == 1);

    frameCfg.mFrameCounter = 99;
    frameCfg.BuildRxFrame(rxFrame, psduBuf);
    VerifyOrQuit(UnitTester::CallProcessRxFrame(*instance, rxFrame));
    VerifyOrQuit(tracker1.mCount == 1);

    // Higher frame counter from same peer right at `end + kConnWindowEndMargin` is accepted and updates info.
    frameCfg.mFrameCounter = 101;
    frameCfg.mTimestamp    = firstCwStart + UnitTester::kConnWindowDuration + UnitTester::kConnWindowEndMargin;
    frameCfg.BuildRxFrame(rxFrame, psduBuf);
    VerifyOrQuit(UnitTester::CallProcessRxFrame(*instance, rxFrame));
    VerifyOrQuit(tracker1.mCount == 2);
    VerifyOrQuit(tracker1.mLastInfo.mRxTimestamp ==
                 firstCwStart + UnitTester::kConnWindowDuration + UnitTester::kConnWindowEndMargin);

    // 4. Common MAC/security header rejections (must return `false` and restore PSDU).
    {
        static const uint8_t kWakePayload[] = {Mac::Frame::kCmdThread, 0x01};

        LinkRequestFrameConfig badCfg;

        // Wrong frame type.
        badCfg.InitDefault(AsCoreType(key1), firstWakeCounter, firstCwStart + 500, 22);
        badCfg.mFrameCounter = 200;
        badCfg.mType         = Mac::Frame::kTypeData;
        VerifyRxFrameRejectedAndRestored(*instance, badCfg);

        // Wrong version.
        badCfg.InitDefault(AsCoreType(key1), firstWakeCounter, firstCwStart + 500, 22);
        badCfg.mFrameCounter = 201;
        badCfg.mVersion      = Mac::Frame::kVersion2006;
        VerifyRxFrameRejectedAndRestored(*instance, badCfg);

        // Ack Request = false.
        badCfg.InitDefault(AsCoreType(key1), firstWakeCounter, firstCwStart + 500, 22);
        badCfg.mFrameCounter = 202;
        badCfg.mAckRequest   = false;
        VerifyRxFrameRejectedAndRestored(*instance, badCfg);

        // Sequence number suppressed.
        badCfg.InitDefault(AsCoreType(key1), firstWakeCounter, firstCwStart + 500, 22);
        badCfg.mFrameCounter     = 202;
        badCfg.mSuppressSequence = true;
        VerifyRxFrameRejectedAndRestored(*instance, badCfg);

        // Security disabled.
        badCfg.InitDefault(AsCoreType(key1), firstWakeCounter, firstCwStart + 500, 22);
        badCfg.mFrameCounter  = 203;
        badCfg.mSecurityLevel = Mac::Frame::kSecurityNone;
        VerifyRxFrameRejectedAndRestored(*instance, badCfg);

        // Wrong security level (MIC-32 without encryption).
        badCfg.InitDefault(AsCoreType(key1), firstWakeCounter, firstCwStart + 500, 22);
        badCfg.mFrameCounter  = 204;
        badCfg.mSecurityLevel = Mac::Frame::kSecurityMic32;
        VerifyRxFrameRejectedAndRestored(*instance, badCfg);

        // Short source address (not Extended).
        badCfg.InitDefault(AsCoreType(key1), firstWakeCounter, firstCwStart + 500, 22);
        badCfg.mFrameCounter = 205;
        badCfg.mAddrs.mSource.SetShort(0x1234);
        VerifyRxFrameRejectedAndRestored(*instance, badCfg);

        // Short destination address (not Extended).
        badCfg.InitDefault(AsCoreType(key1), firstWakeCounter, firstCwStart + 500, 22);
        badCfg.mFrameCounter = 205;
        badCfg.mAddrs.mDestination.SetShort(0x5678);
        VerifyRxFrameRejectedAndRestored(*instance, badCfg);

        // Destination PAN ID present (must be omitted on TD Link Request).
        badCfg.InitDefault(AsCoreType(key1), firstWakeCounter, firstCwStart + 500, 22);
        badCfg.mFrameCounter = 206;
        badCfg.mHasDstPanId  = true;
        VerifyRxFrameRejectedAndRestored(*instance, badCfg);

        // Source address equals local Extended Address.
        badCfg.InitDefault(AsCoreType(key1), firstWakeCounter, firstCwStart + 500, 22);
        badCfg.mFrameCounter = 207;
        badCfg.mAddrs.mSource.SetExtended(MakeExtAddr(kSrcExtBytes));
        VerifyRxFrameRejectedAndRestored(*instance, badCfg);

        // Destination address does not match local Extended Address.
        badCfg.InitDefault(AsCoreType(key1), firstWakeCounter, firstCwStart + 500, 22);
        badCfg.mFrameCounter = 208;
        badCfg.mAddrs.mDestination.SetExtended(MakeExtAddr(kOtherPeerBytes));
        VerifyRxFrameRejectedAndRestored(*instance, badCfg);

        // Wrong KeyIdMode.
        badCfg.InitDefault(AsCoreType(key1), firstWakeCounter, firstCwStart + 500, 22);
        badCfg.mFrameCounter = 209;
        badCfg.mKeyIdMode    = Mac::Frame::kKeyIdMode3;
        VerifyRxFrameRejectedAndRestored(*instance, badCfg);

        // Frame counter == kMax.
        badCfg.InitDefault(AsCoreType(key1), firstWakeCounter, firstCwStart + 500, 22);
        badCfg.mFrameCounter = NumericLimits<uint32_t>::kMax;
        VerifyRxFrameRejectedAndRestored(*instance, badCfg);

        // Wrong channel.
        badCfg.InitDefault(AsCoreType(key1), firstWakeCounter, firstCwStart + 500, 22);
        badCfg.mFrameCounter = 210;
        badCfg.mChannel      = 15;
        VerifyRxFrameRejectedAndRestored(*instance, badCfg);

        // Timestamp past `connWindow.GetEndTime() + kConnWindowEndMargin` (in gap between windows).
        badCfg.InitDefault(AsCoreType(key1), firstWakeCounter,
                           firstCwStart + UnitTester::kConnWindowDuration + UnitTester::kConnWindowEndMargin + 1, 22);
        badCfg.mFrameCounter = 210;
        VerifyRxFrameRejectedAndRestored(*instance, badCfg);

        // Wrong KeyId.
        badCfg.InitDefault(AsCoreType(key1), firstWakeCounter, firstCwStart + 500, 22);
        badCfg.mFrameCounter = 211;
        badCfg.mKeyId        = AsCoreType(key2).GetId();
        VerifyRxFrameRejectedAndRestored(*instance, badCfg);

        // Corrupted MIC (PSDU must be restored byte-for-byte).
        badCfg.InitDefault(AsCoreType(key1), firstWakeCounter, firstCwStart + 500, 22);
        badCfg.mFrameCounter = 212;
        badCfg.mCorruptMic   = true;
        VerifyRxFrameRejectedAndRestored(*instance, badCfg);

        // Echoed frame counter out of range (< `mFirstWakeFrameCounter` and > `mLastWakeFrameCounter`, even if the
        // shared key's frame counter has advanced further).
        badCfg.InitDefault(AsCoreType(key1), firstWakeCounter - 1, firstCwStart + 500, 22);
        badCfg.mFrameCounter = 213;
        VerifyRxFrameRejectedAndRestored(*instance, badCfg);

        {
            uint32_t savedKeyCounter = AsCoreType(key1).GetFrameCounter();

            UnitTester::SetKeyFrameCounter(AsCoreType(key1), firstWakeCounter + 5);
            badCfg.InitDefault(AsCoreType(key1), firstWakeCounter + 1, firstCwStart + 500, 22);
            badCfg.mFrameCounter = 214;
            VerifyRxFrameRejectedAndRestored(*instance, badCfg);
            UnitTester::SetKeyFrameCounter(AsCoreType(key1), savedKeyCounter);
        }

        // Malformed / non-Link-Request payload (e.g., Wake sub-command).
        badCfg.InitDefault(AsCoreType(key1), firstWakeCounter, firstCwStart + 500, 22);
        badCfg.mFrameCounter     = 214;
        badCfg.mUseRawPayload    = true;
        badCfg.mRawPayload       = kWakePayload;
        badCfg.mRawPayloadLength = sizeof(kWakePayload);
        VerifyRxFrameRejectedAndRestored(*instance, badCfg);

        // Invalid LinkRequestCommand (`mHasChannel = true` with invalid channel 0).
        badCfg.InitDefault(AsCoreType(key1), firstWakeCounter, firstCwStart + 500, 22);
        badCfg.mFrameCounter        = 215;
        badCfg.mCmdInfo.mHasChannel = true;
        badCfg.mCmdInfo.mChannel    = 0;
        VerifyRxFrameRejectedAndRestored(*instance, badCfg);

        VerifyOrQuit(tracker1.mCount == 2);
    }

    // 5. Same `KeyId`, different key material (`key1` and `key3`): verify both directions, including `init2` (at list
    // head) failing decryption, restoring the PSDU, and `init1` accepting a `key1`-encrypted frame.
    tracker2.Reset();
    ClearAllBytes(config2);
    config2.mKey                    = key3;
    config2.mRequestCallback        = RequestTracker::HandleRequest;
    config2.mRequestCallbackContext = &tracker2;
    config2.mHasConnParams          = true;
    config2.mWakeChannel            = 15;
    config2.mLinkChannel            = 22;
    config2.mStartTime              = startTime + 5000;
    config2.mWakeInterval           = 15000;
    config2.mWakeDuration           = 30000;
    config2.mRendezvousTime         = 16;
    config2.mRetryInterval          = 4;
    config2.mRetryCount             = 2;

    init2 = otThreadDirectInitiatorStart(instance, &config2);
    VerifyOrQuit(init2 != nullptr);

    // Complete `init1`'s TX #0 so `init2`'s Wake #0 at `startTime + 5000` gets prepared/scheduled.
    sRadioNow = startTime + 1000;
    otPlatRadioScheduledTxDone(instance, nullptr, OT_ERROR_NONE);
    DrainTasklets(instance);
    VerifyOrQuit(sScheduleTxCount == 2);

    frameCfg.InitDefault(AsCoreType(key3), 0, startTime + 5000 + 10500, 22);
    frameCfg.mFrameCounter = 300;
    frameCfg.BuildRxFrame(rxFrame, psduBuf);
    VerifyOrQuit(UnitTester::CallProcessRxFrame(*instance, rxFrame));
    VerifyOrQuit(tracker1.mCount == 2);
    VerifyOrQuit(tracker2.mCount == 1);
    VerifyOrQuit(tracker2.mLastInitiator == init2);

    // At `startTime + 25500` (inside both `init2`'s and `init1`'s Connection Windows), `init2` is visited first,
    // fails AES-CCM decryption, restores the PSDU, and `init1` then decrypts and accepts the frame.
    frameCfg.InitDefault(AsCoreType(key1), firstWakeCounter, startTime + 25500, 22);
    frameCfg.mFrameCounter = 301;
    frameCfg.BuildRxFrame(rxFrame, psduBuf);
    VerifyOrQuit(UnitTester::CallProcessRxFrame(*instance, rxFrame));
    VerifyOrQuit(tracker1.mCount == 3);
    VerifyOrQuit(tracker1.mLastInitiator == init1);
    VerifyOrQuit(tracker1.mLastInfo.mRxTimestamp == startTime + 25500);
    VerifyOrQuit(tracker2.mCount == 1);

    otThreadDirectInitiatorStop(init1);
    otThreadDirectInitiatorStop(init2);
    DrainTasklets(instance);

    // 6. Unicast + `mIncludePanId = true` initiator, plus calling `Stop()` inside `mRequestCallback`.
    sRadioNow = 2000000ULL;
    tracker1.Reset();
    ClearAllBytes(config1);
    config1.mKey                    = key2;
    config1.mRequestCallback        = RequestTracker::HandleRequest;
    config1.mRequestCallbackContext = &tracker1;
    config1.mIsUnicast              = true;
    config1.mIncludePanId           = true;
    config1.mHasConnParams          = true;
    config1.mWakeChannel            = 15;
    config1.mLinkChannel            = 24;
    config1.mStartTime              = 2000000ULL;
    config1.mWakeInterval           = 15000;
    config1.mWakeDuration           = 30000;
    config1.mRendezvousTime         = 16;
    config1.mRetryInterval          = 4;
    config1.mRetryCount             = 1;
    memcpy(config1.mDstExtAddress.m8, kDstExtBytes, sizeof(kDstExtBytes));

    firstWakeCounter = AsCoreType(key2).GetFrameCounter();
    init1            = otThreadDirectInitiatorStart(instance, &config1);
    VerifyOrQuit(init1 != nullptr);
    DrainTasklets(instance);

    // Wrong source Extended Address (not `mDstExtAddress`) must be rejected.
    frameCfg.InitDefault(AsCoreType(key2), firstWakeCounter, 2010500ULL, 24);
    frameCfg.mFrameCounter = 400;
    frameCfg.mAddrs.mSource.SetExtended(MakeExtAddr(kOtherPeerBytes));
    VerifyRxFrameRejectedAndRestored(*instance, frameCfg);

    // Destination PAN ID present must still be rejected even when `mIncludePanId = true`.
    frameCfg.InitDefault(AsCoreType(key2), firstWakeCounter, 2010500ULL, 24);
    frameCfg.mHasDstPanId  = true;
    frameCfg.mFrameCounter = 401;
    VerifyRxFrameRejectedAndRestored(*instance, frameCfg);

    // Matching source Extended Address with PAN IDs omitted succeeds, and `Stop()` inside callback is safe.
    tracker1.mStopOnCallback = true;
    frameCfg.InitDefault(AsCoreType(key2), firstWakeCounter, 2010500ULL, 24);
    frameCfg.mFrameCounter = 402;
    frameCfg.BuildRxFrame(rxFrame, psduBuf);
    VerifyOrQuit(UnitTester::CallProcessRxFrame(*instance, rxFrame));
    VerifyOrQuit(tracker1.mCount == 1);
    VerifyOrQuit(tracker1.mLastInitiator == init1);
    VerifyOrQuit(instance->Get<InitiatorManager>().GetInitiatorList().IsEmpty());

    testFreeInstance(instance);
}

#endif // OPENTHREAD_CONFIG_TD_WAKE_INITIATOR_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE

} // namespace ThreadDirect
} // namespace ot

int main(void)
{
#if OPENTHREAD_CONFIG_TD_WAKE_INITIATOR_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE
    ot::ThreadDirect::TestWakeFrameFormatsAndSecurity();
    ot::ThreadDirect::TestPeriodicSchedulingAndDuration();
    ot::ThreadDirect::TestConcurrentInitiatorsAndPreemption();
    ot::ThreadDirect::TestStopAndKeyUnregisterCancellation();
    ot::ThreadDirect::TestFrameCounterExhaustion();
    ot::ThreadDirect::TestDetermineConnWindow();
    ot::ThreadDirect::TestConnWindowListenSchedulingAndCompletion();
#if OPENTHREAD_CONFIG_TD_WAKE_LISTENER_ENABLE || OPENTHREAD_CONFIG_MAC_CSL_RECEIVER_ENABLE
    ot::ThreadDirect::TestListenSchedulerPriorityArbitration();
#endif
    ot::ThreadDirect::TestProcessRxLinkRequest();

    printf("All tests passed!\n");
#else
    printf("Thread Direct Wake Initiator test skipped\n");
#endif

    return 0;
}
