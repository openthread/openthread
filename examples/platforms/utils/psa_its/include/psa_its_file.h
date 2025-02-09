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
 *   This file defines the configuration API of the example file based PSA ITS backend.
 */

#ifndef OT_PLATFORM_UTILS_PSA_ITS_FILE_H_
#define OT_PLATFORM_UTILS_PSA_ITS_FILE_H_

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Initializes the file based PSA ITS backend.
 *
 * Must be called before the first PSA ITS operation (i.e. before PSA Crypto is initialized). Until it succeeds, all
 * PSA ITS operations fail.
 *
 * @param[in] aDirectory       The directory to store the ITS files in. Created with mode 0700 if it does not exist.
 * @param[in] aFileNamePrefix  The prefix of the ITS file names, which keeps the files of multiple instances (e.g.
 *                             simulated nodes) sharing @p aDirectory apart. Must not contain '/'.
 *
 * @retval true   Successfully initialized.
 * @retval false  Invalid arguments, the resulting file paths would be too long, or @p aDirectory could not be created
 *                or is not a directory.
 */
bool otPsaItsFileInit(const char *aDirectory, const char *aFileNamePrefix);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // OT_PLATFORM_UTILS_PSA_ITS_FILE_H_
