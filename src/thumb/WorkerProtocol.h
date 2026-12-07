#pragma once

#include <cstddef>
#include <cstdint>

namespace thumb
{
constexpr std::size_t MaxInput = 64u * 1024 * 1024;
constexpr unsigned MaxSide = 512;
constexpr unsigned TimeoutMs = 8000;

inline std::size_t PixelBytes(unsigned side)
{
  return static_cast<std::size_t>(side) * side * 4;
}
}
