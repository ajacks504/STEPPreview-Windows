#pragma once

#include <cstdint>
#include <vector>

namespace preview
{
struct Point
{
  float x = 0, y = 0, z = 0;
};

struct Triangle
{
  Point p[3];
  Point n[3];
  Point color;
};

struct Line
{
  Point ends[2];
};

struct Mesh
{
  std::vector<Triangle> triangles;
  std::vector<Line> lines;
};

struct Counts
{
  uint32_t triangles;
  uint32_t lines;
};

constexpr uint32_t MaxTriangles = 250000;
constexpr uint32_t MaxLines = 250000;
constexpr auto BufferBytes = sizeof(Counts) + MaxTriangles * sizeof(Triangle) + MaxLines * sizeof(Line);
}
