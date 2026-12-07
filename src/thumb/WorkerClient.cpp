#include "WorkerClient.h"
#include "WorkerProtocol.h"

#include <cstring>
#include <memory>
#include <type_traits>
#include <vector>

namespace
{
struct CloseHandleOnExit
{
  void operator()(void* handle) const { CloseHandle(handle); }
};
using Handle = std::unique_ptr<void, CloseHandleOnExit>;

struct UnmapOnExit
{
  void operator()(char* view) const { UnmapViewOfFile(view); }
};

struct DeleteAttributes
{
  void operator()(LPPROC_THREAD_ATTRIBUTE_LIST list) const { DeleteProcThreadAttributeList(list); }
};
}

static HRESULT RunStepWorker(HMODULE module, const std::string& input, unsigned side,
                             HANDLE cancel, void* output, size_t outputBytes)
{
  if (input.empty() || input.size() > thumb::MaxInput)
    return E_INVALIDARG;
  wchar_t modulePath[32768];
  const DWORD length = GetModuleFileNameW(module, modulePath, ARRAYSIZE(modulePath));
  if (!length || length == ARRAYSIZE(modulePath))
    return E_FAIL;
  std::wstring worker(modulePath, length);
  worker.resize(worker.find_last_of(L'\\') + 1);
  worker += L"StepThumbWorker.exe";

  SECURITY_ATTRIBUTES inheritable{sizeof(inheritable), nullptr, TRUE};
  Handle mapping(CreateFileMappingW(INVALID_HANDLE_VALUE, &inheritable, PAGE_READWRITE, 0,
                                    static_cast<DWORD>(input.size() + outputBytes), nullptr));
  if (!mapping)
    return HRESULT_FROM_WIN32(GetLastError());
  std::unique_ptr<char, UnmapOnExit> data(
    static_cast<char*>(MapViewOfFile(mapping.get(), FILE_MAP_WRITE, 0, 0, 0)));
  if (!data)
    return HRESULT_FROM_WIN32(GetLastError());
  std::memcpy(data.get(), input.data(), input.size());

  Handle job(CreateJobObjectW(nullptr, nullptr));
  if (!job)
    return HRESULT_FROM_WIN32(GetLastError());
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
  limits.BasicLimitInformation.LimitFlags =
    JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_PROCESS_MEMORY | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
  limits.BasicLimitInformation.ActiveProcessLimit = 1;
  limits.ProcessMemoryLimit = 1024ull * 1024 * 1024;
  if (!SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
    return HRESULT_FROM_WIN32(GetLastError());

  SIZE_T attributeBytes = 0;
  InitializeProcThreadAttributeList(nullptr, 2, 0, &attributeBytes);
  std::vector<std::max_align_t> storage((attributeBytes + sizeof(std::max_align_t) - 1) /
                                        sizeof(std::max_align_t));
  auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
  if (!InitializeProcThreadAttributeList(list, 2, 0, &attributeBytes))
    return HRESULT_FROM_WIN32(GetLastError());
  std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>, DeleteAttributes> attributes(list);
  HANDLE inherited = mapping.get();
  HANDLE jobHandle = job.get();
  if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                 &inherited, sizeof(inherited), nullptr, nullptr)
      || !UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST,
                                    &jobHandle, sizeof(jobHandle), nullptr, nullptr))
    return HRESULT_FROM_WIN32(GetLastError());

  STARTUPINFOEXW startup{};
  startup.StartupInfo.cb = sizeof(startup);
  startup.lpAttributeList = list;
  PROCESS_INFORMATION process{};
  std::wstring command = L"\"" + worker + L"\" "
    + std::to_wstring(reinterpret_cast<uintptr_t>(inherited)) + L" "
    + std::to_wstring(input.size()) + L" " + std::to_wstring(side);
  const auto directory = worker.substr(0, worker.find_last_of(L'\\'));
  if (!CreateProcessW(worker.c_str(), command.data(), nullptr, nullptr, TRUE,
                      EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr,
                      directory.c_str(), &startup.StartupInfo, &process))
    return HRESULT_FROM_WIN32(GetLastError());
  Handle workerProcess(process.hProcess);
  Handle workerThread(process.hThread);

  HANDLE handles[] = {workerProcess.get(), cancel};
  const DWORD wait = WaitForMultipleObjects(cancel ? 2 : 1, handles, FALSE, thumb::TimeoutMs);
  if (wait == WAIT_TIMEOUT)
    return HRESULT_FROM_WIN32(ERROR_TIMEOUT); // closing the job terminates the worker
  if (wait == WAIT_OBJECT_0 + 1)
    return HRESULT_FROM_WIN32(ERROR_CANCELLED);
  DWORD exitCode = 0;
  if (wait != WAIT_OBJECT_0 || !GetExitCodeProcess(workerProcess.get(), &exitCode) || exitCode != 0)
    return E_FAIL;
  std::memcpy(output, data.get() + input.size(), outputBytes);
  return S_OK;
}

HRESULT RenderInWorker(HMODULE module, const std::string& input, unsigned side, void* pixels)
{
  return RunStepWorker(module, input, side, nullptr, pixels, thumb::PixelBytes(side));
}

HRESULT MeshInWorker(HMODULE module, const std::string& input, HANDLE cancel, preview::Mesh& mesh)
{
  std::vector<char> data(preview::BufferBytes);
  HRESULT hr = RunStepWorker(module, input, 0, cancel, data.data(), data.size());
  if (FAILED(hr))
    return hr;
  preview::Counts counts{};
  std::memcpy(&counts, data.data(), sizeof(counts));
  if (counts.triangles > preview::MaxTriangles || counts.lines > preview::MaxLines
      || (!counts.triangles && !counts.lines))
    return E_FAIL;
  mesh.triangles.resize(counts.triangles);
  mesh.lines.resize(counts.lines);
  const auto triangleBytes = counts.triangles * sizeof(preview::Triangle);
  if (counts.triangles)
    std::memcpy(mesh.triangles.data(), data.data() + sizeof(counts), triangleBytes);
  if (counts.lines)
    std::memcpy(mesh.lines.data(), data.data() + sizeof(counts) + triangleBytes,
                counts.lines * sizeof(preview::Line));
  return S_OK;
}
