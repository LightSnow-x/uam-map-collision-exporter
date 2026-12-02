#include "uam/detail/utf16.h"

#include <cstddef>
#include <cstdint>

namespace {

constexpr std::uint16_t kHighSurrogateFirst = 0xD800U;
constexpr std::uint16_t kHighSurrogateLast = 0xDBFFU;
constexpr std::uint16_t kLowSurrogateFirst = 0xDC00U;
constexpr std::uint16_t kLowSurrogateLast = 0xDFFFU;
constexpr std::uint32_t kSupplementaryPlaneFirst = 0x10000U;
constexpr std::uint32_t kReplacementCharacter = 0xFFFDU;

bool IsHighSurrogate(std::uint16_t codeUnit) noexcept {
    return codeUnit >= kHighSurrogateFirst && codeUnit <= kHighSurrogateLast;
}

bool IsLowSurrogate(std::uint16_t codeUnit) noexcept {
    return codeUnit >= kLowSurrogateFirst && codeUnit <= kLowSurrogateLast;
}

std::size_t EncodeUtf8(std::uint32_t codePoint, char (&encoded)[4]) noexcept {
    if (codePoint <= 0x7FU) {
        encoded[0] = static_cast<char>(codePoint);
        return 1U;
    }
    if (codePoint <= 0x7FFU) {
        encoded[0] = static_cast<char>(0xC0U | (codePoint >> 6U));
        encoded[1] = static_cast<char>(0x80U | (codePoint & 0x3FU));
        return 2U;
    }
    if (codePoint <= 0xFFFFU) {
        encoded[0] = static_cast<char>(0xE0U | (codePoint >> 12U));
        encoded[1] = static_cast<char>(0x80U | ((codePoint >> 6U) & 0x3FU));
        encoded[2] = static_cast<char>(0x80U | (codePoint & 0x3FU));
        return 3U;
    }

    encoded[0] = static_cast<char>(0xF0U | (codePoint >> 18U));
    encoded[1] = static_cast<char>(0x80U | ((codePoint >> 12U) & 0x3FU));
    encoded[2] = static_cast<char>(0x80U | ((codePoint >> 6U) & 0x3FU));
    encoded[3] = static_cast<char>(0x80U | (codePoint & 0x3FU));
    return 4U;
}

}

namespace uam::collision {

std::size_t Utf16ToUtf8(const std::uint16_t *source, std::size_t sourceUnitCount, char *output,
                        std::size_t outputCapacity) noexcept {
    if (output == nullptr || outputCapacity == 0U) {
        return 0U;
    }

    std::size_t outputByteCount = 0U;
    output[0] = '\0';

    if (source == nullptr) {
        return 0U;
    }

    std::size_t sourceIndex = 0U;
    while (sourceIndex < sourceUnitCount) {
        const std::uint16_t first = source[sourceIndex];
        if (first == 0U) {
            break;
        }

        std::uint32_t codePoint = first;
        std::size_t consumedUnitCount = 1U;

        if (IsHighSurrogate(first)) {
            if (sourceIndex + 1U < sourceUnitCount && IsLowSurrogate(source[sourceIndex + 1U])) {
                const std::uint32_t high = static_cast<std::uint32_t>(first - kHighSurrogateFirst);
                const std::uint32_t low =
                    static_cast<std::uint32_t>(source[sourceIndex + 1U] - kLowSurrogateFirst);
                codePoint = kSupplementaryPlaneFirst + (high << 10U) + low;
                consumedUnitCount = 2U;
            } else {
                codePoint = kReplacementCharacter;
            }
        } else if (IsLowSurrogate(first)) {
            codePoint = kReplacementCharacter;
        }

        char encoded[4]{};
        const std::size_t encodedByteCount = EncodeUtf8(codePoint, encoded);
        const std::size_t remainingDataCapacity = outputCapacity - outputByteCount - 1U;
        if (encodedByteCount > remainingDataCapacity) {
            break;
        }

        for (std::size_t index = 0U; index < encodedByteCount; ++index) {
            output[outputByteCount + index] = encoded[index];
        }
        outputByteCount += encodedByteCount;
        sourceIndex += consumedUnitCount;
    }

    output[outputByteCount] = '\0';
    return outputByteCount;
}

}
