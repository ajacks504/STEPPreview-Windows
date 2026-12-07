#include <windows.h>
#include <windowsx.h>
#include <propsys.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <GL/gl.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <memory>
#include <new>
#include <string>

#include "WorkerClient.h"
#include "WorkerProtocol.h"

namespace
{
using Microsoft::WRL::ComPtr;
const CLSID ProviderId = {0x211978f1, 0xf975, 0x40b4, {0x8f, 0x14, 0x76, 0x18, 0x38, 0x8b, 0xfb, 0x04}};
const wchar_t WindowClass[] = L"STEPPreviewViewport";
HMODULE module;
std::atomic<long> objects{};
std::atomic<long> locks{};

struct Request
{
  ~Request() { if (cancel) CloseHandle(cancel); }
  HANDLE cancel = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  std::string input;
  preview::Mesh mesh;
  HRESULT result = E_FAIL;
  std::atomic<bool> ready{false};
};

void CALLBACK LoadMesh(PTP_CALLBACK_INSTANCE, void* context)
{
  std::unique_ptr<std::shared_ptr<Request>> holder(static_cast<std::shared_ptr<Request>*>(context));
  Request& request = **holder;
  try
  {
    request.result = MeshInWorker(module, request.input, request.cancel, request.mesh);
  }
  catch (...)
  {
    request.result = E_FAIL;
  }
  std::string().swap(request.input);
  request.ready.store(true, std::memory_order_release);
}

HRESULT ReadStream(IStream* stream, std::string& input)
{
  STATSTG info{};
  if (SUCCEEDED(stream->Stat(&info, STATFLAG_NONAME)) && info.cbSize.QuadPart > thumb::MaxInput)
    return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
  LARGE_INTEGER start{};
  stream->Seek(start, STREAM_SEEK_SET, nullptr);
  char buffer[65536];
  for (;;)
  {
    ULONG read = 0;
    HRESULT hr = stream->Read(buffer, sizeof(buffer), &read);
    if (FAILED(hr))
      return hr;
    if (read > sizeof(buffer) || read > thumb::MaxInput - input.size())
      return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    input.append(buffer, read);
    if (hr == S_FALSE || read == 0)
      return input.empty() ? E_FAIL : S_OK;
  }
}

class Provider final : public IPreviewHandler, public IInitializeWithStream,
                       public IObjectWithSite, public IOleWindow
{
public:
  Provider() { ++objects; }
  IFACEMETHODIMP QueryInterface(REFIID iid, void** result) override
  {
    const QITAB table[] = { QITABENT(Provider, IPreviewHandler), QITABENT(Provider, IInitializeWithStream),
                           QITABENT(Provider, IObjectWithSite), QITABENT(Provider, IOleWindow), {nullptr, 0} };
    return QISearch(this, table, iid, result);
  }
  IFACEMETHODIMP_(ULONG) AddRef() override { return ++refs; }
  IFACEMETHODIMP_(ULONG) Release() override
  {
    const auto count = --refs;
    if (!count)
      delete this;
    return count;
  }
  IFACEMETHODIMP Initialize(IStream* value, DWORD) override
  {
    if (!value)
      return E_POINTER;
    if (stream)
      return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
    stream = value;
    return S_OK;
  }
  IFACEMETHODIMP SetWindow(HWND parent, const RECT* area) override
  {
    if (!area)
      return E_POINTER;
    host = parent;
    if (view)
      SetParent(view, host);
    return SetRect(area);
  }
  IFACEMETHODIMP SetRect(const RECT* area) override
  {
    if (!area)
      return E_POINTER;
    bounds = *area;
    if (view)
      MoveWindow(view, bounds.left, bounds.top, bounds.right - bounds.left,
                 bounds.bottom - bounds.top, TRUE);
    return S_OK;
  }
  IFACEMETHODIMP DoPreview() override
  {
    if (!host || !stream || view)
      return E_UNEXPECTED;
    try
    {
      WNDCLASSW window{};
      window.style = CS_OWNDC;
      window.lpfnWndProc = WindowProc;
      window.hInstance = module;
      window.hCursor = LoadCursorW(nullptr, IDC_ARROW);
      window.lpszClassName = WindowClass;
      if (!RegisterClassW(&window) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return HRESULT_FROM_WIN32(GetLastError());
      view = CreateWindowExW(0, WindowClass, L"STEP preview",
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPCHILDREN,
                             bounds.left, bounds.top, bounds.right - bounds.left,
                             bounds.bottom - bounds.top, host, nullptr, module, this);
      if (!view)
        return HRESULT_FROM_WIN32(GetLastError());
      fit = CreateWindowExW(0, L"BUTTON", L"Fit", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                            8, 8, 54, 26, view, reinterpret_cast<HMENU>(1), module, nullptr);
      SendMessageW(fit, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
      ResetCamera();
      status = L"Loading STEP preview...";
      request = std::make_shared<Request>();
      if (!request->cancel || FAILED(ReadStream(stream.Get(), request->input))
          || !SetTimer(view, 1, 25, nullptr))
      {
        FailLoad();
        return S_OK;
      }
      // The thread pool holds this DLL until the callback returns.
      TP_CALLBACK_ENVIRON environment;
      InitializeThreadpoolEnvironment(&environment);
      SetThreadpoolCallbackLibrary(&environment, module);
      auto context = std::make_unique<std::shared_ptr<Request>>(request);
      auto* argument = context.release();
      const BOOL submitted = TrySubmitThreadpoolCallback(LoadMesh, argument, &environment);
      DestroyThreadpoolEnvironment(&environment);
      if (!submitted)
      {
        delete argument;
        FailLoad();
      }
      return S_OK;
    }
    catch (...)
    {
      Unload();
      return E_FAIL;
    }
  }
  IFACEMETHODIMP Unload() override
  {
    if (request && request->cancel)
      SetEvent(request->cancel);
    request.reset();
    if (view)
      DestroyWindow(view);
    stream.Reset();
    return S_OK;
  }
  IFACEMETHODIMP SetFocus() override
  {
    if (!view)
      return S_FALSE;
    ::SetFocus(view);
    return S_OK;
  }
  IFACEMETHODIMP QueryFocus(HWND* focused) override
  {
    if (!focused)
      return E_POINTER;
    *focused = GetFocus();
    return *focused ? S_OK : S_FALSE;
  }
  IFACEMETHODIMP TranslateAccelerator(MSG* message) override
  {
    ComPtr<IPreviewHandlerFrame> frame;
    if (site && SUCCEEDED(site.As(&frame)))
      return frame->TranslateAccelerator(message);
    return S_FALSE;
  }
  IFACEMETHODIMP SetSite(IUnknown* value) override { site = value; return S_OK; }
  IFACEMETHODIMP GetSite(REFIID iid, void** result) override
  {
    if (!result)
      return E_POINTER;
    *result = nullptr;
    return site ? site->QueryInterface(iid, result) : E_FAIL;
  }
  IFACEMETHODIMP GetWindow(HWND* value) override
  {
    if (!value)
      return E_POINTER;
    *value = view;
    return view ? S_OK : E_FAIL;
  }
  IFACEMETHODIMP ContextSensitiveHelp(BOOL) override { return E_NOTIMPL; }

private:
  ~Provider() { Unload(); --objects; }

  void ResetCamera()
  {
    azimuth = 45;
    elevation = 30;
    zoom = 1;
    panX = panY = 0;
    InvalidateRect(view, nullptr, FALSE);
  }

  void FailLoad()
  {
    KillTimer(view, 1);
    request.reset();
    status = L"STEP preview unavailable.";
    InvalidateRect(view, nullptr, FALSE);
  }

  void FinishLoad()
  {
    if (!request || !request->ready.load(std::memory_order_acquire))
      return;
    KillTimer(view, 1);
    if (FAILED(request->result) || !Upload(request->mesh))
    {
      FailLoad();
      return;
    }
    request.reset();
    InvalidateRect(view, nullptr, FALSE);
  }

  bool Upload(const preview::Mesh& mesh)
  {
    double lo[3], hi[3];
    std::fill_n(lo, 3, std::numeric_limits<double>::infinity());
    std::fill_n(hi, 3, -std::numeric_limits<double>::infinity());
    auto include = [&](const preview::Point& p) {
      const double coordinates[] = {p.x, p.y, p.z};
      for (int i = 0; i < 3; ++i)
      {
        if (!std::isfinite(coordinates[i]))
          return false;
        lo[i] = std::min(lo[i], coordinates[i]);
        hi[i] = std::max(hi[i], coordinates[i]);
      }
      return true;
    };
    for (const auto& triangle : mesh.triangles)
      for (const auto& point : triangle.p)
        if (!include(point))
          return false;
    for (const auto& line : mesh.lines)
      for (const auto& point : line.ends)
        if (!include(point))
          return false;
    for (int i = 0; i < 3; ++i)
      center[i] = (hi[i] + lo[i]) * 0.5;
    const double radius = 0.5 * std::hypot(hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]);
    if (!(radius > 0) || !std::isfinite(radius))
      return false;

    PIXELFORMATDESCRIPTOR format{};
    format.nSize = sizeof(format);
    format.nVersion = 1;
    format.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    format.iPixelType = PFD_TYPE_RGBA;
    format.cColorBits = 24;
    format.cDepthBits = 24;
    dc = GetDC(view);
    if (!dc)
      return false;
    const int pixelFormat = ChoosePixelFormat(dc, &format);
    if (!pixelFormat || !SetPixelFormat(dc, pixelFormat, &format))
      return false;
    gl = wglCreateContext(dc);
    if (!gl || !wglMakeCurrent(dc, gl))
      return false;
    display = glGenLists(1);
    if (display)
    {
      auto vertex = [&](const preview::Point& point) {
        glVertex3d((point.x - center[0]) / radius, (point.y - center[1]) / radius,
                   (point.z - center[2]) / radius);
      };
      glNewList(display, GL_COMPILE);
      glEnable(GL_LIGHTING);
      glBegin(GL_TRIANGLES);
      for (const auto& triangle : mesh.triangles)
      {
        glColor3f(triangle.color.x, triangle.color.y, triangle.color.z);
        for (int i = 0; i < 3; ++i)
        {
          glNormal3f(triangle.n[i].x, triangle.n[i].y, triangle.n[i].z);
          vertex(triangle.p[i]);
        }
      }
      glEnd();
      glDisable(GL_LIGHTING);
      glColor3f(0.15f, 0.24f, 0.37f);
      glBegin(GL_LINES);
      for (const auto& line : mesh.lines)
        for (const auto& point : line.ends)
          vertex(point);
      glEnd();
      glEndList();
      if (glGetError() != GL_NO_ERROR)
        display = 0;
    }
    wglMakeCurrent(nullptr, nullptr);
    return display != 0;
  }

  void Paint(HWND window)
  {
    PAINTSTRUCT paint{};
    HDC canvas = BeginPaint(window, &paint);
    RECT area{};
    GetClientRect(window, &area);
    const int width = area.right;
    const int height = area.bottom;
    if (display && width > 0 && height > 0 && wglMakeCurrent(dc, gl))
    {
      glViewport(0, 0, width, height);
      glClearColor(0.96f, 0.97f, 0.98f, 1.0f);
      glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
      glEnable(GL_DEPTH_TEST);
      glEnable(GL_LIGHT0);
      glEnable(GL_COLOR_MATERIAL);
      glColorMaterial(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE);
      glLightModeli(GL_LIGHT_MODEL_TWO_SIDE, GL_TRUE);
      glMatrixMode(GL_PROJECTION);
      glLoadIdentity();
      const double span = 1.12 / zoom;
      const double scaleX = span * width / std::min(width, height);
      const double scaleY = span * height / std::min(width, height);
      glOrtho(-scaleX, scaleX, -scaleY, scaleY, -4, 4);
      glMatrixMode(GL_MODELVIEW);
      glLoadIdentity();
      const GLfloat light[] = {-0.35f, 0.5f, 1.0f, 0.0f};
      glLightfv(GL_LIGHT0, GL_POSITION, light);
      glTranslated(2 * panX * scaleX / width, -2 * panY * scaleY / height, 0);
      glRotated(elevation - 90, 1, 0, 0);
      glRotated(azimuth, 0, 0, 1);
      glCallList(display);
      SwapBuffers(dc);
      wglMakeCurrent(nullptr, nullptr);
    }
    else
    {
      FillRect(canvas, &area, GetSysColorBrush(COLOR_WINDOW));
      SetTextColor(canvas, GetSysColor(COLOR_WINDOWTEXT));
      SetBkMode(canvas, TRANSPARENT);
      DrawTextW(canvas, status, -1, &area, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_END_ELLIPSIS);
    }
    EndPaint(window, &paint);
  }

  static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
  {
    if (message == WM_NCCREATE)
      SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(
        reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams));
    auto* self = reinterpret_cast<Provider*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    return self ? self->OnMessage(window, message, wparam, lparam)
                : DefWindowProcW(window, message, wparam, lparam);
  }

  LRESULT OnMessage(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
  {
    switch (message)
    {
      case WM_TIMER: FinishLoad(); return 0;
      case WM_PAINT: Paint(window); return 0;
      case WM_ERASEBKGND: return 1;
      case WM_SIZE: InvalidateRect(window, nullptr, FALSE); return 0;
      case WM_COMMAND:
        if (LOWORD(wparam) == 1)
        {
          ResetCamera();
          return 0;
        }
        break;
      case WM_LBUTTONDOWN:
      case WM_MBUTTONDOWN:
      case WM_RBUTTONDOWN:
        ::SetFocus(window);
        SetCapture(window);
        dragging = message;
        panning = message != WM_LBUTTONDOWN || (wparam & MK_SHIFT);
        moved = false;
        last = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        return 0;
      case WM_MOUSEMOVE:
        if (dragging)
        {
          const POINT now{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
          const LONG dx = now.x - last.x;
          const LONG dy = now.y - last.y;
          last = now;
          moved |= dx != 0 || dy != 0;
          if (panning)
          {
            panX += dx;
            panY += dy;
          }
          else
          {
            azimuth = std::remainder(azimuth + dx * 0.5, 360.0);
            elevation = std::clamp(elevation + dy * 0.5, -89.0, 89.0);
          }
          InvalidateRect(window, nullptr, FALSE);
        }
        return 0;
      case WM_LBUTTONUP:
      case WM_MBUTTONUP:
      case WM_RBUTTONUP:
        if ((message == WM_LBUTTONUP && dragging == WM_LBUTTONDOWN)
            || (message == WM_MBUTTONUP && dragging == WM_MBUTTONDOWN)
            || (message == WM_RBUTTONUP && dragging == WM_RBUTTONDOWN))
        {
          const bool rightClick = message == WM_RBUTTONUP && !moved;
          ReleaseCapture();
          if (rightClick)
            break;
        }
        return 0;
      case WM_CAPTURECHANGED: dragging = 0; return 0;
      case WM_MOUSEWHEEL:
        zoom = std::clamp(zoom * std::pow(1.17, GET_WHEEL_DELTA_WPARAM(wparam) / 120.0), 0.1, 30.0);
        InvalidateRect(window, nullptr, FALSE);
        return 0;
      case WM_NCDESTROY:
        if (gl)
          wglDeleteContext(gl);
        if (dc)
          ReleaseDC(window, dc);
        gl = nullptr;
        dc = nullptr;
        display = 0;
        dragging = 0;
        view = fit = nullptr;
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        break;
    }
    return DefWindowProcW(window, message, wparam, lparam);
  }

  std::atomic<ULONG> refs{1};
  ComPtr<IStream> stream;
  ComPtr<IUnknown> site;
  std::shared_ptr<Request> request;
  HWND host{}, view{}, fit{};
  RECT bounds{};
  HDC dc{};
  HGLRC gl{};
  GLuint display{};
  double center[3]{};
  double azimuth{}, elevation{}, zoom{1}, panX{}, panY{};
  POINT last{};
  UINT dragging{};
  bool panning{};
  bool moved{};
  const wchar_t* status = L"Loading STEP preview...";
};

class Factory final : public IClassFactory
{
  IFACEMETHODIMP QueryInterface(REFIID iid, void** result) override
  {
    const QITAB table[] = { QITABENT(Factory, IClassFactory), {nullptr, 0} };
    return QISearch(this, table, iid, result);
  }
  IFACEMETHODIMP_(ULONG) AddRef() override { return ++objects; }
  IFACEMETHODIMP_(ULONG) Release() override { return --objects; }
  IFACEMETHODIMP LockServer(BOOL lock) override { lock ? ++locks : --locks; return S_OK; }
  IFACEMETHODIMP CreateInstance(IUnknown* outer, REFIID iid, void** result) override
  {
    if (!result)
      return E_POINTER;
    *result = nullptr;
    if (outer)
      return CLASS_E_NOAGGREGATION;
    auto* provider = new (std::nothrow) Provider();
    if (!provider)
      return E_OUTOFMEMORY;
    HRESULT hr = provider->QueryInterface(iid, result);
    provider->Release();
    return hr;
  }
} factory;
}

BOOL APIENTRY DllMain(HMODULE instance, DWORD reason, LPVOID)
{
  if (reason == DLL_PROCESS_ATTACH)
    module = instance;
  return TRUE;
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void** result)
{
  return IsEqualCLSID(clsid, ProviderId) ? static_cast<IClassFactory&>(factory).QueryInterface(iid, result)
                                       : CLASS_E_CLASSNOTAVAILABLE;
}

STDAPI DllCanUnloadNow()
{
  if (objects != 0 || locks != 0)
    return S_FALSE;
  UnregisterClassW(WindowClass, module);
  return S_OK;
}
