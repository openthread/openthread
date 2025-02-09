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
 *   This file implements an example PSA ITS (Internal Trusted Storage) backend storing each entry in a file.
 *
 *   WARNING: This backend is intended for simulation and testing only. It stores the data, including key material,
 *   unencrypted in the file system and does not provide the security properties of a real ITS (e.g. isolation and
 *   secure erasure). Products must provide an ITS implementation backed by a secure storage.
 */

#include "openthread-core-config.h"

#if OPENTHREAD_CONFIG_CRYPTO_LIB == OPENTHREAD_CONFIG_CRYPTO_LIB_PSA

#include "psa/error.h"
#include "psa/internal_trusted_storage.h"

#include "psa_its_file.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "utils/code_utils.h"

/**
 * @def ITS_FILE_PATH_MAX
 *
 * The maximum allowed length (in bytes) for file paths.
 */
#define ITS_FILE_PATH_MAX 256

/**
 * @def ITS_FILE_NAME_FORMAT
 *
 * The format string for building the file path from the directory, the file name prefix and the UID.
 */
#define ITS_FILE_NAME_FORMAT "%s/%suid_%llu.psa_its%s"

/**
 * @def ITS_FILE_TEMP_SUFFIX
 *
 * The suffix of the temporary file used to atomically replace an entry.
 */
#define ITS_FILE_TEMP_SUFFIX ".tmp"

/**
 * @def ITS_FILE_DIR_MODE
 *
 * The mode used when creating the directory.
 */
#define ITS_FILE_DIR_MODE 0700

/**
 * @def ITS_FILE_MODE
 *
 * The mode used when creating ITS files.
 */
#define ITS_FILE_MODE 0600

// Each file starts with a header: magic (8 bytes), flags (4 bytes, little-endian), data length (4 bytes,
// little-endian), followed by the data.
#define ITS_FILE_MAGIC_SIZE 8
#define ITS_FILE_HEADER_SIZE (ITS_FILE_MAGIC_SIZE + sizeof(uint32_t) + sizeof(uint32_t))

static const uint8_t kMagic[ITS_FILE_MAGIC_SIZE] = {'O', 'T', 'P', 'S', 'A', 'I', 'T', 'S'};

static bool sInitialized = false;
static char sDirectory[ITS_FILE_PATH_MAX];
static char sFileNamePrefix[ITS_FILE_PATH_MAX];

static void writeUint32Le(uint8_t *aBuffer, uint32_t aValue)
{
    aBuffer[0] = (uint8_t)(aValue);
    aBuffer[1] = (uint8_t)(aValue >> 8);
    aBuffer[2] = (uint8_t)(aValue >> 16);
    aBuffer[3] = (uint8_t)(aValue >> 24);
}

static uint32_t readUint32Le(const uint8_t *aBuffer)
{
    return (uint32_t)aBuffer[0] | ((uint32_t)aBuffer[1] << 8) | ((uint32_t)aBuffer[2] << 16) |
           ((uint32_t)aBuffer[3] << 24);
}

static bool copyString(char *aDest, size_t aDestSize, const char *aSource)
{
    size_t length = strlen(aSource);
    bool   fits   = (length < aDestSize);

    if (fits)
    {
        memcpy(aDest, aSource, length + 1);
    }

    return fits;
}

static bool buildFilePath(psa_storage_uid_t aUid, const char *aSuffix, char *aPath, size_t aPathSize)
{
    int ret = snprintf(aPath, aPathSize, ITS_FILE_NAME_FORMAT, sDirectory, sFileNamePrefix, (unsigned long long)aUid,
                       aSuffix);

    return (ret >= 0) && ((size_t)ret < aPathSize);
}

bool otPsaItsFileInit(const char *aDirectory, const char *aFileNamePrefix)
{
    struct stat st;
    char        path[ITS_FILE_PATH_MAX];

    sInitialized = false;

    otEXPECT(aDirectory != NULL && aDirectory[0] != '\0' && aFileNamePrefix != NULL);
    otEXPECT(strchr(aFileNamePrefix, '/') == NULL);
    otEXPECT(copyString(sDirectory, sizeof(sDirectory), aDirectory));
    otEXPECT(copyString(sFileNamePrefix, sizeof(sFileNamePrefix), aFileNamePrefix));

    // Reject a directory and prefix for which the longest possible file path would not fit.
    otEXPECT(buildFilePath(UINT64_MAX, ITS_FILE_TEMP_SUFFIX, path, sizeof(path)));

    if (stat(sDirectory, &st) != 0)
    {
        // Ignore the result, another process may have created it in the meantime.
        (void)mkdir(sDirectory, ITS_FILE_DIR_MODE);
        otEXPECT(stat(sDirectory, &st) == 0);
    }

    otEXPECT(S_ISDIR(st.st_mode));

    sInitialized = true;

exit:
    return sInitialized;
}

static bool readAll(int aFd, void *aBuffer, size_t aLength)
{
    uint8_t *buffer = (uint8_t *)aBuffer;

    while (aLength > 0)
    {
        ssize_t ret = read(aFd, buffer, aLength);

        if (ret < 0 && errno == EINTR)
        {
            continue;
        }

        otEXPECT(ret > 0);
        buffer += ret;
        aLength -= (size_t)ret;
    }

exit:
    return (aLength == 0);
}

static bool writeAll(int aFd, const void *aBuffer, size_t aLength)
{
    const uint8_t *buffer = (const uint8_t *)aBuffer;

    while (aLength > 0)
    {
        ssize_t ret = write(aFd, buffer, aLength);

        if (ret < 0 && errno == EINTR)
        {
            continue;
        }

        otEXPECT(ret > 0);
        buffer += ret;
        aLength -= (size_t)ret;
    }

exit:
    return (aLength == 0);
}

/**
 * Opens an existing ITS file and validates its header against the file size.
 *
 * A file which fails the format checks is removed and reported as `PSA_ERROR_DOES_NOT_EXIST`.
 *
 * On success, the file offset is positioned at the start of the data and the caller must close @p aFd.
 */
static psa_status_t openEntry(const char *aPath, int *aFd, psa_storage_create_flags_t *aFlags, uint32_t *aDataLength)
{
    psa_status_t status = PSA_SUCCESS;
    int          fd     = open(aPath, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    uint8_t      header[ITS_FILE_HEADER_SIZE];
    struct stat  st;

    otEXPECT_ACTION(fd >= 0, status = (errno == ENOENT) ? PSA_ERROR_DOES_NOT_EXIST : PSA_ERROR_STORAGE_FAILURE);
    otEXPECT_ACTION(fstat(fd, &st) == 0 && S_ISREG(st.st_mode), status = PSA_ERROR_STORAGE_FAILURE);
    otEXPECT_ACTION(st.st_size >= (off_t)ITS_FILE_HEADER_SIZE, status = PSA_ERROR_DATA_CORRUPT);
    otEXPECT_ACTION(readAll(fd, header, sizeof(header)), status = PSA_ERROR_STORAGE_FAILURE);
    otEXPECT_ACTION(memcmp(header, kMagic, sizeof(kMagic)) == 0, status = PSA_ERROR_DATA_CORRUPT);

    *aFlags      = readUint32Le(&header[ITS_FILE_MAGIC_SIZE]);
    *aDataLength = readUint32Le(&header[ITS_FILE_MAGIC_SIZE + sizeof(uint32_t)]);

    otEXPECT_ACTION((uint64_t)st.st_size == ITS_FILE_HEADER_SIZE + (uint64_t)*aDataLength,
                    status = PSA_ERROR_DATA_CORRUPT);

    *aFd = fd;
    fd   = -1;

exit:
    if (fd >= 0)
    {
        close(fd);
    }

    if (status == PSA_ERROR_DATA_CORRUPT)
    {
        status = (unlink(aPath) == 0) ? PSA_ERROR_DOES_NOT_EXIST : PSA_ERROR_STORAGE_FAILURE;
    }

    return status;
}

static psa_status_t readEntryInfo(const char *aPath, psa_storage_create_flags_t *aFlags, uint32_t *aDataLength)
{
    int          fd;
    psa_status_t status = openEntry(aPath, &fd, aFlags, aDataLength);

    if (status == PSA_SUCCESS)
    {
        close(fd);
    }

    return status;
}

static void syncDirectory(void)
{
    int fd = open(sDirectory, O_RDONLY | O_DIRECTORY | O_CLOEXEC);

    if (fd >= 0)
    {
        (void)fsync(fd);
        close(fd);
    }
}

psa_status_t psa_its_set(psa_storage_uid_t          aUid,
                         uint32_t                   aDataLength,
                         const void                *aData,
                         psa_storage_create_flags_t aCreateFlags)
{
    static const int kTempFileFlags = O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC;

    psa_status_t               status      = PSA_SUCCESS;
    int                        fd          = -1;
    bool                       tempCreated = false;
    char                       path[ITS_FILE_PATH_MAX];
    char                       tempPath[ITS_FILE_PATH_MAX];
    uint8_t                    header[ITS_FILE_HEADER_SIZE];
    psa_storage_create_flags_t oldFlags;
    uint32_t                   oldDataLength;

    otEXPECT_ACTION(sInitialized, status = PSA_ERROR_STORAGE_FAILURE);
    otEXPECT_ACTION(aUid != 0, status = PSA_ERROR_INVALID_ARGUMENT);
    otEXPECT_ACTION(aData != NULL || aDataLength == 0, status = PSA_ERROR_INVALID_ARGUMENT);
    otEXPECT_ACTION((aCreateFlags & ~PSA_STORAGE_FLAG_WRITE_ONCE) == 0, status = PSA_ERROR_NOT_SUPPORTED);
    otEXPECT_ACTION(buildFilePath(aUid, "", path, sizeof(path)), status = PSA_ERROR_STORAGE_FAILURE);
    otEXPECT_ACTION(buildFilePath(aUid, ITS_FILE_TEMP_SUFFIX, tempPath, sizeof(tempPath)),
                    status = PSA_ERROR_STORAGE_FAILURE);

    status = readEntryInfo(path, &oldFlags, &oldDataLength);

    if (status == PSA_SUCCESS)
    {
        otEXPECT_ACTION(!(oldFlags & PSA_STORAGE_FLAG_WRITE_ONCE), status = PSA_ERROR_NOT_PERMITTED);
    }
    else
    {
        otEXPECT(status == PSA_ERROR_DOES_NOT_EXIST);
        status = PSA_SUCCESS;
    }

    // Write the new content to a temporary file and rename it, so that an existing entry is replaced atomically.
    // The temporary file is created exclusively and without following symbolic links. A stale temporary file (e.g.
    // left over by a crash) is removed first; `unlink()` removes a symbolic link itself, not its target.
    fd = open(tempPath, kTempFileFlags, ITS_FILE_MODE);

    if (fd < 0 && errno == EEXIST && unlink(tempPath) == 0)
    {
        fd = open(tempPath, kTempFileFlags, ITS_FILE_MODE);
    }

    otEXPECT_ACTION(fd >= 0, status = PSA_ERROR_STORAGE_FAILURE);
    tempCreated = true;

    memcpy(header, kMagic, sizeof(kMagic));
    writeUint32Le(&header[ITS_FILE_MAGIC_SIZE], aCreateFlags);
    writeUint32Le(&header[ITS_FILE_MAGIC_SIZE + sizeof(uint32_t)], aDataLength);

    otEXPECT_ACTION(writeAll(fd, header, sizeof(header)), status = PSA_ERROR_INSUFFICIENT_STORAGE);
    otEXPECT_ACTION(writeAll(fd, aData, aDataLength), status = PSA_ERROR_INSUFFICIENT_STORAGE);
    otEXPECT_ACTION(fsync(fd) == 0, status = PSA_ERROR_STORAGE_FAILURE);

    status = (close(fd) == 0) ? PSA_SUCCESS : PSA_ERROR_STORAGE_FAILURE;
    fd     = -1;
    otEXPECT(status == PSA_SUCCESS);

    otEXPECT_ACTION(rename(tempPath, path) == 0, status = PSA_ERROR_STORAGE_FAILURE);
    tempCreated = false;

    syncDirectory();

exit:
    if (fd >= 0)
    {
        close(fd);
    }

    if (tempCreated)
    {
        (void)unlink(tempPath);
    }

    return status;
}

psa_status_t psa_its_get(psa_storage_uid_t aUid,
                         uint32_t          aDataOffset,
                         uint32_t          aDataLength,
                         void             *aData,
                         size_t           *aDataLengthOut)
{
    psa_status_t               status = PSA_SUCCESS;
    int                        fd     = -1;
    char                       path[ITS_FILE_PATH_MAX];
    psa_storage_create_flags_t flags;
    uint32_t                   totalLength;
    size_t                     toCopy;

    otEXPECT_ACTION(sInitialized, status = PSA_ERROR_STORAGE_FAILURE);
    otEXPECT_ACTION(aUid != 0, status = PSA_ERROR_INVALID_ARGUMENT);
    otEXPECT_ACTION(aDataLengthOut != NULL, status = PSA_ERROR_INVALID_ARGUMENT);
    otEXPECT_ACTION(aData != NULL || aDataLength == 0, status = PSA_ERROR_INVALID_ARGUMENT);
    otEXPECT_ACTION(buildFilePath(aUid, "", path, sizeof(path)), status = PSA_ERROR_STORAGE_FAILURE);
    otEXPECT((status = openEntry(path, &fd, &flags, &totalLength)) == PSA_SUCCESS);
    otEXPECT_ACTION(aDataOffset <= totalLength, status = PSA_ERROR_INVALID_ARGUMENT);

    toCopy = totalLength - aDataOffset;

    if (toCopy > aDataLength)
    {
        toCopy = aDataLength;
    }

    if (toCopy > 0)
    {
        if (aDataOffset > 0)
        {
            otEXPECT_ACTION(lseek(fd, (off_t)aDataOffset, SEEK_CUR) >= 0, status = PSA_ERROR_STORAGE_FAILURE);
        }

        otEXPECT_ACTION(readAll(fd, aData, toCopy), status = PSA_ERROR_STORAGE_FAILURE);
    }

    *aDataLengthOut = toCopy;

exit:
    if (fd >= 0)
    {
        close(fd);
    }

    return status;
}

psa_status_t psa_its_get_info(psa_storage_uid_t aUid, struct psa_storage_info_t *aInfo)
{
    psa_status_t               status = PSA_SUCCESS;
    char                       path[ITS_FILE_PATH_MAX];
    psa_storage_create_flags_t flags;
    uint32_t                   totalLength;

    otEXPECT_ACTION(sInitialized, status = PSA_ERROR_STORAGE_FAILURE);
    otEXPECT_ACTION(aUid != 0, status = PSA_ERROR_INVALID_ARGUMENT);
    otEXPECT_ACTION(aInfo != NULL, status = PSA_ERROR_INVALID_ARGUMENT);
    otEXPECT_ACTION(buildFilePath(aUid, "", path, sizeof(path)), status = PSA_ERROR_STORAGE_FAILURE);
    otEXPECT((status = readEntryInfo(path, &flags, &totalLength)) == PSA_SUCCESS);

    aInfo->size  = totalLength;
    aInfo->flags = flags;

exit:
    return status;
}

psa_status_t psa_its_remove(psa_storage_uid_t aUid)
{
    psa_status_t               status = PSA_SUCCESS;
    char                       path[ITS_FILE_PATH_MAX];
    psa_storage_create_flags_t flags;
    uint32_t                   totalLength;

    otEXPECT_ACTION(sInitialized, status = PSA_ERROR_STORAGE_FAILURE);
    otEXPECT_ACTION(aUid != 0, status = PSA_ERROR_INVALID_ARGUMENT);
    otEXPECT_ACTION(buildFilePath(aUid, "", path, sizeof(path)), status = PSA_ERROR_STORAGE_FAILURE);

    otEXPECT((status = readEntryInfo(path, &flags, &totalLength)) == PSA_SUCCESS);
    otEXPECT_ACTION(!(flags & PSA_STORAGE_FLAG_WRITE_ONCE), status = PSA_ERROR_NOT_PERMITTED);
    otEXPECT_ACTION(unlink(path) == 0, status = PSA_ERROR_STORAGE_FAILURE);

    syncDirectory();

exit:
    return status;
}

#endif // OPENTHREAD_CONFIG_CRYPTO_LIB == OPENTHREAD_CONFIG_CRYPTO_LIB_PSA
