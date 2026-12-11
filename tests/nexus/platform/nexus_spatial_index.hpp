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

#ifndef OT_NEXUS_PLATFORM_NEXUS_SPATIAL_INDEX_HPP_
#define OT_NEXUS_PLATFORM_NEXUS_SPATIAL_INDEX_HPP_

#include "openthread-core-config.h"

#include <unordered_map>
#include <vector>

#include <stddef.h>
#include <stdint.h>

namespace ot {
namespace Nexus {

/**
 * Represents a 3D Cartesian coordinate position.
 */
struct Position
{
    /**
     * Calculates the squared Euclidean distance to another position.
     *
     * @param[in] aOther  The other position.
     *
     * @returns The squared Euclidean distance between this position and @p aOther.
     */
    double DistanceSquaredTo(const Position &aOther) const
    {
        double dx = mX - aOther.mX;
        double dy = mY - aOther.mY;
        double dz = mZ - aOther.mZ;

        return (dx * dx) + (dy * dy) + (dz * dz);
    }

    double mX = 0.0; ///< X coordinate.
    double mY = 0.0; ///< Y coordinate.
    double mZ = 0.0; ///< Z coordinate.
};

/**
 * Implements a uniform 3D spatial hash grid for fast radius-based neighbor queries.
 *
 * `QueryRadius()` always returns deterministically sorted node IDs.
 */
class SpatialIndex
{
public:
    static constexpr double kDefaultCellSize = 160.0; ///< Default spatial grid cell size.
    static constexpr double kMinCellSize     = 1.0;   ///< Minimum spatial grid cell size.

    /**
     * Initializes the spatial index with a given cell size.
     *
     * @param[in] aCellSize  The uniform grid cell size (clamped to at least `kMinCellSize`, or
     *                       `kDefaultCellSize` if non-finite).
     */
    explicit SpatialIndex(double aCellSize = kDefaultCellSize);

    /**
     * Sets the uniform grid cell size and rebuilds the grid if the effective cell size changes.
     *
     * Non-finite values are ignored. Values smaller than `kMinCellSize` are clamped to `kMinCellSize`.
     *
     * @param[in] aCellSize  The new grid cell size.
     */
    void SetCellSize(double aCellSize);

    /**
     * Returns the current uniform grid cell size.
     *
     * @returns The current grid cell size.
     */
    double GetCellSize(void) const { return mCellSize; }

    /**
     * Inserts or updates a node's position in the spatial index.
     *
     * @param[in] aNodeId  The node ID.
     * @param[in] aPos     The node's 3D position.
     */
    void Upsert(uint32_t aNodeId, const Position &aPos);

    /**
     * Removes a node from the spatial index if present.
     *
     * @param[in] aNodeId  The node ID to remove.
     */
    void Remove(uint32_t aNodeId);

    /**
     * Removes all entries from the spatial index.
     */
    void Clear(void);

    /**
     * Queries all node IDs within a given radius of a center position.
     *
     * If @p aRadius is negative or non-finite, all stored node IDs are returned.
     * The output vector @p aResult is cleared before populating and sorted in ascending node ID order.
     *
     * @param[in]  aCenter  The center 3D position of the query.
     * @param[in]  aRadius  The query radius (negative or non-finite returns all nodes).
     * @param[out] aResult  The vector populated with matching node IDs sorted in ascending order.
     */
    void QueryRadius(const Position &aCenter, double aRadius, std::vector<uint32_t> &aResult) const;

    /**
     * Returns the number of nodes currently stored in the spatial index.
     *
     * @returns The number of stored nodes.
     */
    size_t GetSize(void) const { return mEntries.size(); }

private:
    static constexpr uint64_t kMaxSpanPerAxis      = 64;
    static constexpr uint64_t kMaxGridCellsToVisit = 4096;

    struct CellCoord
    {
        bool operator==(const CellCoord &aOther) const
        {
            return (mCx == aOther.mCx) && (mCy == aOther.mCy) && (mCz == aOther.mCz);
        }

        int32_t mCx = 0;
        int32_t mCy = 0;
        int32_t mCz = 0;
    };

    struct CellHash
    {
        size_t operator()(const CellCoord &aCoord) const noexcept
        {
            uint64_t h1 = static_cast<uint64_t>(static_cast<uint32_t>(aCoord.mCx)) * 73856093ULL;
            uint64_t h2 = static_cast<uint64_t>(static_cast<uint32_t>(aCoord.mCy)) * 19349663ULL;
            uint64_t h3 = static_cast<uint64_t>(static_cast<uint32_t>(aCoord.mCz)) * 83492791ULL;

            return static_cast<size_t>(h1 ^ h2 ^ h3);
        }
    };

    struct Entry
    {
        Position  mPos;
        CellCoord mCell;
        bool      mIsIndexed;
    };

    bool ToCellCoord(double aValue, int32_t &aCoord) const;
    bool TryToCell(const Position &aPos, CellCoord &aCell) const;
    void EraseFromCell(const CellCoord &aCell, uint32_t aNodeId);
    void RebuildGrid(void);

    static bool IsWithinRadius(const Position &aCenter, const Position &aPos, double aRadius, double aRadiusSq);

    double                                                         mCellSize;
    size_t                                                         mUnindexedCount;
    std::unordered_map<uint32_t, Entry>                            mEntries;
    std::unordered_map<CellCoord, std::vector<uint32_t>, CellHash> mGrid;
};

} // namespace Nexus
} // namespace ot

#endif // OT_NEXUS_PLATFORM_NEXUS_SPATIAL_INDEX_HPP_
