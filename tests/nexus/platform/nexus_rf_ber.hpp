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

#ifndef OT_NEXUS_PLATFORM_NEXUS_RF_BER_HPP_
#define OT_NEXUS_PLATFORM_NEXUS_RF_BER_HPP_

#include "openthread-core-config.h"

#include <stddef.h>

#include "nexus_prng.hpp"

namespace ot {
namespace Nexus {

/**
 * Implements the IEEE 802.15.4-2006 Annex E.4.1.8 O-QPSK 2.4 GHz BER/PER model.
 */
class BerModel
{
public:
    static constexpr size_t kPhyPreambleLenBytes = 4; ///< IEEE 802.15.4 O-QPSK preamble length in bytes.
    static constexpr size_t kPhySfdLenBytes      = 1; ///< Start-of-frame delimiter length in bytes.
    static constexpr size_t kPhyPhrLenBytes      = 1; ///< PHY header length in bytes.
    static constexpr size_t kPhyHeaderLenBytes   = kPhyPreambleLenBytes + kPhySfdLenBytes + kPhyPhrLenBytes;

    static constexpr double kSirMinDb = -10.0; ///< Minimum SIR (dB) below which reception always fails.
    static constexpr double kSirMaxDb = 6.0;   ///< SIR (dB) at or above which reception always succeeds.

    BerModel(void) = delete;

    /**
     * Computes the packet success rate for an IEEE 802.15.4 frame at a given SIR.
     *
     * Excludes the 4-byte preamble and evaluates bit errors across `kPhySfdLenBytes + kPhyPhrLenBytes + aPsduLenBytes`.
     *
     * @param[in] aSirDb         The signal-to-interference-plus-noise ratio in dB.
     * @param[in] aPsduLenBytes  The PSDU length in bytes.
     *
     * @returns The packet success probability in `[0.0, 1.0]`.
     */
    static double ComputePacketSuccessRate(double aSirDb, size_t aPsduLenBytes);

    /**
     * Evaluates whether a frame is received without bit errors at a given SIR.
     *
     * @param[in]     aSirDb         The signal-to-interference-plus-noise ratio in dB.
     * @param[in]     aPsduLenBytes  The PSDU length in bytes.
     * @param[in,out] aRng           The PRNG used for probabilistic frame error evaluation.
     *
     * @retval true   The frame is received cleanly.
     * @retval false  The frame is corrupted.
     */
    static bool EvaluateFrameSuccess(double aSirDb, size_t aPsduLenBytes, Prng &aRng);
};

} // namespace Nexus
} // namespace ot

#endif // OT_NEXUS_PLATFORM_NEXUS_RF_BER_HPP_
