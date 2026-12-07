// Windows Explorer thumbnail handler for STEP files (.step / .stp).
// In-process COM server implementing IInitializeWithStream + IThumbnailProvider.
// Explorer hosts it in an isolated surrogate process (dllhost.exe), so a crash on a bad file cannot take Explorer down.

#include <windows.h>
#include <propsys.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <thumbcache.h>

#include <atomic>
#include <new>
#include <memory>
#include <type_traits>
#include <algorithm>
#include <string>

#include "WorkerClient.h"
#include "WorkerProtocol.h"

namespace
{
// {C2182544-327F-4CE3-A824-3CE404A3FA39}
const CLSID   CLSID_StepThumbProvider = {0xc2182544, 0x327f, 0x4ce3, {0xa8, 0x24, 0x3c, 0xe4, 0x04, 0xa3, 0xfa, 0x39}};
const wchar_t kClsidStr[]             = L"{C2182544-327F-4CE3-A824-3CE404A3FA39}";
const wchar_t kThumbHandlerKey[]      = L"{e357fccd-a995-4576-b01f-234630154e96}";

HMODULE           g_hModule = nullptr;
std::atomic<long> g_nbObjects{0};
std::atomic<long> g_nbLocks{0};

class StepThumbProvider final : public IInitializeWithStream, public IThumbnailProvider
{
public:
  StepThumbProvider() { ++g_nbObjects; }

  // IUnknown
  IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override
  {
    static const QITAB qit[] = {
      QITABENT(StepThumbProvider, IInitializeWithStream),
      QITABENT(StepThumbProvider, IThumbnailProvider),
      {nullptr, 0},
    };
    return QISearch(this, qit, riid, ppv);
  }
  IFACEMETHODIMP_(ULONG) AddRef() override { return ++myRef; }
  IFACEMETHODIMP_(ULONG) Release() override
  {
    const long aRef = --myRef;
    if (aRef == 0)
    {
      delete this;
    }
    return aRef;
  }

  // IInitializeWithStream
  IFACEMETHODIMP Initialize(IStream* theStream, DWORD) override
  {
    if (myStream != nullptr)
    {
      return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
    }
    if (!theStream)
      return E_POINTER;
    return theStream->QueryInterface(IID_PPV_ARGS(&myStream));
  }

  // IThumbnailProvider
  IFACEMETHODIMP GetThumbnail(UINT theSize, HBITMAP* theBitmap, WTS_ALPHATYPE* theAlpha) override
  {
    if (!theBitmap || !theAlpha)
      return E_POINTER;
    *theBitmap = nullptr;
    *theAlpha = WTSAT_UNKNOWN;
    if (!myStream || theSize < 8)
      return E_INVALIDARG;

    try
    {
      std::string input;
      HRESULT hr = readAll(input);
      if (FAILED(hr))
        return hr;
      const UINT side = std::min(theSize, thumb::MaxSide);
      BITMAPINFO info{};
      info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
      info.bmiHeader.biWidth = static_cast<LONG>(side);
      info.bmiHeader.biHeight = -static_cast<LONG>(side);
      info.bmiHeader.biPlanes = 1;
      info.bmiHeader.biBitCount = 32;
      info.bmiHeader.biCompression = BI_RGB;
      void* bits = nullptr;
      using Bitmap = std::unique_ptr<std::remove_pointer_t<HBITMAP>, decltype(&DeleteObject)>;
      Bitmap bitmap(CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0), DeleteObject);
      if (!bitmap)
        return E_OUTOFMEMORY;
      hr = RenderInWorker(g_hModule, input, side, bits);
      if (FAILED(hr))
        return hr;
      *theBitmap = bitmap.release();
      *theAlpha = WTSAT_ARGB;
      return S_OK;
    }
    catch (const std::bad_alloc&)
    {
      return E_OUTOFMEMORY;
    }
    catch (...)
    {
      return E_FAIL;
    }
  }

private:
  ~StepThumbProvider()
  {
    if (myStream != nullptr)
    {
      myStream->Release();
    }
    --g_nbObjects;
  }

  HRESULT readAll(std::string& theData)
  {
    STATSTG aStat = {};
    if (SUCCEEDED(myStream->Stat(&aStat, STATFLAG_NONAME)))
    {
      if (aStat.cbSize.QuadPart > thumb::MaxInput)
      {
        return E_FAIL;
      }
      theData.reserve((size_t)aStat.cbSize.QuadPart);
    }
    LARGE_INTEGER aZero = {};
    myStream->Seek(aZero, STREAM_SEEK_SET, nullptr);
    char aBuf[1 << 16];
    for (;;)
    {
      ULONG   aRead = 0;
      HRESULT hr    = myStream->Read(aBuf, sizeof(aBuf), &aRead);
      if (FAILED(hr))
      {
        return hr;
      }
      if (aRead > sizeof(aBuf) || aRead > thumb::MaxInput - theData.size())
      {
        return E_FAIL;
      }
      theData.append(aBuf, aRead);
      if (hr == S_FALSE || aRead == 0)
      {
        break;
      }
    }
    return theData.empty() ? E_FAIL : S_OK;
  }

private:
  std::atomic<long> myRef{1};
  IStream*          myStream = nullptr;
};

class ClassFactory final : public IClassFactory
{
public:
  IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override
  {
    static const QITAB qit[] = {QITABENT(ClassFactory, IClassFactory), {nullptr, 0}};
    return QISearch(this, qit, riid, ppv);
  }
  IFACEMETHODIMP_(ULONG) AddRef() override { return ++g_nbObjects; }
  IFACEMETHODIMP_(ULONG) Release() override { return --g_nbObjects; }

  IFACEMETHODIMP CreateInstance(IUnknown* theOuter, REFIID riid, void** ppv) override
  {
    *ppv = nullptr;
    if (theOuter != nullptr)
    {
      return CLASS_E_NOAGGREGATION;
    }
    StepThumbProvider* aProv = new (std::nothrow) StepThumbProvider();
    if (aProv == nullptr)
    {
      return E_OUTOFMEMORY;
    }
    HRESULT hr = aProv->QueryInterface(riid, ppv);
    aProv->Release();
    return hr;
  }
  IFACEMETHODIMP LockServer(BOOL theLock) override
  {
    theLock ? ++g_nbLocks : --g_nbLocks;
    return S_OK;
  }
};

ClassFactory g_factory;

// ---- self registration (per-user, HKCU) - used for development; the installer writes the same keys.
HRESULT setRegString(HKEY theRoot, const std::wstring& theKey, const wchar_t* theName, const std::wstring& theValue)
{
  HKEY    aKey = nullptr;
  LSTATUS st   = RegCreateKeyExW(theRoot, theKey.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &aKey, nullptr);
  if (st == ERROR_SUCCESS)
  {
    st = RegSetValueExW(aKey, theName, 0, REG_SZ, (const BYTE*)theValue.c_str(), (DWORD)((theValue.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(aKey);
  }
  return HRESULT_FROM_WIN32(st);
}

std::wstring handlerKey(const wchar_t* extension)
{
  return std::wstring(L"SystemFileAssociations\\") + extension + L"\\ShellEx\\" + kThumbHandlerKey;
}

LSTATUS readHandler(HKEY root, const std::wstring& key, wchar_t (&value)[64])
{
  DWORD bytes = sizeof(value);
  return RegGetValueW(root, key.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, value, &bytes);
}

} // namespace

BOOL APIENTRY DllMain(HMODULE theModule, DWORD theReason, LPVOID)
{
  if (theReason == DLL_PROCESS_ATTACH)
  {
    g_hModule = theModule;
  }
  return TRUE;
}

STDAPI DllGetClassObject(REFCLSID theClsid, REFIID riid, void** ppv)
{
  if (!IsEqualCLSID(theClsid, CLSID_StepThumbProvider))
  {
    return CLASS_E_CLASSNOTAVAILABLE;
  }
  return g_factory.QueryInterface(riid, ppv);
}

STDAPI DllCanUnloadNow()
{
  return (g_nbObjects == 0 && g_nbLocks == 0) ? S_OK : S_FALSE;
}

STDAPI DllUnregisterServer();

STDAPI DllRegisterServer()
{
  wchar_t aPath[MAX_PATH] = {};
  const DWORD length = GetModuleFileNameW(g_hModule, aPath, ARRAYSIZE(aPath));
  if (!length || length == ARRAYSIZE(aPath))
    return E_FAIL;

  for (const wchar_t* extension : {L".step", L".stp"})
  {
    wchar_t value[64]{};
    const LSTATUS status = readHandler(HKEY_CLASSES_ROOT, handlerKey(extension), value);
    if (status == ERROR_SUCCESS && _wcsicmp(value, kClsidStr) != 0)
      return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
    if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND && status != ERROR_PATH_NOT_FOUND)
      return HRESULT_FROM_WIN32(status);
  }
  const std::wstring aClsidKey = std::wstring(L"Software\\Classes\\CLSID\\") + kClsidStr;
  HRESULT            hr        = setRegString(HKEY_CURRENT_USER, aClsidKey, nullptr, L"STEP Thumbnail Provider");
  if (SUCCEEDED(hr))
    hr = setRegString(HKEY_CURRENT_USER, aClsidKey + L"\\InprocServer32", nullptr, aPath);
  if (SUCCEEDED(hr))
    hr = setRegString(HKEY_CURRENT_USER, aClsidKey + L"\\InprocServer32", L"ThreadingModel", L"Apartment");
  for (const wchar_t* anExt : {L".step", L".stp"})
  {
    if (SUCCEEDED(hr))
      hr = setRegString(HKEY_CURRENT_USER, L"Software\\Classes\\" + handlerKey(anExt), nullptr, kClsidStr);
  }
  if (FAILED(hr))
    DllUnregisterServer();
  SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
  return hr;
}

STDAPI DllUnregisterServer()
{
  LSTATUS result = ERROR_SUCCESS;
  for (const wchar_t* anExt : {L".step", L".stp"})
  {
    const auto key = L"Software\\Classes\\" + handlerKey(anExt);
    wchar_t value[64]{};
    LSTATUS status = readHandler(HKEY_CURRENT_USER, key, value);
    if (status == ERROR_SUCCESS && _wcsicmp(value, kClsidStr) == 0)
      status = RegDeleteKeyValueW(HKEY_CURRENT_USER, key.c_str(), nullptr);
    if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND && status != ERROR_PATH_NOT_FOUND)
      result = status;
  }
  if (result == ERROR_SUCCESS)
  {
    const auto key = std::wstring(L"Software\\Classes\\CLSID\\") + kClsidStr;
    result = RegDeleteTreeW(HKEY_CURRENT_USER, key.c_str());
    if (result == ERROR_FILE_NOT_FOUND || result == ERROR_PATH_NOT_FOUND)
      result = ERROR_SUCCESS;
  }
  SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
  return HRESULT_FROM_WIN32(result);
}
