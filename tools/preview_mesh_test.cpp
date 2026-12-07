#include "WorkerClient.h"

#include <shobjidl.h>
#include <wrl/client.h>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>

using Microsoft::WRL::ComPtr;
using GetClassObject = HRESULT(WINAPI*)(REFCLSID, REFIID, void**);
const CLSID ProviderId = {0x211978f1, 0xf975, 0x40b4, {0x8f, 0x14, 0x76, 0x18, 0x38, 0x8b, 0xfb, 0x04}};

int TestPreview(HMODULE module, const wchar_t* sample)
{
  auto getClass = reinterpret_cast<GetClassObject>(GetProcAddress(module, "DllGetClassObject"));
  ComPtr<IClassFactory> factory;
  ComPtr<IPreviewHandler> handler;
  if (!getClass || FAILED(getClass(ProviderId, IID_PPV_ARGS(factory.GetAddressOf())))
      || FAILED(factory->CreateInstance(nullptr, IID_PPV_ARGS(handler.GetAddressOf()))))
    return 1;
  std::ifstream file(std::filesystem::path(sample), std::ios::binary);
  if (!file)
    return 2;
  const std::string data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  preview::Mesh mesh;
  if (FAILED(MeshInWorker(module, data, nullptr, mesh)) || mesh.triangles.empty())
    return 3;
  for (const auto& triangle : mesh.triangles)
    for (const auto& point : triangle.p)
      if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z))
        return 4;
  preview::Mesh malformed;
  return SUCCEEDED(MeshInWorker(module, "not a STEP file", nullptr, malformed)) ? 5 : 0;
}

int wmain(int argc, wchar_t** argv)
{
  if (argc != 3)
    return 6;
  HMODULE module = LoadLibraryExW(argv[1], nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (!module)
    return 7;
  int result = TestPreview(module, argv[2]);
  FreeLibrary(module);
  return result;
}
