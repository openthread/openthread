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
 *   This file defines the PSA Internal Trusted Storage (ITS) API implemented by the example native ITS backends and
 *   used by the PSA Crypto core to store persistent keys.
 */

#ifndef PSA_INTERNAL_TRUSTED_STORAGE_H_
#define PSA_INTERNAL_TRUSTED_STORAGE_H_

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#include "psa/error.h"

/**
 * Represents the flags of an ITS entry, specified when the entry is created.
 */
typedef uint32_t psa_storage_create_flags_t;

/**
 * Represents the unique identifier (UID) of an ITS entry. The value 0 is reserved and is not a valid UID.
 */
typedef uint64_t psa_storage_uid_t;

/**
 * Indicates no flags.
 */
#define PSA_STORAGE_FLAG_NONE 0

/**
 * Indicates that the entry cannot be modified or removed once it has been created.
 */
#define PSA_STORAGE_FLAG_WRITE_ONCE (1 << 0)

/**
 * Represents the metadata of an ITS entry.
 */
struct psa_storage_info_t
{
    uint32_t                   size;  ///< The size of the entry data (in bytes).
    psa_storage_create_flags_t flags; ///< The flags of the entry.
};

/**
 * Creates a new ITS entry or replaces the data of an existing one.
 *
 * @param[in] aUid          The UID of the entry.
 * @param[in] aDataLength   The length of @p aData (in bytes).
 * @param[in] aData         A pointer to the data to store. Can be NULL if @p aDataLength is zero.
 * @param[in] aCreateFlags  The flags of the entry.
 *
 * @retval PSA_SUCCESS                     The entry was stored.
 * @retval PSA_ERROR_INVALID_ARGUMENT      @p aUid is 0, or @p aData is NULL while @p aDataLength is not zero.
 * @retval PSA_ERROR_NOT_SUPPORTED         @p aCreateFlags contains an unsupported flag.
 * @retval PSA_ERROR_NOT_PERMITTED         The existing entry was created with `PSA_STORAGE_FLAG_WRITE_ONCE`.
 * @retval PSA_ERROR_INSUFFICIENT_STORAGE  There is not enough space to store the entry.
 * @retval PSA_ERROR_STORAGE_FAILURE       The storage failed.
 */
psa_status_t psa_its_set(psa_storage_uid_t          aUid,
                         uint32_t                   aDataLength,
                         const void                *aData,
                         psa_storage_create_flags_t aCreateFlags);

/**
 * Reads data of an ITS entry.
 *
 * Reads up to @p aDataLength bytes, starting at @p aDataOffset, into @p aData.
 *
 * @param[in]  aUid            The UID of the entry.
 * @param[in]  aDataOffset     The offset in the entry data to start reading from.
 * @param[in]  aDataLength     The maximum number of bytes to read (size of @p aData).
 * @param[out] aData           A pointer to a buffer to output the data. Can be NULL if @p aDataLength is zero.
 * @param[out] aDataLengthOut  A pointer to output the number of bytes read.
 *
 * @retval PSA_SUCCESS                 The data was read.
 * @retval PSA_ERROR_INVALID_ARGUMENT  @p aUid is 0, a required pointer is NULL, or @p aDataOffset is beyond the end of
 *                                     the entry data.
 * @retval PSA_ERROR_DOES_NOT_EXIST    No entry exists for @p aUid.
 * @retval PSA_ERROR_DATA_CORRUPT      The entry data is corrupted.
 * @retval PSA_ERROR_STORAGE_FAILURE   The storage failed.
 */
psa_status_t psa_its_get(psa_storage_uid_t aUid,
                         uint32_t          aDataOffset,
                         uint32_t          aDataLength,
                         void             *aData,
                         size_t           *aDataLengthOut);

/**
 * Gets the metadata of an ITS entry.
 *
 * @param[in]  aUid   The UID of the entry.
 * @param[out] aInfo  A pointer to output the metadata.
 *
 * @retval PSA_SUCCESS                 The metadata was retrieved.
 * @retval PSA_ERROR_INVALID_ARGUMENT  @p aUid is 0 or @p aInfo is NULL.
 * @retval PSA_ERROR_DOES_NOT_EXIST    No entry exists for @p aUid.
 * @retval PSA_ERROR_DATA_CORRUPT      The entry data is corrupted.
 * @retval PSA_ERROR_STORAGE_FAILURE   The storage failed.
 */
psa_status_t psa_its_get_info(psa_storage_uid_t aUid, struct psa_storage_info_t *aInfo);

/**
 * Removes an ITS entry.
 *
 * @param[in] aUid  The UID of the entry.
 *
 * @retval PSA_SUCCESS                 The entry was removed.
 * @retval PSA_ERROR_INVALID_ARGUMENT  @p aUid is 0.
 * @retval PSA_ERROR_DOES_NOT_EXIST    No entry exists for @p aUid.
 * @retval PSA_ERROR_NOT_PERMITTED     The entry was created with `PSA_STORAGE_FLAG_WRITE_ONCE`.
 * @retval PSA_ERROR_STORAGE_FAILURE   The storage failed.
 */
psa_status_t psa_its_remove(psa_storage_uid_t aUid);

#ifdef __cplusplus
}
#endif

#endif /* PSA_INTERNAL_TRUSTED_STORAGE_H_ */
