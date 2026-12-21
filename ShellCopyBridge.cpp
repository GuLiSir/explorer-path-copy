#include <windows.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace
{
    const CLSID AbsoluteClass = {0x9afbcb2c, 0xd74c, 0x4327, {0x8b, 0xef, 0x1a, 0x96, 0x88, 0x4c, 0x1f, 0xbb}};
    const CLSID RelativeClass = {0x1bd2f0ea, 0x12d3, 0x4657, {0xad, 0xa6, 0x4e, 0x72, 0x67, 0x01, 0x5b, 0x7b}};
    HMODULE moduleHandle;
    LONG objectCount;

    HRESULT LastError()
    {
        return HRESULT_FROM_WIN32(GetLastError());
    }

    HRESULT LaunchCopyTool(const std::wstring& paths, bool relative, bool noUi)
    {
        wchar_t modulePath[32768];
        DWORD pathLength = GetModuleFileNameW(moduleHandle, modulePath, ARRAYSIZE(modulePath));
        if (pathLength == 0 || pathLength >= ARRAYSIZE(modulePath))
            return LastError();
        std::wstring program(modulePath, pathLength);
        program.resize(program.find_last_of(L'\\') + 1);
        program += L"ExplorerPathCopy.exe";

        // 用匿名共享内存一次传递全部路径。命令行只传句柄和长度，并限制可继承的句柄。
        if (paths.size() > MAXDWORD / sizeof(wchar_t))
            return HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW);
        DWORD bytes = static_cast<DWORD>(paths.size() * sizeof(wchar_t));
        SECURITY_ATTRIBUTES access = {sizeof(access), nullptr, TRUE};
        std::unique_ptr<void, decltype(&CloseHandle)> mapping(
            CreateFileMappingW(INVALID_HANDLE_VALUE, &access, PAGE_READWRITE, 0, bytes, nullptr), CloseHandle);
        if (!mapping)
            return LastError();
        std::unique_ptr<void, decltype(&UnmapViewOfFile)> view(
            MapViewOfFile(mapping.get(), FILE_MAP_WRITE, 0, 0, bytes), UnmapViewOfFile);
        if (!view)
            return LastError();
        std::memcpy(view.get(), paths.data(), bytes);

        std::wstring command = L"\"" + program + L"\"";
        command += relative ? L" --selection-relative " : L" --selection-absolute ";
        command += std::to_wstring(reinterpret_cast<ULONG_PTR>(mapping.get())) + L" " + std::to_wstring(paths.size());
        command += noUi ? L" 0" : L" 1";

        SIZE_T attributeBytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeBytes);
        if (attributeBytes == 0)
            return LastError();
        std::vector<BYTE> storage(attributeBytes);
        auto attributes = reinterpret_cast<PPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (!InitializeProcThreadAttributeList(attributes, 1, 0, &attributeBytes))
            return LastError();
        auto deleteAttributes = [](void* list) { DeleteProcThreadAttributeList(static_cast<PPROC_THREAD_ATTRIBUTE_LIST>(list)); };
        std::unique_ptr<void, decltype(deleteAttributes)> attributeGuard(attributes, deleteAttributes);
        HANDLE childHandle = mapping.get();
        if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
            &childHandle, sizeof(childHandle), nullptr, nullptr))
            return LastError();

        STARTUPINFOEXW startup = {};
        startup.StartupInfo.cb = sizeof(startup);
        startup.lpAttributeList = attributes;
        PROCESS_INFORMATION child = {};
        if (!CreateProcessW(program.c_str(), &command[0], nullptr, nullptr, TRUE,
            EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &startup.StartupInfo, &child))
            return LastError();
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
        return S_OK;
    }

    class CopyCommand final : public IExecuteCommand, public IObjectWithSelection
    {
    public:
        explicit CopyCommand(bool relative) : relative_(relative) { InterlockedIncrement(&objectCount); }

        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** result) override
        {
            *result = nullptr;
            if (iid == IID_IUnknown || iid == __uuidof(IExecuteCommand))
                *result = static_cast<IExecuteCommand*>(this);
            else if (iid == __uuidof(IObjectWithSelection))
                *result = static_cast<IObjectWithSelection*>(this);
            else
                return E_NOINTERFACE;
            AddRef();
            return S_OK;
        }

        ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs_); }
        ULONG STDMETHODCALLTYPE Release() override
        {
            ULONG refs = InterlockedDecrement(&refs_);
            if (refs == 0)
                delete this;
            return refs;
        }

        HRESULT STDMETHODCALLTYPE SetSelection(IShellItemArray* items) override { items_ = items; return S_OK; }
        HRESULT STDMETHODCALLTYPE GetSelection(REFIID iid, void** items) override
        {
            *items = nullptr;
            return items_ ? items_->QueryInterface(iid, items) : E_FAIL;
        }

        HRESULT STDMETHODCALLTYPE SetKeyState(DWORD) override { return S_OK; }
        HRESULT STDMETHODCALLTYPE SetParameters(PCWSTR) override { return S_OK; }
        HRESULT STDMETHODCALLTYPE SetPosition(POINT) override { return S_OK; }
        HRESULT STDMETHODCALLTYPE SetShowWindow(int) override { return S_OK; }
        HRESULT STDMETHODCALLTYPE SetNoShowUI(BOOL value) override { noUi_ = value != FALSE; return S_OK; }
        HRESULT STDMETHODCALLTYPE SetDirectory(PCWSTR) override { return S_OK; }

        HRESULT STDMETHODCALLTYPE Execute() override
        {
            if (!items_)
                return E_FAIL;
            if (relative_ && noUi_)
                return E_ABORT;

            try
            {
                DWORD count = 0;
                HRESULT result = items_->GetCount(&count);
                if (FAILED(result))
                    return result;
                if (count == 0)
                    return E_INVALIDARG;

                // 先读取整个选区，任何一项取不到文件系统路径时都不启动复制。
                std::wstring paths;
                for (DWORD index = 0; index < count; ++index)
                {
                    ComPtr<IShellItem> item;
                    result = items_->GetItemAt(index, &item);
                    if (FAILED(result))
                        return result;
                    PWSTR name = nullptr;
                    result = item->GetDisplayName(SIGDN_FILESYSPATH, &name);
                    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> path(name, CoTaskMemFree);
                    if (FAILED(result) || !path)
                        return FAILED(result) ? result : E_FAIL;
                    paths.append(path.get());
                    paths.push_back(L'\0');
                }
                return LaunchCopyTool(paths, relative_, noUi_);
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
        ~CopyCommand() { InterlockedDecrement(&objectCount); }

        LONG refs_ = 1;
        ComPtr<IShellItemArray> items_;
        const bool relative_;
        bool noUi_ = false;
    };

    class CopyFactory final : public IClassFactory
    {
    public:
        explicit CopyFactory(bool relative) : relative_(relative) { InterlockedIncrement(&objectCount); }

        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** result) override
        {
            *result = nullptr;
            if (iid != IID_IUnknown && iid != IID_IClassFactory)
                return E_NOINTERFACE;
            *result = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }

        ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs_); }
        ULONG STDMETHODCALLTYPE Release() override
        {
            ULONG refs = InterlockedDecrement(&refs_);
            if (refs == 0)
                delete this;
            return refs;
        }

        HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer, REFIID iid, void** result) override
        {
            *result = nullptr;
            if (outer)
                return CLASS_E_NOAGGREGATION;
            auto command = new (std::nothrow) CopyCommand(relative_);
            if (!command)
                return E_OUTOFMEMORY;
            HRESULT status = command->QueryInterface(iid, result);
            command->Release();
            return status;
        }

        HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) override
        {
            if (lock)
                InterlockedIncrement(&objectCount);
            else
                InterlockedDecrement(&objectCount);
            return S_OK;
        }

    private:
        ~CopyFactory() { InterlockedDecrement(&objectCount); }
        LONG refs_ = 1;
        const bool relative_;
    };
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
        moduleHandle = instance;
    return TRUE;
}

#ifdef _M_IX86
#pragma comment(linker, "/EXPORT:DllGetClassObject=_DllGetClassObject@12,PRIVATE")
#pragma comment(linker, "/EXPORT:DllCanUnloadNow=_DllCanUnloadNow@0,PRIVATE")
#else
#pragma comment(linker, "/EXPORT:DllGetClassObject,PRIVATE")
#pragma comment(linker, "/EXPORT:DllCanUnloadNow,PRIVATE")
#endif

STDAPI DllGetClassObject(REFCLSID classId, REFIID iid, void** result)
{
    *result = nullptr;
    if (classId != AbsoluteClass && classId != RelativeClass)
        return CLASS_E_CLASSNOTAVAILABLE;
    auto factory = new (std::nothrow) CopyFactory(classId == RelativeClass);
    if (!factory)
        return E_OUTOFMEMORY;
    HRESULT status = factory->QueryInterface(iid, result);
    factory->Release();
    return status;
}

STDAPI DllCanUnloadNow()
{
    return InterlockedCompareExchange(&objectCount, 0, 0) == 0 ? S_OK : S_FALSE;
}
