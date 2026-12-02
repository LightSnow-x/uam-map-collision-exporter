#pragma once

#include <cstddef>
#include <cstdint>

namespace uam::collision {

std::size_t Utf16ToUtf8(const std::uint16_t *source, std::size_t sourceUnitCount, char *output,
                        std::size_t outputCapacity) noexcept;

}
