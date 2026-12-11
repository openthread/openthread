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

#include "nexus_radio_model.hpp"

#include <cmath>

#include "nexus_node.hpp"
#include "common/code_utils.hpp"
#include "common/num_utils.hpp"

namespace ot {
namespace Nexus {

int16_t RadioModel::CalculateRssi(const Node &aTxNode, const Node &aRxNode)
{
    // Simple path loss model:
    // RSSI = TxPower - PathLoss
    // PathLoss = kPathLossExponent * log10(distance) + kPathLossConstant

    int16_t rssi        = kRssiOutOfRange;
    double  dx          = static_cast<double>(aTxNode.GetPositionX()) - static_cast<double>(aRxNode.GetPositionX());
    double  dy          = static_cast<double>(aTxNode.GetPositionY()) - static_cast<double>(aRxNode.GetPositionY());
    double  dz          = static_cast<double>(aTxNode.GetPositionZ()) - static_cast<double>(aRxNode.GetPositionZ());
    double  rawDistance = std::hypot(dx, dy, dz);
    double  radioRange  = static_cast<double>(aTxNode.GetRadioRange());
    double  distance;
    double  rssiDbm;

    VerifyOrExit(std::isfinite(rawDistance));

    if (std::isfinite(radioRange) && (radioRange > 0.0))
    {
        VerifyOrExit(rawDistance <= radioRange);
    }

    distance = Max(rawDistance, 1.0);
    rssiDbm  = aTxNode.mRadio.mTxPower - (kPathLossConstant + kPathLossExponent * std::log10(distance));

    VerifyOrExit(std::isfinite(rssiDbm));
    rssi = static_cast<int16_t>(std::round(rssiDbm));

exit:
    return rssi;
}

bool RadioModel::ShouldDropPacket(int16_t aRssi) { return aRssi < Radio::kRadioSensitivity; }

double RadioModel::GetMaxReachableDistance(const Node &aTxNode)
{
    static constexpr double kDistanceMargin = 1.0;

    double maxDistance = -1.0;
    double radioRange  = static_cast<double>(aTxNode.GetRadioRange());

    if (kPathLossExponent > 0.0)
    {
        // Account for `std::round()` in `CalculateRssi()`: values above `kRadioSensitivity - 0.5` round up.
        double exponent = (static_cast<double>(aTxNode.mRadio.mTxPower) -
                           (static_cast<double>(Radio::kRadioSensitivity) - 0.5) - kPathLossConstant) /
                          kPathLossExponent;
        double pathLossDistance = std::pow(10.0, exponent);

        if (std::isfinite(pathLossDistance))
        {
            maxDistance = pathLossDistance;
        }
    }

    if (std::isfinite(radioRange) && (radioRange > 0.0))
    {
        maxDistance = (maxDistance < 0.0) ? radioRange : Min(maxDistance, radioRange);
    }

    if (maxDistance >= 0.0)
    {
        maxDistance += kDistanceMargin;

        if (!std::isfinite(maxDistance))
        {
            maxDistance = -1.0;
        }
    }

    return maxDistance;
}

} // namespace Nexus
} // namespace ot
