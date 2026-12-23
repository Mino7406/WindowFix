// Stand-in for another taskbar tool: connects to XAML, watches the tree, does nothing and never leaves.
#include "fake_taskbar.h"

#include <unknwn.h>
#include <ocidl.h>
#include <xamlom.h>

#include <winrt/base.h>

namespace winrt
{
    template <>
    bool is_guid_of<IVisualTreeServiceCallback2>(guid const& id) noexcept
    {
        return is_guid_of<IVisualTreeServiceCallback2, IVisualTreeServiceCallback>(id);
    }
}

namespace
{
    struct Watcher : winrt::implements<Watcher, IVisualTreeServiceCallback2>
    {
        HRESULT STDMETHODCALLTYPE OnVisualTreeChange(ParentChildRelation, VisualElement, VisualMutationType) noexcept override
        {
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE OnElementStateChanged(InstanceHandle, VisualElementState, LPCWSTR) noexcept override
        {
            return S_OK;
        }
    };

    DWORD WINAPI Watch(void* parameter)
    {
        winrt::init_apartment();
        auto* service = static_cast<IVisualTreeService*>(parameter); // kept for good
        if (SUCCEEDED(service->AdviseVisualTreeChange(winrt::make<Watcher>().as<IVisualTreeServiceCallback>().get())))
        {
            HWND window = nullptr;
            DWORD owner = 0;
            while ((window = FindWindowExW(nullptr, window, fake::kTrayClass, nullptr)) != nullptr)
                if (GetWindowThreadProcessId(window, &owner) && owner == GetCurrentProcessId())
                    SetPropW(window, fake::kOtherTapReady, reinterpret_cast<HANDLE>(static_cast<uintptr_t>(1)));
        }
        return 0;
    }

    struct Tap : winrt::implements<Tap, IObjectWithSite>
    {
        HRESULT STDMETHODCALLTYPE SetSite(IUnknown* site) noexcept override
        {
            HMODULE self = nullptr;
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                reinterpret_cast<LPCWSTR>(&Watch), &self);
            IVisualTreeService* service = nullptr;
            if (site && SUCCEEDED(site->QueryInterface(IID_PPV_ARGS(&service))))
                if (const HANDLE thread = CreateThread(nullptr, 0, Watch, service, 0, nullptr))
                    CloseHandle(thread);
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetSite(REFIID, void**) noexcept override { return E_NOTIMPL; }
    };

    struct Factory : winrt::implements<Factory, IClassFactory>
    {
        HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown*, REFIID id, void** object) noexcept override
        {
            return winrt::make<Tap>()->QueryInterface(id, object);
        }
        HRESULT STDMETHODCALLTYPE LockServer(BOOL) noexcept override { return S_OK; }
    };
}

STDAPI DllGetClassObject(_In_ REFCLSID classId, _In_ REFIID id, _Outptr_ LPVOID* object)
{
    if (classId != fake::kOtherTapClsid)
        return CLASS_E_CLASSNOTAVAILABLE;
    return winrt::make<Factory>()->QueryInterface(id, object);
}

STDAPI DllCanUnloadNow()
{
    return S_FALSE;
}
