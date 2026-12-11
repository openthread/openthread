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

#include "nexus_spatial_index.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

#include "common/code_utils.hpp"
#include "common/num_utils.hpp"
#include "common/numeric_limits.hpp"

namespace ot {
namespace Nexus {

SpatialIndex::SpatialIndex(double aCellSize)
    : mCellSize(std::isfinite(aCellSize) ? Max(aCellSize, kMinCellSize) : kDefaultCellSize)
    , mUnindexedCount(0)
{
}

void SpatialIndex::SetCellSize(double aCellSize)
{
    double clamped;

    VerifyOrExit(std::isfinite(aCellSize));

    clamped = Max(aCellSize, kMinCellSize);
    VerifyOrExit(clamped != mCellSize);

    mCellSize = clamped;
    RebuildGrid();

exit:
    return;
}

bool SpatialIndex::ToCellCoord(double aValue, int32_t &aCoord) const
{
    bool   valid = false;
    double scaled;

    VerifyOrExit(std::isfinite(aValue));

    scaled = std::floor(aValue / mCellSize);
    VerifyOrExit(std::isfinite(scaled));
    VerifyOrExit((scaled >= static_cast<double>(NumericLimits<int32_t>::kMin)) &&
                 (scaled <= static_cast<double>(NumericLimits<int32_t>::kMax)));

    aCoord = static_cast<int32_t>(scaled);
    valid  = true;

exit:
    return valid;
}

bool SpatialIndex::TryToCell(const Position &aPos, CellCoord &aCell) const
{
    return ToCellCoord(aPos.mX, aCell.mCx) && ToCellCoord(aPos.mY, aCell.mCy) && ToCellCoord(aPos.mZ, aCell.mCz);
}

void SpatialIndex::EraseFromCell(const CellCoord &aCell, uint32_t aNodeId)
{
    auto git = mGrid.find(aCell);

    VerifyOrExit(git != mGrid.end());

    {
        auto &bucket = git->second;

        bucket.erase(std::remove(bucket.begin(), bucket.end(), aNodeId), bucket.end());

        if (bucket.empty())
        {
            mGrid.erase(git);
        }
    }

exit:
    return;
}

void SpatialIndex::Upsert(uint32_t aNodeId, const Position &aPos)
{
    CellCoord newCell;
    bool      isIndexed = TryToCell(aPos, newCell);
    auto      it        = mEntries.find(aNodeId);

    if (it != mEntries.end())
    {
        Entry &entry = it->second;

        if ((entry.mIsIndexed && isIndexed && (entry.mCell == newCell)) || (!entry.mIsIndexed && !isIndexed))
        {
            entry.mPos = aPos;
            ExitNow();
        }

        if (entry.mIsIndexed)
        {
            EraseFromCell(entry.mCell, aNodeId);
        }
        else
        {
            mUnindexedCount--;
        }

        entry.mPos       = aPos;
        entry.mCell      = newCell;
        entry.mIsIndexed = isIndexed;
    }
    else
    {
        mEntries.emplace(aNodeId, Entry{aPos, newCell, isIndexed});
    }

    if (isIndexed)
    {
        mGrid[newCell].push_back(aNodeId);
    }
    else
    {
        mUnindexedCount++;
    }

exit:
    return;
}

void SpatialIndex::Remove(uint32_t aNodeId)
{
    auto it = mEntries.find(aNodeId);

    VerifyOrExit(it != mEntries.end());

    if (it->second.mIsIndexed)
    {
        EraseFromCell(it->second.mCell, aNodeId);
    }
    else
    {
        mUnindexedCount--;
    }

    mEntries.erase(it);

exit:
    return;
}

void SpatialIndex::Clear(void)
{
    mEntries.clear();
    mGrid.clear();
    mUnindexedCount = 0;
}

void SpatialIndex::RebuildGrid(void)
{
    mGrid.clear();
    mUnindexedCount = 0;

    for (auto &pair : mEntries)
    {
        Entry &entry = pair.second;

        entry.mIsIndexed = TryToCell(entry.mPos, entry.mCell);

        if (entry.mIsIndexed)
        {
            mGrid[entry.mCell].push_back(pair.first);
        }
        else
        {
            mUnindexedCount++;
        }
    }
}

bool SpatialIndex::IsWithinRadius(const Position &aCenter, const Position &aPos, double aRadius, double aRadiusSq)
{
    bool within;

    if ((aRadiusSq >= std::numeric_limits<double>::min()) && (aRadiusSq < (std::numeric_limits<double>::max() / 2.0)))
    {
        within = (aCenter.DistanceSquaredTo(aPos) <= aRadiusSq);
    }
    else
    {
        double dx = aCenter.mX - aPos.mX;
        double dy = aCenter.mY - aPos.mY;
        double dz = aCenter.mZ - aPos.mZ;

        within = (std::hypot(dx, dy, dz) <= aRadius);
    }

    return within;
}

void SpatialIndex::QueryRadius(const Position &aCenter, double aRadius, std::vector<uint32_t> &aResult) const
{
    aResult.clear();

    VerifyOrExit(!mEntries.empty());

    if ((aRadius < 0.0) || !std::isfinite(aRadius))
    {
        aResult.reserve(mEntries.size());

        for (const auto &pair : mEntries)
        {
            aResult.push_back(pair.first);
        }
    }
    else
    {
        double radiusSq = aRadius * aRadius;
        double padX =
            (aRadius > 0.0) ? (4.0 * std::numeric_limits<double>::epsilon() * (std::abs(aCenter.mX) + aRadius)) : 0.0;
        double padY =
            (aRadius > 0.0) ? (4.0 * std::numeric_limits<double>::epsilon() * (std::abs(aCenter.mY) + aRadius)) : 0.0;
        double padZ =
            (aRadius > 0.0) ? (4.0 * std::numeric_limits<double>::epsilon() * (std::abs(aCenter.mZ) + aRadius)) : 0.0;
        CellCoord minCell;
        CellCoord maxCell;
        bool      useGrid = false;

        if ((mUnindexedCount == 0) &&
            TryToCell(Position{aCenter.mX - aRadius - padX, aCenter.mY - aRadius - padY, aCenter.mZ - aRadius - padZ},
                      minCell) &&
            TryToCell(Position{aCenter.mX + aRadius + padX, aCenter.mY + aRadius + padY, aCenter.mZ + aRadius + padZ},
                      maxCell))
        {
            int64_t diffX = static_cast<int64_t>(maxCell.mCx) - static_cast<int64_t>(minCell.mCx);
            int64_t diffY = static_cast<int64_t>(maxCell.mCy) - static_cast<int64_t>(minCell.mCy);
            int64_t diffZ = static_cast<int64_t>(maxCell.mCz) - static_cast<int64_t>(minCell.mCz);

            if ((diffX >= 0) && (diffY >= 0) && (diffZ >= 0))
            {
                uint64_t spanX = static_cast<uint64_t>(diffX) + 1;
                uint64_t spanY = static_cast<uint64_t>(diffY) + 1;
                uint64_t spanZ = static_cast<uint64_t>(diffZ) + 1;

                if ((spanX <= kMaxSpanPerAxis) && (spanY <= kMaxSpanPerAxis) && (spanZ <= kMaxSpanPerAxis))
                {
                    uint64_t cellCount = spanX * spanY * spanZ;

                    useGrid = (cellCount <= kMaxGridCellsToVisit) &&
                              (cellCount < (static_cast<uint64_t>(mEntries.size()) * 2));
                }
            }
        }

        if (!useGrid)
        {
            for (const auto &pair : mEntries)
            {
                if (IsWithinRadius(aCenter, pair.second.mPos, aRadius, radiusSq))
                {
                    aResult.push_back(pair.first);
                }
            }
        }
        else
        {
            for (int64_t cx = minCell.mCx; cx <= maxCell.mCx; ++cx)
            {
                for (int64_t cy = minCell.mCy; cy <= maxCell.mCy; ++cy)
                {
                    for (int64_t cz = minCell.mCz; cz <= maxCell.mCz; ++cz)
                    {
                        auto git = mGrid.find(
                            CellCoord{static_cast<int32_t>(cx), static_cast<int32_t>(cy), static_cast<int32_t>(cz)});

                        if (git == mGrid.end())
                        {
                            continue;
                        }

                        for (uint32_t nodeId : git->second)
                        {
                            auto eit = mEntries.find(nodeId);

                            if ((eit != mEntries.end()) && IsWithinRadius(aCenter, eit->second.mPos, aRadius, radiusSq))
                            {
                                aResult.push_back(nodeId);
                            }
                        }
                    }
                }
            }
        }
    }

    std::sort(aResult.begin(), aResult.end());

exit:
    return;
}

} // namespace Nexus
} // namespace ot
