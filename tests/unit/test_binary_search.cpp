/*
 *  Copyright (c) 2020, The OpenThread Authors.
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

#include <string.h>

#include "test_platform.h"
#include "test_util.h"

#include <openthread/config.h>

#include "common/binary_search.hpp"
#include "common/string.hpp"

namespace ot {

void TestBinarySearch(void)
{
    static constexpr uint16_t kMaxNameSize = 30;

    struct Entry
    {
        int Compare(const char *aName) const { return strcmp(aName, mName); }

        static constexpr bool AreInOrder(const Entry &aFirst, const Entry &aSecond)
        {
            return AreStringsInOrder(aFirst.mName, aSecond.mName);
        }

        const char *mName;
        uint8_t     mRank;
    };

    constexpr Entry kTable[] = {
        {"arkham city", 9}, {"arkham knight", 7}, {"bloodborne", 10}, {"god of war", 10},       {"horizon", 9},
        {"infamous", 7},    {"last guardian", 7}, {"last of us", 11}, {"last of us part 2", 8}, {"mass effect", 8},
        {"sekiro", 10},     {"tomb raider", 9},   {"uncharted", 9},
    };

    constexpr Entry kSingleEntryTable[]      = {{"only", 1}};
    constexpr Entry kTwoEntrySortedTable[]   = {{"a", 1}, {"b", 2}};
    constexpr Entry kTwoEntryUnsortedTable[] = {{"b", 2}, {"a", 1}};
    constexpr Entry kUnsortedTable[]         = {{"z", 0}, {"a", 0}, {"b", 0}};
    constexpr Entry kUnsortedAtEndTable[]    = {{"a", 1}, {"b", 2}, {"d", 4}, {"c", 3}};
    constexpr Entry kDuplicateEntryTable[]   = {{"duplicate", 1}, {"duplicate", 2}};
    constexpr Entry kDuplicateAtEndTable[]   = {{"a", 1}, {"b", 2}, {"b", 3}};

    static_assert(BinarySearch::IsSorted(kTable), "IsSorted() failed");
    static_assert(BinarySearch::IsSorted(kSingleEntryTable), "failed for single-entry table");
    static_assert(BinarySearch::IsSorted(kTwoEntrySortedTable), "failed for two-entry sorted table");
    static_assert(!BinarySearch::IsSorted(kTwoEntryUnsortedTable), "failed for two-entry unsorted table");
    static_assert(!BinarySearch::IsSorted(kUnsortedTable), "failed for unsorted table");
    static_assert(!BinarySearch::IsSorted(kUnsortedAtEndTable), "failed for table unsorted at end");
    static_assert(!BinarySearch::IsSorted(kDuplicateEntryTable), "failed for table with duplicate entries");
    static_assert(!BinarySearch::IsSorted(kDuplicateAtEndTable), "failed for table with duplicate entries at end");

    VerifyOrQuit(BinarySearch::IsSorted(kTable));
    VerifyOrQuit(BinarySearch::IsSorted(kSingleEntryTable));
    VerifyOrQuit(BinarySearch::IsSorted(kTwoEntrySortedTable));
    VerifyOrQuit(!BinarySearch::IsSorted(kTwoEntryUnsortedTable));
    VerifyOrQuit(!BinarySearch::IsSorted(kUnsortedTable));
    VerifyOrQuit(!BinarySearch::IsSorted(kUnsortedAtEndTable));
    VerifyOrQuit(!BinarySearch::IsSorted(kDuplicateEntryTable));
    VerifyOrQuit(!BinarySearch::IsSorted(kDuplicateAtEndTable));

    {
        char  firstName[]    = "alpha";
        char  secondName[]   = "beta";
        Entry runtimeTable[] = {{firstName, 1}, {secondName, 2}};

        VerifyOrQuit(BinarySearch::IsSorted(runtimeTable));

        runtimeTable[0].mName = secondName;
        runtimeTable[1].mName = firstName;
        VerifyOrQuit(!BinarySearch::IsSorted(runtimeTable));
    }

    for (const Entry &tableEntry : kTable)
    {
        const Entry *entry;
        char         name[kMaxNameSize];

        strcpy(name, tableEntry.mName);

        entry = BinarySearch::Find(name, kTable);
        VerifyOrQuit(entry == &tableEntry, "BinarySearch::Find() failed");

        name[strlen(name) - 1] = '\0';

        entry = BinarySearch::Find(name, kTable);
        VerifyOrQuit(entry == nullptr, "BinarySearch::Find() failed with non-matching name");
    }

    VerifyOrQuit(BinarySearch::Find("dragon age", kTable) == nullptr, "failed with non-exiting match");
}

} // namespace ot

int main(void)
{
    ot::TestBinarySearch();
    printf("All tests passed\n");
    return 0;
}
