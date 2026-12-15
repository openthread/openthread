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

#include "nexus_rf_ber.hpp"

#include <cmath>

#include "common/array.hpp"
#include "common/code_utils.hpp"
#include "common/num_utils.hpp"

namespace ot {
namespace Nexus {

// Alternating binomial coefficients (-1)^k * C(16, k) for k = 2..16 per IEEE 802.15.4-2006 Annex E.4.1.8.
static constexpr double kBinomialCoeffs[15] = {
    120.0,  -560.0,  1820.0, -4368.0, 8008.0, -11440.0, 12870.0, -11440.0,
    8008.0, -4368.0, 1820.0, -560.0,  120.0,  -16.0,    1.0,
};

double BerModel::ComputePacketSuccessRate(double aSirDb, size_t aPsduLenBytes)
{
    double result = 0.0;

    VerifyOrExit(!std::isnan(aSirDb) && (aSirDb >= kSirMinDb));

    if (aSirDb >= kSirMaxDb)
    {
        result = 1.0;
        ExitNow();
    }

    {
        double berBits =
            (static_cast<double>(kPhySfdLenBytes + kPhyPhrLenBytes) + static_cast<double>(aPsduLenBytes)) * 8.0;
        double snr = std::pow(10.0, aSirDb / 10.0);
        double ber = 0.0;

        for (size_t idx = 0; idx < GetArrayLength(kBinomialCoeffs); idx++)
        {
            double k = static_cast<double>(idx + 2u);

            ber += kBinomialCoeffs[idx] * std::exp(20.0 * snr * ((1.0 / k) - 1.0));
        }

        ber    = Clamp(ber * (8.0 / 15.0) / 16.0, 0.0, 1.0);
        result = std::pow(1.0 - ber, berBits);
    }

exit:
    return result;
}

bool BerModel::EvaluateFrameSuccess(double aSirDb, size_t aPsduLenBytes, Prng &aRng)
{
    bool success = false;

    VerifyOrExit(!std::isnan(aSirDb) && (aSirDb >= kSirMinDb));

    if (aSirDb >= kSirMaxDb)
    {
        success = true;
        ExitNow();
    }

    {
        double pSuccess = ComputePacketSuccessRate(aSirDb, aPsduLenBytes);

        success = (pSuccess >= 1.0) || (aRng.NextUnitDouble() < pSuccess);
    }

exit:
    return success;
}

} // namespace Nexus
} // namespace ot
