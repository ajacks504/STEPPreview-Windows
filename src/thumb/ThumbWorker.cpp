#include <windows.h>

#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <sstream>

#include "ThumbRenderer.h"
#include "WorkerProtocol.h"

int wmain(int argc, wchar_t** argv)
{
  if (argc != 4)
    return 1;

  const auto handleValue = std::wcstoull(argv[1], nullptr, 10);
  const auto inputBytes = std::wcstoull(argv[2], nullptr, 10);
  const auto side = std::wcstoul(argv[3], nullptr, 10);
  if (!handleValue || !inputBytes || inputBytes > thumb::MaxInput || side > thumb::MaxSide)
    return 1;

  HANDLE mapping = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(handleValue));
  auto* data = static_cast<char*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0,
                                               inputBytes + (side ? thumb::PixelBytes(side) : preview::BufferBytes)));
  CloseHandle(mapping);
  if (!data)
    return 2;

  // This process handles exactly one request. Process exit releases the OCCT document
  // and mapped view even on parser or renderer failure.
  try
  {
    std::istringstream input(std::string(data, static_cast<std::size_t>(inputBytes)));
    StepModel model;
    if (!stepcore::LoadStepStream(input, model))
      return 3;
    if (!side)
    {
      preview::Mesh mesh;
      if (!stepcore::BuildPreviewMesh(model, mesh))
        return 3;
      const preview::Counts counts{static_cast<uint32_t>(mesh.triangles.size()),
                                   static_cast<uint32_t>(mesh.lines.size())};
      char* output = data + inputBytes;
      std::memcpy(output, &counts, sizeof(counts));
      output += sizeof(counts);
      if (counts.triangles)
      {
        const auto bytes = counts.triangles * sizeof(preview::Triangle);
        std::memcpy(output, mesh.triangles.data(), bytes);
        output += bytes;
      }
      if (counts.lines)
        std::memcpy(output, mesh.lines.data(), counts.lines * sizeof(preview::Line));
      return 0;
    }
    ThumbImage image;
    if (!stepcore::RenderThumbnail(model, static_cast<int>(side), image)
        || image.Width != static_cast<int>(side) || image.Height != static_cast<int>(side)
        || image.Pixels.size() != thumb::PixelBytes(side))
      return 3;
    std::memcpy(data + inputBytes, image.Pixels.data(), image.Pixels.size());
    return 0;
  }
  catch (...)
  {
    return 4;
  }
}
