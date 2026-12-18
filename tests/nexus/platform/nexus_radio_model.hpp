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

#ifndef OT_NEXUS_PLATFORM_NEXUS_RADIO_MODEL_HPP_
#define OT_NEXUS_PLATFORM_NEXUS_RADIO_MODEL_HPP_

#include "openthread-core-config.h"

#include <map>
#include <set>

#include <stddef.h>
#include <stdint.h>

#include "nexus_prng.hpp"
#include "nexus_rf_fading.hpp"
#include "nexus_utils.hpp"
#include "common/numeric_limits.hpp"
#include "radio/radio.hpp"

namespace ot {
namespace Nexus {

class Core;
class Node;

/**
 * Represents a lightweight RF endpoint snapshot decoupled from `Node`.
 */
struct RadioEndpoint
{
    static constexpr uint8_t kNumChannels = ot::Radio::kChannelMax - ot::Radio::kChannelMin + 1; ///< Channel count.

    /**
     * Initializes a `RadioEndpoint` with no noise set on any channel.
     */
    RadioEndpoint(void);

    /**
     * Gets the noise set for this endpoint's receiver on a given channel.
     *
     * @param[in] aChannel  The IEEE 802.15.4 channel number.
     *
     * @returns The noise in dBm, or `OT_RADIO_RSSI_INVALID` if none is set.
     */
    int8_t GetNoiseRssi(uint8_t aChannel) const;

    /**
     * Constructs a `RadioEndpoint` snapshot from a `Node`.
     *
     * @param[in] aNode  The node to snapshot.
     *
     * @returns The populated `RadioEndpoint`.
     */
    static RadioEndpoint FromNode(const Node &aNode);

    uint32_t mId         = kInvalidNodeId; ///< Unique node ID.
    float    mX          = 0.0f;           ///< X coordinate.
    float    mY          = 0.0f;           ///< Y coordinate.
    float    mZ          = 0.0f;           ///< Z coordinate.
    float    mRadioRange = 0.0f;           ///< Hard radio range limit (`0.0f` for unbounded).
    int8_t   mTxPower    = 0;              ///< Transmit power in dBm.
    bool     mPowered    = false;          ///< `true` if the node is powered on.
    uint8_t  mChannel    = 0;              ///< Current radio channel.
    int8_t   mNoiseRssi[kNumChannels];     ///< Noise set on the node's radio per channel (`Radio::SetNoiseRssi()`).
};

/**
 * Implements a configurable RF propagation, fading, interference, and BER radio model.
 */
class RadioModel
{
public:
    static constexpr double  kPathLossConstant     = 40.0;
    static constexpr double  kPathLossExponent     = 20.0;
    static constexpr int16_t kRssiOutOfRange       = NumericLimits<int16_t>::kMin;
    static constexpr double  kRssiMinDbm           = -127.0;
    static constexpr double  kRssiMaxDbm           = 127.0;
    static constexpr double  kRssiMinusInfinityDbm = -127.0;
    static constexpr double  kDefaultNoiseFloorDbm = -95.0;
    static constexpr double  kDefaultMeterPerUnit  = 0.10;

    /**
     * Defines built-in RF propagation presets.
     */
    enum Preset : uint8_t
    {
        kInstantDefault,     ///< Legacy Nexus 3D path-loss, -100 dBm cutoff, no fading, no interference.
        kIdeal,              ///< Disc range limit, constant ideal RSSI (-60 dBm), no interference.
        kIdealRssi,          ///< Disc range limit, ITU indoor pathloss RSSI, no interference.
        kMutualInterference, ///< 3GPP indoor pathloss + shadow/time fading + SINR/BER + interference.
        kMidisc,             ///< Mutual interference with hard disc range limit.
        kOutdoor,            ///< Outdoor LoS pathloss + lighter fading + SINR/BER + interference.
    };

    /**
     * Holds configurable RF propagation, fading, and interference parameters.
     *
     * When `mPreset` is `kInstantDefault`, `RadioModel` delegates propagation calculations to the legacy static
     * Nexus path-loss helpers. Any other preset activates the configurable ITU/3GPP path-loss, fading, and BER engine.
     */
    struct Params
    {
        /**
         * Returns the parameter set corresponding to a given preset.
         *
         * @param[in] aPreset  The radio model preset.
         *
         * @returns The initialized `Params` structure for @p aPreset.
         */
        static Params FromPreset(Preset aPreset);

        /**
         * Extracts the fading-related parameters for `FadingModel`.
         *
         * @returns A `FadingModel::Params` instance populated from this `Params`.
         */
        FadingModel::Params GetFadingParams(void) const
        {
            return FadingModel::Params{mMeterPerUnit, mShadowFadingSigmaDb, mTimeFadingSigmaMaxDb,
                                       mMeanTimeFadingChange};
        }

        Preset mPreset               = kInstantDefault;   ///< Active RF preset selector.
        double mMeterPerUnit         = 1.0;               ///< Distance scale in meters per simulation unit.
        bool   mIsDiscLimit          = false;             ///< Enforce per-node `mRadioRange` hard disc cutoff.
        bool   mUse3gppPathloss      = false;             ///< Use 3GPP TR 38.901 path loss instead of ITU.
        bool   mEnableInterference   = false;             ///< Enable co-channel interference, SINR/BER, and scans.
        double mRssiMinDbm           = kRssiMinDbm;       ///< Minimum RSSI clamp in dBm (equals max for fixed RSSI).
        double mRssiMaxDbm           = kRssiMaxDbm;       ///< Maximum RSSI clamp in dBm.
        double mExponentDb           = kPathLossExponent; ///< LoS path-loss exponent in dB per decade.
        double mFixedLossDb          = kPathLossConstant; ///< LoS fixed reference path loss in dB at 1 m.
        double mNlosExponentDb       = 0.0;               ///< NLoS path-loss exponent in dB/decade (<= 0 disables).
        double mNlosFixedLossDb      = 0.0;               ///< NLoS fixed reference path loss in dB at 1 m.
        double mNoiseFloorDbm        = kRssiMinusInfinityDbm; ///< Ambient channel noise floor in dBm.
        double mSnrMinThresholdDb    = 0.0;                   ///< Minimum SNR above noise floor for reception in dB.
        double mShadowFadingSigmaDb  = 0.0;                   ///< Shadow fading standard deviation in dB.
        double mTimeFadingSigmaMaxDb = 0.0;                   ///< Maximum time-variant fading std deviation in dB.
        double mMeanTimeFadingChange = 0.0;                   ///< Mean TVF update interval in seconds (<= 0 disables).
    };

    /**
     * Initializes the radio model with a given preset and deterministic seed.
     *
     * @param[in] aPreset  The initial RF model preset.
     * @param[in] aSeed    The initial 64-bit PRNG and fading seed.
     */
    explicit RadioModel(Preset aPreset = kInstantDefault, uint64_t aSeed = Prng::kDefaultSeed);

    /**
     * Switches the radio model to a built-in preset.
     *
     * @param[in] aPreset  The target RF model preset.
     */
    void SetPreset(Preset aPreset);

    /**
     * Applies custom RF model parameters and invalidates the fading cache if fading or scale parameters changed.
     *
     * @param[in] aParams  The new parameter set.
     */
    void SetParams(const Params &aParams);

    /**
     * Returns the currently active RF model parameters.
     *
     * @returns A const reference to the active `Params`.
     */
    const Params &GetParams(void) const { return mParams; }

    /**
     * Returns the currently configured RF model preset.
     *
     * @returns The active `Preset`.
     */
    Preset GetPreset(void) const { return mParams.mPreset; }

    /**
     * Indicates whether timed interference mode is enabled.
     *
     * @retval true   Interference / timed RF mode is enabled.
     * @retval false  Instant zero-interference delivery mode is active.
     */
    bool IsTimedMode(void) const { return IsInterferenceEnabled(); }

    /**
     * Resets active medium state, timestamp, PRNG, and fading state while preserving configured parameters.
     *
     * @param[in] aSeed  The 64-bit seed to reinitialize the PRNG and fading model.
     */
    void Reset(uint64_t aSeed);

    /**
     * Advances the radio model timestamp.
     *
     * @param[in] aNowUs  The current simulation time in microseconds.
     */
    void AdvanceTime(uint64_t aNowUs);

    /**
     * Computes the received signal strength (RSSI) from @p aTxNode to @p aRxNode under the active model.
     *
     * @param[in] aTxNode  The transmitter node.
     * @param[in] aRxNode  The receiver node.
     *
     * @returns The calculated RSSI in dBm, or `kRssiOutOfRange` if outside range.
     */
    int16_t ComputeRssi(const Node &aTxNode, const Node &aRxNode);

    /**
     * Computes the received signal strength (RSSI) from @p aTx to @p aRx under the active model.
     *
     * @param[in] aTx  The transmitter RF endpoint.
     * @param[in] aRx  The receiver RF endpoint.
     *
     * @returns The calculated RSSI in dBm, or `kRssiOutOfRange` if outside range.
     */
    int16_t ComputeRssi(const RadioEndpoint &aTx, const RadioEndpoint &aRx);

    /**
     * Determines whether a packet from @p aTxNode to @p aRxNode with @p aRssi should be dropped.
     *
     * @param[in] aTxNode  The transmitter node.
     * @param[in] aRxNode  The receiver node.
     * @param[in] aRssi    The computed RSSI in dBm.
     *
     * @retval true   The packet should be dropped.
     * @retval false  The packet should be delivered.
     */
    bool ShouldDropPacket(const Node &aTxNode, const Node &aRxNode, int16_t aRssi) const;

    /**
     * Determines whether a packet from @p aTx to @p aRx with @p aRssi should be dropped.
     *
     * @param[in] aTx    The transmitter RF endpoint.
     * @param[in] aRx    The receiver RF endpoint.
     * @param[in] aRssi  The computed RSSI in dBm.
     *
     * @retval true   The packet should be dropped.
     * @retval false  The packet should be delivered.
     */
    bool ShouldDropPacket(const RadioEndpoint &aTx, const RadioEndpoint &aRx, int16_t aRssi) const;

    /**
     * Returns a conservative upper bound on the spatial search radius for transmissions from @p aTxNode.
     *
     * @param[in] aTxNode  The transmitter node.
     *
     * @returns A non-negative upper-bound search radius, or a negative value if unbounded.
     */
    double GetMaxSearchRadius(const Node &aTxNode) const;

    /**
     * Returns a conservative upper bound on the spatial search radius for transmissions from @p aTx.
     *
     * @param[in] aTx  The transmitter RF endpoint.
     *
     * @returns A non-negative upper-bound search radius, or a negative value if unbounded.
     */
    double GetMaxSearchRadius(const RadioEndpoint &aTx) const;

    /**
     * Samples the instantaneous co-channel RSSI (noise floor plus active transmitters) at @p aNode.
     *
     * The noise floor includes any noise set on @p aNode's radio (`Radio::SetNoiseRssi()`).
     *
     * Returns `kRssiMinusInfinityDbm` when interference modeling is disabled.
     *
     * @param[in] aNode     The sampling node.
     * @param[in] aChannel  The IEEE 802.15.4 channel number.
     * @param[in] aCore     The simulation core used to resolve active transmitter nodes.
     *
     * @returns The instantaneous channel RSSI in dBm.
     */
    double SampleChannelRssi(const Node &aNode, uint8_t aChannel, const Core &aCore);

    /**
     * Samples the instantaneous co-channel RSSI (noise floor plus active transmitters) at @p aEndpoint.
     *
     * The noise floor includes any noise set on @p aEndpoint (`RadioEndpoint::mNoiseRssi`).
     *
     * Returns `kRssiMinusInfinityDbm` when interference modeling is disabled.
     *
     * @param[in] aEndpoint  The sampling RF endpoint.
     * @param[in] aChannel   The IEEE 802.15.4 channel number.
     * @param[in] aCore      The simulation core used to resolve active transmitter endpoints.
     *
     * @returns The instantaneous channel RSSI in dBm.
     */
    double SampleChannelRssi(const RadioEndpoint &aEndpoint, uint8_t aChannel, const Core &aCore);

    /**
     * Indicates whether a frame that @p aNode could receive is on the air on a given channel.
     *
     * Always false when interference modeling is disabled, since frames are then delivered without air time.
     *
     * @param[in] aNode     The receiving node.
     * @param[in] aChannel  The IEEE 802.15.4 channel number.
     * @param[in] aCore     The simulation core used to resolve active transmitter endpoints.
     *
     * @retval TRUE   A frame @p aNode could receive is being transmitted on @p aChannel.
     * @retval FALSE  No such frame is on the air.
     */
    bool IsReceivableFrameOnAir(const Node &aNode, uint8_t aChannel, const Core &aCore);

    /**
     * Indicates whether a frame that @p aEndpoint could receive is on the air on a given channel.
     *
     * Always false when interference modeling is disabled, since frames are then delivered without air time.
     *
     * @param[in] aEndpoint  The receiving RF endpoint.
     * @param[in] aChannel   The IEEE 802.15.4 channel number.
     * @param[in] aCore      The simulation core used to resolve active transmitter endpoints.
     *
     * @retval TRUE   A frame @p aEndpoint could receive is being transmitted on @p aChannel.
     * @retval FALSE  No such frame is on the air.
     */
    bool IsReceivableFrameOnAir(const RadioEndpoint &aEndpoint, uint8_t aChannel, const Core &aCore);

    /**
     * Registers an active co-channel transmission and updates mutual interference sets.
     *
     * @param[in] aTxNodeId    The transmitting node ID.
     * @param[in] aChannel     The IEEE 802.15.4 channel number.
     * @param[in] aTxPowerDbm  The transmission power in dBm.
     */
    void BeginTx(uint32_t aTxNodeId, uint8_t aChannel, int8_t aTxPowerDbm);

    /**
     * Unregisters an active co-channel transmission.
     *
     * @param[in] aTxNodeId  The transmitting node ID.
     * @param[in] aChannel   The IEEE 802.15.4 channel number.
     */
    void EndTx(uint32_t aTxNodeId, uint8_t aChannel);

    /**
     * Evaluates whether a frame from @p aTxNode to @p aRxNode succeeds under active interference and BER modeling.
     *
     * @param[in]  aTxNode        The transmitter node.
     * @param[in]  aRxNode        The receiver node.
     * @param[in]  aChannel       The IEEE 802.15.4 channel number.
     * @param[in]  aPsduLenBytes  The PSDU length in bytes.
     * @param[out] aOutRssi       The computed signal RSSI in dBm (or `kRssiOutOfRange` if unreachable).
     * @param[in]  aCore          The simulation core used to resolve interfering nodes.
     * @param[out] aOutFcsError   Optional pointer set to `true` only when a reachable, non-transmitting receiver
     *                            fails `BerModel::EvaluateFrameSuccess()` due to noise or interference; `false`
     *                            otherwise.
     *
     * @retval true   The frame is received cleanly.
     * @retval false  The frame is out of range, aborted by half-duplex TX, or corrupted by noise/interference.
     */
    bool EvaluateRxSuccess(const Node &aTxNode,
                           const Node &aRxNode,
                           uint8_t     aChannel,
                           size_t      aPsduLenBytes,
                           int16_t    &aOutRssi,
                           const Core &aCore,
                           bool       *aOutFcsError = nullptr);

    /**
     * Evaluates whether a frame from @p aTx to @p aRx succeeds under active interference and BER modeling.
     *
     * @param[in]  aTx            The transmitter RF endpoint.
     * @param[in]  aRx            The receiver RF endpoint.
     * @param[in]  aChannel       The IEEE 802.15.4 channel number.
     * @param[in]  aPsduLenBytes  The PSDU length in bytes.
     * @param[out] aOutRssi       The computed signal RSSI in dBm (or `kRssiOutOfRange` if unreachable).
     * @param[in]  aCore          The simulation core used to resolve interfering endpoints.
     * @param[out] aOutFcsError   Optional pointer set to `true` only when a reachable, non-transmitting receiver
     *                            fails `BerModel::EvaluateFrameSuccess()` due to noise or interference; `false`
     *                            otherwise.
     *
     * @retval true   The frame is received cleanly.
     * @retval false  The frame is out of range, aborted by half-duplex TX, or corrupted by noise/interference.
     */
    bool EvaluateRxSuccess(const RadioEndpoint &aTx,
                           const RadioEndpoint &aRx,
                           uint8_t              aChannel,
                           size_t               aPsduLenBytes,
                           int16_t             &aOutRssi,
                           const Core          &aCore,
                           bool                *aOutFcsError = nullptr);

    /**
     * Starts tracking peak channel energy for an energy scan on @p aNodeId.
     *
     * @param[in] aNodeId          The scanning node ID.
     * @param[in] aChannel         The IEEE 802.15.4 channel number.
     * @param[in] aInitialRssiDbm  The initial sampled channel RSSI in dBm.
     *
     * @retval true   The energy scan started successfully.
     * @retval false  The node is already transmitting or scanning when interference mode is enabled.
     */
    bool BeginEnergyScan(uint32_t aNodeId, uint8_t aChannel, double aInitialRssiDbm);

    /**
     * Updates peak RSSI measurements for all active energy scans on @p aChannel.
     *
     * @param[in] aChannel  The IEEE 802.15.4 channel number.
     * @param[in] aCore     The simulation core used to resolve scanning and transmitting endpoints.
     */
    void UpdateEnergyScans(uint8_t aChannel, const Core &aCore);

    /**
     * Ends an active energy scan on @p aNodeId and returns the peak observed RSSI.
     *
     * @param[in] aNodeId   The scanning node ID.
     * @param[in] aChannel  The IEEE 802.15.4 channel number.
     *
     * @returns The peak observed RSSI in dBm, `kRssiMinusInfinityDbm` when interference is disabled, or
     *          `OT_RADIO_RSSI_INVALID` if no scan was active for @p aNodeId.
     */
    int8_t EndEnergyScan(uint32_t aNodeId, uint8_t aChannel);

    /**
     * This static method calculates the RSSI between two nodes based on transmit power and 3D distance.
     *
     * If @p aTxNode has a positive hard radio range limit configured and the 3D distance to @p aRxNode
     * exceeds that range, `kRssiOutOfRange` is returned.
     *
     * @param[in] aTxNode  The transmitter node.
     * @param[in] aRxNode  The receiver node.
     *
     * @returns The calculated RSSI in dBm, or `kRssiOutOfRange` if outside range.
     */
    static int16_t CalculateRssi(const Node &aTxNode, const Node &aRxNode);

    /**
     * Calculates the legacy RSSI between two RF endpoints based on transmit power and 3D distance.
     *
     * @param[in] aTx  The transmitter RF endpoint.
     * @param[in] aRx  The receiver RF endpoint.
     *
     * @returns The calculated RSSI in dBm, or `kRssiOutOfRange` if outside range.
     */
    static int16_t CalculateRssi(const RadioEndpoint &aTx, const RadioEndpoint &aRx);

    /**
     * This static method determines if a packet should be dropped based on its RSSI.
     *
     * @param[in] aRssi  The RSSI of the packet.
     *
     * @retval true if the packet should be dropped.
     * @retval false if the packet should not be dropped.
     */
    static bool ShouldDropPacket(int16_t aRssi);

    /**
     * This static method returns a conservative upper bound on the maximum distance at which a receiver
     * can receive a transmission from @p aTxNode.
     *
     * Accounts for transmit power, path loss, receiver sensitivity rounding, and any positive hard radio
     * range limit configured on @p aTxNode.
     *
     * @param[in] aTxNode  The transmitter node.
     *
     * @returns A non-negative upper-bound reachable distance, or a negative value if unbounded.
     */
    static double GetMaxReachableDistance(const Node &aTxNode);

    /**
     * Returns a conservative upper bound on the maximum distance at which a receiver can receive a
     * transmission from @p aTx under the legacy path-loss model.
     *
     * @param[in] aTx  The transmitter RF endpoint.
     *
     * @returns A non-negative upper-bound reachable distance, or a negative value if unbounded.
     */
    static double GetMaxReachableDistance(const RadioEndpoint &aTx);

private:
    struct ActiveTxInfo
    {
        uint8_t                    mChannel;
        int8_t                     mTxPowerDbm;
        std::map<uint32_t, int8_t> mInterferers; // Sorted by node ID for deterministic power summation.
    };

    struct ActiveScanInfo
    {
        uint8_t mChannel;
        double  mMaxRssiDbm;
    };

    static double ComputeDistance(const RadioEndpoint &aTx, const RadioEndpoint &aRx);
    static void   EraseFromChannelSet(std::map<uint8_t, std::set<uint32_t>> &aByCh, uint8_t aChannel, uint32_t aNodeId);

    bool IsInterferenceEnabled(void) const
    {
        return (mParams.mPreset != kInstantDefault) && mParams.mEnableInterference;
    }
    double GetNoiseFloorDbm(const RadioEndpoint &aRx, uint8_t aChannel) const;
    bool   ComputeRxThresholdDbm(double aNoiseFloorDbm, double &aOutFloorDbm) const;
    bool   ComputeRawRssi(const RadioEndpoint &aTx, const RadioEndpoint &aRx, int8_t aTxPowerDbm, double &aOutRssi);
    int8_t GetActiveTxPower(const RadioEndpoint &aTx) const;

    Params                                mParams;
    Prng                                  mRng;
    FadingModel                           mFading;
    std::map<uint8_t, std::set<uint32_t>> mActiveTxByCh;
    std::map<uint32_t, ActiveTxInfo>      mActiveTx;
    std::map<uint8_t, std::set<uint32_t>> mActiveScanByCh;
    std::map<uint32_t, ActiveScanInfo>    mActiveScans;
};

/**
 * Computes indoor received signal strength (dBm) using the ITU-R P.1238 path-loss model.
 *
 * @param[in] aDistUnits   The 3D separation distance in simulation units.
 * @param[in] aTxPowerDbm  The transmit power in dBm.
 * @param[in] aParams      The radio model parameters.
 *
 * @returns The received signal strength in dBm, or `RadioModel::kRssiMinusInfinityDbm` on invalid inputs.
 */
double ComputeIndoorRssiItu(double aDistUnits, double aTxPowerDbm, const RadioModel::Params &aParams);

/**
 * Computes indoor received signal strength (dBm) using the 3GPP TR 38.901 InH LoS/NLoS path-loss model.
 *
 * @param[in] aDistUnits   The 3D separation distance in simulation units.
 * @param[in] aTxPowerDbm  The transmit power in dBm.
 * @param[in] aParams      The radio model parameters.
 *
 * @returns The received signal strength in dBm, or `RadioModel::kRssiMinusInfinityDbm` on invalid inputs.
 */
double ComputeIndoorRssi3gpp(double aDistUnits, double aTxPowerDbm, const RadioModel::Params &aParams);

} // namespace Nexus
} // namespace ot

#endif // OT_NEXUS_PLATFORM_NEXUS_RADIO_MODEL_HPP_
