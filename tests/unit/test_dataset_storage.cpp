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

#include "test_platform.h"

#include <map>
#include <vector>

#include <openthread/dataset.h>
#include <openthread/platform/crypto.h>
#include <openthread/platform/flash.h>
#include <openthread/platform/settings.h>

#include "crypto/storage.hpp"
#include "meshcop/dataset_manager.hpp"

#if OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE && OPENTHREAD_CONFIG_PLATFORM_FLASH_API_ENABLE

static void TestSaveAndReadDataset(void)
{
    using namespace ot;
    using namespace ot::MeshCoP;
    using KeyRefManager = Crypto::Storage::KeyRefManager;

    Instance  *instance       = testInitInstance();
    auto      &manager        = instance->Get<ActiveDatasetManager>();
    auto      &refs           = instance->Get<KeyRefManager>();
    const auto netA           = refs.KeyRefFor(KeyRefManager::kActiveDatasetNetworkKey);
    const auto pskA           = refs.KeyRefFor(KeyRefManager::kActiveDatasetPskc);
    uint8_t    networkKey[16] = {1};
    uint8_t    pskc[16]       = {2};
    Dataset    dataset;
    Dataset    stored;
    Dataset    result;

    SuccessOrQuit(dataset.WriteTlv(ot::MeshCoP::Tlv::kNetworkKey, networkKey, sizeof(networkKey)));
    SuccessOrQuit(dataset.WriteTlv(ot::MeshCoP::Tlv::kPskc, pskc, sizeof(pskc)));
    manager.SaveLocal(dataset);
    VerifyOrQuit(Crypto::Storage::HasKey(netA) && Crypto::Storage::HasKey(pskA));
    SuccessOrQuit(instance->Get<Settings>().ReadOperationalDataset(Dataset::kActive, stored));
    VerifyOrQuit(stored.FindTlv(static_cast<ot::MeshCoP::Tlv::Type>(0xff)) != nullptr);
    VerifyOrQuit(stored.FindTlv(ot::MeshCoP::Tlv::kNetworkKey) == nullptr);
    VerifyOrQuit(stored.FindTlv(ot::MeshCoP::Tlv::kPskc) == nullptr);
    SuccessOrQuit(manager.Read(result));
    VerifyOrQuit(memcmp(result.FindTlv(ot::MeshCoP::Tlv::kNetworkKey)->GetValue(), networkKey, sizeof(networkKey)) ==
                 0);
    VerifyOrQuit(memcmp(result.FindTlv(ot::MeshCoP::Tlv::kPskc)->GetValue(), pskc, sizeof(pskc)) == 0);

    testFreeInstance(instance);
}

#if OT_TEST_USE_MOCK_KEY_STORAGE

extern "C" uint8_t *GetFlash(void);
static unsigned int sFlashWrites;
static bool         sDropFlashWrites;
static bool         sCapture;
struct Snapshot
{
    std::vector<uint8_t>                           mFlash;
    std::map<otCryptoKeyRef, std::vector<uint8_t>> mKeys;
};
static std::vector<Snapshot> sSnapshots;
static void                  Capture(void)
{
    if (sCapture)
    {
        sSnapshots.push_back({std::vector<uint8_t>(GetFlash(), GetFlash() + 4096), gTestCryptoKeys});
    }
}
extern "C" void otPlatFlashWrite(otInstance *, uint8_t aSwapIndex, uint32_t aOffset, const void *aData, uint32_t aSize)
{
    VerifyOrQuit(aSwapIndex < 2 && aOffset <= 2048 && aSize <= 2048 - aOffset);

    if (!sDropFlashWrites)
    {
        for (uint32_t index = 0; index < aSize; index++)
        {
            GetFlash()[aSwapIndex * 2048 + aOffset + index] &= static_cast<const uint8_t *>(aData)[index];
        }
        sFlashWrites++;
        Capture();
    }
}

static void TestReuseUnchangedKeys(void)
{
    using namespace ot;
    using namespace ot::MeshCoP;

    gTestCryptoKeys.clear();
    gTestCryptoFailExport    = 0;
    sCapture                 = false;
    Instance *instance       = testInitInstance();
    auto     &manager        = instance->Get<ActiveDatasetManager>();
    uint8_t   networkKey[16] = {1};
    uint8_t   pskc[16]       = {2};
    Dataset   dataset;
    Dataset   result;

    SuccessOrQuit(dataset.WriteTlv(ot::MeshCoP::Tlv::kNetworkKey, networkKey, sizeof(networkKey)));
    SuccessOrQuit(dataset.WriteTlv(ot::MeshCoP::Tlv::kPskc, pskc, sizeof(pskc)));
    manager.SaveLocal(dataset);

    unsigned int  imports  = gTestCryptoImports;
    unsigned int  destroys = gTestCryptoDestroys;
    const uint8_t panid[]  = {0x12, 0x34};
    SuccessOrQuit(dataset.WriteTlv(ot::MeshCoP::Tlv::kPanId, panid, sizeof(panid)));
    manager.SaveLocal(dataset);
    VerifyOrQuit(gTestCryptoImports == imports && gTestCryptoDestroys == destroys);
    SuccessOrQuit(manager.Read(result));
    VerifyOrQuit(memcmp(result.FindTlv(ot::MeshCoP::Tlv::kPanId)->GetValue(), panid, sizeof(panid)) == 0);

    testFreeInstance(instance);
}

static void TestKeySlotRotation(void)
{
    using namespace ot;
    using namespace ot::MeshCoP;

    gTestCryptoKeys.clear();
    gTestCryptoFailExport     = 0;
    sCapture                  = false;
    Instance *instance        = testInitInstance();
    auto     &manager         = instance->Get<ActiveDatasetManager>();
    using KeyRefManager       = Crypto::Storage::KeyRefManager;
    auto      &refs           = instance->Get<KeyRefManager>();
    const auto netA           = refs.KeyRefFor(KeyRefManager::kActiveDatasetNetworkKey);
    const auto netB           = refs.KeyRefFor(KeyRefManager::kActiveDatasetNetworkKeyB);
    const auto pskA           = refs.KeyRefFor(KeyRefManager::kActiveDatasetPskc);
    const auto pskB           = refs.KeyRefFor(KeyRefManager::kActiveDatasetPskcB);
    uint8_t    networkKey[16] = {1};
    uint8_t    pskc[16]       = {2};
    Dataset    dataset;
    Dataset    result;

    SuccessOrQuit(dataset.WriteTlv(ot::MeshCoP::Tlv::kNetworkKey, networkKey, sizeof(networkKey)));
    SuccessOrQuit(dataset.WriteTlv(ot::MeshCoP::Tlv::kPskc, pskc, sizeof(pskc)));
    manager.SaveLocal(dataset);

    networkKey[0] = 3;
    SuccessOrQuit(dataset.WriteTlv(ot::MeshCoP::Tlv::kNetworkKey, networkKey, sizeof(networkKey)));
    manager.SaveLocal(dataset);
    VerifyOrQuit(gTestCryptoKeys.count(netA) == 0 && gTestCryptoKeys.count(netB) == 1 &&
                 gTestCryptoKeys.count(pskA) == 1);
    SuccessOrQuit(manager.Read(result));
    VerifyOrQuit(memcmp(result.FindTlv(ot::MeshCoP::Tlv::kNetworkKey)->GetValue(), networkKey, sizeof(networkKey)) ==
                 0);

    // Change PSKc independently, then rotate both keys back to the other slots.
    pskc[0] = 4;
    SuccessOrQuit(dataset.WriteTlv(ot::MeshCoP::Tlv::kPskc, pskc, sizeof(pskc)));
    manager.SaveLocal(dataset);
    VerifyOrQuit(gTestCryptoKeys.count(netB) == 1 && gTestCryptoKeys.count(pskA) == 0 &&
                 gTestCryptoKeys.count(pskB) == 1);
    networkKey[0] = 5;
    pskc[0]       = 6;
    SuccessOrQuit(dataset.WriteTlv(ot::MeshCoP::Tlv::kNetworkKey, networkKey, sizeof(networkKey)));
    SuccessOrQuit(dataset.WriteTlv(ot::MeshCoP::Tlv::kPskc, pskc, sizeof(pskc)));
    manager.SaveLocal(dataset);
    VerifyOrQuit(gTestCryptoKeys.count(netA) == 1 && gTestCryptoKeys.count(netB) == 0 &&
                 gTestCryptoKeys.count(pskA) == 1 && gTestCryptoKeys.count(pskB) == 0);

    // A failed read of the referenced key causes replacement in the other slot.
    gTestCryptoFailExport = netA;
    manager.SaveLocal(dataset);
    gTestCryptoFailExport = 0;
    VerifyOrQuit(gTestCryptoKeys.count(netA) == 0 && gTestCryptoKeys.count(netB) == 1);

    manager.Clear();
    VerifyOrQuit(gTestCryptoKeys.count(netB) == 0 && gTestCryptoKeys.count(pskA) == 0);
    VerifyOrQuit(manager.Read(result) == kErrorNotFound);
    testFreeInstance(instance);
}

static void TestStoredDatasetRecovery(void)
{
    using namespace ot;
    using namespace ot::MeshCoP;

    gTestCryptoKeys.clear();
    gTestCryptoFailExport     = 0;
    sCapture                  = false;
    Instance *instance        = testInitInstance();
    using KeyRefManager       = Crypto::Storage::KeyRefManager;
    auto      &refs           = instance->Get<KeyRefManager>();
    const auto netA           = refs.KeyRefFor(KeyRefManager::kActiveDatasetNetworkKey);
    const auto netB           = refs.KeyRefFor(KeyRefManager::kActiveDatasetNetworkKeyB);
    const auto pskA           = refs.KeyRefFor(KeyRefManager::kActiveDatasetPskc);
    uint8_t    networkKey[16] = {1};
    uint8_t    pskc[16]       = {2};
    Dataset    result;

    // A record created before initialization can select different slots for the two keys.
    const uint8_t storedRecord[] = {0xff, 1, 6};
    gTestCryptoKeys[netB]        = std::vector<uint8_t>(networkKey, networkKey + sizeof(networkKey));
    gTestCryptoKeys[pskA]        = std::vector<uint8_t>(pskc, pskc + sizeof(pskc));
    SuccessOrQuit(
        instance->Get<SettingsDriver>().Set(OT_SETTINGS_KEY_ACTIVE_DATASET, storedRecord, sizeof(storedRecord)));
    unsigned int preseedWrites = sFlashWrites;
    instance                   = testResetInstance(instance);
    auto &manager              = instance->Get<ActiveDatasetManager>();
    VerifyOrQuit(sFlashWrites == preseedWrites);
    SuccessOrQuit(manager.Read(result));
    VerifyOrQuit(sFlashWrites == preseedWrites);
    VerifyOrQuit(result.FindTlv(static_cast<ot::MeshCoP::Tlv::Type>(0xff)) == nullptr);
    VerifyOrQuit(memcmp(result.FindTlv(ot::MeshCoP::Tlv::kNetworkKey)->GetValue(), networkKey, sizeof(networkKey)) ==
                 0);
    VerifyOrQuit(memcmp(result.FindTlv(ot::MeshCoP::Tlv::kPskc)->GetValue(), pskc, sizeof(pskc)) == 0);

    // A truncated key must not be restored as a complete Dataset key.
    gTestCryptoKeys[netB].resize(sizeof(networkKey) - 1);
    VerifyOrQuit(manager.Read(result) == kErrorNotFound);
    VerifyOrQuit(result.GetLength() == 0);
    gTestCryptoKeys[netB] = std::vector<uint8_t>(networkKey, networkKey + sizeof(networkKey));

    // A committed new record can coexist with an old key until recovery.
    gTestCryptoKeys[netA] = std::vector<uint8_t>(16, 9);
    SuccessOrQuit(manager.Read(result));
    VerifyOrQuit(gTestCryptoKeys.count(netA) == 1);

    // Keep the old slot until both referenced keys have been restored.
    gTestCryptoFailExport = pskA;
    VerifyOrQuit(manager.Restore() == kErrorNotFound);
    VerifyOrQuit(gTestCryptoKeys.count(netA) == 1);
    gTestCryptoFailExport = 0;

    SuccessOrQuit(manager.Restore());
    VerifyOrQuit(gTestCryptoKeys.count(netA) == 0 && gTestCryptoKeys.count(netB) == 1);
    SuccessOrQuit(manager.Read(result));
    VerifyOrQuit(memcmp(result.FindTlv(ot::MeshCoP::Tlv::kNetworkKey)->GetValue(), networkKey, sizeof(networkKey)) ==
                 0);

    // Before commit, Settings still selects A and must not expose the staged B key.
    manager.Clear();
    const uint8_t oldRecord[] = {0xff, 1, 5};
    gTestCryptoKeys[netA]     = std::vector<uint8_t>(networkKey, networkKey + sizeof(networkKey));
    gTestCryptoKeys[netB]     = std::vector<uint8_t>(16, 9);
    gTestCryptoKeys[pskA]     = std::vector<uint8_t>(pskc, pskc + sizeof(pskc));
    SuccessOrQuit(instance->Get<SettingsDriver>().Set(OT_SETTINGS_KEY_ACTIVE_DATASET, oldRecord, sizeof(oldRecord)));
    SuccessOrQuit(manager.Restore());
    SuccessOrQuit(manager.Read(result));
    VerifyOrQuit(memcmp(result.FindTlv(ot::MeshCoP::Tlv::kNetworkKey)->GetValue(), networkKey, sizeof(networkKey)) ==
                 0);
    VerifyOrQuit(gTestCryptoKeys.count(netA) == 1 && gTestCryptoKeys.count(netB) == 0);

    testFreeInstance(instance);
}

static void TestLegacyDatasetMigration(void)
{
    using namespace ot;
    using namespace ot::MeshCoP;

    gTestCryptoKeys.clear();
    gTestCryptoFailExport     = 0;
    sCapture                  = false;
    Instance *instance        = testInitInstance();
    auto     &manager         = instance->Get<ActiveDatasetManager>();
    using KeyRefManager       = Crypto::Storage::KeyRefManager;
    auto      &refs           = instance->Get<KeyRefManager>();
    const auto netA           = refs.KeyRefFor(KeyRefManager::kActiveDatasetNetworkKey);
    const auto pskA           = refs.KeyRefFor(KeyRefManager::kActiveDatasetPskc);
    uint8_t    networkKey[16] = {1};
    uint8_t    pskc[16]       = {2};
    Dataset    result;

    // Legacy zero placeholders resolve through the existing PSA Slot A keys.
    manager.Clear();
    uint8_t zeros[16] = {};
    Dataset placeholders;
    SuccessOrQuit(placeholders.WriteTlv(ot::MeshCoP::Tlv::kNetworkKey, zeros, sizeof(zeros)));
    SuccessOrQuit(placeholders.WriteTlv(ot::MeshCoP::Tlv::kPskc, zeros, sizeof(zeros)));
    gTestCryptoKeys[netA] = std::vector<uint8_t>(networkKey, networkKey + sizeof(networkKey));
    gTestCryptoKeys[pskA] = std::vector<uint8_t>(pskc, pskc + sizeof(pskc));
    SuccessOrQuit(instance->Get<SettingsDriver>().Set(OT_SETTINGS_KEY_ACTIVE_DATASET, placeholders.GetBytes(),
                                                      placeholders.GetLength()));

    // Do not migrate incomplete placeholders or partially exported Slot A keys.
    gTestCryptoKeys.erase(pskA);
    unsigned int writes = sFlashWrites;
    VerifyOrQuit(manager.Read(result) == kErrorNotFound);
    VerifyOrQuit(result.GetLength() == 0 && sFlashWrites == writes && gTestCryptoKeys.count(netA) == 1);
    gTestCryptoKeys.erase(netA);
    gTestCryptoKeys[pskA] = std::vector<uint8_t>(pskc, pskc + sizeof(pskc));
    VerifyOrQuit(manager.Read(result) == kErrorNotFound);
    VerifyOrQuit(result.GetLength() == 0 && sFlashWrites == writes && gTestCryptoKeys.count(pskA) == 1);
    gTestCryptoKeys[netA] = std::vector<uint8_t>(networkKey, networkKey + sizeof(networkKey) - 1);
    VerifyOrQuit(manager.Read(result) == kErrorNotFound);
    VerifyOrQuit(result.GetLength() == 0 && sFlashWrites == writes);
    gTestCryptoKeys[netA] = std::vector<uint8_t>(networkKey, networkKey + sizeof(networkKey));
    SuccessOrQuit(manager.Read(result));
    VerifyOrQuit(memcmp(result.FindTlv(ot::MeshCoP::Tlv::kNetworkKey)->GetValue(), networkKey, sizeof(networkKey)) ==
                 0);
    VerifyOrQuit(memcmp(result.FindTlv(ot::MeshCoP::Tlv::kPskc)->GetValue(), pskc, sizeof(pskc)) == 0);

    // A literal legacy Dataset, including an all-zero PSKc, migrates on read.
    manager.Clear();
    uint8_t zeroPskc[16] = {};
    Dataset legacy;
    SuccessOrQuit(legacy.WriteTlv(ot::MeshCoP::Tlv::kNetworkKey, networkKey, sizeof(networkKey)));
    SuccessOrQuit(legacy.WriteTlv(ot::MeshCoP::Tlv::kPskc, zeroPskc, sizeof(zeroPskc)));
    SuccessOrQuit(
        instance->Get<SettingsDriver>().Set(OT_SETTINGS_KEY_ACTIVE_DATASET, legacy.GetBytes(), legacy.GetLength()));
    SuccessOrQuit(manager.Read(result));
    VerifyOrQuit(memcmp(result.FindTlv(ot::MeshCoP::Tlv::kNetworkKey)->GetValue(), networkKey, sizeof(networkKey)) ==
                 0);
    VerifyOrQuit(memcmp(result.FindTlv(ot::MeshCoP::Tlv::kPskc)->GetValue(), zeroPskc, sizeof(zeroPskc)) == 0);

    // All-zero literal keys remain valid when neither Slot A key exists.
    manager.Clear();
    SuccessOrQuit(instance->Get<SettingsDriver>().Set(OT_SETTINGS_KEY_ACTIVE_DATASET, placeholders.GetBytes(),
                                                      placeholders.GetLength()));
    SuccessOrQuit(manager.Read(result));
    VerifyOrQuit(memcmp(result.FindTlv(ot::MeshCoP::Tlv::kNetworkKey)->GetValue(), zeros, sizeof(zeros)) == 0);
    VerifyOrQuit(memcmp(result.FindTlv(ot::MeshCoP::Tlv::kPskc)->GetValue(), zeros, sizeof(zeros)) == 0);

    // An oversized legacy key is rejected before it can be compared or saved.
    manager.Clear();
    Dataset oversized;
    uint8_t oversizedKey[17] = {};
    SuccessOrQuit(oversized.WriteTlv(ot::MeshCoP::Tlv::kNetworkKey, oversizedKey, sizeof(oversizedKey)));
    SuccessOrQuit(instance->Get<SettingsDriver>().Set(OT_SETTINGS_KEY_ACTIVE_DATASET, oversized.GetBytes(),
                                                      oversized.GetLength()));
    writes          = sFlashWrites;
    auto keysBefore = gTestCryptoKeys;
    VerifyOrQuit(manager.Read(result) == kErrorNotFound);
    VerifyOrQuit(result.GetLength() == 0 && sFlashWrites == writes && gTestCryptoKeys == keysBefore);

    testFreeInstance(instance);
}

static void TestInvalidRecords(void)
{
    using namespace ot;
    using namespace ot::MeshCoP;

    gTestCryptoKeys.clear();
    gTestCryptoFailExport = 0;
    sCapture              = false;
    Instance *instance    = testInitInstance();
    auto     &manager     = instance->Get<ActiveDatasetManager>();
    using KeyRefManager   = Crypto::Storage::KeyRefManager;
    auto      &refs       = instance->Get<KeyRefManager>();
    const auto netA       = refs.KeyRefFor(KeyRefManager::kActiveDatasetNetworkKey);
    const auto pskA       = refs.KeyRefFor(KeyRefManager::kActiveDatasetPskc);
    uint8_t    pskc[16]   = {2};
    Dataset    result;

    const uint8_t storedRecord[]    = {0xff, 1, 6};
    gTestCryptoKeys[netA]           = std::vector<uint8_t>(16, 7);
    auto          keysBeforeInvalid = gTestCryptoKeys;
    const uint8_t invalidRecord[]   = {0xff, 1, 3};
    SuccessOrQuit(
        instance->Get<SettingsDriver>().Set(OT_SETTINGS_KEY_ACTIVE_DATASET, invalidRecord, sizeof(invalidRecord)));
    VerifyOrQuit(manager.Read(result) == kErrorNotFound);
    VerifyOrQuit(result.GetLength() == 0 && gTestCryptoKeys == keysBeforeInvalid);

    const uint8_t invalidLength[] = {0xff, 2, 1, 1};
    const uint8_t invalidBits[]   = {0xff, 1, 0x10};
    SuccessOrQuit(
        instance->Get<SettingsDriver>().Set(OT_SETTINGS_KEY_ACTIVE_DATASET, invalidLength, sizeof(invalidLength)));
    VerifyOrQuit(manager.Read(result) == kErrorNotFound);
    VerifyOrQuit(result.GetLength() == 0 && gTestCryptoKeys == keysBeforeInvalid);
    SuccessOrQuit(
        instance->Get<SettingsDriver>().Set(OT_SETTINGS_KEY_ACTIVE_DATASET, invalidBits, sizeof(invalidBits)));
    VerifyOrQuit(manager.Read(result) == kErrorNotFound);
    VerifyOrQuit(result.GetLength() == 0 && gTestCryptoKeys == keysBeforeInvalid);
    manager.Clear();
    gTestCryptoKeys[pskA] = std::vector<uint8_t>(pskc, pskc + sizeof(pskc));
    SuccessOrQuit(
        instance->Get<SettingsDriver>().Set(OT_SETTINGS_KEY_ACTIVE_DATASET, storedRecord, sizeof(storedRecord)));
    VerifyOrQuit(manager.Read(result) == kErrorNotFound);
    VerifyOrQuit(result.GetLength() == 0 && gTestCryptoKeys.count(pskA) == 1);
    manager.Clear();
    unsigned int writes = sFlashWrites;
    manager.Clear();
    VerifyOrQuit(sFlashWrites == writes);
    VerifyOrQuit(manager.Read(result) == kErrorNotFound);

    testFreeInstance(instance);
}

static void TestInterruptedUpdate(void)
{
    using namespace ot;
    using namespace ot::MeshCoP;

    gTestCryptoKeys.clear();
    gTestCryptoFailExport = 0;
    sCapture              = false;
    Instance *instance    = testInitInstance();
    auto     &manager     = instance->Get<ActiveDatasetManager>();
    Dataset   result;

    // Capture each key and flash mutation during a two-key update. Reboot from
    // each captured storage state and check that both keys belong to one version.
    manager.Clear();
    Dataset beforeUpdate;
    Dataset afterUpdate;
    uint8_t oldNetwork[16] = {0x11};
    uint8_t oldPskc[16]    = {0x22};
    uint8_t newNetwork[16] = {0x33};
    uint8_t newPskc[16]    = {0x44};
    SuccessOrQuit(beforeUpdate.WriteTlv(ot::MeshCoP::Tlv::kNetworkKey, oldNetwork, sizeof(oldNetwork)));
    SuccessOrQuit(beforeUpdate.WriteTlv(ot::MeshCoP::Tlv::kPskc, oldPskc, sizeof(oldPskc)));
    SuccessOrQuit(afterUpdate.WriteTlv(ot::MeshCoP::Tlv::kNetworkKey, newNetwork, sizeof(newNetwork)));
    SuccessOrQuit(afterUpdate.WriteTlv(ot::MeshCoP::Tlv::kPskc, newPskc, sizeof(newPskc)));
    manager.SaveLocal(beforeUpdate);
    sSnapshots.clear();
    sCapture = true;
    manager.SaveLocal(afterUpdate);
    sCapture = false;
    VerifyOrQuit(sSnapshots.size() >= 6);
    bool sawOld = false;
    bool sawNew = false;
    for (const Snapshot &snapshot : sSnapshots)
    {
        memcpy(GetFlash(), snapshot.mFlash.data(), snapshot.mFlash.size());
        gTestCryptoKeys = snapshot.mKeys;
        instance        = testResetInstance(instance);
        SuccessOrQuit(instance->Get<ActiveDatasetManager>().Read(result));
        const uint8_t *readNetwork = result.FindTlv(ot::MeshCoP::Tlv::kNetworkKey)->GetValue();
        const uint8_t *readPskc    = result.FindTlv(ot::MeshCoP::Tlv::kPskc)->GetValue();
        if (memcmp(readNetwork, oldNetwork, sizeof(oldNetwork)) == 0)
        {
            VerifyOrQuit(memcmp(readPskc, oldPskc, sizeof(oldPskc)) == 0);
            VerifyOrQuit(!sawNew);
            sawOld = true;
        }
        else
        {
            VerifyOrQuit(memcmp(readNetwork, newNetwork, sizeof(newNetwork)) == 0);
            VerifyOrQuit(memcmp(readPskc, newPskc, sizeof(newPskc)) == 0);
            sawNew = true;
        }
    }
    VerifyOrQuit(sawOld && sawNew);

    testFreeInstance(instance);
}

static void TestClearDatasets(void)
{
    using namespace ot;
    using namespace ot::MeshCoP;

    gTestCryptoKeys.clear();
    gTestCryptoFailExport     = 0;
    sCapture                  = false;
    Instance *instance        = testInitInstance();
    auto     &manager         = instance->Get<ActiveDatasetManager>();
    using KeyRefManager       = Crypto::Storage::KeyRefManager;
    auto      &refs           = instance->Get<KeyRefManager>();
    const auto netA           = refs.KeyRefFor(KeyRefManager::kActiveDatasetNetworkKey);
    const auto netB           = refs.KeyRefFor(KeyRefManager::kActiveDatasetNetworkKeyB);
    const auto pskA           = refs.KeyRefFor(KeyRefManager::kActiveDatasetPskc);
    const auto pskB           = refs.KeyRefFor(KeyRefManager::kActiveDatasetPskcB);
    uint8_t    networkKey[16] = {1};
    uint8_t    pskc[16]       = {2};
    Dataset    dataset;
    Dataset    result;

    SuccessOrQuit(dataset.WriteTlv(ot::MeshCoP::Tlv::kNetworkKey, networkKey, sizeof(networkKey)));
    SuccessOrQuit(dataset.WriteTlv(ot::MeshCoP::Tlv::kPskc, pskc, sizeof(pskc)));
    // Pending Dataset uses its own Settings entry and key references.
    auto      &pending     = instance->Get<PendingDatasetManager>();
    const auto pendingNet  = refs.KeyRefFor(KeyRefManager::kPendingDatasetNetworkKey);
    const auto pendingPsk  = refs.KeyRefFor(KeyRefManager::kPendingDatasetPskc);
    const auto pendingNetB = refs.KeyRefFor(KeyRefManager::kPendingDatasetNetworkKeyB);
    const auto pendingPskB = refs.KeyRefFor(KeyRefManager::kPendingDatasetPskcB);
    manager.SaveLocal(dataset);
    pending.SaveLocal(dataset);
    VerifyOrQuit(gTestCryptoKeys.count(pendingNet) == 1 && gTestCryptoKeys.count(pendingPsk) == 1);
    SuccessOrQuit(pending.Read(result));
    VerifyOrQuit(memcmp(result.FindTlv(ot::MeshCoP::Tlv::kNetworkKey)->GetValue(), networkKey, sizeof(networkKey)) ==
                 0);

    // A failed delete must leave the keys referenced by the stored Dataset intact.
    sDropFlashWrites = true;
    pending.Clear();
    sDropFlashWrites = false;
    SuccessOrQuit(pending.Read(result));

    gTestCryptoKeys[pendingNetB] = std::vector<uint8_t>(16, 7);
    gTestCryptoKeys[pendingPskB] = std::vector<uint8_t>(16, 8);
    pending.Clear();
    VerifyOrQuit(gTestCryptoKeys.count(pendingNet) == 0 && gTestCryptoKeys.count(pendingPsk) == 0 &&
                 gTestCryptoKeys.count(pendingNetB) == 0 && gTestCryptoKeys.count(pendingPskB) == 0);
    SuccessOrQuit(manager.Read(result));

    // A reset after deleting the record can leave an unreferenced key.
    gTestCryptoKeys[pendingNetB] = std::vector<uint8_t>(16, 7);
    pending.Clear();
    VerifyOrQuit(gTestCryptoKeys.count(pendingNetB) == 0);
    VerifyOrQuit(pending.Read(result) == kErrorNotFound);
    pending.SaveLocal(dataset);
    gTestCryptoKeys[netA] = std::vector<uint8_t>(16, 1);
    gTestCryptoKeys[netB] = std::vector<uint8_t>(16, 2);
    gTestCryptoKeys[pskA] = std::vector<uint8_t>(16, 3);
    gTestCryptoKeys[pskB] = std::vector<uint8_t>(16, 4);
    manager.Clear();
    VerifyOrQuit(gTestCryptoKeys.count(netA) == 0 && gTestCryptoKeys.count(netB) == 0 &&
                 gTestCryptoKeys.count(pskA) == 0 && gTestCryptoKeys.count(pskB) == 0);
    SuccessOrQuit(pending.Read(result));

    testFreeInstance(instance);
}

#endif // OT_TEST_USE_MOCK_KEY_STORAGE
#endif // OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE && OPENTHREAD_CONFIG_PLATFORM_FLASH_API_ENABLE

int main(void)
{
#if OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE && OPENTHREAD_CONFIG_PLATFORM_FLASH_API_ENABLE
    TestSaveAndReadDataset();
#if OT_TEST_USE_MOCK_KEY_STORAGE
    gTestCryptoChangeCallback = Capture;
    TestReuseUnchangedKeys();
    TestKeySlotRotation();
    TestStoredDatasetRecovery();
    TestLegacyDatasetMigration();
    TestInvalidRecords();
    TestInterruptedUpdate();
    TestClearDatasets();
#endif
#endif
    return 0;
}
