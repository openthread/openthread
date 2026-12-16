/*
 *  Copyright (c) 2025, The OpenThread Authors.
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
 *   This file includes definition for bit manipulation utility functions.
 */

#ifndef OT_CORE_COMMON_BIT_UTILS_HPP_
#define OT_CORE_COMMON_BIT_UTILS_HPP_

#include "common/encoding.hpp"
#include "common/numeric_limits.hpp"
#include "common/type_traits.hpp"

namespace ot {

static constexpr uint8_t kBitsPerByte = 8; ///< Number of bits in a byte.

/**
 * Returns the bit-size (number of bits) of a given type or variable.
 *
 * @param[in] aItem   The item (type or variable or expression) to get the bit-size of.
 *
 * @returns Number of bits of @p aItem.
 */
#define BitSizeOf(aItem) (sizeof(aItem) * kBitsPerByte)

/**
 * Determines number of bytes to represent a given number of bits.
 *
 * @tparam UintType   The value type (MUST be `uint8_t`, `uint16_t`, `uint32_t`, or `uint64_t`).
 *
 * @param[in] aBitSize    The bit-size (number of bits).
 *
 * @returns Number of bytes to represent @p aBitSize.
 */
template <typename UintType> constexpr UintType BytesForBitSize(UintType aBitSize)
{
    static_assert(TypeTraits::IsUint<UintType>::kValue, "UintType must be an unsigned int (8, 16, 32, or 64 bit len)");

    return ((aBitSize + (kBitsPerByte - 1)) / kBitsPerByte);
}

/**
 * Counts the number of `1` bits in the binary representation of a given `uint32_t` bit-mask value.
 *
 * @param[in] aMask   A bit mask.
 *
 * @returns The number of `1` bits in @p aMask.
 */
uint8_t CountBitsInMask(uint32_t aMask);

/**
 * Counts the number of consecutive matching bits between two byte arrays.
 *
 * This function compares two byte arrays bit-by-bit, starting from the most significant bit (MSB) of the first byte
 * in each array. The comparison proceeds until a mismatch is found or until a maximum of @p aMaxBitLength bits have
 * been successfully compared.
 *
 * It is the caller's responsibility to ensure that both @p aFirst and @p aSecond point to buffers large enough to
 * contain at least @p aMaxBitLength bits.
 *
 * @param[in] aFirst         A pointer to the first byte array to compare.
 * @param[in] aSecond        A pointer to the second byte array to compare.
 * @param[in] aMaxBitLength  The maximum number of bits to compare from the start of the arrays.
 *
 * @return The number of consecutive matching bits.
 */
uint16_t CountMatchingBits(const uint8_t *aFirst, const uint8_t *aSecond, uint16_t aMaxBitLength);

/**
 * Determines the minimum number of bits required to represent a given integer value.
 *
 * @note For a value of `0`, this function returns `1`.
 *
 * @param[in] aValue  The 32-bit unsigned integer value.
 *
 * @returns The minimum number of bits required to represent @p aValue.
 */
uint8_t DetermineMinBitSizeFor(uint32_t aValue);

/**
 * Clears any unused trailing bits in the last byte of an MSB-first bitmask beyond a given bit length.
 *
 * Bits are numbered starting from the most significant bit (MSB) of the first byte (`aMask[0]`). When @p aBitLength
 * is not a multiple of 8, the unused low bits in the last byte (`aMask[aBitLength / 8]`) are cleared to `0`. Does
 * nothing if @p aBitLength is `0` or a multiple of 8.
 *
 * @param[in,out] aMask       A pointer to the bitmask byte array.
 * @param[in]     aBitLength  The length of the bitmask in bits.
 */
void ClearTrailingBits(uint8_t *aMask, uint16_t aBitLength);

/**
 * Rotates a bitmask pattern forward (to the right) in place by a given number of bits.
 *
 * Bits are numbered starting from the most significant bit (MSB) of the first byte (`aMask[0]`). Shifting forward
 * rotates the bit pattern so the bit at index `i` moves to `(i + aBitShift) % aBitLength`, wrapping the trailing bits
 * back to the start of the mask. Any unused trailing bits in the last byte beyond @p aBitLength are cleared to `0`.
 *
 * @param[in,out] aMask       A pointer to the bitmask byte array to rotate in place.
 * @param[in]     aBitLength  The length of the bitmask in bits.
 * @param[in]     aBitShift   The number of bits to rotate forward.
 */
void RotateBitmask(uint8_t *aMask, uint16_t aBitLength, uint16_t aBitShift);

/**
 * Generates an unsigned integer bit-mask with a specified number of lowest bits set to 1.
 *
 * @tparam UintType    The value type (MUST be `uint8_t`, `uint16_t`, `uint32_t`, or `uint64_t`).
 *
 * @param[in] aBitSize  The number of lowest bits to set to 1.
 *
 * @returns The generated bit-mask.
 */
template <typename UintType> constexpr inline UintType MaskForBitSize(uint8_t aBitSize)
{
    static_assert(TypeTraits::IsUint<UintType>::kValue, "UintType must be an unsigned int (8, 16, 32, or 64 bit len)");

    return (aBitSize >= BitSizeOf(UintType)) ? NumericLimits<UintType>::kMax
                                             : static_cast<UintType>((static_cast<UintType>(1) << aBitSize) - 1);
}

/**
 * Sets the specified bit in a given integer to 1.
 *
 * @tparam UintType   The value type (MUST be `uint8_t`, `uint16_t`, `uint32_t`, or `uint64_t`).
 *
 * @param[in,out]  aBits       A reference to the integer to modify.
 * @param[in]      aBitOffset  The offset of the bit to set (0 corresponds to the least-significant bit).
 */
template <typename UintType> void SetBit(UintType &aBits, uint8_t aBitOffset)
{
    static_assert(TypeTraits::IsUint<UintType>::kValue, "UintType must be an unsigned int (8, 16, 32, or 64 bit len)");

    aBits |= static_cast<UintType>(static_cast<UintType>(1) << aBitOffset);
}

/**
 * Clears the specified bit in a given integer to 0.
 *
 * @tparam UintType   The value type (MUST be `uint8_t`, `uint16_t`, `uint32_t`, or `uint64_t`).
 *
 * @param[in,out]  aBits       A reference to the integer to modify.
 * @param[in]      aBitOffset  The offset of the bit to clear (0 corresponds to the least-significant bit).
 */
template <typename UintType> void ClearBit(UintType &aBits, uint8_t aBitOffset)
{
    static_assert(TypeTraits::IsUint<UintType>::kValue, "UintType must be an unsigned int (8, 16, 32, or 64 bit len)");

    aBits &= (~(static_cast<UintType>(1) << aBitOffset));
}

/**
 * Gets the value of the specified bit in a given integer.
 *
 * @tparam UintType   The value type (MUST be `uint8_t`, `uint16_t`, `uint32_t`, or `uint64_t`).
 *
 * @param[in] aBits       The integer to read from.
 * @param[in] aBitOffset  The offset of the bit to read (0 corresponds to the least-significant bit).
 *
 * @returns The value of the specified bit.
 */
template <typename UintType> bool GetBit(UintType aBits, uint8_t aBitOffset)
{
    static_assert(TypeTraits::IsUint<UintType>::kValue, "UintType must be an unsigned int (8, 16, 32, or 64 bit len)");

    return (aBits & (static_cast<UintType>(1) << aBitOffset)) != 0;
}

/**
 * Writes the specified bit in a given integer to a given value (0 or 1).
 *
 * @tparam UintType   The value type (MUST be `uint8_t`, `uint16_t`, `uint32_t`, or `uint64_t`).
 *
 * @param[in,out]  aBits      A reference to the integer to modify.
 * @param[in]      aBitOffset The offset of the bit to write (0 corresponds to the least-significant bit).
 * @param[in]      aValue     The value to write.
 */
template <typename UintType> void WriteBit(UintType &aBits, uint8_t aBitOffset, bool aValue)
{
    static_assert(TypeTraits::IsUint<UintType>::kValue, "UintType must be an unsigned int (8, 16, 32, or 64 bit len)");

    if (aValue)
    {
        SetBit<UintType>(aBits, aBitOffset);
    }
    else
    {
        ClearBit<UintType>(aBits, aBitOffset);
    }
}

/**
 * Gets the offset of the lowest non-zero bit in a given mask.
 *
 * @tparam UintType  The value type (MUST be `uint8_t`, `uint16_t`, `uint32_t`, or `uint64_t`).
 *
 * @param[in] aMask  The bitmask to inspect (MUST NOT be zero).
 *
 * @returns The offset of the lowest set bit (0 corresponds to the least-significant bit).
 */
template <typename UintType> inline constexpr uint8_t BitOffsetOfMask(UintType aMask)
{
    static_assert(TypeTraits::IsUint<UintType>::kValue, "UintType must be an unsigned int (8, 16, 32, or 64 bit len)");

    uint8_t offset = 0;

    while ((aMask & 0x1) == 0)
    {
        aMask >>= 1;
        offset++;
    }

    return offset;
}

/**
 * Writes a value to a specified bit-field within an integer.
 *
 * @tparam UintType   The value type (MUST be `uint8_t`, `uint16_t`, `uint32_t`, or `uint64_t`).
 * @tparam kMask      The bit mask indicating the field to modify (MUST not be 0). The mask must be pre-shifted.
 * @tparam kOffset    The bit offset to write. If not provided, this is computed from @p kMask.
 *
 * @param[in,out]  aBits   A reference to the integer to modify.
 * @param[in]      aValue  The value to write into the field (the value should not be pre-shifted).
 */
template <typename UintType, UintType kMask, UintType kOffset = BitOffsetOfMask(kMask)>
void WriteBits(UintType &aBits, UintType aValue)
{
    static_assert(TypeTraits::IsUint<UintType>::kValue, "UintType must be an unsigned int (8, 16, 32, or 64 bit len)");

    aBits = ((aBits & ~kMask) | ((aValue << kOffset) & kMask));
}

/**
 * Writes a value to a specified bit-field within an integer and returns the modified integer.
 *
 * @tparam UintType   The value type (MUST be `uint8_t`, `uint16_t`, `uint32_t`, or `uint64_t`).
 * @tparam kMask      The bitmask indicating the field to modify (must not be zero). The mask must be pre-shifted.
 * @tparam kOffset    The bit offset of the field. If not provided, this is computed from @p kMask.
 *
 * @param[in] aBits  The original integer value.
 * @param[in] aValue The value to write into the field (it should not be pre-shifted).
 *
 * @returns The integer with the specified bit-field updated.
 */
template <typename UintType, UintType kMask, UintType kOffset = BitOffsetOfMask(kMask)>
UintType UpdateBits(UintType aBits, UintType aValue)
{
    static_assert(TypeTraits::IsUint<UintType>::kValue, "UintType must be an unsigned int (8, 16, 32, or 64 bit len)");

    return ((aBits & ~kMask) | ((aValue << kOffset) & kMask));
}

/**
 * Reads the value of a specified bit-field from an integer.
 *
 * @tparam UintType   The value type (MUST be `uint8_t`, `uint16_t`, `uint32_t`, or `uint64_t`).
 * @tparam kMask      The bitmask indicating the field to read (must not be zero). The mask must be pre-shifted.
 * @tparam kOffset    The bit offset of the field. If not provided, this is computed from @p kMask.
 *
 * @param[in] aBits   The integer value to read from.
 *
 * @returns The value from the bit-field (shifted to start at bit 0).
 */
template <typename UintType, UintType kMask, UintType kOffset = BitOffsetOfMask(kMask)>
UintType ReadBits(UintType aBits)
{
    static_assert(TypeTraits::IsUint<UintType>::kValue, "UintType must be an unsigned int (8, 16, 32, or 64 bit len)");

    return (aBits & kMask) >> kOffset;
}

/**
 * Writes a value to a specified bit-field within an integer encoded with a given byte ordering and returns the
 * modified integer in the same encoding.
 *
 * @tparam kEncoding  The byte-order encoding (big-endian or little-endian).
 * @tparam UintType   The value type (MUST be `uint8_t`, `uint16_t`, `uint32_t`, or `uint64_t`).
 * @tparam kMask      The bitmask indicating the field to modify (must not be zero). The mask must be pre-shifted.
 * @tparam kOffset    The bit offset of the field. If not provided, this is computed from @p kMask.
 *
 * @param[in]  aBits   The original integer value in @p kEncoding format.
 * @param[in]  aValue  The value to write into the field (it should not be pre-shifted).
 *
 * @returns The updated integer in @p kEncoding format.
 */
template <Encoding kEncoding, typename UintType, UintType kMask, UintType kOffset = BitOffsetOfMask(kMask)>
UintType UpdateBitsIn(UintType aBits, UintType aValue)
{
    return HostSwap<kEncoding, UintType>(
        UpdateBits<UintType, kMask, kOffset>(HostSwap<kEncoding, UintType>(aBits), aValue));
}

/**
 * Reads the value of a specified bit-field from an integer encoded with a given byte ordering.
 *
 * @tparam kEncoding  The byte-order encoding (big-endian or little-endian).
 * @tparam UintType   The value type (MUST be `uint8_t`, `uint16_t`, `uint32_t`, or `uint64_t`).
 * @tparam kMask      The bitmask indicating the field to read (must not be zero). The mask must be pre-shifted.
 * @tparam kOffset    The bit offset of the field. If not provided, this is computed from @p kMask.
 *
 * @param[in] aBits   The integer value in @p kEncoding format to read from.
 *
 * @returns The value from the bit-field (shifted to start at bit 0).
 */
template <Encoding kEncoding, typename UintType, UintType kMask, UintType kOffset = BitOffsetOfMask(kMask)>
UintType ReadBitsIn(UintType aBits)
{
    return ReadBits<UintType, kMask, kOffset>(HostSwap<kEncoding, UintType>(aBits));
}

} // namespace ot

#endif // OT_CORE_COMMON_BIT_UTILS_HPP_
