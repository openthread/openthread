/*
 *  Copyright (c) 2016, The OpenThread Authors.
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
 *   This file implements MeshCoP Datasets manager to process commands.
 */

#include "dataset_manager.hpp"

#include <string.h>

#include "instance/instance.hpp"

namespace ot {
namespace MeshCoP {

RegisterLogModule("DatasetManager");

//---------------------------------------------------------------------------------------------------------------------
// DatasetManager

DatasetManager::DatasetManager(Instance &aInstance, Type aType, Timer::Handler aTimerHandler)
    : InstanceLocator(aInstance)
    , mType(aType)
    , mLocalSaved(false)
    , mMgmtPending(false)
    , mLocalUpdateTime(0)
    , mTimer(aInstance, aTimerHandler)
{
    mLocalTimestamp.SetToInvalid();
    mNetworkTimestamp.SetToInvalid();
}

Error DatasetManager::Restore(void)
{
    Error   error;
    Dataset dataset;

    // If the read fails, `dataset` will remain empty. We still call
    // `Restore(dataset)` to stop timer and clear the timestamp
    // flags.

    error = Read(dataset);
#if OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE
    if (error == kErrorNone)
    {
        CleanupKeySlots();
    }
#endif
    Restore(dataset);

    return error;
}

void DatasetManager::Restore(const Dataset &aDataset)
{
    mTimer.Stop();

    mNetworkTimestamp.SetToInvalid();
    mLocalTimestamp.SetToInvalid();

    VerifyOrExit(aDataset.GetLength() != 0);

    mLocalSaved = true;

    if (aDataset.ReadTimestamp(mType, mLocalTimestamp) == kErrorNone)
    {
        mNetworkTimestamp = mLocalTimestamp;
    }

    if (IsActiveDataset())
    {
        IgnoreError(ApplyConfiguration(aDataset));
    }

    SignalDatasetChange();

exit:
    return;
}

Error DatasetManager::Read(Dataset &aDataset) const
{
    Error error = ReadDatasetRecord(aDataset);

    if (error == kErrorNone)
    {
        UpdateReadDataset(aDataset);
    }

    return error;
}

void DatasetManager::UpdateReadDataset(Dataset &aDataset) const
{
    if (mType == Dataset::kActive)
    {
        aDataset.RemoveTlv(Tlv::kPendingTimestamp);
        aDataset.RemoveTlv(Tlv::kDelayTimer);
    }
    else
    {
        Tlv *tlv = aDataset.FindTlv(Tlv::kDelayTimer);

        VerifyOrExit(tlv != nullptr);
        tlv->WriteValueAs<DelayTimerTlv>(DelayTimerTlv::CalculateRemainingDelay(*tlv, mLocalUpdateTime));
    }

    aDataset.mUpdateTime = TimerMilli::GetNow();

exit:
    return;
}

Error DatasetManager::Read(Dataset::Info &aDatasetInfo) const
{
    Dataset dataset;
    Error   error;

    aDatasetInfo.Clear();

    SuccessOrExit(error = Read(dataset));
    dataset.ConvertTo(aDatasetInfo);

exit:
    return error;
}

Error DatasetManager::Read(Dataset::Tlvs &aDatasetTlvs) const
{
    Dataset dataset;
    Error   error;

    ClearAllBytes(aDatasetTlvs);

    SuccessOrExit(error = Read(dataset));
    dataset.ConvertTo(aDatasetTlvs);

exit:
    return error;
}

Error DatasetManager::ApplyConfiguration(void) const
{
    Error   error;
    Dataset dataset;

    SuccessOrExit(error = Read(dataset));
    error = ApplyConfiguration(dataset);

exit:
    return error;
}

Error DatasetManager::ApplyConfiguration(const Dataset &aDataset) const
{
    Error error = kErrorNone;

    SuccessOrExit(error = aDataset.ValidateTlvs());

    for (const Tlv *cur = aDataset.GetTlvsStart(); cur < aDataset.GetTlvsEnd(); cur = cur->GetNext())
    {
        switch (cur->GetType())
        {
        case Tlv::kChannel:
        {
            uint8_t channel = static_cast<uint8_t>(cur->ReadValueAs<ChannelTlv>().GetChannel());

            error = Get<Mac::Mac>().SetPanChannel(channel);
            LogCritOnError(error, "set PAN channel to %u when applying dataset", channel);
            break;
        }

        case Tlv::kPanId:
            Get<Mac::Mac>().SetPanId(cur->ReadValueAs<PanIdTlv>());
            break;

        case Tlv::kExtendedPanId:
            Get<NetworkIdentity>().SetExtPanId(cur->ReadValueAs<ExtendedPanIdTlv>());
            break;

        case Tlv::kNetworkName:
            IgnoreError(Get<NetworkIdentity>().SetNetworkName(As<NetworkNameTlv>(cur)->GetNetworkName()));
            break;

        case Tlv::kNetworkKey:
            Get<KeyManager>().SetNetworkKey(cur->ReadValueAs<NetworkKeyTlv>());
            break;

#if OPENTHREAD_FTD
        case Tlv::kPskc:
            Get<KeyManager>().SetPskc(cur->ReadValueAs<PskcTlv>());
            break;
#endif

        case Tlv::kMeshLocalPrefix:
            Get<Mle::Mle>().SetMeshLocalPrefix(cur->ReadValueAs<MeshLocalPrefixTlv>());
            break;

        case Tlv::kSecurityPolicy:
            Get<KeyManager>().SetSecurityPolicy(As<SecurityPolicyTlv>(cur)->GetSecurityPolicy());
            break;

        default:
            break;
        }
    }

exit:
    return error;
}

void DatasetManager::Clear(void)
{
    mNetworkTimestamp.SetToInvalid();
    mLocalTimestamp.SetToInvalid();

    mLocalSaved = false;

    DeleteStoredDataset();
    mTimer.Stop();

    if (IsPendingDataset())
    {
        Get<PendingDatasetManager>().mDelayTimer.Stop();
    }

    SignalDatasetChange();
}

Error DatasetManager::Save(const Dataset &aDataset, bool aAllowOlderTimestamp)
{
    Error error = kErrorNone;
    int   compare;

    if ((aDataset.ReadTimestamp(mType, mNetworkTimestamp) == kErrorNone) && IsActiveDataset())
    {
        SuccessOrExit(error = ApplyConfiguration(aDataset));
    }

    compare = Timestamp::Compare(mNetworkTimestamp, mLocalTimestamp);

    if ((compare > 0) || aAllowOlderTimestamp)
    {
        LocalSave(aDataset);

#if OPENTHREAD_FTD
        Get<NetworkData::Leader>().IncrementVersionAndStableVersion();
#endif
    }
    else if (compare < 0)
    {
        mTimer.Start(kSendSetDelay);
    }

exit:
    return error;
}

void DatasetManager::SaveLocal(const Dataset::Info &aDatasetInfo)
{
    Dataset dataset;

    dataset.SetFrom(aDatasetInfo);
    SaveLocal(dataset);
}

Error DatasetManager::SaveLocal(const Dataset::Tlvs &aDatasetTlvs)
{
    Error   error = kErrorInvalidArgs;
    Dataset dataset;

    SuccessOrExit(dataset.SetFrom(aDatasetTlvs));
    SuccessOrExit(dataset.ValidateTlvs());
    SaveLocal(dataset);
    error = kErrorNone;

exit:
    return error;
}

void DatasetManager::SaveLocal(const Dataset &aDataset)
{
    LocalSave(aDataset);

    switch (Get<Mle::Mle>().GetRole())
    {
    case Mle::kRoleDisabled:
        Restore(aDataset);
        break;

    case Mle::kRoleChild:
        SyncLocalWithLeader(aDataset);
        break;
#if OPENTHREAD_FTD
    case Mle::kRoleRouter:
        SyncLocalWithLeader(aDataset);
        break;

    case Mle::kRoleLeader:
        Restore(aDataset);
        Get<NetworkData::Leader>().IncrementVersionAndStableVersion();
        break;
#endif

    default:
        break;
    }
}

void DatasetManager::LocalSave(const Dataset &aDataset)
{
    if (aDataset.GetLength() == 0)
    {
        DeleteStoredDataset();
    }
    else
    {
#if OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE
        SuccessOrAssert(StoreDataset(aDataset));
#else
        Get<Settings>().SaveOperationalDataset(mType, aDataset);
#endif
    }

    mLocalSaved = (aDataset.GetLength() != 0);
    LogInfo("%s dataset %s", Dataset::TypeToString(mType), mLocalSaved ? "set" : "deleted");

    if (aDataset.ReadTimestamp(mType, mLocalTimestamp) != kErrorNone)
    {
        mLocalTimestamp.SetToInvalid();
    }

    mLocalUpdateTime = TimerMilli::GetNow();

    if (IsPendingDataset())
    {
        Get<PendingDatasetManager>().StartDelayTimer(aDataset);
    }

    SignalDatasetChange();
}

void DatasetManager::SignalDatasetChange(void) const
{
    Get<Notifier>().Signal(IsActiveDataset() ? kEventActiveDatasetChanged : kEventPendingDatasetChanged);
}

Error DatasetManager::GetChannelMask(Mac::ChannelMask &aChannelMask) const
{
    Error                 error;
    const ChannelMaskTlv *channelMaskTlv;
    uint32_t              mask;
    Dataset               dataset;

    SuccessOrExit(error = Read(dataset));

    channelMaskTlv = As<ChannelMaskTlv>(dataset.FindTlv(Tlv::kChannelMask));
    VerifyOrExit(channelMaskTlv != nullptr, error = kErrorNotFound);
    SuccessOrExit(channelMaskTlv->ReadChannelMask(mask));

    aChannelMask.SetMask(mask & Get<Mac::Mac>().GetSupportedChannelMask().GetMask());

    VerifyOrExit(!aChannelMask.IsEmpty(), error = kErrorNotFound);

exit:
    return error;
}

void DatasetManager::HandleTimer(void)
{
    Dataset dataset;

    SuccessOrExit(Read(dataset));
    SyncLocalWithLeader(dataset);

exit:
    return;
}

void DatasetManager::SyncLocalWithLeader(const Dataset &aDataset)
{
    // Attempts to synchronize the local Dataset with the leader by
    // sending `MGMT_SET` command if the local Dataset's timestamp is
    // newer.

    Error error = kErrorNone;

    VerifyOrExit(!mMgmtPending, error = kErrorBusy);
    VerifyOrExit(Get<Mle::Mle>().IsChild() || Get<Mle::Mle>().IsRouter(), error = kErrorInvalidState);

    VerifyOrExit(mNetworkTimestamp < mLocalTimestamp, error = kErrorAlready);

    if (IsActiveDataset())
    {
        Dataset   pendingDataset;
        Timestamp timestamp;

        IgnoreError(Get<PendingDatasetManager>().Read(pendingDataset));

        if ((pendingDataset.Read<ActiveTimestampTlv>(timestamp) == kErrorNone) && (timestamp == mLocalTimestamp))
        {
            // Stop registration attempts during dataset transition
            ExitNow(error = kErrorInvalidState);
        }
    }

    error = SendSetRequest(aDataset);

exit:
    if (error == kErrorNoBufs)
    {
        mTimer.Start(kSendSetDelay);
    }

    if (error != kErrorAlready)
    {
        LogWarnOnError(error, "send Dataset set to leader");
    }
}

Error DatasetManager::SendSetRequest(const Dataset &aDataset)
{
    Error          error   = kErrorNone;
    Coap::Message *message = nullptr;

    VerifyOrExit(!mMgmtPending, error = kErrorAlready);

    message = Get<Tmf::Agent>().AllocateAndInitPriorityConfirmablePostMessage(IsActiveDataset() ? kUriActiveSet
                                                                                                : kUriPendingSet);
    VerifyOrExit(message != nullptr, error = kErrorNoBufs);

    SuccessOrExit(error = message->AppendBytes(aDataset.GetBytes(), aDataset.GetLength()));

    SuccessOrExit(error = Get<Tmf::Agent>().SendMessageToLeaderAloc(*message, HandleMgmtSetResponse, this));
    mMgmtPending = true;

    LogInfo("Sent dataset set request to leader");

exit:
    FreeMessageOnError(message, error);
    return error;
}

void DatasetManager::HandleMgmtSetResponse(Coap::Msg *aMsg, Error aError)
{
    Error   error;
    uint8_t state = StateTlv::kPending;

    SuccessOrExit(error = aError);
    VerifyOrExit(Tlv::Find<StateTlv>(aMsg->mMessage, state) == kErrorNone && state != StateTlv::kPending,
                 error = kErrorParse);

    if (state == StateTlv::kReject)
    {
        error = kErrorRejected;
    }

exit:
    LogInfo("MGMT_SET finished: %s", error == kErrorNone ? "Accepted" : ErrorToString(error));

    mMgmtPending = false;

    mMgmtSetCallback.InvokeAndClearIfSet(error);

    mTimer.Start(kSendSetDelay);
}

void DatasetManager::HandleGet(const Coap::Msg &aMsg) const
{
    Error          error    = kErrorNone;
    Coap::Message *response = ProcessGetRequest(aMsg.mMessage, kCheckSecurityPolicyFlags);

    VerifyOrExit(response != nullptr);
    SuccessOrExit(error = Get<Tmf::Agent>().SendMessage(*response, aMsg.mMessageInfo));

    LogInfo("sent %s dataset get response to %s", IsActiveDataset() ? "active" : "pending",
            aMsg.mMessageInfo.GetPeerAddr().ToString().AsCString());

exit:
    FreeMessageOnError(response, error);
}

Coap::Message *DatasetManager::ProcessGetRequest(const Coap::Message    &aRequest,
                                                 SecurityPolicyCheckMode aCheckMode) const
{
    // Processes a MGMT_ACTIVE_GET or MGMT_PENDING_GET request
    // and prepares the response.

    Error          error    = kErrorNone;
    Coap::Message *response = nullptr;
    Dataset        dataset;
    TlvList        tlvList;
    OffsetRange    offsetRange;

    if (Tlv::FindTlvValueOffsetRange(aRequest, Tlv::kGet, offsetRange) == kErrorNone)
    {
        while (!offsetRange.IsEmpty())
        {
            uint8_t tlvType;

            IgnoreError(aRequest.ReadAndAdvance(offsetRange, tlvType));
            tlvList.Add(tlvType);
        }

        // MGMT_PENDING_GET.rsp must include Delay Timer TLV (Thread 1.1.1
        // Section 8.7.5.4).

        if (!tlvList.IsEmpty() && IsPendingDataset())
        {
            tlvList.Add(Tlv::kDelayTimer);
        }
    }

    // Ignore `Read()` error, since even if no Dataset is saved, we should
    // respond with an empty one.

    IgnoreError(Read(dataset));

    response = Get<Tmf::Agent>().AllocateAndInitPriorityResponseFor(aRequest);
    VerifyOrExit(response != nullptr, error = kErrorNoBufs);

    for (const Tlv *tlv = dataset.GetTlvsStart(); tlv < dataset.GetTlvsEnd(); tlv = tlv->GetNext())
    {
        bool shouldAppend = true;

        if (!tlvList.IsEmpty())
        {
            shouldAppend = tlvList.Contains(tlv->GetType());
        }

        if ((aCheckMode == kCheckSecurityPolicyFlags) && (tlv->GetType() == Tlv::kNetworkKey) &&
            !Get<KeyManager>().GetSecurityPolicy().mObtainNetworkKeyEnabled)
        {
            shouldAppend = false;
        }

        if (shouldAppend)
        {
            SuccessOrExit(error = tlv->AppendTo(*response));
        }
    }

exit:
    FreeAndNullMessageOnError(response, error);
    return response;
}

Error DatasetManager::SendSetRequest(const Dataset::Info &aDatasetInfo,
                                     const uint8_t       *aTlvs,
                                     uint8_t              aLength,
                                     MgmtSetCallback      aCallback,
                                     void                *aContext)
{
    Error   error = kErrorNone;
    Dataset dataset;

    dataset.SetFrom(aDatasetInfo);
    SuccessOrExit(error = dataset.AppendTlvsFrom(aTlvs, aLength));

#if OPENTHREAD_CONFIG_COMMISSIONER_ENABLE && OPENTHREAD_FTD
    if (Get<Commissioner>().IsActive() && !dataset.ContainsTlv(Tlv::kCommissionerSessionId))
    {
        SuccessOrExit(error = dataset.Write<CommissionerSessionIdTlv>(Get<Commissioner>().GetSessionId()));
    }
#endif

    SuccessOrExit(error = SendSetRequest(dataset));
    mMgmtSetCallback.Set(aCallback, aContext);

exit:
    return error;
}

Error DatasetManager::SendGetRequest(const Dataset::Components &aDatasetComponents,
                                     const uint8_t             *aTlvTypes,
                                     uint8_t                    aLength,
                                     const Ip6::Address        *aAddress) const
{
    Error          error = kErrorNone;
    Coap::Message *message;
    TlvList        tlvList;

    if (aDatasetComponents.IsPresent<Dataset::kActiveTimestamp>())
    {
        tlvList.Add(Tlv::kActiveTimestamp);
    }

    if (aDatasetComponents.IsPresent<Dataset::kPendingTimestamp>())
    {
        tlvList.Add(Tlv::kPendingTimestamp);
    }

    if (aDatasetComponents.IsPresent<Dataset::kNetworkKey>())
    {
        tlvList.Add(Tlv::kNetworkKey);
    }

    if (aDatasetComponents.IsPresent<Dataset::kNetworkName>())
    {
        tlvList.Add(Tlv::kNetworkName);
    }

    if (aDatasetComponents.IsPresent<Dataset::kExtendedPanId>())
    {
        tlvList.Add(Tlv::kExtendedPanId);
    }

    if (aDatasetComponents.IsPresent<Dataset::kMeshLocalPrefix>())
    {
        tlvList.Add(Tlv::kMeshLocalPrefix);
    }

    if (aDatasetComponents.IsPresent<Dataset::kDelay>())
    {
        tlvList.Add(Tlv::kDelayTimer);
    }

    if (aDatasetComponents.IsPresent<Dataset::kPanId>())
    {
        tlvList.Add(Tlv::kPanId);
    }

    if (aDatasetComponents.IsPresent<Dataset::kChannel>())
    {
        tlvList.Add(Tlv::kChannel);
    }

    if (aDatasetComponents.IsPresent<Dataset::kPskc>())
    {
        tlvList.Add(Tlv::kPskc);
    }

    if (aDatasetComponents.IsPresent<Dataset::kSecurityPolicy>())
    {
        tlvList.Add(Tlv::kSecurityPolicy);
    }

    if (aDatasetComponents.IsPresent<Dataset::kChannelMask>())
    {
        tlvList.Add(Tlv::kChannelMask);
    }

    for (uint8_t index = 0; index < aLength; index++)
    {
        tlvList.Add(aTlvTypes[index]);
    }

    message = Get<Tmf::Agent>().AllocateAndInitPriorityConfirmablePostMessage(IsActiveDataset() ? kUriActiveGet
                                                                                                : kUriPendingGet);
    VerifyOrExit(message != nullptr, error = kErrorNoBufs);

    if (!tlvList.IsEmpty())
    {
        SuccessOrExit(error = Tlv::AppendTlv(*message, Tlv::kGet, tlvList.GetArrayBuffer(), tlvList.GetLength()));
    }

    if (aAddress != nullptr)
    {
        error = Get<Tmf::Agent>().SendMessageTo(*message, *aAddress);
    }
    else
    {
        error = Get<Tmf::Agent>().SendMessageToLeaderAloc(*message);
    }

    SuccessOrExit(error);

    LogInfo("sent dataset get request");

exit:
    FreeMessageOnError(message, error);
    return error;
}

void DatasetManager::TlvList::Add(uint8_t aTlvType)
{
    if (!Contains(aTlvType))
    {
        IgnoreError(PushBack(aTlvType));
    }
}

#if OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE

static constexpr uint8_t kStoredKeySize = NetworkKey::kSize;

static_assert(kStoredKeySize >= NetworkKey::kSize, "Stored Dataset keys must be at least the size of the Network Key");
static_assert(kStoredKeySize >= Pskc::kSize, "Stored Dataset keys must be at least the size of the PSKc");

const DatasetManager::KeyStorage DatasetManager::kNetworkKeyStorage = {
    Tlv::kNetworkKey,
    KeySlots::kNetworkKeyShift,
    {KeyRefManager::kActiveDatasetNetworkKey, KeyRefManager::kActiveDatasetNetworkKeyB},
    {KeyRefManager::kPendingDatasetNetworkKey, KeyRefManager::kPendingDatasetNetworkKeyB},
};

const DatasetManager::KeyStorage DatasetManager::kPskcStorage = {
    Tlv::kPskc,
    KeySlots::kPskcShift,
    {KeyRefManager::kActiveDatasetPskc, KeyRefManager::kActiveDatasetPskcB},
    {KeyRefManager::kPendingDatasetPskc, KeyRefManager::kPendingDatasetPskcB},
};

void DatasetManager::KeySlots::Set(uint8_t aShift, KeySlot aSlot)
{
    mValue = static_cast<uint8_t>((mValue & ~(kSlotMask << aShift)) | (aSlot << aShift));
}

Error DatasetManager::KeySlots::ReadFrom(const Dataset &aDataset)
{
    const Tlv *tlv = aDataset.FindTlv(Dataset::kSettingsKeySlotsTlvType);
    uint8_t    slots;
    Error      error = kErrorNone;

    if (tlv == nullptr)
    {
        mValue = 0;
        ExitNow();
    }

    VerifyOrExit(tlv->GetLength() == sizeof(slots), error = kErrorParse);
    slots = tlv->ReadValueAs<SettingsKeySlotsTlv>();
    VerifyOrExit(slots != 0 && (slots & kSlotMask) <= kSlotB && (slots >> kPskcShift) <= kSlotB, error = kErrorParse);

    mValue = slots;

exit:
    return error;
}

Error DatasetManager::KeySlots::WriteTo(Dataset &aDataset) const
{
    return IsEmpty() ? kErrorNone : aDataset.Write<SettingsKeySlotsTlv>(mValue);
}

void DatasetManager::KeySlots::ReserveLegacySlots(void)
{
    Set(kNetworkKeyShift, kSlotA);
    Set(kPskcShift, kSlotA);
}

DatasetManager::KeyRef DatasetManager::GetKeyRef(const KeyStorage &aStorage, KeySlot aSlot) const
{
    const KeyRefType *refs = IsActiveDataset() ? aStorage.mActiveRefs : aStorage.mPendingRefs;

    OT_ASSERT(aSlot == kSlotA || aSlot == kSlotB);

    return Get<KeyRefManager>().KeyRefFor(refs[aSlot - kSlotA]);
}

static Error ReadStoredKey(Crypto::Storage::KeyRef aRef, uint8_t (&aKey)[kStoredKeySize])
{
    Error  error;
    size_t length;

    SuccessOrExit(error = Crypto::Storage::ReadKey(aRef, aKey, sizeof(aKey), length));
    VerifyOrExit(length == sizeof(aKey), error = kErrorFailed);

exit:
    return error;
}

Error DatasetManager::StageDatasetKey(Dataset          &aDataset,
                                      const KeyStorage &aStorage,
                                      const KeySlots   &aOldSlots,
                                      KeySlots         &aSlots) const
{
    using namespace Crypto::Storage;

    Error   error = kErrorNone;
    Tlv    *tlv   = aDataset.FindTlv(aStorage.mTlvType);
    KeySlot slot  = aOldSlots.Get(aStorage.mShift);
    uint8_t currentKey[kStoredKeySize];

    VerifyOrExit(tlv != nullptr);
    VerifyOrExit(tlv->GetLength() == kStoredKeySize, error = kErrorParse);

    if (slot == kNoSlot || ReadStoredKey(GetKeyRef(aStorage, slot), currentKey) != kErrorNone ||
        memcmp(currentKey, tlv->GetValue(), tlv->GetLength()) != 0)
    {
        KeyRef ref;

        slot = (slot == kSlotA) ? kSlotB : kSlotA;
        ref  = GetKeyRef(aStorage, slot);

        // An interrupted update may have left a key in this inactive slot.
        if (HasKey(ref))
        {
            DestroyKey(ref);
        }

        SuccessOrExit(error = SaveKey(ref, kKeyTypeRaw, kKeyAlgorithmVendor, kUsageExport, kTypePersistent,
                                      tlv->GetValue(), tlv->GetLength()));
    }

    aSlots.Set(aStorage.mShift, slot);
    aDataset.RemoveTlv(tlv);

exit:
    return error;
}

Error DatasetManager::RestoreDatasetKey(Dataset &aDataset, const KeyStorage &aStorage, const KeySlots &aSlots) const
{
    KeySlot slot  = aSlots.Get(aStorage.mShift);
    Error   error = kErrorNone;
    uint8_t key[kStoredKeySize];

    VerifyOrExit(slot != kNoSlot);
    SuccessOrExit(error = ReadStoredKey(GetKeyRef(aStorage, slot), key));
    error = aDataset.WriteTlv(aStorage.mTlvType, key, sizeof(key));

exit:
    return error;
}

Error DatasetManager::StoreDataset(const Dataset &aDataset) const
{
    Dataset  datasetForStorage;
    KeySlots oldSlots;
    Error    error = Get<Settings>().ReadOperationalDataset(mType, datasetForStorage);

    VerifyOrExit(error == kErrorNone || error == kErrorNotFound);

    if (error == kErrorNone && oldSlots.ReadFrom(datasetForStorage) == kErrorNone && oldSlots.IsEmpty())
    {
        // A legacy record may still rely on its Slot A keys.
        oldSlots.ReserveLegacySlots();
    }

    datasetForStorage.SetFrom(aDataset);
    error = StoreDataset(datasetForStorage, oldSlots);

exit:
    return error;
}

Error DatasetManager::StoreDataset(Dataset &aDataset, const KeySlots &aOldSlots) const
{
    KeySlots slots;
    Error    error;

    SuccessOrExit(error = StageDatasetKey(aDataset, kNetworkKeyStorage, aOldSlots, slots));
    SuccessOrExit(error = StageDatasetKey(aDataset, kPskcStorage, aOldSlots, slots));
    SuccessOrExit(error = slots.WriteTo(aDataset));

    Get<Settings>().SaveOperationalDataset(mType, aDataset);
    CleanupKeySlots(slots);

exit:
    return error;
}

Error DatasetManager::RestoreLegacyDatasetKeys(Dataset &aDataset) const
{
    using namespace Crypto::Storage;

    static constexpr uint8_t kZeroKey[kStoredKeySize] = {};

    struct LegacyKey
    {
        const KeyStorage &mStorage;
        Tlv              *mTlv;
    };

    const LegacyKey keys[] = {
        {kNetworkKeyStorage, aDataset.FindTlv(Tlv::kNetworkKey)},
        {kPskcStorage, aDataset.FindTlv(Tlv::kPskc)},
    };

    Error error      = kErrorNone;
    bool  hasKey     = false;
    bool  missingKey = false;

    for (const LegacyKey &key : keys)
    {
        VerifyOrExit(key.mTlv == nullptr || key.mTlv->GetLength() == kStoredKeySize, error = kErrorParse);
    }

    // Legacy firmware zeroed all present key values before writing Settings. If any key is nonzero,
    // the Settings record still holds the literal keys (including a possibly all-zero PSKc).
    for (const LegacyKey &key : keys)
    {
        VerifyOrExit(key.mTlv == nullptr || memcmp(key.mTlv->GetValue(), kZeroKey, key.mTlv->GetLength()) == 0);
    }

    for (const LegacyKey &key : keys)
    {
        if (key.mTlv != nullptr)
        {
            if (HasKey(GetKeyRef(key.mStorage, kSlotA)))
            {
                hasKey = true;
            }
            else
            {
                missingKey = true;
            }
        }
    }

    // If no Slot A key exists, the record may contain literal all-zero keys.
    VerifyOrExit(!hasKey || !missingKey, error = kErrorNotFound);
    VerifyOrExit(hasKey);

    for (const LegacyKey &key : keys)
    {
        if (key.mTlv != nullptr)
        {
            uint8_t storedKey[kStoredKeySize];

            SuccessOrExit(error = ReadStoredKey(GetKeyRef(key.mStorage, kSlotA), storedKey));
            memcpy(key.mTlv->GetValue(), storedKey, key.mTlv->GetLength());
        }
    }

exit:
    return error;
}

void DatasetManager::CleanupKeySlots(void) const
{
    Dataset  dataset;
    KeySlots slots;
    VerifyOrExit(Get<Settings>().ReadOperationalDataset(mType, dataset) == kErrorNone);
    VerifyOrExit(slots.ReadFrom(dataset) == kErrorNone);
    VerifyOrExit(!slots.IsEmpty());
    CleanupKeySlots(slots);

exit:
    return;
}

void DatasetManager::CleanupKeySlots(const KeySlots &aSlotsToKeep) const
{
    using namespace Crypto::Storage;

    static const KeyStorage *const kKeyStorage[] = {&kNetworkKeyStorage, &kPskcStorage};
    static constexpr KeySlot       kSlots[]      = {kSlotA, kSlotB};

    for (const KeyStorage *storage : kKeyStorage)
    {
        for (KeySlot slot : kSlots)
        {
            if (slot != aSlotsToKeep.Get(storage->mShift))
            {
                KeyRef ref = GetKeyRef(*storage, slot);

                if (HasKey(ref))
                {
                    DestroyKey(ref);
                }
            }
        }
    }
}

#endif // OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE

Error DatasetManager::ReadDatasetRecord(Dataset &aDataset) const
{
    Error error;
#if OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE
    KeySlots slots;
    bool     readSucceeded;
#endif

    aDataset.Clear();
    error = Get<Settings>().ReadOperationalDataset(mType, aDataset);

#if OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE
    readSucceeded = (error == kErrorNone);
    SuccessOrExit(error);

    SuccessOrExit(error = slots.ReadFrom(aDataset));
    aDataset.RemoveTlv(Dataset::kSettingsKeySlotsTlvType);

    SuccessOrExit(error = aDataset.ValidateTlvs());

    if (!slots.IsEmpty())
    {
        VerifyOrExit(!aDataset.ContainsTlv(Tlv::kNetworkKey) && !aDataset.ContainsTlv(Tlv::kPskc), error = kErrorParse);

        SuccessOrExit(error = RestoreDatasetKey(aDataset, kNetworkKeyStorage, slots));
        SuccessOrExit(error = RestoreDatasetKey(aDataset, kPskcStorage, slots));
    }
    else if (aDataset.ContainsTlv(Tlv::kNetworkKey) || aDataset.ContainsTlv(Tlv::kPskc))
    {
        Dataset datasetForStorage;
        Error   migrationError;

        SuccessOrExit(error = RestoreLegacyDatasetKeys(aDataset));

        // Preserve the Slot A keys that the legacy record may still reference.
        slots.ReserveLegacySlots();
        datasetForStorage.SetFrom(aDataset);
        migrationError = StoreDataset(datasetForStorage, slots);
        LogWarnOnError(migrationError, "migrate legacy dataset storage");
    }

exit:
    if (error != kErrorNone && readSucceeded)
    {
        LogWarn("Failed to read %s dataset: %s", Dataset::TypeToString(mType), ErrorToString(error));
        aDataset.Clear();
        error = kErrorNotFound;
    }
    else if (error == kErrorNone && aDataset.GetLength() == 0)
    {
        error = kErrorNotFound;
    }
#endif

    return error;
}

void DatasetManager::DeleteStoredDataset(void) const
{
    Get<Settings>().DeleteOperationalDataset(mType);
#if OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE
    CleanupKeySlots(KeySlots());
#endif
}

//---------------------------------------------------------------------------------------------------------------------
// ActiveDatasetManager

ActiveDatasetManager::ActiveDatasetManager(Instance &aInstance)
    : DatasetManager(aInstance, Dataset::kActive, ActiveDatasetManager::HandleTimer)
{
}

bool ActiveDatasetManager::IsPartiallyComplete(void) const { return mLocalSaved && !mNetworkTimestamp.IsValid(); }

bool ActiveDatasetManager::IsComplete(void) const { return mLocalSaved && mNetworkTimestamp.IsValid(); }

bool ActiveDatasetManager::IsCommissioned(void) const
{
    static const Tlv::Type kRequiredTlvs[] = {
        Tlv::kNetworkKey, Tlv::kNetworkName, Tlv::kExtendedPanId, Tlv::kPanId, Tlv::kChannel,
    };

    Dataset dataset;
    bool    isValid = false;

    SuccessOrExit(Read(dataset));
    isValid = dataset.ContainsAllTlvs(kRequiredTlvs, sizeof(kRequiredTlvs));

exit:
    return isValid;
}

template <> void ActiveDatasetManager::HandleTmf<kUriActiveGet>(Coap::Msg &aMsg) { DatasetManager::HandleGet(aMsg); }

void ActiveDatasetManager::HandleTimer(Timer &aTimer) { aTimer.Get<ActiveDatasetManager>().HandleTimer(); }

//---------------------------------------------------------------------------------------------------------------------
// PendingDatasetManager

PendingDatasetManager::PendingDatasetManager(Instance &aInstance)
    : DatasetManager(aInstance, Dataset::kPending, PendingDatasetManager::HandleTimer)
    , mDelayTimer(aInstance)
#if OPENTHREAD_FTD
    , mDelayTimerMinimal(DelayTimerTlv::kMinDelay)
#endif
{
}

Error PendingDatasetManager::ReadActiveTimestamp(Timestamp &aTimestamp) const
{
    Error   error = kErrorNotFound;
    Dataset dataset;

    SuccessOrExit(Read(dataset));

    SuccessOrExit(dataset.Read<ActiveTimestampTlv>(aTimestamp));
    error = kErrorNone;

exit:
    return error;
}

Error PendingDatasetManager::ReadRemainingDelay(uint32_t &aRemainingDelay) const
{
    Error     error = kErrorNone;
    TimeMilli now   = TimerMilli::GetNow();

    aRemainingDelay = 0;

    VerifyOrExit(mDelayTimer.IsRunning(), error = kErrorNotFound);
    VerifyOrExit(mDelayTimer.GetFireTime() > now);
    aRemainingDelay = mDelayTimer.GetFireTime() - now;

exit:
    return error;
}

void PendingDatasetManager::StartDelayTimer(void)
{
    Dataset dataset;

    mDelayTimer.Stop();

    SuccessOrExit(Read(dataset));
    StartDelayTimer(dataset);

exit:
    return;
}

void PendingDatasetManager::StartDelayTimer(const Dataset &aDataset)
{
    uint32_t delay;

    mDelayTimer.Stop();

    SuccessOrExit(aDataset.Read<DelayTimerTlv>(delay));

    delay = Min(delay, DelayTimerTlv::kMaxDelay);

    mDelayTimer.StartAt(aDataset.GetUpdateTime(), delay);
    LogInfo("delay timer started %lu", ToUlong(delay));

exit:
    return;
}

void PendingDatasetManager::HandleDelayTimer(void)
{
    Dataset   dataset;
    Timestamp activeTimestamp;
    bool      shouldReplaceActive = false;

    SuccessOrExit(Read(dataset));

    LogInfo("Pending delay timer expired");

    // Determine whether the Pending Dataset should replace the
    // current Active Dataset. This is allowed if the Pending
    // Dataset's Active Timestamp is newer, or the Pending Dataset
    // contains a different key.

    SuccessOrExit(dataset.Read<ActiveTimestampTlv>(activeTimestamp));

    if (activeTimestamp > Get<ActiveDatasetManager>().GetTimestamp())
    {
        shouldReplaceActive = true;
    }
    else
    {
        NetworkKey newKey;
        NetworkKey currentKey;

        SuccessOrExit(dataset.Read<NetworkKeyTlv>(newKey));
        Get<KeyManager>().GetNetworkKey(currentKey);
        shouldReplaceActive = (currentKey != newKey);
    }

    VerifyOrExit(shouldReplaceActive);

    // Convert Pending Dataset to Active by removing the Pending
    // Timestamp and the Delay Timer TLVs.

    dataset.RemoveTlv(Tlv::kPendingTimestamp);
    dataset.RemoveTlv(Tlv::kDelayTimer);

    IgnoreError(Get<ActiveDatasetManager>().Save(dataset, /* aAllowOlderTimestamp */ true));

exit:
    Clear();
}

template <> void PendingDatasetManager::HandleTmf<kUriPendingGet>(Coap::Msg &aMsg) { DatasetManager::HandleGet(aMsg); }

void PendingDatasetManager::HandleTimer(Timer &aTimer) { aTimer.Get<PendingDatasetManager>().HandleTimer(); }

} // namespace MeshCoP
} // namespace ot
