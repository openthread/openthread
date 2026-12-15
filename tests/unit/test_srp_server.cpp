/*
 *  Copyright (c) 2022, The OpenThread Authors.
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

#include "test_platform.h"
#include "test_util.hpp"

#include <openthread/dataset_ftd.h>
#include <openthread/srp_client.h>
#include <openthread/srp_server.h>
#include <openthread/thread.h>

#include "common/arg_macros.hpp"
#include "common/array.hpp"
#include "common/string.hpp"
#include "common/time.hpp"
#include "instance/instance.hpp"

#if OPENTHREAD_CONFIG_SRP_SERVER_ENABLE && OPENTHREAD_CONFIG_SRP_CLIENT_ENABLE && \
    !OPENTHREAD_CONFIG_TIME_SYNC_ENABLE && !OPENTHREAD_PLATFORM_POSIX
#define ENABLE_SRP_TEST 1
#else
#define ENABLE_SRP_TEST 0
#endif

namespace ot {

#if ENABLE_SRP_TEST

// Logs a message and adds current time (sNow) as "<hours>:<min>:<secs>.<msec>"
#define Log(...)                                                                                          \
    printf("%02u:%02u:%02u.%03u " OT_FIRST_ARG(__VA_ARGS__) "\n", (sNow / 36000000), (sNow / 60000) % 60, \
           (sNow / 1000) % 60, sNow % 1000 OT_REST_ARGS(__VA_ARGS__))

static constexpr uint16_t kMaxRaSize = 800;

static Instance *sInstance;

static uint32_t sNow = 0;
static uint32_t sAlarmTime;
static bool     sAlarmOn = false;

static otRadioFrame sRadioTxFrame;
static uint8_t      sRadioTxFramePsdu[OT_RADIO_FRAME_MAX_SIZE];
static bool         sRadioTxOngoing = false;

//----------------------------------------------------------------------------------------------------------------------
// Function prototypes

void ProcessRadioTxAndTasklets(void);
void AdvanceTime(uint32_t aDuration);

//----------------------------------------------------------------------------------------------------------------------
// `otPlatRadio`

extern "C" {

otRadioCaps otPlatRadioGetCaps(otInstance *) { return OT_RADIO_CAPS_ACK_TIMEOUT | OT_RADIO_CAPS_CSMA_BACKOFF; }

otError otPlatRadioTransmit(otInstance *, otRadioFrame *)
{
    sRadioTxOngoing = true;

    return OT_ERROR_NONE;
}

otRadioFrame *otPlatRadioGetTransmitBuffer(otInstance *) { return &sRadioTxFrame; }

//----------------------------------------------------------------------------------------------------------------------
// `otPlatAlaram`

void otPlatAlarmMilliStop(otInstance *) { sAlarmOn = false; }

void otPlatAlarmMilliStartAt(otInstance *, uint32_t aT0, uint32_t aDt)
{
    sAlarmOn   = true;
    sAlarmTime = aT0 + aDt;
}

uint32_t otPlatAlarmMilliGetNow(void) { return sNow; }

//----------------------------------------------------------------------------------------------------------------------

Array<void *, 500> sHeapAllocatedPtrs;

#if OPENTHREAD_CONFIG_HEAP_EXTERNAL_ENABLE
void *otPlatCAlloc(size_t aNum, size_t aSize)
{
    void *ptr = calloc(aNum, aSize);

    SuccessOrQuit(sHeapAllocatedPtrs.PushBack(ptr));

    return ptr;
}

void otPlatFree(void *aPtr)
{
    if (aPtr != nullptr)
    {
        void **entry = sHeapAllocatedPtrs.Find(aPtr);

        VerifyOrQuit(entry != nullptr, "A heap allocated item is freed twice");
        sHeapAllocatedPtrs.Remove(*entry);
    }

    free(aPtr);
}
#endif

#if OPENTHREAD_CONFIG_LOG_OUTPUT == OPENTHREAD_CONFIG_LOG_OUTPUT_PLATFORM_DEFINED
#if OPENTHREAD_CONFIG_LOG_INSTANCE_AWARE_API_ENABLE
void otPlatLogOutput(otInstance *, otLogLevel, const char *aLogLine) { printf("   %s\n", aLogLine); }
#else
void otPlatLog(otLogLevel, otLogRegion, const char *aFormat, ...)
{
    va_list args;

    printf("   ");
    va_start(args, aFormat);
    vprintf(aFormat, args);
    va_end(args);
    printf("\n");
}
#endif
#endif

} // extern "C"

//---------------------------------------------------------------------------------------------------------------------

void ProcessRadioTxAndTasklets(void)
{
    do
    {
        if (sRadioTxOngoing)
        {
            sRadioTxOngoing = false;
            otPlatRadioTxStarted(sInstance, &sRadioTxFrame);
            otPlatRadioTxDone(sInstance, &sRadioTxFrame, nullptr, OT_ERROR_NONE);
        }

        otTaskletsProcess(sInstance);
    } while (otTaskletsArePending(sInstance));
}

void AdvanceTime(uint32_t aDuration)
{
    uint32_t time = sNow + aDuration;

    Log("AdvanceTime for %u.%03u", aDuration / 1000, aDuration % 1000);

    while (TimeMilli(sAlarmTime) <= TimeMilli(time))
    {
        ProcessRadioTxAndTasklets();
        sNow = sAlarmTime;
        otPlatAlarmMilliFired(sInstance);
    }

    ProcessRadioTxAndTasklets();
    sNow = time;
}

void InitTest(bool aStartThread = true)
{
    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Initialize OT instance.

    sNow      = 0;
    sAlarmOn  = false;
    sInstance = static_cast<Instance *>(testInitInstance());

    memset(&sRadioTxFrame, 0, sizeof(sRadioTxFrame));
    sRadioTxFrame.mPsdu = sRadioTxFramePsdu;
    sRadioTxOngoing     = false;

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Initialize Border Router and start Thread operation.

    otOperationalDataset     dataset;
    otOperationalDatasetTlvs datasetTlvs;

    SuccessOrQuit(otDatasetCreateNewNetwork(sInstance, &dataset));
    otDatasetConvertToTlvs(&dataset, &datasetTlvs);
    SuccessOrQuit(otDatasetSetActiveTlvs(sInstance, &datasetTlvs));

    if (aStartThread)
    {
        SuccessOrQuit(otIp6SetEnabled(sInstance, true));
        SuccessOrQuit(otThreadSetEnabled(sInstance, true));

        //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        // Ensure device starts as leader.

        AdvanceTime(10000);

        VerifyOrQuit(otThreadGetDeviceRole(sInstance) == OT_DEVICE_ROLE_LEADER);
    }
}

void FinalizeTest(void)
{
    SuccessOrQuit(otIp6SetEnabled(sInstance, false));
    SuccessOrQuit(otThreadSetEnabled(sInstance, false));
    SuccessOrQuit(otInstanceErasePersistentInfo(sInstance));
    testFreeInstance(sInstance);
}

//---------------------------------------------------------------------------------------------------------------------

enum UpdateHandlerMode
{
    kAccept, // Accept all updates.
    kReject, // Reject all updates.
    kIgnore  // Ignore all updates (do not call `otSrpServerHandleServiceUpdateResult()`).
};

static UpdateHandlerMode          sUpdateHandlerMode       = kAccept;
static bool                       sProcessedUpdateCallback = false;
static otSrpServerServiceUpdateId sLastUpdateId            = 0;
static otSrpServerLeaseInfo       sUpdateHostLeaseInfo;
static uint32_t                   sUpdateHostKeyLease;

void HandleSrpServerUpdate(otSrpServerServiceUpdateId aId,
                           const otSrpServerHost     *aHost,
                           uint32_t                   aTimeout,
                           void                      *aContext)
{
    Log("HandleSrpServerUpdate() called with %u, timeout:%u", aId, aTimeout);

    VerifyOrQuit(aHost != nullptr);
    VerifyOrQuit(aContext == sInstance);

    sProcessedUpdateCallback = true;
    sLastUpdateId            = aId;

    otSrpServerHostGetLeaseInfo(aHost, &sUpdateHostLeaseInfo);

    switch (sUpdateHandlerMode)
    {
    case kAccept:
        otSrpServerHandleServiceUpdateResult(sInstance, aId, kErrorNone);
        break;
    case kReject:
        otSrpServerHandleServiceUpdateResult(sInstance, aId, kErrorFailed);
        break;
    case kIgnore:
        break;
    }
}

static bool  sProcessedClientCallback = false;
static Error sLastClientCallbackError = kErrorNone;

void HandleSrpClientCallback(otError                    aError,
                             const otSrpClientHostInfo *aHostInfo,
                             const otSrpClientService  *aServices,
                             const otSrpClientService  *aRemovedServices,
                             void                      *aContext)
{
    Log("HandleSrpClientCallback() called with error %s", ErrorToString(aError));

    VerifyOrQuit(aContext == sInstance);

    sProcessedClientCallback = true;
    sLastClientCallbackError = aError;

    OT_UNUSED_VARIABLE(aHostInfo);
    OT_UNUSED_VARIABLE(aServices);
    OT_UNUSED_VARIABLE(aRemovedServices);
}

static const char kHostName[] = "myhost";

void PrepareService1(Srp::Client::Service &aService)
{
    static const char          kServiceName[]   = "_srv._udp";
    static const char          kInstanceLabel[] = "srv.instance";
    static const char          kSub1[]          = "_sub1";
    static const char          kSub2[]          = "_V1234567";
    static const char          kSub3[]          = "_XYZWS";
    static const char         *kSubLabels[]     = {kSub1, kSub2, kSub3, nullptr};
    static const char          kTxtKey1[]       = "ABCD";
    static const uint8_t       kTxtValue1[]     = {'a', '0'};
    static const char          kTxtKey2[]       = "Z0";
    static const uint8_t       kTxtValue2[]     = {'1', '2', '3'};
    static const char          kTxtKey3[]       = "D";
    static const uint8_t       kTxtValue3[]     = {0};
    static const otDnsTxtEntry kTxtEntries[]    = {
        {kTxtKey1, kTxtValue1, sizeof(kTxtValue1)},
        {kTxtKey2, kTxtValue2, sizeof(kTxtValue2)},
        {kTxtKey3, kTxtValue3, sizeof(kTxtValue3)},
    };

    memset(&aService, 0, sizeof(aService));
    aService.mName          = kServiceName;
    aService.mInstanceName  = kInstanceLabel;
    aService.mSubTypeLabels = kSubLabels;
    aService.mTxtEntries    = kTxtEntries;
    aService.mNumTxtEntries = 3;
    aService.mPort          = 777;
    aService.mWeight        = 1;
    aService.mPriority      = 2;
}

void PrepareService2(Srp::Client::Service &aService)
{
    static const char  kService2Name[]   = "_00112233667882554._matter._udp";
    static const char  kInstance2Label[] = "ABCDEFGHI";
    static const char  kSub4[]           = "_44444444";
    static const char *kSubLabels2[]     = {kSub4, nullptr};

    memset(&aService, 0, sizeof(aService));
    aService.mName          = kService2Name;
    aService.mInstanceName  = kInstance2Label;
    aService.mSubTypeLabels = kSubLabels2;
    aService.mTxtEntries    = nullptr;
    aService.mNumTxtEntries = 0;
    aService.mPort          = 555;
    aService.mWeight        = 0;
    aService.mPriority      = 3;
}

void ValidateHost(Srp::Server &aServer, const char *aHostName)
{
    // Validate that only a host with `aHostName` is
    // registered on SRP server.

    const Srp::Server::Host *host;
    const char              *name;

    Log("ValidateHost()");

    host = aServer.GetNextHost(nullptr);
    VerifyOrQuit(host != nullptr);

    name = host->GetFullName();
    Log("Hostname: %s", name);

    VerifyOrQuit(StringStartsWith(name, aHostName, kStringCaseInsensitiveMatch));
    VerifyOrQuit(name[strlen(aHostName)] == '.');

    // Only one host on server
    VerifyOrQuit(aServer.GetNextHost(host) == nullptr);
}

//----------------------------------------------------------------------------------------------------------------------

void TestSrpServerBase(void)
{
    Srp::Server         *srpServer;
    Srp::Client         *srpClient;
    Srp::Client::Service service1;
    Srp::Client::Service service2;
    uint16_t             heapAllocations;

    Log("--------------------------------------------------------------------------------------------");
    Log("TestSrpServerBase");

    InitTest();

    srpServer = &sInstance->Get<Srp::Server>();
    srpClient = &sInstance->Get<Srp::Client>();

    heapAllocations = sHeapAllocatedPtrs.GetLength();

    PrepareService1(service1);
    PrepareService2(service2);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Start SRP server.

    SuccessOrQuit(srpServer->SetAddressMode(Srp::Server::kAddressModeUnicast));
    VerifyOrQuit(srpServer->GetAddressMode() == Srp::Server::kAddressModeUnicast);

    VerifyOrQuit(srpServer->GetState() == Srp::Server::kStateDisabled);

    srpServer->SetServiceHandler(HandleSrpServerUpdate, sInstance);

    srpServer->SetEnabled(true);
    VerifyOrQuit(srpServer->GetState() != Srp::Server::kStateDisabled);

    AdvanceTime(10000);
    VerifyOrQuit(srpServer->GetState() == Srp::Server::kStateRunning);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Start SRP client.

    srpClient->SetCallback(HandleSrpClientCallback, sInstance);

    srpClient->EnableAutoStartMode(nullptr, nullptr);
    VerifyOrQuit(srpClient->IsAutoStartModeEnabled());

    AdvanceTime(2000);
    VerifyOrQuit(srpClient->IsRunning());

    SuccessOrQuit(srpClient->SetHostName(kHostName));
    SuccessOrQuit(srpClient->EnableAutoHostAddress());

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Register a service, validate that update handler is called.

    SuccessOrQuit(srpClient->AddService(service1));

    sUpdateHandlerMode       = kAccept;
    sProcessedUpdateCallback = false;
    sProcessedClientCallback = false;

    AdvanceTime(2 * 1000);

    VerifyOrQuit(sProcessedUpdateCallback);
    VerifyOrQuit(sProcessedClientCallback);
    VerifyOrQuit(sLastClientCallbackError == kErrorNone);

    VerifyOrQuit(service1.GetState() == Srp::Client::kRegistered);
    ValidateHost(*srpServer, kHostName);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Register a second service, validate that update handler is called.

    SuccessOrQuit(srpClient->AddService(service2));

    sProcessedUpdateCallback = false;
    sProcessedClientCallback = false;

    AdvanceTime(2 * 1000);

    VerifyOrQuit(sProcessedUpdateCallback);
    VerifyOrQuit(sProcessedClientCallback);
    VerifyOrQuit(sLastClientCallbackError == kErrorNone);

    VerifyOrQuit(service1.GetState() == Srp::Client::kRegistered);
    VerifyOrQuit(service2.GetState() == Srp::Client::kRegistered);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Unregister first service, validate that update handler is called.

    SuccessOrQuit(srpClient->RemoveService(service1));

    sProcessedUpdateCallback = false;
    sProcessedClientCallback = false;

    AdvanceTime(2 * 1000);

    VerifyOrQuit(sProcessedUpdateCallback);
    VerifyOrQuit(sProcessedClientCallback);
    VerifyOrQuit(sLastClientCallbackError == kErrorNone);

    VerifyOrQuit(service1.GetState() == Srp::Client::kRemoved);
    VerifyOrQuit(service2.GetState() == Srp::Client::kRegistered);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Disable SRP server, verify that all heap allocations by SRP server
    // are freed.

    Log("Disabling SRP server");

    srpServer->SetEnabled(false);
    AdvanceTime(100);

    VerifyOrQuit(heapAllocations == sHeapAllocatedPtrs.GetLength());

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Finalize OT instance and validate all heap allocations are freed.

    Log("Finalizing OT instance");
    FinalizeTest();

    VerifyOrQuit(sHeapAllocatedPtrs.IsEmpty());

    Log("End of TestSrpServerBase");
}

void TestSrpServerReject(void)
{
    Srp::Server         *srpServer;
    Srp::Client         *srpClient;
    Srp::Client::Service service1;
    Srp::Client::Service service2;
    uint16_t             heapAllocations;

    Log("--------------------------------------------------------------------------------------------");
    Log("TestSrpServerReject");

    InitTest();

    srpServer = &sInstance->Get<Srp::Server>();
    srpClient = &sInstance->Get<Srp::Client>();

    heapAllocations = sHeapAllocatedPtrs.GetLength();

    PrepareService1(service1);
    PrepareService2(service2);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Start SRP server.

    SuccessOrQuit(srpServer->SetAddressMode(Srp::Server::kAddressModeUnicast));
    VerifyOrQuit(srpServer->GetState() == Srp::Server::kStateDisabled);

    srpServer->SetServiceHandler(HandleSrpServerUpdate, sInstance);

    srpServer->SetEnabled(true);
    VerifyOrQuit(srpServer->GetState() != Srp::Server::kStateDisabled);

    AdvanceTime(10000);
    VerifyOrQuit(srpServer->GetState() == Srp::Server::kStateRunning);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Start SRP client.

    srpClient->SetCallback(HandleSrpClientCallback, sInstance);

    srpClient->EnableAutoStartMode(nullptr, nullptr);
    VerifyOrQuit(srpClient->IsAutoStartModeEnabled());

    AdvanceTime(15 * 1000);
    VerifyOrQuit(srpClient->IsRunning());

    SuccessOrQuit(srpClient->SetHostName(kHostName));
    SuccessOrQuit(srpClient->EnableAutoHostAddress());

    sUpdateHandlerMode = kReject;

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Register a service, validate that update handler is called
    // and rejected and no service is registered.

    SuccessOrQuit(srpClient->AddService(service1));

    sProcessedUpdateCallback = false;
    sProcessedClientCallback = false;

    AdvanceTime(2 * 1000);

    VerifyOrQuit(sProcessedUpdateCallback);
    VerifyOrQuit(sProcessedClientCallback);
    VerifyOrQuit(sLastClientCallbackError != kErrorNone);

    VerifyOrQuit(service1.GetState() != Srp::Client::kRegistered);

    VerifyOrQuit(srpServer->GetNextHost(nullptr) == nullptr);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Register a second service, validate that update handler is
    // again called and update is rejected.

    SuccessOrQuit(srpClient->AddService(service2));

    sProcessedUpdateCallback = false;
    sProcessedClientCallback = false;

    AdvanceTime(2 * 1000);

    VerifyOrQuit(sProcessedUpdateCallback);
    VerifyOrQuit(sProcessedClientCallback);
    VerifyOrQuit(sLastClientCallbackError != kErrorNone);

    VerifyOrQuit(service1.GetState() != Srp::Client::kRegistered);
    VerifyOrQuit(service2.GetState() != Srp::Client::kRegistered);

    VerifyOrQuit(srpServer->GetNextHost(nullptr) == nullptr);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Disable SRP server, verify that all heap allocations by SRP server
    // are freed.

    Log("Disabling SRP server");

    srpServer->SetEnabled(false);
    AdvanceTime(100);

    VerifyOrQuit(heapAllocations == sHeapAllocatedPtrs.GetLength());

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Finalize OT instance and validate all heap allocations are freed.

    Log("Finalizing OT instance");
    FinalizeTest();

    VerifyOrQuit(sHeapAllocatedPtrs.IsEmpty());

    Log("End of TestSrpServerReject");
}

void TestSrpServerIgnore(void)
{
    Srp::Server         *srpServer;
    Srp::Client         *srpClient;
    Srp::Client::Service service1;
    Srp::Client::Service service2;
    uint16_t             heapAllocations;

    Log("--------------------------------------------------------------------------------------------");
    Log("TestSrpServerIgnore");

    InitTest();

    srpServer = &sInstance->Get<Srp::Server>();
    srpClient = &sInstance->Get<Srp::Client>();

    heapAllocations = sHeapAllocatedPtrs.GetLength();

    PrepareService1(service1);
    PrepareService2(service2);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Start SRP server.

    SuccessOrQuit(srpServer->SetAddressMode(Srp::Server::kAddressModeUnicast));
    VerifyOrQuit(srpServer->GetState() == Srp::Server::kStateDisabled);

    srpServer->SetServiceHandler(HandleSrpServerUpdate, sInstance);

    srpServer->SetEnabled(true);
    VerifyOrQuit(srpServer->GetState() != Srp::Server::kStateDisabled);

    AdvanceTime(10000);
    VerifyOrQuit(srpServer->GetState() == Srp::Server::kStateRunning);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Start SRP client.

    srpClient->SetCallback(HandleSrpClientCallback, sInstance);

    srpClient->EnableAutoStartMode(nullptr, nullptr);
    VerifyOrQuit(srpClient->IsAutoStartModeEnabled());

    AdvanceTime(15 * 1000);
    VerifyOrQuit(srpClient->IsRunning());

    SuccessOrQuit(srpClient->SetHostName(kHostName));
    SuccessOrQuit(srpClient->EnableAutoHostAddress());

    sUpdateHandlerMode = kIgnore;

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Register a service, validate that update handler is called
    // and ignored the update and no service is registered.

    SuccessOrQuit(srpClient->AddService(service1));

    sProcessedUpdateCallback = false;
    sProcessedClientCallback = false;

    AdvanceTime(2 * 1000);

    VerifyOrQuit(sProcessedUpdateCallback);
    VerifyOrQuit(sProcessedClientCallback);
    VerifyOrQuit(sLastClientCallbackError != kErrorNone);

    VerifyOrQuit(service1.GetState() != Srp::Client::kRegistered);

    VerifyOrQuit(srpServer->GetNextHost(nullptr) == nullptr);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Register a second service, validate that update handler is
    // again called and update is still ignored.

    SuccessOrQuit(srpClient->AddService(service2));

    sProcessedUpdateCallback = false;
    sProcessedClientCallback = false;

    AdvanceTime(2 * 1000);

    VerifyOrQuit(sProcessedUpdateCallback);
    VerifyOrQuit(sProcessedClientCallback);
    VerifyOrQuit(sLastClientCallbackError != kErrorNone);

    VerifyOrQuit(service1.GetState() != Srp::Client::kRegistered);
    VerifyOrQuit(service2.GetState() != Srp::Client::kRegistered);

    VerifyOrQuit(srpServer->GetNextHost(nullptr) == nullptr);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Disable SRP server, verify that all heap allocations by SRP server
    // are freed.

    Log("Disabling SRP server");

    srpServer->SetEnabled(false);
    AdvanceTime(100);

    VerifyOrQuit(heapAllocations == sHeapAllocatedPtrs.GetLength());

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Finalize OT instance and validate all heap allocations are freed.

    Log("Finalizing OT instance");
    FinalizeTest();

    VerifyOrQuit(sHeapAllocatedPtrs.IsEmpty());

    Log("End of TestSrpServerIgnore");
}

void TestSrpServerStopWithPendingUpdates(void)
{
    Srp::Server         *srpServer;
    Srp::Client         *srpClient;
    Srp::Client::Service service1;
    uint16_t             heapAllocations;

    Log("--------------------------------------------------------------------------------------------");
    Log("TestSrpServerStopWithPendingUpdates");

    InitTest();

    srpServer = &sInstance->Get<Srp::Server>();
    srpClient = &sInstance->Get<Srp::Client>();

    heapAllocations = sHeapAllocatedPtrs.GetLength();

    PrepareService1(service1);

    SuccessOrQuit(srpServer->SetAddressMode(Srp::Server::kAddressModeUnicast));
    srpServer->SetServiceHandler(HandleSrpServerUpdate, sInstance);
    srpServer->SetEnabled(true);

    AdvanceTime(10000);
    VerifyOrQuit(srpServer->GetState() == Srp::Server::kStateRunning);

    srpClient->SetCallback(HandleSrpClientCallback, sInstance);
    srpClient->EnableAutoStartMode(nullptr, nullptr);

    AdvanceTime(2000);
    VerifyOrQuit(srpClient->IsRunning());

    SuccessOrQuit(srpClient->SetHostName(kHostName));
    SuccessOrQuit(srpClient->EnableAutoHostAddress());

    sUpdateHandlerMode = kIgnore;

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Stop SRP server while an update is still pending in `mOutstandingUpdates`.

    sProcessedUpdateCallback = false;
    sProcessedClientCallback = false;
    SuccessOrQuit(srpClient->AddService(service1));

    for (uint8_t i = 0; !sProcessedUpdateCallback && (i < 40); i++)
    {
        AdvanceTime(50);
    }

    VerifyOrQuit(sProcessedUpdateCallback);
    VerifyOrQuit(!sProcessedClientCallback);
#if OPENTHREAD_CONFIG_HEAP_EXTERNAL_ENABLE
    VerifyOrQuit(sHeapAllocatedPtrs.GetLength() > heapAllocations);
#endif

    srpServer->SetEnabled(false);
    VerifyOrQuit(heapAllocations == sHeapAllocatedPtrs.GetLength());

    AdvanceTime(100);
    VerifyOrQuit(srpServer->GetNextHost(nullptr) == nullptr);
    VerifyOrQuit(heapAllocations == sHeapAllocatedPtrs.GetLength());

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Stop SRP server while an update is queued in `mCompletedUpdates` awaiting tasklet execution.

    srpClient->ClearHostAndServices();
    srpClient->Stop();

    srpServer->SetEnabled(true);
    AdvanceTime(10000);
    VerifyOrQuit(srpServer->GetState() == Srp::Server::kStateRunning);

    srpClient->EnableAutoStartMode(nullptr, nullptr);
    AdvanceTime(2000);
    VerifyOrQuit(srpClient->IsRunning());

    SuccessOrQuit(srpClient->SetHostName(kHostName));
    SuccessOrQuit(srpClient->EnableAutoHostAddress());

    PrepareService1(service1);
    sProcessedUpdateCallback = false;
    sProcessedClientCallback = false;
    SuccessOrQuit(srpClient->AddService(service1));

    for (uint8_t i = 0; !sProcessedUpdateCallback && (i < 40); i++)
    {
        AdvanceTime(50);
    }

    VerifyOrQuit(sProcessedUpdateCallback);
    VerifyOrQuit(!sProcessedClientCallback);

    otSrpServerHandleServiceUpdateResult(sInstance, sLastUpdateId, kErrorNone);
#if OPENTHREAD_CONFIG_HEAP_EXTERNAL_ENABLE
    VerifyOrQuit(sHeapAllocatedPtrs.GetLength() > heapAllocations);
#endif

    srpServer->SetEnabled(false);
    VerifyOrQuit(heapAllocations == sHeapAllocatedPtrs.GetLength());

    AdvanceTime(100);
    VerifyOrQuit(srpServer->GetNextHost(nullptr) == nullptr);
    VerifyOrQuit(heapAllocations == sHeapAllocatedPtrs.GetLength());

    FinalizeTest();
    VerifyOrQuit(sHeapAllocatedPtrs.IsEmpty());

    Log("End of TestSrpServerStopWithPendingUpdates");
}

void TestSrpServerClientRemove(bool aShouldRemoveKeyLease)
{
    Srp::Server         *srpServer;
    Srp::Client         *srpClient;
    Srp::Client::Service service1;
    Srp::Client::Service service2;
    uint16_t             heapAllocations;

    Log("--------------------------------------------------------------------------------------------");
    Log("TestSrpServerClientRemove(aShouldRemoveKeyLease:%u)", aShouldRemoveKeyLease);

    InitTest();

    srpServer = &sInstance->Get<Srp::Server>();
    srpClient = &sInstance->Get<Srp::Client>();

    heapAllocations = sHeapAllocatedPtrs.GetLength();

    PrepareService1(service1);
    PrepareService2(service2);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Start SRP server.

    SuccessOrQuit(srpServer->SetAddressMode(Srp::Server::kAddressModeUnicast));
    VerifyOrQuit(srpServer->GetAddressMode() == Srp::Server::kAddressModeUnicast);

    VerifyOrQuit(srpServer->GetState() == Srp::Server::kStateDisabled);

    srpServer->SetServiceHandler(HandleSrpServerUpdate, sInstance);

    srpServer->SetEnabled(true);
    VerifyOrQuit(srpServer->GetState() != Srp::Server::kStateDisabled);

    AdvanceTime(10000);
    VerifyOrQuit(srpServer->GetState() == Srp::Server::kStateRunning);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Start SRP client.

    srpClient->SetCallback(HandleSrpClientCallback, sInstance);

    srpClient->EnableAutoStartMode(nullptr, nullptr);
    VerifyOrQuit(srpClient->IsAutoStartModeEnabled());

    AdvanceTime(15 * 1000);
    VerifyOrQuit(srpClient->IsRunning());

    SuccessOrQuit(srpClient->SetHostName(kHostName));
    SuccessOrQuit(srpClient->EnableAutoHostAddress());

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Register two services, validate that update handler is called.

    SuccessOrQuit(srpClient->AddService(service1));
    SuccessOrQuit(srpClient->AddService(service2));

    sUpdateHandlerMode       = kAccept;
    sProcessedUpdateCallback = false;
    sProcessedClientCallback = false;

    AdvanceTime(2 * 1000);

    VerifyOrQuit(sProcessedUpdateCallback);
    VerifyOrQuit(sProcessedClientCallback);
    VerifyOrQuit(sLastClientCallbackError == kErrorNone);

    VerifyOrQuit(service1.GetState() == Srp::Client::kRegistered);
    VerifyOrQuit(service2.GetState() == Srp::Client::kRegistered);
    ValidateHost(*srpServer, kHostName);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Remove two services and clear key-lease, validate that update handler is called.

    SuccessOrQuit(srpClient->RemoveHostAndServices(aShouldRemoveKeyLease));

    AdvanceTime(2 * 1000);

    VerifyOrQuit(sProcessedUpdateCallback);
    VerifyOrQuit(sProcessedClientCallback);
    VerifyOrQuit(sLastClientCallbackError == kErrorNone);

    VerifyOrQuit(service1.GetState() == Srp::Client::kRemoved);
    VerifyOrQuit(service2.GetState() == Srp::Client::kRemoved);

    if (aShouldRemoveKeyLease)
    {
        VerifyOrQuit(srpServer->GetNextHost(nullptr) == nullptr);
    }
    else
    {
        ValidateHost(*srpServer, kHostName);
    }

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Disable SRP server, verify that all heap allocations by SRP server
    // are freed.

    Log("Disabling SRP server");

    srpServer->SetEnabled(false);
    AdvanceTime(100);

    VerifyOrQuit(heapAllocations == sHeapAllocatedPtrs.GetLength());

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Finalize OT instance and validate all heap allocations are freed.

    Log("Finalizing OT instance");
    FinalizeTest();

    VerifyOrQuit(sHeapAllocatedPtrs.IsEmpty());

    Log("End of TestSrpServerClientRemove");
}

const Srp::Server::Service *FindService(const Srp::Server::Host &aHost, const char *aInstanceLabel)
{
    const Srp::Server::Service *service = nullptr;

    while ((service = aHost.GetNextService(service)) != nullptr)
    {
        if (StringMatch(service->GetInstanceLabel(), aInstanceLabel))
        {
            break;
        }
    }

    return service;
}

void TestSrpServerRetainedServiceKeyLease(void)
{
    Srp::Server                *srpServer;
    Srp::Client                *srpClient;
    Srp::Client::Service        service1;
    Srp::Client::Service        service2;
    Srp::Client::Service        service3;
    const Srp::Server::Host    *host;
    const Srp::Server::Service *srv;
    uint16_t                    heapAllocations;

    Log("--------------------------------------------------------------------------------------------");
    Log("TestSrpServerRetainedServiceKeyLease");

    InitTest();

    srpServer = &sInstance->Get<Srp::Server>();
    srpClient = &sInstance->Get<Srp::Client>();

    heapAllocations = sHeapAllocatedPtrs.GetLength();

    PrepareService1(service1);
    service1.mLease    = 30;
    service1.mKeyLease = 60;

    PrepareService2(service2);
    service2.mLease    = 45;
    service2.mKeyLease = 80;

    PrepareService2(service3);
    service3.mInstanceName = "JKLMNOPQR";
    service3.mLease        = 30;
    service3.mKeyLease     = 120;

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Start SRP server and client.

    SuccessOrQuit(srpServer->SetAddressMode(Srp::Server::kAddressModeUnicast));
    srpServer->SetServiceHandler(HandleSrpServerUpdate, sInstance);
    srpServer->SetEnabled(true);

    AdvanceTime(10000);
    VerifyOrQuit(srpServer->GetState() == Srp::Server::kStateRunning);

    srpClient->SetCallback(HandleSrpClientCallback, sInstance);
    srpClient->EnableAutoStartMode(nullptr, nullptr);

    AdvanceTime(2000);
    VerifyOrQuit(srpClient->IsRunning());

    SuccessOrQuit(srpClient->SetHostName(kHostName));
    SuccessOrQuit(srpClient->EnableAutoHostAddress());

    sUpdateHandlerMode = kAccept;

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Register three services with distinct lease / key-lease intervals:
    // - service1: lease = 30s, key-lease = 60s
    // - service2: lease = 45s, key-lease = 80s
    // - service3: lease = 30s, key-lease = 120s (also sets host lease = 30s, key-lease = 120s)

    SuccessOrQuit(srpClient->AddService(service1));
    AdvanceTime(2 * 1000);
    VerifyOrQuit(service1.GetState() == Srp::Client::kRegistered);

    SuccessOrQuit(srpClient->AddService(service2));
    AdvanceTime(2 * 1000);
    VerifyOrQuit(service2.GetState() == Srp::Client::kRegistered);

    SuccessOrQuit(srpClient->AddService(service3));
    AdvanceTime(2 * 1000);
    VerifyOrQuit(service3.GetState() == Srp::Client::kRegistered);

    ValidateHost(*srpServer, kHostName);
    host = srpServer->GetNextHost(nullptr);
    VerifyOrQuit(!host->IsDeleted());
    VerifyOrQuit(host->GetLease() == 30);
    VerifyOrQuit(host->GetKeyLease() == 120);

    srv = FindService(*host, service1.mInstanceName);
    VerifyOrQuit(srv != nullptr && !srv->IsDeleted());
    VerifyOrQuit(srv->GetLease() == 30 && srv->GetKeyLease() == 60);

    srv = FindService(*host, service2.mInstanceName);
    VerifyOrQuit(srv != nullptr && !srv->IsDeleted());
    VerifyOrQuit(srv->GetLease() == 45 && srv->GetKeyLease() == 80);

    srv = FindService(*host, service3.mInstanceName);
    VerifyOrQuit(srv != nullptr && !srv->IsDeleted());
    VerifyOrQuit(srv->GetLease() == 30 && srv->GetKeyLease() == 120);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Stop SRP client without unregistering so leases expire on the server.

    srpClient->ClearHostAndServices();
    srpClient->Stop();
    VerifyOrQuit(!srpClient->IsRunning());

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Advance 26s: service1's LEASE expires while the host, service2, and service3 remain active.

    AdvanceTime(26 * 1000);

    VerifyOrQuit(!host->IsDeleted());
    srv = FindService(*host, service1.mInstanceName);
    VerifyOrQuit(srv != nullptr && srv->IsDeleted());
    srv = FindService(*host, service2.mInstanceName);
    VerifyOrQuit(srv != nullptr && !srv->IsDeleted());
    srv = FindService(*host, service3.mInstanceName);
    VerifyOrQuit(srv != nullptr && !srv->IsDeleted());

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Advance 4s: the host's LEASE expires; host and all three services are now deleted with retained names.

    AdvanceTime(4 * 1000);

    VerifyOrQuit(host->IsDeleted());
    srv = FindService(*host, service1.mInstanceName);
    VerifyOrQuit(srv != nullptr && srv->IsDeleted());
    srv = FindService(*host, service2.mInstanceName);
    VerifyOrQuit(srv != nullptr && srv->IsDeleted());
    srv = FindService(*host, service3.mInstanceName);
    VerifyOrQuit(srv != nullptr && srv->IsDeleted());

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Advance 26s: service1's KEY lease expires and its retained name is removed, while service2 and service3 remain.

    AdvanceTime(26 * 1000);

    VerifyOrQuit(host->IsDeleted());
    VerifyOrQuit(FindService(*host, service1.mInstanceName) == nullptr);
    srv = FindService(*host, service2.mInstanceName);
    VerifyOrQuit(srv != nullptr && srv->IsDeleted());
    srv = FindService(*host, service3.mInstanceName);
    VerifyOrQuit(srv != nullptr && srv->IsDeleted());

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Advance 22s: service2's KEY lease expires and its retained name is removed, while host and service3 remain.

    AdvanceTime(22 * 1000);

    VerifyOrQuit(host->IsDeleted());
    VerifyOrQuit(FindService(*host, service1.mInstanceName) == nullptr);
    VerifyOrQuit(FindService(*host, service2.mInstanceName) == nullptr);
    srv = FindService(*host, service3.mInstanceName);
    VerifyOrQuit(srv != nullptr && srv->IsDeleted());

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Start SRP client with a new key and host name before the first host's KEY lease expires.
    // Verify that service3 (still within KEY lease) conflicts, whereas service1 and service2 can be claimed.

#if OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE
    Crypto::Storage::DestroyKey(
        sInstance->Get<Crypto::Storage::KeyRefManager>().KeyRefFor(Crypto::Storage::KeyRefManager::kEcdsa));
#else
    sInstance->Get<Settings>().Delete<Settings::SrpEcdsaKey>();
#endif

    srpClient->EnableAutoStartMode(nullptr, nullptr);
    AdvanceTime(2 * 1000);
    VerifyOrQuit(srpClient->IsRunning());

    SuccessOrQuit(srpClient->SetHostName("myhost2"));
    SuccessOrQuit(srpClient->EnableAutoHostAddress());

    sProcessedClientCallback = false;
    SuccessOrQuit(srpClient->AddService(service3));
    AdvanceTime(2 * 1000);
    VerifyOrQuit(sProcessedClientCallback);
    VerifyOrQuit(sLastClientCallbackError == kErrorDuplicated);
    SuccessOrQuit(srpClient->ClearService(service3));

    service1.mLease    = 30;
    service1.mKeyLease = 120;
    service2.mLease    = 30;
    service2.mKeyLease = 120;

    sProcessedClientCallback = false;
    SuccessOrQuit(srpClient->AddService(service1));
    SuccessOrQuit(srpClient->AddService(service2));
    AdvanceTime(2 * 1000);
    VerifyOrQuit(sProcessedClientCallback);
    VerifyOrQuit(sLastClientCallbackError == kErrorNone);
    VerifyOrQuit(service1.GetState() == Srp::Client::kRegistered);
    VerifyOrQuit(service2.GetState() == Srp::Client::kRegistered);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Advance 40s: the first host's KEY lease expires and it is fully removed, leaving only "myhost2".

    AdvanceTime(40 * 1000);

    ValidateHost(*srpServer, "myhost2");

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Disable SRP server, verify that all heap allocations by SRP server are freed.

    srpServer->SetEnabled(false);
    AdvanceTime(100);

    VerifyOrQuit(heapAllocations == sHeapAllocatedPtrs.GetLength());

    FinalizeTest();
    VerifyOrQuit(sHeapAllocatedPtrs.IsEmpty());

    Log("End of TestSrpServerRetainedServiceKeyLease");
}

#if OPENTHREAD_CONFIG_REFERENCE_DEVICE_ENABLE
void TestUpdateLeaseShortVariant(void)
{
    // Test behavior of SRP client and server when short variant of
    // Update Lease Option is used (which only include lease interval).
    // This test uses `SetUseShortLeaseOption()` method of `Srp::Client`
    // which changes the default behavior and is available under the
    // `REFERENCE_DEVICE` config.

    Srp::Server                *srpServer;
    Srp::Server::LeaseConfig    leaseConfig;
    const Srp::Server::Service *service;
    Srp::Client                *srpClient;
    Srp::Client::Service        service1;
    uint16_t                    heapAllocations;

    Log("--------------------------------------------------------------------------------------------");
    Log("TestUpdateLeaseShortVariant");

    InitTest();

    srpServer = &sInstance->Get<Srp::Server>();
    srpClient = &sInstance->Get<Srp::Client>();

    heapAllocations = sHeapAllocatedPtrs.GetLength();

    PrepareService1(service1);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Start SRP server.

    SuccessOrQuit(srpServer->SetAddressMode(Srp::Server::kAddressModeUnicast));
    VerifyOrQuit(srpServer->GetState() == Srp::Server::kStateDisabled);

    srpServer->SetServiceHandler(HandleSrpServerUpdate, sInstance);

    srpServer->SetEnabled(true);
    VerifyOrQuit(srpServer->GetState() != Srp::Server::kStateDisabled);

    AdvanceTime(10000);
    VerifyOrQuit(srpServer->GetState() == Srp::Server::kStateRunning);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Check the default Lease Config on SRP server.
    // Server to accept lease in [30 sec, 27 hours] and
    // key-lease in [30 sec, 189 hours].

    srpServer->GetLeaseConfig(leaseConfig);

    VerifyOrQuit(leaseConfig.mMinLease == 30);             // 30 seconds
    VerifyOrQuit(leaseConfig.mMaxLease == 27u * 3600);     // 27 hours
    VerifyOrQuit(leaseConfig.mMinKeyLease == 30);          // 30 seconds
    VerifyOrQuit(leaseConfig.mMaxKeyLease == 189u * 3600); // 189 hours

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Start SRP client.

    srpClient->SetCallback(HandleSrpClientCallback, sInstance);

    srpClient->EnableAutoStartMode(nullptr, nullptr);
    VerifyOrQuit(srpClient->IsAutoStartModeEnabled());

    AdvanceTime(15 * 1000);
    VerifyOrQuit(srpClient->IsRunning());

    SuccessOrQuit(srpClient->SetHostName(kHostName));
    SuccessOrQuit(srpClient->EnableAutoHostAddress());

    sUpdateHandlerMode = kAccept;

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Change default lease intervals on SRP client and enable
    // "use short Update Lease Option" mode.

    srpClient->SetLeaseInterval(15u * 3600);
    srpClient->SetKeyLeaseInterval(40u * 3600);

    srpClient->SetUseShortLeaseOption(true);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Register a service, validate that update handler is called
    // and service is successfully registered.

    SuccessOrQuit(srpClient->AddService(service1));

    sProcessedUpdateCallback = false;
    sProcessedClientCallback = false;

    AdvanceTime(2 * 1000);

    VerifyOrQuit(sProcessedUpdateCallback);
    VerifyOrQuit(sProcessedClientCallback);
    VerifyOrQuit(sLastClientCallbackError == kErrorNone);

    VerifyOrQuit(service1.GetState() == Srp::Client::kRegistered);

    ValidateHost(*srpServer, kHostName);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Validate the lease info for service on SRP server. The client
    // is set up to use "short Update Lease Option format, so it only
    // include the lease interval as 15 hours in its request
    // message. Server should then see 15 hours for both lease and
    // key lease

    VerifyOrQuit(sUpdateHostLeaseInfo.mLease == 15u * 3600 * 1000);
    VerifyOrQuit(sUpdateHostLeaseInfo.mKeyLease == 15u * 3600 * 1000);

    // Check that SRP server granted 15 hours for both lease and
    // key lease.

    service = srpServer->GetNextHost(nullptr)->GetServices().GetHead();
    VerifyOrQuit(service != nullptr);
    VerifyOrQuit(service->GetLease() == 15u * 3600);
    VerifyOrQuit(service->GetKeyLease() == 15u * 3600);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Remove the service.

    SuccessOrQuit(srpClient->RemoveService(service1));

    sProcessedUpdateCallback = false;
    sProcessedClientCallback = false;

    AdvanceTime(2 * 1000);

    VerifyOrQuit(sProcessedUpdateCallback);
    VerifyOrQuit(sProcessedClientCallback);
    VerifyOrQuit(sLastClientCallbackError == kErrorNone);

    VerifyOrQuit(service1.GetState() == Srp::Client::kRemoved);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Register the service again, but this time request a lease time
    // larger than the server's `LeaseConfig.mMaxLease` of 27 hours, so
    // the server grants a different (clamped) interval. Validate that
    // the client adopts the granted lease from the Update Lease
    // Option in the response.

    service1.mLease    = 100u * 3600; // 100 hours >= 27 hours.
    service1.mKeyLease = 110u * 3600;

    SuccessOrQuit(srpClient->AddService(service1));

    sProcessedUpdateCallback = false;
    sProcessedClientCallback = false;

    AdvanceTime(2 * 1000);

    VerifyOrQuit(sProcessedUpdateCallback);
    VerifyOrQuit(sProcessedClientCallback);
    VerifyOrQuit(sLastClientCallbackError == kErrorNone);

    VerifyOrQuit(service1.GetState() == Srp::Client::kRegistered);

    ValidateHost(*srpServer, kHostName);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Validate the lease info for service on SRP server.

    // We should see the 100 hours in request from client
    VerifyOrQuit(sUpdateHostLeaseInfo.mLease == 100u * 3600 * 1000);
    VerifyOrQuit(sUpdateHostLeaseInfo.mKeyLease == 100u * 3600 * 1000);

    // Check that SRP server granted  27 hours for both lease and
    // key lease.

    service = srpServer->GetNextHost(nullptr)->GetServices().GetHead();
    VerifyOrQuit(service != nullptr);
    VerifyOrQuit(service->GetLease() == 27u * 3600);
    VerifyOrQuit(service->GetKeyLease() == 27u * 3600);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Disable SRP server, verify that all heap allocations by SRP server
    // are freed.

    Log("Disabling SRP server");

    srpServer->SetEnabled(false);
    AdvanceTime(100);

    VerifyOrQuit(heapAllocations == sHeapAllocatedPtrs.GetLength());

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Finalize OT instance and validate all heap allocations are freed.

    Log("Finalizing OT instance");
    FinalizeTest();

    VerifyOrQuit(sHeapAllocatedPtrs.IsEmpty());

    Log("End of TestUpdateLeaseShortVariant");
}

static uint16_t         sServerRxCount;
static Ip6::MessageInfo sServerMsgInfo;
static uint16_t         sServerLastMsgId;
static uint16_t         sServerLastMsgLength;

void HandleServerUdpReceive(void *aContext, otMessage *aMessage, const otMessageInfo *aMessageInfo)
{
    Dns::Header header;

    VerifyOrQuit(aContext == nullptr);
    VerifyOrQuit(aMessage != nullptr);
    VerifyOrQuit(aMessageInfo != nullptr);

    SuccessOrQuit(AsCoreType(aMessage).Read(0, header));

    sServerMsgInfo       = AsCoreType(aMessageInfo);
    sServerLastMsgId     = header.GetMessageId();
    sServerLastMsgLength = AsCoreType(aMessage).GetLength();
    sServerRxCount++;

    Log("HandleServerUdpReceive(), message-id:0x%x, message-len:%u", sServerLastMsgId, sServerLastMsgLength);
}

void TestSrpClientDelayedResponse(void)
{
    static constexpr uint16_t kServerPort = 53535;

    Srp::Client         *srpClient;
    Srp::Client::Service service1;
    Srp::Client::Service service2;

    Log("--------------------------------------------------------------------------------------------");
    Log("TestSrpClientDelayedResponse");

    InitTest();

    srpClient = &sInstance->Get<Srp::Client>();

    for (uint8_t testIter = 0; testIter < 2; testIter++)
    {
        Log("- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -");
        Log("testIter = %u", testIter);

        //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        // Prepare a socket to act as SRP server.

        Ip6::Udp::Socket  udpSocket(*sInstance, HandleServerUdpReceive, nullptr);
        Ip6::SockAddr     serverSockAddr;
        uint16_t          firstMsgId;
        uint16_t          secondMsgId;
        Message          *response;
        Dns::UpdateHeader header;

        sServerRxCount = 0;

        SuccessOrQuit(udpSocket.Open(Ip6::kNetifThreadInternal));
        SuccessOrQuit(udpSocket.Bind(kServerPort));

        serverSockAddr.SetAddress(sInstance->Get<Mle::Mle>().GetMeshLocalRloc());
        serverSockAddr.SetPort(kServerPort);
        SuccessOrQuit(srpClient->Start(serverSockAddr));

        //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        // Register a service

        SuccessOrQuit(srpClient->SetHostName(kHostName));
        SuccessOrQuit(srpClient->EnableAutoHostAddress());

        PrepareService1(service1);
        SuccessOrQuit(srpClient->AddService(service1));

        //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        // Wait for short time and make sure server receives an SRP
        // update message from client.

        AdvanceTime(1 * 1000);

        VerifyOrQuit(sServerRxCount == 1);
        firstMsgId     = sServerLastMsgId;
        sServerRxCount = 0;

        if (testIter == 1)
        {
            // In the second test iteration, register a second
            // service. Ensure that client uses a new ID for new
            // updated SRP message (containing both services).

            AdvanceTime(5 * 1000);

            PrepareService2(service2);
            SuccessOrQuit(srpClient->AddService(service2));

            AdvanceTime(20 * 1000);
            VerifyOrQuit(sServerRxCount > 1);
            VerifyOrQuit(sServerLastMsgId != firstMsgId);
            secondMsgId    = sServerLastMsgId;
            sServerRxCount = 0;
        }

        //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        // Wait for longer to allow client to retry a bunch of times.
        // Ensure the same ID is used for retries.

        AdvanceTime(60 * 1000);
        VerifyOrQuit(sServerRxCount > 1);

        switch (testIter)
        {
        case 0:
            VerifyOrQuit(sServerLastMsgId == firstMsgId);
            break;
        case 1:
            VerifyOrQuit(sServerLastMsgId == secondMsgId);
            break;
        }

        VerifyOrQuit(srpClient->GetHostInfo().GetState() != Srp::Client::kRegistered);
        VerifyOrQuit(service1.GetState() != Srp::Client::kRegistered);

        //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        // Now send a delayed response from server using the first
        // message ID.

        response = udpSocket.NewMessage();
        VerifyOrQuit(response != nullptr);

        Log("Sending response with msg-id: 0x%x", firstMsgId);

        header.SetMessageId(firstMsgId);
        header.SetType(Dns::UpdateHeader::kTypeResponse);
        header.SetResponseCode(Dns::UpdateHeader::kResponseSuccess);
        SuccessOrQuit(response->Append(header));
        SuccessOrQuit(udpSocket.SendTo(*response, sServerMsgInfo));

        AdvanceTime(10);

        //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        // In the first test iteration, we ensure that client did
        // successfully accept the response with first message ID.
        // This should not be the case in the second iteration due to
        // changes to client services after the first Update message
        // was sent by client.

        switch (testIter)
        {
        case 0:
            VerifyOrQuit(srpClient->GetHostInfo().GetState() == Srp::Client::kRegistered);
            VerifyOrQuit(service1.GetState() == Srp::Client::kRegistered);
            break;
        case 1:
            VerifyOrQuit(srpClient->GetHostInfo().GetState() != Srp::Client::kRegistered);
            VerifyOrQuit(service1.GetState() != Srp::Client::kRegistered);
            break;
        }

        //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        // Remove service and close socket.

        srpClient->ClearHostAndServices();
        srpClient->Stop();

        SuccessOrQuit(udpSocket.Close());
    }

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Finalize OT instance

    Log("Finalizing OT instance");
    FinalizeTest();

    Log("End of TestSrpClientDelayedResponse");
}

void TestSrpClientSingleServiceMode(void)
{
    static constexpr uint16_t kNumServices = 5;
    static constexpr uint16_t kServerPort  = 53535;

    static const char *kSubLabels[] = {"_longsubtypelebel11111", "_longsubtypelebel2222222", nullptr};

    Srp::Client           *srpClient;
    Srp::Client::Service   services[kNumServices];
    Dns::Name::LabelBuffer serviceInstnaces[kNumServices];

    Log("--------------------------------------------------------------------------------------------");
    Log("TestSrpClientSingleServiceMode");

    InitTest();

    srpClient = &sInstance->Get<Srp::Client>();

    {
        //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        // Prepare a socket to act as SRP server.

        Ip6::Udp::Socket  udpSocket(*sInstance, HandleServerUdpReceive, nullptr);
        Ip6::SockAddr     serverSockAddr;
        uint16_t          firstMsgId;
        uint16_t          secondMsgId;
        uint16_t          firstMsgLength;
        uint16_t          numServices;
        Message          *response;
        Dns::UpdateHeader header;

        sServerRxCount = 0;

        SuccessOrQuit(udpSocket.Open(Ip6::kNetifThreadInternal));
        SuccessOrQuit(udpSocket.Bind(kServerPort));

        serverSockAddr.SetAddress(sInstance->Get<Mle::Mle>().GetMeshLocalRloc());
        serverSockAddr.SetPort(kServerPort);
        SuccessOrQuit(srpClient->Start(serverSockAddr));

        //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        // Prepare five services with long service names and multiple sub-types.

        for (uint16_t i = 0; i < GetArrayLength(services); i++)
        {
            StringWriter writer(serviceInstnaces[i], sizeof(Dns::Name::LabelBuffer));

            writer.Append("IncrediblyLongServiceInstanceName-001122334455667788-%02X", i);

            ClearAllBytes(services[i]);
            services[i].mName          = "_longsrvname._udp";
            services[i].mInstanceName  = serviceInstnaces[i];
            services[i].mSubTypeLabels = kSubLabels;
            services[i].mTxtEntries    = nullptr;
            services[i].mNumTxtEntries = 0;
            services[i].mPort          = 5536 + i;
        }

        //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        // Register four services (they should still fit in an IPv6 MTU).

        SuccessOrQuit(srpClient->SetHostName("SuperLongHostNameAABBCCDDEEFF001122334455667788990123457889"));
        SuccessOrQuit(srpClient->EnableAutoHostAddress());

        SuccessOrQuit(srpClient->AddService(services[0]));
        SuccessOrQuit(srpClient->AddService(services[1]));
        SuccessOrQuit(srpClient->AddService(services[2]));
        SuccessOrQuit(srpClient->AddService(services[3]));

        //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        // Wait for a short time for the server to receive the SRP
        // update from the client. Verify that the message is smaller
        // than the IPv6 MTU and includes all services.

        AdvanceTime(1 * 1000);

        VerifyOrQuit(sServerRxCount == 1);
        firstMsgId     = sServerLastMsgId;
        firstMsgLength = sServerLastMsgLength;
        sServerRxCount = 0;

        VerifyOrQuit(services[0].GetState() == Srp::Client::kAdding);
        VerifyOrQuit(services[1].GetState() == Srp::Client::kAdding);
        VerifyOrQuit(services[2].GetState() == Srp::Client::kAdding);
        VerifyOrQuit(services[3].GetState() == Srp::Client::kAdding);

        //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        // Wait longer to allow the client to retry multiple times, and
        // ensure the same ID is used for all retries.

        AdvanceTime(60 * 1000);
        VerifyOrQuit(sServerRxCount > 1);
        VerifyOrQuit(sServerLastMsgId == firstMsgId);

        VerifyOrQuit(services[0].GetState() == Srp::Client::kAdding);
        VerifyOrQuit(services[1].GetState() == Srp::Client::kAdding);
        VerifyOrQuit(services[2].GetState() == Srp::Client::kAdding);
        VerifyOrQuit(services[3].GetState() == Srp::Client::kAdding);

        sServerRxCount = 0;

        //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        // Register a fifth service, causing the SRP update to exceed
        // the MTU limit. The client should now enter "single service
        // mode" and register services one by one.

        SuccessOrQuit(srpClient->AddService(services[4]));

        AdvanceTime(60 * 1000);
        VerifyOrQuit(sServerRxCount > 1);
        VerifyOrQuit(sServerLastMsgId != firstMsgId);
        VerifyOrQuit(sServerLastMsgLength < firstMsgLength);

        secondMsgId = sServerLastMsgId;

        // Check that only one service is included in the message.

        numServices = 0;

        for (const Srp::Client::Service &service : services)
        {
            switch (service.GetState())
            {
            case Srp::Client::kToAdd:
            case Srp::Client::kToRefresh:
                break;

            case Srp::Client::kAdding:
            case Srp::Client::kRefreshing:
                numServices++;
                break;

            default:
                VerifyOrQuit(false);
            }
        }

        VerifyOrQuit(numServices == 1);

        //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        // Now send a response from server accepting the registration.

        response = udpSocket.NewMessage();
        VerifyOrQuit(response != nullptr);

        Log("Sending response with msg-id: 0x%x", secondMsgId);

        header.SetMessageId(secondMsgId);
        header.SetType(Dns::UpdateHeader::kTypeResponse);
        header.SetResponseCode(Dns::UpdateHeader::kResponseSuccess);
        SuccessOrQuit(response->Append(header));
        SuccessOrQuit(udpSocket.SendTo(*response, sServerMsgInfo));

        sServerRxCount = 0;
        AdvanceTime(10);

        // Check that exactly one service is successfully
        // registered.

        numServices = 0;

        for (const Srp::Client::Service &service : services)
        {
            switch (service.GetState())
            {
            case Srp::Client::kToAdd:
            case Srp::Client::kToRefresh:
            case Srp::Client::kAdding:
            case Srp::Client::kRefreshing:
                break;
            case Srp::Client::kRegistered:
                numServices++;
                break;

            default:
                VerifyOrQuit(false);
            }
        }

        VerifyOrQuit(numServices == 1);

        //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        // Wait for the client to register the remaining services and
        // validate that it used a new message ID.

        AdvanceTime(60 * 1000);

        VerifyOrQuit(sServerRxCount > 1);
        VerifyOrQuit(sServerLastMsgId != secondMsgId);

        // Check that all remaining services are included in
        // the message.

        numServices = 0;

        for (const Srp::Client::Service &service : services)
        {
            switch (service.GetState())
            {
            case Srp::Client::kAdding:
            case Srp::Client::kRefreshing:
                break;
            case Srp::Client::kRegistered:
                numServices++;
                break;

            default:
                VerifyOrQuit(false);
            }
        }

        VerifyOrQuit(numServices == 1);

        srpClient->ClearHostAndServices();
        srpClient->Stop();
        SuccessOrQuit(udpSocket.Close());
    }

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Finalize OT instance

    Log("Finalizing OT instance");
    FinalizeTest();

    Log("End of TestSrpClientSingleServiceMode");
}

#endif // OPENTHREAD_CONFIG_REFERENCE_DEVICE_ENABLE

void HandleRawClientUdpReceive(void *, otMessage *, const otMessageInfo *) {}

#if OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE
typedef Crypto::Ecdsa::P256::KeyPairAsRef RawClientKeyPair;
#else
typedef Crypto::Ecdsa::P256::KeyPair RawClientKeyPair;
#endif

void SendRawSrpUpdate(Ip6::Udp::Socket       &aSocket,
                      uint16_t                aServerPort,
                      const RawClientKeyPair &aKeyPair,
                      const char             *aPtrServiceName,
                      const char             *aInstanceName,
                      const char             *aSubPtrServiceName         = nullptr,
                      const char             *aSubPtrRdataName           = nullptr,
                      const char             *aSubPtrFirstLabel          = nullptr,
                      const char             *aInstanceSecondLabel       = nullptr,
                      bool                    aDuplicateServiceDeleteAll = false,
                      const char             *aHostFullName              = "testhost.default.service.arpa.")
{
    static constexpr uint32_t kTtl            = 300;
    static constexpr uint16_t kUdpPayloadSize = 1280;

    static uint16_t sMessageId = 1;

    Message                       *msg;
    Ip6::MessageInfo               serverMsgInfo;
    Dns::UpdateHeader              header;
    Dns::ResourceRecord            rr;
    Dns::SrvRecord                 srv;
    Dns::KeyRecord                 keyRecord;
    Crypto::Ecdsa::P256::PublicKey publicKey;
    Dns::OptRecord                 optRecord;
    Dns::LeaseOption               leaseOption;
    Dns::SigRecord                 sig;
    Crypto::Sha256                 sha256;
    Crypto::Sha256::Hash           hash;
    Crypto::Ecdsa::P256::Signature signature;
    uint16_t                       recordCount = 0;
    uint16_t                       serviceNameOffset;
    uint16_t                       instanceNameOffset;
    uint16_t                       offset;
    uint16_t                       optionSize;
    uint16_t                       sigOffset;
    uint16_t                       sigRecordOffset;

    msg = aSocket.NewMessage();
    VerifyOrQuit(msg != nullptr);

    header.SetMessageId(sMessageId++);
    header.SetZoneRecordCount(1);
    header.SetAdditionalRecordCount(1);
    SuccessOrQuit(msg->Append(header));

    // Zone section
    SuccessOrQuit(Dns::Name::AppendName("default.service.arpa.", *msg));
    SuccessOrQuit(msg->Append(Dns::Zone()));

    // Base PTR record
    serviceNameOffset = msg->GetLength();
    SuccessOrQuit(Dns::Name::AppendName(aPtrServiceName, *msg));
    ClearAllBytes(rr);
    rr.Init(Dns::ResourceRecord::kTypePtr);
    rr.SetTtl(kTtl);
    offset = msg->GetLength();
    SuccessOrQuit(msg->Append(rr));
    instanceNameOffset = msg->GetLength();

    if (aInstanceSecondLabel != nullptr)
    {
        SuccessOrQuit(Dns::Name::AppendLabel(aInstanceName, *msg));
        SuccessOrQuit(Dns::Name::AppendLabel(aInstanceSecondLabel, *msg));
        SuccessOrQuit(Dns::Name::AppendName("service.arpa.", *msg));
    }
    else if (StringFind(aInstanceName, Dns::Name::kLabelSeparatorChar) == nullptr)
    {
        SuccessOrQuit(Dns::Name::AppendLabel(aInstanceName, *msg));
        SuccessOrQuit(Dns::Name::AppendPointerLabel(serviceNameOffset, *msg));
    }
    else
    {
        SuccessOrQuit(Dns::Name::AppendName(aInstanceName, *msg));
    }

    Dns::ResourceRecord::UpdateRecordLengthInMessage(*msg, offset);
    recordCount++;

    // Optional sub-type PTR record
    if (aSubPtrServiceName != nullptr)
    {
        if (aSubPtrFirstLabel != nullptr)
        {
            SuccessOrQuit(Dns::Name::AppendLabel(aSubPtrFirstLabel, *msg));
        }

        SuccessOrQuit(Dns::Name::AppendName(aSubPtrServiceName, *msg));
        rr.Init(Dns::ResourceRecord::kTypePtr);
        rr.SetTtl(kTtl);
        offset = msg->GetLength();
        SuccessOrQuit(msg->Append(rr));
        SuccessOrQuit(Dns::Name::AppendName(aSubPtrRdataName, *msg));
        Dns::ResourceRecord::UpdateRecordLengthInMessage(*msg, offset);
        recordCount++;
    }

    // Service Description: Delete-All, SRV, and TXT records
    SuccessOrQuit(Dns::Name::AppendPointerLabel(instanceNameOffset, *msg));
    rr.Init(Dns::ResourceRecord::kTypeAny, Dns::ResourceRecord::kClassAny);
    rr.SetTtl(0);
    rr.SetLength(0);
    SuccessOrQuit(msg->Append(rr));
    recordCount++;

    if (aDuplicateServiceDeleteAll)
    {
        SuccessOrQuit(Dns::Name::AppendPointerLabel(instanceNameOffset, *msg));
        SuccessOrQuit(msg->Append(rr));
        recordCount++;
    }

    SuccessOrQuit(Dns::Name::AppendPointerLabel(instanceNameOffset, *msg));
    ClearAllBytes(srv);
    srv.Init();
    srv.SetTtl(kTtl);
    srv.SetPort(888);
    offset = msg->GetLength();
    SuccessOrQuit(msg->Append(srv));
    SuccessOrQuit(Dns::Name::AppendName(aHostFullName, *msg));
    Dns::ResourceRecord::UpdateRecordLengthInMessage(*msg, offset);
    recordCount++;

    SuccessOrQuit(Dns::Name::AppendPointerLabel(instanceNameOffset, *msg));
    rr.Init(Dns::ResourceRecord::kTypeTxt);
    rr.SetTtl(kTtl);
    offset = msg->GetLength();
    SuccessOrQuit(msg->Append(rr));
    SuccessOrQuit(msg->Append<uint8_t>(0));
    Dns::ResourceRecord::UpdateRecordLengthInMessage(*msg, offset);
    recordCount++;

    // Host Description: Delete-All, AAAA, and KEY records
    SuccessOrQuit(Dns::Name::AppendName(aHostFullName, *msg));
    rr.Init(Dns::ResourceRecord::kTypeAny, Dns::ResourceRecord::kClassAny);
    rr.SetTtl(0);
    rr.SetLength(0);
    SuccessOrQuit(msg->Append(rr));
    recordCount++;

    SuccessOrQuit(Dns::Name::AppendName(aHostFullName, *msg));
    rr.Init(Dns::ResourceRecord::kTypeAaaa);
    rr.SetTtl(kTtl);
    rr.SetLength(sizeof(Ip6::Address));
    SuccessOrQuit(msg->Append(rr));
    SuccessOrQuit(msg->Append(sInstance->Get<Mle::Mle>().GetMeshLocalEid()));
    recordCount++;

    SuccessOrQuit(Dns::Name::AppendName(aHostFullName, *msg));
    keyRecord.Init();
    keyRecord.SetTtl(kTtl);
    keyRecord.SetFlags(Dns::KeyRecord::kAuthConfidPermitted, Dns::KeyRecord::kOwnerNonZone,
                       Dns::KeyRecord::kSignatoryFlagGeneral);
    keyRecord.SetProtocol(Dns::KeyRecord::kProtocolDnsSec);
    keyRecord.SetAlgorithm(Dns::KeyRecord::kAlgorithmEcdsaP256Sha256);
    keyRecord.SetLength(sizeof(Dns::KeyRecord) - sizeof(Dns::ResourceRecord) + sizeof(Crypto::Ecdsa::P256::PublicKey));
    SuccessOrQuit(msg->Append(keyRecord));
    SuccessOrQuit(aKeyPair.GetPublicKey(publicKey));
    SuccessOrQuit(msg->Append(publicKey));
    recordCount++;

    header.SetUpdateRecordCount(recordCount);
    msg->Write(0, header);

    // Additional section: EDNS(0) Update Lease OPT and SIG(0) records
    SuccessOrQuit(Dns::Name::AppendTerminator(*msg));
    optRecord.Init();
    optRecord.SetUdpPayloadSize(kUdpPayloadSize);
    optRecord.SetDnsSecurityFlag();
    leaseOption.InitAsLongVariant(kTtl, kTtl * 2);
    optionSize = static_cast<uint16_t>(leaseOption.GetSize());
    optRecord.SetLength(optionSize);
    SuccessOrQuit(msg->Append(optRecord));
    SuccessOrQuit(msg->AppendBytes(&leaseOption, optionSize));

    sigOffset = msg->GetLength();
    SuccessOrQuit(Dns::Name::AppendTerminator(*msg));
    sigRecordOffset = msg->GetLength();
    sig.Clear();
    sig.Init(Dns::ResourceRecord::kClassAny);
    sig.SetAlgorithm(Dns::KeyRecord::kAlgorithmEcdsaP256Sha256);
    SuccessOrQuit(msg->Append(sig));
    SuccessOrQuit(Dns::Name::AppendName(aHostFullName, *msg));

    sha256.Start();
    sha256.Update(*msg, sigRecordOffset + sizeof(Dns::ResourceRecord),
                  msg->GetLength() - sigRecordOffset - sizeof(Dns::ResourceRecord));
    sha256.Update(*msg, 0, sigOffset);
    sha256.Finish(hash);
    SuccessOrQuit(aKeyPair.Sign(hash, signature));

    SuccessOrQuit(msg->Append(signature));
    Dns::ResourceRecord::UpdateRecordLengthInMessage(*msg, sigRecordOffset);

    header.SetAdditionalRecordCount(2);
    msg->Write(0, header);

    serverMsgInfo.SetPeerAddr(sInstance->Get<Mle::Mle>().GetMeshLocalEid());
    serverMsgInfo.SetPeerPort(aServerPort);
    SuccessOrQuit(aSocket.SendTo(*msg, serverMsgInfo));
}

void TestSrpServerServiceNameValidation(void)
{
    Srp::Server *srpServer;
    uint16_t     heapAllocations;
    uint16_t     serverPort;

    Log("--------------------------------------------------------------------------------------------");
    Log("TestSrpServerServiceNameValidation");

    InitTest();

    srpServer       = &sInstance->Get<Srp::Server>();
    heapAllocations = sHeapAllocatedPtrs.GetLength();

    SuccessOrQuit(srpServer->SetAddressMode(Srp::Server::kAddressModeUnicast));
    srpServer->SetServiceHandler(HandleSrpServerUpdate, sInstance);
    sUpdateHandlerMode = kAccept;
    srpServer->SetEnabled(true);

    AdvanceTime(10000);
    VerifyOrQuit(srpServer->GetState() == Srp::Server::kStateRunning);
    VerifyOrQuit(srpServer->GetResponseCounters()->mRefused == 0);
    VerifyOrQuit(srpServer->GetResponseCounters()->mServerFailure == 0);
    VerifyOrQuit(srpServer->GetResponseCounters()->mSuccess == 0);
    serverPort = srpServer->GetPort();

    {
        Ip6::Udp::Socket clientSocket(*sInstance, HandleRawClientUdpReceive, nullptr);
#if OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE
        RawClientKeyPair keyPair(
            sInstance->Get<Crypto::Storage::KeyRefManager>().KeyRefFor(Crypto::Storage::KeyRefManager::kEcdsa));
#else
        RawClientKeyPair keyPair;
#endif

        SuccessOrQuit(clientSocket.Open(Ip6::kNetifThreadInternal));
        SuccessOrQuit(clientSocket.Bind());
        SuccessOrQuit(keyPair.Generate());

        // Extra label between instance label and service name in base PTR RDATA.
        SendRawSrpUpdate(clientSocket, serverPort, keyPair, "_srv._udp.default.service.arpa.",
                         "inst.extra._srv._udp.default.service.arpa.");
        AdvanceTime(100);
        VerifyOrQuit(srpServer->GetResponseCounters()->mRefused == 1);
        VerifyOrQuit(srpServer->GetNextHost(nullptr) == nullptr);

        // Extra label in sub-type PTR RDATA.
        SendRawSrpUpdate(clientSocket, serverPort, keyPair, "_srv._udp.default.service.arpa.",
                         "inst._srv._udp.default.service.arpa.", "_sub1._sub._srv._udp.default.service.arpa.",
                         "inst.extra._srv._udp.default.service.arpa.");
        AdvanceTime(100);
        VerifyOrQuit(srpServer->GetResponseCounters()->mRefused == 2);
        VerifyOrQuit(srpServer->GetNextHost(nullptr) == nullptr);

        // PTR RDATA missing instance label (equal to service name).
        SendRawSrpUpdate(clientSocket, serverPort, keyPair, "_srv._udp.default.service.arpa.",
                         "_srv._udp.default.service.arpa.");
        AdvanceTime(100);
        VerifyOrQuit(srpServer->GetResponseCounters()->mRefused == 3);
        VerifyOrQuit(srpServer->GetNextHost(nullptr) == nullptr);

        // PTR owner equal to domain with no service labels.
        SendRawSrpUpdate(clientSocket, serverPort, keyPair, "default.service.arpa.", "inst.default.service.arpa.");
        AdvanceTime(100);
        VerifyOrQuit(srpServer->GetResponseCounters()->mRefused == 4);
        VerifyOrQuit(srpServer->GetNextHost(nullptr) == nullptr);

        // Sub-type PTR owner missing base service labels before domain.
        SendRawSrpUpdate(clientSocket, serverPort, keyPair, "_srv._udp.default.service.arpa.",
                         "inst._srv._udp.default.service.arpa.", "_sub1._sub.default.service.arpa.",
                         "inst.default.service.arpa.");
        AdvanceTime(100);
        VerifyOrQuit(srpServer->GetResponseCounters()->mRefused == 5);
        VerifyOrQuit(srpServer->GetNextHost(nullptr) == nullptr);

        // Sub-type PTR owner missing `<sub-label>` before `_sub`.
        SendRawSrpUpdate(clientSocket, serverPort, keyPair, "_srv._udp.default.service.arpa.",
                         "inst._srv._udp.default.service.arpa.", "_sub._srv._udp.default.service.arpa.",
                         "inst._srv._udp.default.service.arpa.");
        AdvanceTime(100);
        VerifyOrQuit(srpServer->GetResponseCounters()->mRefused == 6);
        VerifyOrQuit(srpServer->GetNextHost(nullptr) == nullptr);

        // Sub-type PTR owner with multiple labels before `_sub`.
        SendRawSrpUpdate(clientSocket, serverPort, keyPair, "_srv._udp.default.service.arpa.",
                         "inst._srv._udp.default.service.arpa.", "a.b._sub._srv._udp.default.service.arpa.",
                         "inst._srv._udp.default.service.arpa.");
        AdvanceTime(100);
        VerifyOrQuit(srpServer->GetResponseCounters()->mRefused == 7);
        VerifyOrQuit(srpServer->GetNextHost(nullptr) == nullptr);

        // Sub-type PTR owner with first wire label starting with `"._sub"` (empty `<sub-label>`).
        SendRawSrpUpdate(clientSocket, serverPort, keyPair, "_srv._udp.default.service.arpa.",
                         "inst._srv._udp.default.service.arpa.", "_srv._udp.default.service.arpa.",
                         "inst._srv._udp.default.service.arpa.", "._sub");
        AdvanceTime(100);
        VerifyOrQuit(srpServer->GetResponseCounters()->mRefused == 8);
        VerifyOrQuit(srpServer->GetNextHost(nullptr) == nullptr);

        // Sub-type PTR owner with dot inside `<sub-label>` wire label.
        SendRawSrpUpdate(clientSocket, serverPort, keyPair, "_srv._udp.default.service.arpa.",
                         "inst._srv._udp.default.service.arpa.", "_sub._srv._udp.default.service.arpa.",
                         "inst._srv._udp.default.service.arpa.", "a.b");
        AdvanceTime(100);
        VerifyOrQuit(srpServer->GetResponseCounters()->mRefused == 9);
        VerifyOrQuit(srpServer->GetNextHost(nullptr) == nullptr);

        // Base PTR whose `instanceServiceName` contains `._sub.`.
        SendRawSrpUpdate(clientSocket, serverPort, keyPair, "_sub1._sub._srv._udp.default.service.arpa.",
                         "inst._sub1._sub._srv._udp.default.service.arpa.");
        AdvanceTime(100);
        VerifyOrQuit(srpServer->GetResponseCounters()->mRefused == 10);
        VerifyOrQuit(srpServer->GetNextHost(nullptr) == nullptr);

        // Base PTR whose `instanceServiceName` starts with `_sub.`.
        SendRawSrpUpdate(clientSocket, serverPort, keyPair, "_sub._srv._udp.default.service.arpa.",
                         "inst._sub._srv._udp.default.service.arpa.");
        AdvanceTime(100);
        VerifyOrQuit(srpServer->GetResponseCounters()->mRefused == 11);
        VerifyOrQuit(srpServer->GetNextHost(nullptr) == nullptr);

        // Base PTR whose `instanceServiceName` contains `._SUB.` (case-insensitive).
        SendRawSrpUpdate(clientSocket, serverPort, keyPair, "_sub1._SUB._srv._udp.default.service.arpa.",
                         "inst._sub1._SUB._srv._udp.default.service.arpa.");
        AdvanceTime(100);
        VerifyOrQuit(srpServer->GetResponseCounters()->mRefused == 12);
        VerifyOrQuit(srpServer->GetNextHost(nullptr) == nullptr);

        // PTR RDATA whose `instanceServiceName` has a leading-dot wire label (`".default"`).
        SendRawSrpUpdate(clientSocket, serverPort, keyPair, "_srv._udp.default.service.arpa.", "inst", nullptr, nullptr,
                         nullptr, ".default");
        AdvanceTime(100);
        VerifyOrQuit(srpServer->GetResponseCounters()->mRefused == 13);
        VerifyOrQuit(srpServer->GetNextHost(nullptr) == nullptr);

        // PTR RDATA whose combined `instanceLabel` and `instanceServiceName` exceed `Dns::Name::kMaxNameSize`.
        SendRawSrpUpdate(clientSocket, serverPort, keyPair,
                         "a12345678901234567890123456789012345678901234567890123456789."
                         "b12345678901234567890123456789012345678901234567890123456789."
                         "c12345678901234567890123456789012345678901234567890123456789."
                         "_srv._udp.default.service.arpa.",
                         "inst56789012345678901234567890123456789012345678901234567890");
        AdvanceTime(100);
        VerifyOrQuit(srpServer->GetResponseCounters()->mServerFailure == 1);
        VerifyOrQuit(srpServer->GetResponseCounters()->mRefused == 13);
        VerifyOrQuit(srpServer->GetNextHost(nullptr) == nullptr);

        // Well-formed base and sub-type PTR records succeed.
        SendRawSrpUpdate(clientSocket, serverPort, keyPair, "_srv._udp.default.service.arpa.",
                         "inst._srv._udp.default.service.arpa.", "_sub1._sub._srv._udp.default.service.arpa.",
                         "inst._srv._udp.default.service.arpa.");
        AdvanceTime(100);
        VerifyOrQuit(srpServer->GetResponseCounters()->mSuccess == 1);
        VerifyOrQuit(srpServer->GetResponseCounters()->mServerFailure == 1);
        VerifyOrQuit(srpServer->GetResponseCounters()->mRefused == 13);
        VerifyOrQuit(srpServer->GetNextHost(nullptr) != nullptr);

        SuccessOrQuit(clientSocket.Close());
    }

    srpServer->SetEnabled(false);
    AdvanceTime(100);
    VerifyOrQuit(heapAllocations == sHeapAllocatedPtrs.GetLength());

    FinalizeTest();
    VerifyOrQuit(sHeapAllocatedPtrs.IsEmpty());

    Log("End of TestSrpServerServiceNameValidation");
}

void TestSrpServerDuplicateServiceDeleteAll(void)
{
    Srp::Server *srpServer;
    uint16_t     heapAllocations;
    uint16_t     serverPort;

    Log("--------------------------------------------------------------------------------------------");
    Log("TestSrpServerDuplicateServiceDeleteAll");

    InitTest();

    srpServer       = &sInstance->Get<Srp::Server>();
    heapAllocations = sHeapAllocatedPtrs.GetLength();

    SuccessOrQuit(srpServer->SetAddressMode(Srp::Server::kAddressModeUnicast));
    srpServer->SetServiceHandler(HandleSrpServerUpdate, sInstance);
    sUpdateHandlerMode = kAccept;
    srpServer->SetEnabled(true);

    AdvanceTime(10000);
    VerifyOrQuit(srpServer->GetState() == Srp::Server::kStateRunning);
    VerifyOrQuit(srpServer->GetResponseCounters()->mRefused == 0);
    VerifyOrQuit(srpServer->GetResponseCounters()->mServerFailure == 0);
    VerifyOrQuit(srpServer->GetResponseCounters()->mSuccess == 0);
    serverPort = srpServer->GetPort();

    {
        Ip6::Udp::Socket clientSocket(*sInstance, HandleRawClientUdpReceive, nullptr);
#if OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE
        RawClientKeyPair keyPair(
            sInstance->Get<Crypto::Storage::KeyRefManager>().KeyRefFor(Crypto::Storage::KeyRefManager::kEcdsa));
#else
        RawClientKeyPair keyPair;
#endif

        SuccessOrQuit(clientSocket.Open(Ip6::kNetifThreadInternal));
        SuccessOrQuit(clientSocket.Bind());
        SuccessOrQuit(keyPair.Generate());

        // Duplicate "Delete All RRsets From A Name" RR for the same service instance must be refused.
        sProcessedUpdateCallback = false;
        SendRawSrpUpdate(clientSocket, serverPort, keyPair, "_srv._udp.default.service.arpa.",
                         "inst._srv._udp.default.service.arpa.", nullptr, nullptr, nullptr, nullptr,
                         /* aDuplicateServiceDeleteAll */ true);
        AdvanceTime(100);
        VerifyOrQuit(!sProcessedUpdateCallback);
        VerifyOrQuit(srpServer->GetResponseCounters()->mRefused == 1);
        VerifyOrQuit(srpServer->GetResponseCounters()->mServerFailure == 0);
        VerifyOrQuit(srpServer->GetResponseCounters()->mSuccess == 0);
        VerifyOrQuit(srpServer->GetNextHost(nullptr) == nullptr);

        // Well-formed update with a single service Delete-All RR succeeds.
        sProcessedUpdateCallback = false;
        SendRawSrpUpdate(clientSocket, serverPort, keyPair, "_srv._udp.default.service.arpa.",
                         "inst._srv._udp.default.service.arpa.");
        AdvanceTime(100);
        VerifyOrQuit(sProcessedUpdateCallback);
        VerifyOrQuit(srpServer->GetResponseCounters()->mSuccess == 1);
        VerifyOrQuit(srpServer->GetResponseCounters()->mRefused == 1);
        VerifyOrQuit(srpServer->GetResponseCounters()->mServerFailure == 0);
        VerifyOrQuit(srpServer->GetNextHost(nullptr) != nullptr);

        SuccessOrQuit(clientSocket.Close());
    }

    srpServer->SetEnabled(false);
    AdvanceTime(100);
    VerifyOrQuit(heapAllocations == sHeapAllocatedPtrs.GetLength());

    FinalizeTest();
    VerifyOrQuit(sHeapAllocatedPtrs.IsEmpty());

    Log("End of TestSrpServerDuplicateServiceDeleteAll");
}

void TestSrpServerPendingNameConflicts(void)
{
    Srp::Server               *srpServer;
    uint16_t                   heapAllocations;
    uint16_t                   serverPort;
    otSrpServerServiceUpdateId idA;
    otSrpServerServiceUpdateId idARetry;
    otSrpServerServiceUpdateId idD;
    otSrpServerServiceUpdateId idE;

    Log("--------------------------------------------------------------------------------------------");
    Log("TestSrpServerPendingNameConflicts");

    InitTest();

    srpServer       = &sInstance->Get<Srp::Server>();
    heapAllocations = sHeapAllocatedPtrs.GetLength();

    SuccessOrQuit(srpServer->SetAddressMode(Srp::Server::kAddressModeUnicast));
    srpServer->SetServiceHandler(HandleSrpServerUpdate, sInstance);
    sUpdateHandlerMode = kIgnore;
    srpServer->SetEnabled(true);

    AdvanceTime(10000);
    VerifyOrQuit(srpServer->GetState() == Srp::Server::kStateRunning);
    serverPort = srpServer->GetPort();

    {
        Ip6::Udp::Socket clientSocket(*sInstance, HandleRawClientUdpReceive, nullptr);
#if OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE
        RawClientKeyPair keyA(
            sInstance->Get<Crypto::Storage::KeyRefManager>().KeyRefFor(Crypto::Storage::KeyRefManager::kEcdsa));
        RawClientKeyPair keyB(keyA.GetKeyRef() + 1);
#else
        RawClientKeyPair keyA;
        RawClientKeyPair keyB;
#endif

        SuccessOrQuit(clientSocket.Open(Ip6::kNetifThreadInternal));
        SuccessOrQuit(clientSocket.Bind());
        SuccessOrQuit(keyA.Generate());
        SuccessOrQuit(keyB.Generate());

        // Client A registers hosta + insta; hold update pending in `mOutstandingUpdates`.
        sProcessedUpdateCallback = false;
        SendRawSrpUpdate(clientSocket, serverPort, keyA, "_srv._udp.default.service.arpa.",
                         "insta._srv._udp.default.service.arpa.", nullptr, nullptr, nullptr, nullptr, false,
                         "hosta.default.service.arpa.");
        AdvanceTime(10);
        VerifyOrQuit(sProcessedUpdateCallback);
        idA = sLastUpdateId;
        VerifyOrQuit(srpServer->GetNextHost(nullptr) == nullptr);
        VerifyOrQuit(srpServer->GetResponseCounters()->mNameExists == 0);

        // Client B racing on the same host name must get YXDOMAIN (`mNameExists`).
        sProcessedUpdateCallback = false;
        SendRawSrpUpdate(clientSocket, serverPort, keyB, "_srv._udp.default.service.arpa.",
                         "instb._srv._udp.default.service.arpa.", nullptr, nullptr, nullptr, nullptr, false,
                         "hosta.default.service.arpa.");
        AdvanceTime(10);
        VerifyOrQuit(!sProcessedUpdateCallback);
        VerifyOrQuit(srpServer->GetResponseCounters()->mNameExists == 1);

        // Client B racing on a different host name with the same service instance name must get YXDOMAIN.
        sProcessedUpdateCallback = false;
        SendRawSrpUpdate(clientSocket, serverPort, keyB, "_srv._udp.default.service.arpa.",
                         "insta._srv._udp.default.service.arpa.", nullptr, nullptr, nullptr, nullptr, false,
                         "hostb.default.service.arpa.");
        AdvanceTime(10);
        VerifyOrQuit(!sProcessedUpdateCallback);
        VerifyOrQuit(srpServer->GetResponseCounters()->mNameExists == 2);

        // Same-key retry by Client A remains allowed while update A is pending.
        sProcessedUpdateCallback = false;
        SendRawSrpUpdate(clientSocket, serverPort, keyA, "_srv._udp.default.service.arpa.",
                         "insta._srv._udp.default.service.arpa.", nullptr, nullptr, nullptr, nullptr, false,
                         "hosta.default.service.arpa.");
        AdvanceTime(10);
        VerifyOrQuit(sProcessedUpdateCallback);
        idARetry = sLastUpdateId;
        VerifyOrQuit(idARetry != idA);
        VerifyOrQuit(srpServer->GetResponseCounters()->mNameExists == 2);

        // Client B racing while A sits succeeded in `mCompletedUpdates` must still get YXDOMAIN.
        // Queue Client B's packet before completing A so `Ip6::mSendQueueTask` runs ahead of
        // `mCompletedUpdateTask` in FIFO tasklet order.
        sProcessedUpdateCallback = false;
        SendRawSrpUpdate(clientSocket, serverPort, keyB, "_srv._udp.default.service.arpa.",
                         "instb._srv._udp.default.service.arpa.", nullptr, nullptr, nullptr, nullptr, false,
                         "hosta.default.service.arpa.");
        otSrpServerHandleServiceUpdateResult(sInstance, idA, kErrorNone);
        otSrpServerHandleServiceUpdateResult(sInstance, idARetry, kErrorNone);
        VerifyOrQuit(srpServer->GetNextHost(nullptr) == nullptr);
        AdvanceTime(10);
        VerifyOrQuit(!sProcessedUpdateCallback);
        VerifyOrQuit(srpServer->GetResponseCounters()->mNameExists == 3);
        VerifyOrQuit(srpServer->GetNextHost(nullptr) != nullptr);

        // A failed update sitting in `mCompletedUpdates` must NOT block Client B.
        sProcessedUpdateCallback = false;
        SendRawSrpUpdate(clientSocket, serverPort, keyA, "_srv._udp.default.service.arpa.",
                         "instd._srv._udp.default.service.arpa.", nullptr, nullptr, nullptr, nullptr, false,
                         "hostd.default.service.arpa.");
        AdvanceTime(10);
        VerifyOrQuit(sProcessedUpdateCallback);
        idD = sLastUpdateId;

        sProcessedUpdateCallback = false;
        SendRawSrpUpdate(clientSocket, serverPort, keyB, "_srv._udp.default.service.arpa.",
                         "instd._srv._udp.default.service.arpa.", nullptr, nullptr, nullptr, nullptr, false,
                         "hostd.default.service.arpa.");
        otSrpServerHandleServiceUpdateResult(sInstance, idD, kErrorFailed);
        AdvanceTime(10);
        VerifyOrQuit(sProcessedUpdateCallback);
        idE = sLastUpdateId;
        VerifyOrQuit(idE != idD);
        VerifyOrQuit(srpServer->GetResponseCounters()->mNameExists == 3);

        otSrpServerHandleServiceUpdateResult(sInstance, idE, kErrorNone);
        AdvanceTime(10);

#if OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE
        Crypto::Storage::DestroyKey(keyB.GetKeyRef());
#endif
        SuccessOrQuit(clientSocket.Close());
    }

    srpServer->SetEnabled(false);
    AdvanceTime(100);
    VerifyOrQuit(heapAllocations == sHeapAllocatedPtrs.GetLength());

    FinalizeTest();
    VerifyOrQuit(sHeapAllocatedPtrs.IsEmpty());

    Log("End of TestSrpServerPendingNameConflicts");
}

void TestSrpServerAddressModeForceAdd(void)
{
    Srp::Server *srpServer;
    Srp::Client *srpClient;
    uint16_t     heapAllocations;

    Log("--------------------------------------------------------------------------------------------");
    Log("TestSrpServerAddressModeForceAdd");

    InitTest();

    srpServer = &sInstance->Get<Srp::Server>();
    srpClient = &sInstance->Get<Srp::Client>();

    heapAllocations = sHeapAllocatedPtrs.GetLength();

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Set address mode to `kAddressModeUnicastForceAdd`.

    SuccessOrQuit(srpServer->SetAddressMode(Srp::Server::kAddressModeUnicastForceAdd));
    VerifyOrQuit(srpServer->GetAddressMode() == Srp::Server::kAddressModeUnicastForceAdd);

    VerifyOrQuit(srpServer->GetState() == Srp::Server::kStateDisabled);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Start SRP server, ensure it starts quickly.

    srpServer->SetEnabled(true);
    VerifyOrQuit(srpServer->GetState() != Srp::Server::kStateDisabled);

    AdvanceTime(0);
    VerifyOrQuit(srpServer->GetState() == Srp::Server::kStateRunning);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Start SRP client and validate that it discovers server.

    srpClient->SetCallback(HandleSrpClientCallback, sInstance);

    srpClient->EnableAutoStartMode(nullptr, nullptr);
    VerifyOrQuit(srpClient->IsAutoStartModeEnabled());

    AdvanceTime(2000);
    VerifyOrQuit(srpClient->IsRunning());

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Disable SRP server. Validate that the NetData entry is removed and
    // client detects this.

    Log("Disabling SRP server");

    srpServer->SetEnabled(false);
    AdvanceTime(1);

    VerifyOrQuit(!srpClient->IsRunning());

    VerifyOrQuit(heapAllocations == sHeapAllocatedPtrs.GetLength());

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Finalize OT instance and validate all heap allocations are freed.

    Log("Finalizing OT instance");
    FinalizeTest();

    VerifyOrQuit(sHeapAllocatedPtrs.IsEmpty());

    Log("End of TestSrpServerAddressModeForceAdd");
}

#if OPENTHREAD_CONFIG_SRP_SERVER_FAST_START_MODE_ENABLE

void TestSrpServerFastStartMode(void)
{
    Srp::Server          *srpServer;
    otExternalRouteConfig route;
    Ip6::Address          address;

    Log("--------------------------------------------------------------------------------------------");
    Log("TestSrpServerFastStartMode");

    InitTest(/* aStartThread */ false);

    srpServer = &sInstance->Get<Srp::Server>();

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Configure SRP server to use the "Fast Start Mode"/

    SuccessOrQuit(srpServer->EnableFastStartMode());
    VerifyOrQuit(srpServer->IsFastStartModeEnabled());

    VerifyOrQuit(srpServer->GetState() == Srp::Server::kStateDisabled);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Bring the IPv6 interface up and start Thread operation.

    SuccessOrQuit(otIp6SetEnabled(sInstance, true));
    SuccessOrQuit(otThreadSetEnabled(sInstance, true));

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Ensure that as soon as device attaches, the SRP server is started.

    while (otThreadGetDeviceRole(sInstance) == OT_DEVICE_ROLE_DETACHED)
    {
        AdvanceTime(100);
    }

    VerifyOrQuit(otThreadGetDeviceRole(sInstance) == OT_DEVICE_ROLE_LEADER);
    VerifyOrQuit(srpServer->GetState() == Srp::Server::kStateRunning);
    VerifyOrQuit(srpServer->GetAddressMode() == Srp::Server::kAddressModeUnicastForceAdd);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Add new entries in Network Data to trigger an "NetDataChanged" event
    // and ensure that the SRP server continues to run.

    AdvanceTime(10 * 1000);

    VerifyOrQuit(srpServer->GetState() == Srp::Server::kStateRunning);

    ClearAllBytes(route);
    route.mStable = true;

    SuccessOrQuit(otBorderRouterAddRoute(sInstance, &route));
    SuccessOrQuit(otBorderRouterRegister(sInstance));

    AdvanceTime(1 * 1000);

    VerifyOrQuit(srpServer->GetState() == Srp::Server::kStateRunning);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Publish an "DNS/SRP" entry in Network Data and ensure that this is
    // correctly detected by the "Fast Start Mode" and triggers SRP server to be
    // disabled.

    SuccessOrQuit(address.FromString("fd00::1"));
    otNetDataPublishDnsSrpServiceUnicast(sInstance, &address, /* aPort */ 1234, 0);

    AdvanceTime(10 * 1000);
    VerifyOrQuit(otNetDataIsDnsSrpServiceAdded(sInstance));

    VerifyOrQuit(srpServer->IsFastStartModeEnabled());
    VerifyOrQuit(srpServer->GetState() == Srp::Server::kStateDisabled);

    // Ensure the original AddressMode is restored on SRP server

    VerifyOrQuit(srpServer->GetAddressMode() == Srp::Server::kAddressModeUnicast);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Unpublish the "DNS/SRP" entry in Network Data and check that
    // the "Fast Start Mode" causes the SRP server to start again.

    otNetDataUnpublishDnsSrpService(sInstance);

    AdvanceTime(25 * 1000);
    VerifyOrQuit(!otNetDataIsDnsSrpServiceAdded(sInstance));

    VerifyOrQuit(srpServer->IsFastStartModeEnabled());
    VerifyOrQuit(srpServer->GetState() == Srp::Server::kStateRunning);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Start auto-enable mode and ensure "fast start mode" is turned
    // off and the original AddressMode is restored on the SRP server.

#if OPENTHREAD_CONFIG_BORDER_ROUTING_ENABLE
    srpServer->SetAutoEnableMode(true);

    VerifyOrQuit(!srpServer->IsFastStartModeEnabled());
    VerifyOrQuit(srpServer->IsAutoEnableMode());

    VerifyOrQuit(srpServer->GetState() == Srp::Server::kStateDisabled);
    VerifyOrQuit(srpServer->GetAddressMode() == Srp::Server::kAddressModeUnicast);

    VerifyOrQuit(srpServer->EnableFastStartMode() == kErrorInvalidState);
#endif

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Finalize OT instance and validate all heap allocations are freed.

    Log("Finalizing OT instance");
    FinalizeTest();

    Log("End of TestSrpServerFastStartMode");
}

#endif // OPENTHREAD_CONFIG_SRP_SERVER_FAST_START_MODE_ENABLE

#endif // ENABLE_SRP_TEST

} // namespace ot

int main(void)
{
#if ENABLE_SRP_TEST
    ot::TestSrpServerBase();
    ot::TestSrpServerReject();
    ot::TestSrpServerIgnore();
    ot::TestSrpServerStopWithPendingUpdates();
    ot::TestSrpServerClientRemove(/* aShouldRemoveKeyLease */ true);
    ot::TestSrpServerClientRemove(/* aShouldRemoveKeyLease */ false);
    ot::TestSrpServerRetainedServiceKeyLease();
    ot::TestSrpServerServiceNameValidation();
    ot::TestSrpServerDuplicateServiceDeleteAll();
    ot::TestSrpServerPendingNameConflicts();
#if OPENTHREAD_CONFIG_REFERENCE_DEVICE_ENABLE
    ot::TestUpdateLeaseShortVariant();
    ot::TestSrpClientDelayedResponse();
    ot::TestSrpClientSingleServiceMode();
#endif
    ot::TestSrpServerAddressModeForceAdd();
#if OPENTHREAD_CONFIG_SRP_SERVER_FAST_START_MODE_ENABLE
    ot::TestSrpServerFastStartMode();
#endif

    printf("All tests passed\n");
#else
    printf("SRP_SERVER or SRP_CLIENT feature is not enabled\n");
#endif

    return 0;
}
