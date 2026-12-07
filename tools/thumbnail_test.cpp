#include <windows.h>
#include <objbase.h>
#include <propsys.h>
#include <shlwapi.h>
#include <thumbcache.h>
#include <wrl/client.h>

#include <cstdio>

using Microsoft::WRL::ComPtr;
using GetClassObject = HRESULT(WINAPI*)(REFCLSID, REFIID, void**);
const CLSID Provider = {0xc2182544, 0x327f, 0x4ce3, {0xa8, 0x24, 0x3c, 0xe4, 0x04, 0xa3, 0xfa, 0x39}};

bool CheckThumbnail(IClassFactory* factory, IStream* stream, bool expectImage)
{
  ComPtr<IInitializeWithStream> initializer;
  ComPtr<IThumbnailProvider> provider;
  if (FAILED(factory->CreateInstance(nullptr, IID_PPV_ARGS(initializer.GetAddressOf())))
      || FAILED(initializer->Initialize(stream, STGM_READ))
      || FAILED(initializer.As(&provider)))
    return false;

  HBITMAP bitmap = nullptr;
  WTS_ALPHATYPE alpha = WTSAT_UNKNOWN;
  const HRESULT hr = provider->GetThumbnail(128, &bitmap, &alpha);
  if (!expectImage && FAILED(hr) && !bitmap)
    return true;

  DIBSECTION dib{};
  bool hasGeometry = false;
  if (SUCCEEDED(hr) && bitmap && alpha == WTSAT_ARGB
      && GetObjectW(bitmap, sizeof(dib), &dib) == sizeof(dib)
      && dib.dsBm.bmWidth == 128 && dib.dsBm.bmHeight == 128 && dib.dsBm.bmBitsPixel == 32)
  {
    auto* pixels = static_cast<const unsigned char*>(dib.dsBm.bmBits);
    bool hasBackground = false;
    for (int i = 3; i < 128 * 128 * 4; i += 4)
    {
      hasGeometry |= pixels[i] != 0;
      hasBackground |= pixels[i] == 0;
    }
    hasGeometry &= hasBackground;
  }
  if (bitmap)
    DeleteObject(bitmap);
  if (!expectImage || !hasGeometry)
    std::fprintf(stderr, "GetThumbnail returned 0x%08lx, alpha %d\n", static_cast<unsigned long>(hr), alpha);
  return expectImage && hasGeometry;
}

bool Run(HMODULE dll, const wchar_t* path)
{
  const auto getClassObject = reinterpret_cast<GetClassObject>(GetProcAddress(dll, "DllGetClassObject"));
  ComPtr<IClassFactory> factory;
  ComPtr<IStream> file;
  if (!getClassObject || FAILED(getClassObject(Provider, IID_PPV_ARGS(factory.GetAddressOf())))
      || FAILED(SHCreateStreamOnFileEx(path, STGM_READ | STGM_SHARE_DENY_NONE, 0, FALSE, nullptr,
                                       file.GetAddressOf())))
    return false;
  const BYTE invalid[] = {'n', 'o', 't', ' ', 'S', 'T', 'E', 'P'};
  ComPtr<IStream> malformed;
  malformed.Attach(SHCreateMemStream(invalid, sizeof(invalid)));
  return malformed && CheckThumbnail(factory.Get(), file.Get(), true)
         && CheckThumbnail(factory.Get(), malformed.Get(), false);
}

int wmain(int argc, wchar_t** argv)
{
  if (argc != 3 || FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
    return 1;
  HMODULE dll = LoadLibraryExW(argv[1], nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
  const bool passed = dll && Run(dll, argv[2]);
  if (!passed)
    std::fprintf(stderr, "Thumbnail integration test failed (last Win32 error %lu)\n", GetLastError());
  if (dll)
    FreeLibrary(dll);
  CoUninitialize();
  return passed ? 0 : 1;
}
