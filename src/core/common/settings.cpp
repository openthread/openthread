/*
 *  Copyright (c) 2018, The OpenThread Authors.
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
 *   This file includes definitions for non-volatile storage of settings.
 */

#include "settings.hpp"

#include "instance/instance.hpp"

namespace ot {

RegisterLogModule("Settings");

//---------------------------------------------------------------------------------------------------------------------
// SettingsBase

#if OT_CONFIG_THREAD_DIRECT_ENABLE

bool SettingsBase::ThreadDirectKeyInfo::Matches(const ThreadDirect::Key &aKey) const
{
    bool matches = false;

#if !OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE
    VerifyOrExit(GetKey() == aKey.GetKeyMaterial().GetKey());
#else
    VerifyOrExit(GetKeyRef() == aKey.GetKeyMaterial().GetKeyRef());
#endif

    VerifyOrExit(aKey.HasId(GetKeyId()));

    matches = true;

exit:
    return matches;
}

#endif

// LCOV_EXCL_START

#if OT_SHOULD_LOG_AT(OT_LOG_LEVEL_INFO)

void SettingsBase::NetworkInfo::Log(Action aAction) const
{
    LogInfo("%s NetworkInfo {rloc:0x%04x, extaddr:%s, role:%s, mode:0x%02x, version:%u, keyseq:0x%lx, ...",
            ActionToString(aAction), GetRloc16(), GetExtAddress().ToString().AsCString(),
            Mle::RoleToString(static_cast<Mle::DeviceRole>(GetRole())), GetDeviceMode(), GetVersion(),
            ToUlong(GetKeySequence()));

    LogInfo("... pid:0x%lx, mlecntr:0x%lx, maccntr:0x%lx, mliid:%s}", ToUlong(GetPreviousPartitionId()),
            ToUlong(GetMleFrameCounter()), ToUlong(GetMacFrameCounter()), GetMeshLocalIid().ToString().AsCString());
}

void SettingsBase::ParentInfo::Log(Action aAction) const
{
    LogInfo("%s ParentInfo {extaddr:%s, version:%u}", ActionToString(aAction), GetExtAddress().ToString().AsCString(),
            GetVersion());
}

#if OPENTHREAD_FTD
void SettingsBase::ChildInfo::Log(Action aAction) const
{
    LogInfo("%s ChildInfo {rloc:0x%04x, extaddr:%s, timeout:%lu, mode:0x%02x, version:%u}", ActionToString(aAction),
            GetRloc16(), GetExtAddress().ToString().AsCString(), ToUlong(GetTimeout()), GetMode(), GetVersion());
}
#endif

#if OPENTHREAD_CONFIG_BORDER_ROUTING_ENABLE
void SettingsBase::LogPrefix(Action aAction, Key aKey, const Ip6::Prefix &aPrefix)
{
    LogInfo("%s %s %s", ActionToString(aAction), KeyToString(aKey), aPrefix.ToString().AsCString());
}
#endif

#if OPENTHREAD_CONFIG_SRP_CLIENT_ENABLE && OPENTHREAD_CONFIG_SRP_CLIENT_SAVE_SELECTED_SERVER_ENABLE
void SettingsBase::SrpClientInfo::Log(Action aAction) const
{
    LogInfo("%s SrpClientInfo {Server:[%s]:%u}", ActionToString(aAction), GetServerAddress().ToString().AsCString(),
            GetServerPort());
}
#endif

#if OPENTHREAD_CONFIG_SRP_SERVER_ENABLE && OPENTHREAD_CONFIG_SRP_SERVER_PORT_SWITCH_ENABLE
void SettingsBase::SrpServerInfo::Log(Action aAction) const
{
    LogInfo("%s SrpServerInfo {port:%u}", ActionToString(aAction), GetPort());
}
#endif

#if OPENTHREAD_CONFIG_BORDER_AGENT_ENABLE && OPENTHREAD_CONFIG_BORDER_AGENT_ID_ENABLE
void SettingsBase::BorderAgentId::Log(Action aAction, const MeshCoP::BorderAgent::Id &aId)
{
    static constexpr uint8_t kStringSize = sizeof(MeshCoP::BorderAgent::Id) * 2 + 1;

    String<kStringSize> string;

    string.AppendHexBytes(aId.mId, sizeof(aId));
    LogInfo("%s BorderAgentId {id:%s}", ActionToString(aAction), string.AsCString());
}
#endif

#if OT_CONFIG_THREAD_DIRECT_ENABLE
void SettingsBase::ThreadDirectKeyInfo::Log(Action aAction) const
{
    LogInfo("%s ThreadDirectKeyInfo {id:%s, cntr:0x%lx}", ActionToString(aAction), GetKeyId().ToString().AsCString(),
            ToUlong(GetFrameCounter()));
}
#endif

#endif // OT_SHOULD_LOG_AT(OT_LOG_LEVEL_INFO)

#if OT_SHOULD_LOG_AT(OT_LOG_LEVEL_INFO)
const char *SettingsBase::ActionToString(Action aAction)
{
#define ActionMapList(_)         \
    _(kActionRead, "Read")       \
    _(kActionSave, "Saved")      \
    _(kActionResave, "Re-saved") \
    _(kActionDelete, "Deleted")  \
    FtdActionMapList(_)

#if OPENTHREAD_FTD || OT_CONFIG_THREAD_DIRECT_ENABLE
#define FtdActionMapList(_)     \
    _(kActionAdd, "Added")      \
    _(kActionRemove, "Removed") \
    _(kActionDeleteAll, "Deleted all")
#else
#define FtdActionMapList(_)
#endif

    DefineEnumStringArray(ActionMapList);

    return kStrings[aAction];
}
#endif // OT_SHOULD_LOG_AT(OT_LOG_LEVEL_INFO)

#if OT_SHOULD_LOG_AT(OT_LOG_LEVEL_WARN)
const char *SettingsBase::KeyToString(Key aKey)
{
#define KeyMapList(_)                                 \
    _(0, "")                                          \
    _(kKeyActiveDataset, "ActiveDataset")             \
    _(kKeyPendingDataset, "PendingDataset")           \
    _(kKeyNetworkInfo, "NetworkInfo")                 \
    _(kKeyParentInfo, "ParentInfo")                   \
    _(kKeyChildInfo, "ChildInfo")                     \
    _(6, "")                                          \
    _(kKeySlaacIidSecretKey, "SlaacIidSecretKey")     \
    _(8, "")                                          \
    _(9, "")                                          \
    _(10, "")                                         \
    _(kKeySrpEcdsaKey, "SrpEcdsaKey")                 \
    _(kKeySrpClientInfo, "SrpClientInfo")             \
    _(kKeySrpServerInfo, "SrpServerInfo")             \
    _(14, "")                                         \
    _(kKeyBrUlaPrefix, "BrUlaPrefix")                 \
    _(kKeyBrOnLinkPrefixes, "BrOnLinkPrefixes")       \
    _(kKeyBorderAgentId, "BorderAgentId")             \
    _(kKeyTcatCommrCert, "TcatCommrCert")             \
    _(kKeyThreadDirectKeys, "ThreadDirectKeys")       \
    _(kKeyThreadDirectKeyRefs, "ThreadDirectKeyRefs") \
    _(kKeyActiveDatasetSecure, "ActiveDatasetSecure") \
    _(kKeyPendingDatasetSecure, "PendingDatasetSecure")

    DefineEnumStringArray(KeyMapList);

    static_assert(kLastKey == kKeyPendingDatasetSecure, "kLastKey is not valid");

    OT_ASSERT(aKey <= kLastKey);

    return kStrings[aKey];
}
#endif // OT_SHOULD_LOG_AT(OT_LOG_LEVEL_WARN)

// LCOV_EXCL_STOP

//---------------------------------------------------------------------------------------------------------------------
// Settings

// This array contains sensitive keys that should be stored in the secure area.
const uint16_t Settings::kSensitiveKeys[] = {
    SettingsBase::kKeyActiveDataset,
    SettingsBase::kKeyPendingDataset,
    SettingsBase::kKeySrpEcdsaKey,
    SettingsBase::kKeyThreadDirectKeys,
};

void Settings::Init(void) { Get<SettingsDriver>().Init(kSensitiveKeys, GetArrayLength(kSensitiveKeys)); }

void Settings::Deinit(void) { Get<SettingsDriver>().Deinit(); }

void Settings::Wipe(void)
{
    Get<SettingsDriver>().Wipe();
    LogInfo("Wiped all info");
}

Settings::Key Settings::KeyForDatasetType(MeshCoP::Dataset::Type aType)
{
    return (aType == MeshCoP::Dataset::kActive) ? kKeyActiveDataset : kKeyPendingDataset;
}

void Settings::SaveOperationalDataset(MeshCoP::Dataset::Type aType, const MeshCoP::Dataset &aDataset)
{
    Key   key   = KeyForDatasetType(aType);
    Error error = Get<SettingsDriver>().Set(key, aDataset.GetBytes(), aDataset.GetLength());

    Log(kActionSave, error, key);

    SuccessOrAssert(error);
}

Error Settings::ReadOperationalDataset(MeshCoP::Dataset::Type aType, MeshCoP::Dataset &aDataset) const
{
    Error    error  = kErrorNone;
    uint16_t length = MeshCoP::Dataset::kMaxLength;

    SuccessOrExit(error = Get<SettingsDriver>().Get(KeyForDatasetType(aType), aDataset.GetBytes(), &length));
    VerifyOrExit(length <= MeshCoP::Dataset::kMaxLength, error = kErrorNotFound);

    aDataset.SetLength(static_cast<uint8_t>(length));

exit:
    return error;
}

void Settings::DeleteOperationalDataset(MeshCoP::Dataset::Type aType)
{
    Key   key   = KeyForDatasetType(aType);
    Error error = Get<SettingsDriver>().Delete(key);

    Log(kActionDelete, error, key);
}

#if OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE

void SettingsBase::DatasetWithKeySlots::SetFrom(const MeshCoP::Dataset &aDataset, uint8_t aSlots)
{
    mKeySlotsTlv.SetType(kKeySlotsTlvType);
    mKeySlotsTlv.SetLength(sizeof(mSlots));
    mSlots = aSlots;

    mDatasetTlv.SetType(kDatasetTlvType);
    mDatasetTlv.SetLength(aDataset.GetLength());
    memcpy(mDatasetBytes, aDataset.GetBytes(), mDatasetTlv.GetLength());
}

bool SettingsBase::DatasetWithKeySlots::HasValidHeader(uint16_t aSize) const
{
    return aSize >= kHeaderSize && aSize <= sizeof(*this) && mKeySlotsTlv.GetType() == kKeySlotsTlvType &&
           mKeySlotsTlv.GetLength() == sizeof(mSlots) && mDatasetTlv.GetType() == kDatasetTlvType && aSize == GetSize();
}

Error SettingsBase::DatasetWithKeySlots::CopyDatasetTo(MeshCoP::Dataset &aDataset) const
{
    return aDataset.SetFrom(mDatasetBytes, mDatasetTlv.GetLength());
}

Error Settings::SaveDatasetWithKeySlots(MeshCoP::Dataset::Type aType, const MeshCoP::Dataset &aDataset, uint8_t aSlots)
{
    DatasetWithKeySlots record;
    Key                 key = DatasetWithKeySlots::KeyForType(aType);
    Error               error;

    record.SetFrom(aDataset, aSlots);
    error = Get<SettingsDriver>().Set(key, &record, record.GetSize());
    Log(kActionSave, error, key);

    return error;
}

Error Settings::ReadDatasetWithKeySlots(MeshCoP::Dataset::Type aType, MeshCoP::Dataset &aDataset, uint8_t &aSlots) const
{
    DatasetWithKeySlots record;
    Error               error;

    SuccessOrExit(error = ReadDatasetRecord(aType, record));
    SuccessOrExit(error = record.CopyDatasetTo(aDataset));
    SuccessOrExit(error = aDataset.ValidateTlvs());
    VerifyOrExit(!aDataset.ContainsTlv(MeshCoP::Tlv::kNetworkKey) && !aDataset.ContainsTlv(MeshCoP::Tlv::kPskc),
                 error = kErrorParse);

    aSlots = record.GetSlots();

exit:
    return error;
}

Error Settings::ReadKeySlots(MeshCoP::Dataset::Type aType, uint8_t &aSlots) const
{
    DatasetWithKeySlots record;
    Error               error;

    SuccessOrExit(error = ReadDatasetRecord(aType, record));
    aSlots = record.GetSlots();

exit:
    return error;
}

Error Settings::ReadDatasetRecord(MeshCoP::Dataset::Type aType, DatasetWithKeySlots &aRecord) const
{
    uint16_t length = sizeof(aRecord);
    Error    error;

    SuccessOrExit(error = Get<SettingsDriver>().Get(DatasetWithKeySlots::KeyForType(aType), &aRecord, &length));
    VerifyOrExit(aRecord.HasValidHeader(length), error = kErrorParse);

exit:
    return error;
}

Error Settings::CheckLegacyOperationalDataset(MeshCoP::Dataset::Type aType) const
{
    return Get<SettingsDriver>().Get(KeyForDatasetType(aType), nullptr, nullptr);
}

#endif // OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE

#if OPENTHREAD_CONFIG_BLE_TCAT_ENABLE
void Settings::SaveTcatCommissionerCertificate(const uint8_t *aCert, uint16_t aCertLen)
{
    Error error = Get<SettingsDriver>().Set(kKeyTcatCommrCert, aCert, aCertLen);

    Log(kActionSave, error, kKeyTcatCommrCert);

    SuccessOrAssert(error);
}

Error Settings::ReadTcatCommissionerCertificate(uint8_t *aCert, uint16_t &aCertLen) const
{
    return Get<SettingsDriver>().Get(kKeyTcatCommrCert, aCert, &aCertLen);
}
#endif

#if OPENTHREAD_FTD
Error Settings::AddChildInfo(const ChildInfo &aChildInfo)
{
    Error error = Get<SettingsDriver>().Add(kKeyChildInfo, &aChildInfo, sizeof(aChildInfo));

    Log(kActionAdd, error, kKeyChildInfo, &aChildInfo);

    return error;
}

void Settings::DeleteAllChildInfo(void)
{
    Error error = Get<SettingsDriver>().Delete(kKeyChildInfo);

    Log(kActionDeleteAll, error, kKeyChildInfo);
}

Settings::ChildInfoIterator::ChildInfoIterator(Instance &aInstance)
    : SettingsBase(aInstance)
    , mIndex(0)
    , mIsDone(false)
{
    Read();
}

void Settings::ChildInfoIterator::Advance(void)
{
    if (!mIsDone)
    {
        mIndex++;
        Read();
    }
}

Error Settings::ChildInfoIterator::Delete(void)
{
    Error error = kErrorNone;

    VerifyOrExit(!mIsDone, error = kErrorInvalidState);
    SuccessOrExit(error = Get<SettingsDriver>().Delete(kKeyChildInfo, mIndex));

exit:
    Log(kActionRemove, error, kKeyChildInfo, &mChildInfo);
    return error;
}

void Settings::ChildInfoIterator::Read(void)
{
    uint16_t length = sizeof(ChildInfo);
    Error    error;

    mChildInfo.Init();
    SuccessOrExit(
        error = Get<SettingsDriver>().Get(kKeyChildInfo, mIndex, reinterpret_cast<uint8_t *>(&mChildInfo), &length));

exit:
    Log(kActionRead, error, kKeyChildInfo, &mChildInfo);
    mIsDone = (error != kErrorNone);
}
#endif // OPENTHREAD_FTD

#if OPENTHREAD_CONFIG_BORDER_ROUTING_ENABLE
Error Settings::AddOrUpdateBrOnLinkPrefix(const BrOnLinkPrefix &aBrOnLinkPrefix)
{
    Error          error = kErrorNone;
    int            index = 0;
    BrOnLinkPrefix brPrefix;
    bool           didUpdate = false;

    while (ReadBrOnLinkPrefix(index, brPrefix) == kErrorNone)
    {
        if (brPrefix.GetPrefix() == aBrOnLinkPrefix.GetPrefix())
        {
            if (brPrefix.GetLifetime() == aBrOnLinkPrefix.GetLifetime())
            {
                // Existing entry fully matches `aBrOnLinkPrefix`.
                // No need to make any changes.
                ExitNow();
            }

            SuccessOrExit(error = Get<SettingsDriver>().Delete(kKeyBrOnLinkPrefixes, index));
            didUpdate = true;
            break;
        }

        index++;
    }

    SuccessOrExit(error = Get<SettingsDriver>().Add(kKeyBrOnLinkPrefixes, &aBrOnLinkPrefix, sizeof(BrOnLinkPrefix)));
    brPrefix.Log(didUpdate ? "Updated" : "Added");

exit:
    return error;
}

void Settings::RemoveBrOnLinkPrefix(const Ip6::Prefix &aPrefix)
{
    BrOnLinkPrefix brPrefix;

    for (int index = 0; ReadBrOnLinkPrefix(index, brPrefix) == kErrorNone; index++)
    {
        if (brPrefix.GetPrefix() == aPrefix)
        {
            IgnoreError(Get<SettingsDriver>().Delete(kKeyBrOnLinkPrefixes, index));
            brPrefix.Log("Removed");
            break;
        }
    }
}

void Settings::DeleteAllBrOnLinkPrefixes(void) { IgnoreError(Get<SettingsDriver>().Delete(kKeyBrOnLinkPrefixes)); }

Error Settings::ReadBrOnLinkPrefix(int aIndex, BrOnLinkPrefix &aBrOnLinkPrefix)
{
    uint16_t length = sizeof(BrOnLinkPrefix);

    aBrOnLinkPrefix.Init();

    return Get<SettingsDriver>().Get(kKeyBrOnLinkPrefixes, aIndex, &aBrOnLinkPrefix, &length);
}

void Settings::BrOnLinkPrefix::Log(const char *aActionText) const
{
    OT_UNUSED_VARIABLE(aActionText);

    LogInfo("%s %s entry {prefix:%s,lifetime:%lu}", aActionText, KeyToString(kKeyBrOnLinkPrefixes),
            GetPrefix().ToString().AsCString(), ToUlong(GetLifetime()));
}

#endif // OPENTHREAD_CONFIG_BORDER_ROUTING_ENABLE

#if OT_CONFIG_THREAD_DIRECT_ENABLE

void Settings::SaveThreadDirectKey(ThreadDirect::Key &aKey)
{
    ThreadDirectKeyInfo keyInfo;

    keyInfo.Init();

#if !OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE
    keyInfo.SetKey(aKey.GetKeyMaterial().GetKey());
#else
    keyInfo.SetKeyRef(aKey.GetKeyMaterial().GetKeyRef());
#endif
    keyInfo.SetKeyId(aKey.GetId());
    keyInfo.SetFrameCounter(aKey.UpdateSavedFrameCounter());

    // Add the new entry with the updated frame counter first before
    // removing any previously saved entries for the same key. This
    // ensures that the key entry is never lost if a power loss or
    // reset occurs mid-operation.

    SuccessOrAssert(Get<SettingsDriver>().Add(ThreadDirectKeyInfo::kKey, &keyInfo, sizeof(ThreadDirectKeyInfo)));
    keyInfo.Log(kActionSave);

    RemoveMatchingThreadDirectKeys(aKey, /* aKeepEntryMatchingFrameCounter */ true);
}

void Settings::DeleteThreadDirectKey(const ThreadDirect::Key &aKey)
{
    RemoveMatchingThreadDirectKeys(aKey, /* aKeepEntryMatchingFrameCounter */ false);
}

void Settings::RemoveMatchingThreadDirectKeys(const ThreadDirect::Key &aKey, bool aKeepEntryMatchingFrameCounter)
{
    // Removes all saved `ThreadDirectKeyInfo` entries matching
    // `aKey`. When `aKeepEntryMatchingFrameCounter` is true (used
    // after saving an updated entry in `SaveThreadDirectKey()`), any
    // entry whose frame counter matches `aKey.GetSavedFrameCounter()`
    // is kept and only older entries with stale frame counters are
    // removed.

    ThreadDirectKeyInfo keyInfo;

    while (true)
    {
        for (int index = 0; true; index++)
        {
            SuccessOrExit(ReadThreadDirectKey(index, keyInfo));

            if (!keyInfo.Matches(aKey))
            {
                continue;
            }

            if (aKeepEntryMatchingFrameCounter && (keyInfo.GetFrameCounter() == aKey.GetSavedFrameCounter()))
            {
                continue;
            }

            IgnoreError(Get<SettingsDriver>().Delete(ThreadDirectKeyInfo::kKey, index));

            if (!aKeepEntryMatchingFrameCounter)
            {
                keyInfo.Log(kActionDelete);
            }

            // Deleting an entry from the settings list can shift or
            // reorder the remaining entries' indices, so we restart
            // the inner scan from index 0 after each deletion.

            break;
        }
    }

exit:
    return;
}

void Settings::DeleteAllThreadDirectKeys(void)
{
    Error error = Get<SettingsDriver>().Delete(ThreadDirectKeyInfo::kKey);

    Log(kActionDeleteAll, error, ThreadDirectKeyInfo::kKey);
}

Error Settings::ReadThreadDirectKey(int aIndex, ThreadDirectKeyInfo &aKeyInfo) const
{
    uint16_t length = sizeof(aKeyInfo);

    aKeyInfo.Init();

    return Get<SettingsDriver>().Get(ThreadDirectKeyInfo::kKey, aIndex, &aKeyInfo, &length);
}

#endif // OT_CONFIG_THREAD_DIRECT_ENABLE

Error Settings::ReadEntry(Key aKey, void *aValue, uint16_t aMaxLength) const
{
    Error    error;
    uint16_t length = aMaxLength;

    error = Get<SettingsDriver>().Get(aKey, aValue, &length);
    Log(kActionRead, error, aKey, aValue);

    return error;
}

void Settings::SaveEntry(Key aKey, const void *aValue, void *aPrev, uint16_t aLength)
{
    Error    error      = kErrorNone;
    uint16_t readLength = aLength;
    Action   action     = kActionSave;

    if ((Get<SettingsDriver>().Get(aKey, aPrev, &readLength) == kErrorNone) && (readLength == aLength) &&
        (memcmp(aValue, aPrev, aLength) == 0))
    {
        action = kActionResave;
    }
    else
    {
        error = Get<SettingsDriver>().Set(aKey, aValue, aLength);
    }

    Log(action, error, aKey, aValue);

    SuccessOrAssert(error);
}

void Settings::DeleteEntry(Key aKey)
{
    Error error = Get<SettingsDriver>().Delete(aKey);

    Log(kActionDelete, error, aKey);
}

void Settings::Log(Action aAction, Error aError, Key aKey, const void *aValue)
{
    OT_UNUSED_VARIABLE(aAction);
    OT_UNUSED_VARIABLE(aKey);
    OT_UNUSED_VARIABLE(aError);
    OT_UNUSED_VARIABLE(aValue);

    if (aError != kErrorNone)
    {
        // Log error if log level is at "warn" or higher.

#if OT_SHOULD_LOG_AT(OT_LOG_LEVEL_WARN)
        const char *actionText = "";

        switch (aAction)
        {
        case kActionSave:
        case kActionResave:
            actionText = "saving";
            break;

        case kActionDelete:
            VerifyOrExit(aError != kErrorNotFound);
            actionText = "deleting";
            break;

#if OPENTHREAD_FTD || OT_CONFIG_THREAD_DIRECT_ENABLE
        case kActionAdd:
            actionText = "adding";
            break;

        case kActionRemove:
            VerifyOrExit(aError != kErrorNotFound);
            actionText = "removing";
            break;

        case kActionDeleteAll:
            VerifyOrExit(aError != kErrorNotFound);
            actionText = "deleting all";
            break;
#endif
        case kActionRead:
            ExitNow();
        }

        LogWarn("Error %s %s %s", ErrorToString(aError), actionText, KeyToString(aKey));

#endif // #if OT_SHOULD_LOG_AT(OT_LOG_LEVEL_WARN)

        ExitNow();
    }

    // We reach here when `aError` is `kErrorNone`.
    // Log success if log level is at "info" or higher.

#if OT_SHOULD_LOG_AT(OT_LOG_LEVEL_INFO)
    if (aValue != nullptr)
    {
        switch (aKey)
        {
        case kKeyNetworkInfo:
            reinterpret_cast<const NetworkInfo *>(aValue)->Log(aAction);
            break;

        case kKeyParentInfo:
            reinterpret_cast<const ParentInfo *>(aValue)->Log(aAction);
            break;

#if OPENTHREAD_FTD
        case kKeyChildInfo:
            reinterpret_cast<const ChildInfo *>(aValue)->Log(aAction);
            break;
#endif

#if OPENTHREAD_CONFIG_BORDER_ROUTING_ENABLE
        case kKeyBrUlaPrefix:
            LogPrefix(aAction, aKey, *reinterpret_cast<const Ip6::Prefix *>(aValue));
            break;
#endif

#if OPENTHREAD_CONFIG_SRP_CLIENT_ENABLE && OPENTHREAD_CONFIG_SRP_CLIENT_SAVE_SELECTED_SERVER_ENABLE
        case kKeySrpClientInfo:
            reinterpret_cast<const SrpClientInfo *>(aValue)->Log(aAction);
            break;
#endif

#if OPENTHREAD_CONFIG_SRP_SERVER_ENABLE && OPENTHREAD_CONFIG_SRP_SERVER_PORT_SWITCH_ENABLE
        case kKeySrpServerInfo:
            reinterpret_cast<const SrpServerInfo *>(aValue)->Log(aAction);
            break;
#endif

#if OPENTHREAD_CONFIG_BORDER_AGENT_ENABLE && OPENTHREAD_CONFIG_BORDER_AGENT_ID_ENABLE
        case kKeyBorderAgentId:
            BorderAgentId::Log(aAction, *reinterpret_cast<const MeshCoP::BorderAgent::Id *>(aValue));
            break;
#endif

        default:
            // For any other keys, we do not want to include the value
            // in the log, so even if it is given we set `aValue` to
            // `nullptr`. This ensures that we just log the action and
            // the key.
            aValue = nullptr;
            break;
        }
    }

    if (aValue == nullptr)
    {
        LogInfo("%s %s", ActionToString(aAction), KeyToString(aKey));
    }
#endif // OT_SHOULD_LOG_AT(OT_LOG_LEVEL_INFO)

exit:
    return;
}

} // namespace ot

//---------------------------------------------------------------------------------------------------------------------
// Default/weak implementation of settings platform APIs

OT_TOOL_WEAK void otPlatSettingsSetCriticalKeys(otInstance *aInstance, const uint16_t *aKeys, uint16_t aKeysLength)
{
    OT_UNUSED_VARIABLE(aInstance);
    OT_UNUSED_VARIABLE(aKeys);
    OT_UNUSED_VARIABLE(aKeysLength);
}
