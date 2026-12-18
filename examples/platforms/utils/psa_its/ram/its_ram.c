/*
 *    Copyright (c) 2026, The OpenThread Authors.
 *    All rights reserved.
 *
 *    Redistribution and use in source and binary forms, with or without
 *    modification, are permitted provided that the following conditions are met:
 *    1. Redistributions of source code must retain the above copyright
 *       notice, this list of conditions and the following disclaimer.
 *    2. Redistributions in binary form must reproduce the above copyright
 *       notice, this list of conditions and the following disclaimer in the
 *       documentation and/or other materials provided with the distribution.
 *    3. Neither the name of the copyright holder nor the
 *       names of its contributors may be used to endorse or promote products
 *       derived from this software without specific prior written permission.
 *
 *    THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
 *    ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
 *    WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 *    DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY
 *    DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
 *    (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
 *    LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND
 *    ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 *    (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
 *    SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

/**
 * @file
 *   This file implements an example PSA ITS (Internal Trusted Storage) backend storing entries in RAM.
 *
 *   All data is stored in memory and is not persisted after process termination.
 *
 *   WARNING: This backend is intended for testing only. It does not provide the security properties of a real ITS
 *   (e.g. isolation). Products must provide an ITS implementation backed by a secure storage.
 */

#include "openthread-core-config.h"

#if OPENTHREAD_CONFIG_CRYPTO_LIB == OPENTHREAD_CONFIG_CRYPTO_LIB_PSA

#include "psa/error.h"
#include "psa/internal_trusted_storage.h"

#include "psa_its_ram.h"

#include <stdbool.h>
#include <string.h>

#include "utils/code_utils.h"

/**
 * @def RAM_ITS_MAX_ENTRIES
 *
 * The maximum number of PSA ITS entries that can be stored in RAM.
 */
#ifndef RAM_ITS_MAX_ENTRIES
#define RAM_ITS_MAX_ENTRIES 64
#endif

/**
 * @def RAM_ITS_MAX_DATA_SIZE
 *
 * The maximum size (in bytes) of data that can be stored for each entry.
 */
#define RAM_ITS_MAX_DATA_SIZE 128

typedef struct RamItsEntry
{
    bool                       mInUse;
    psa_storage_uid_t          mUid;
    psa_storage_create_flags_t mFlags;
    uint32_t                   mDataLength;
    uint8_t                    mData[RAM_ITS_MAX_DATA_SIZE];
} RamItsEntry;

static RamItsEntry sEntries[RAM_ITS_MAX_ENTRIES];

void otPsaItsRamReset(void) { memset(sEntries, 0, sizeof(sEntries)); }

static RamItsEntry *findEntry(psa_storage_uid_t aUid)
{
    RamItsEntry *entry = NULL;

    for (size_t i = 0; i < RAM_ITS_MAX_ENTRIES; i++)
    {
        if (sEntries[i].mInUse && (sEntries[i].mUid == aUid))
        {
            entry = &sEntries[i];
            break;
        }
    }

    return entry;
}

static RamItsEntry *findFreeEntry(void)
{
    RamItsEntry *entry = NULL;

    for (size_t i = 0; i < RAM_ITS_MAX_ENTRIES; i++)
    {
        if (!sEntries[i].mInUse)
        {
            entry = &sEntries[i];
            break;
        }
    }

    return entry;
}

psa_status_t psa_its_set(psa_storage_uid_t          aUid,
                         uint32_t                   aDataLength,
                         const void                *aData,
                         psa_storage_create_flags_t aCreateFlags)
{
    psa_status_t status = PSA_SUCCESS;
    RamItsEntry *entry;

    otEXPECT_ACTION(aUid != 0, status = PSA_ERROR_INVALID_ARGUMENT);
    otEXPECT_ACTION(aData != NULL || aDataLength == 0, status = PSA_ERROR_INVALID_ARGUMENT);
    otEXPECT_ACTION((aCreateFlags & ~PSA_STORAGE_FLAG_WRITE_ONCE) == 0, status = PSA_ERROR_NOT_SUPPORTED);
    otEXPECT_ACTION(aDataLength <= RAM_ITS_MAX_DATA_SIZE, status = PSA_ERROR_INSUFFICIENT_STORAGE);

    entry = findEntry(aUid);

    if (entry != NULL)
    {
        otEXPECT_ACTION(!(entry->mFlags & PSA_STORAGE_FLAG_WRITE_ONCE), status = PSA_ERROR_NOT_PERMITTED);
    }
    else
    {
        entry = findFreeEntry();
        otEXPECT_ACTION(entry != NULL, status = PSA_ERROR_INSUFFICIENT_STORAGE);

        entry->mInUse = true;
        entry->mUid   = aUid;
    }

    entry->mFlags      = aCreateFlags;
    entry->mDataLength = aDataLength;

    // Clear the whole buffer so that no bytes of a previous (longer) value remain.
    memset(entry->mData, 0, sizeof(entry->mData));

    if (aDataLength > 0)
    {
        memcpy(entry->mData, aData, aDataLength);
    }

exit:
    return status;
}

psa_status_t psa_its_get(psa_storage_uid_t aUid,
                         uint32_t          aDataOffset,
                         uint32_t          aDataLength,
                         void             *aData,
                         size_t           *aDataLengthOut)
{
    psa_status_t status = PSA_SUCCESS;
    RamItsEntry *entry;
    size_t       toCopy;

    otEXPECT_ACTION(aUid != 0, status = PSA_ERROR_INVALID_ARGUMENT);
    otEXPECT_ACTION(aDataLengthOut != NULL, status = PSA_ERROR_INVALID_ARGUMENT);
    otEXPECT_ACTION(aData != NULL || aDataLength == 0, status = PSA_ERROR_INVALID_ARGUMENT);

    entry = findEntry(aUid);
    otEXPECT_ACTION(entry != NULL, status = PSA_ERROR_DOES_NOT_EXIST);
    otEXPECT_ACTION(aDataOffset <= entry->mDataLength, status = PSA_ERROR_INVALID_ARGUMENT);

    toCopy = entry->mDataLength - aDataOffset;

    if (toCopy > aDataLength)
    {
        toCopy = aDataLength;
    }

    if (toCopy > 0)
    {
        memcpy(aData, &entry->mData[aDataOffset], toCopy);
    }

    *aDataLengthOut = toCopy;

exit:
    return status;
}

psa_status_t psa_its_get_info(psa_storage_uid_t aUid, struct psa_storage_info_t *aInfo)
{
    psa_status_t status = PSA_SUCCESS;
    RamItsEntry *entry;

    otEXPECT_ACTION(aUid != 0, status = PSA_ERROR_INVALID_ARGUMENT);
    otEXPECT_ACTION(aInfo != NULL, status = PSA_ERROR_INVALID_ARGUMENT);

    entry = findEntry(aUid);
    otEXPECT_ACTION(entry != NULL, status = PSA_ERROR_DOES_NOT_EXIST);

    aInfo->size  = entry->mDataLength;
    aInfo->flags = entry->mFlags;

exit:
    return status;
}

psa_status_t psa_its_remove(psa_storage_uid_t aUid)
{
    psa_status_t status = PSA_SUCCESS;
    RamItsEntry *entry;

    otEXPECT_ACTION(aUid != 0, status = PSA_ERROR_INVALID_ARGUMENT);
    entry = findEntry(aUid);
    otEXPECT_ACTION(entry != NULL, status = PSA_ERROR_DOES_NOT_EXIST);
    otEXPECT_ACTION(!(entry->mFlags & PSA_STORAGE_FLAG_WRITE_ONCE), status = PSA_ERROR_NOT_PERMITTED);

    memset(entry, 0, sizeof(*entry));

exit:
    return status;
}

#endif // OPENTHREAD_CONFIG_CRYPTO_LIB == OPENTHREAD_CONFIG_CRYPTO_LIB_PSA
