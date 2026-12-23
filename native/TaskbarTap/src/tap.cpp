// Entry into Explorer. The XAML runtime loads this DLL there, creates the object below and hands it the diagnostics
// service of the process. Both happen on one of Explorer's UI threads, so everything slow moves to other threads.
#include "injector.h"
#include "painter.h"
#include "server.h"
#include "xaml.h"

#include <ocidl.h>
#include <xamlom.h>

namespace winrt
{
    template <>
    bool is_guid_of<IVisualTreeServiceCallback2>(guid const& id) noexcept
    {
        return is_guid_of<IVisualTreeServiceCallback2, IVisualTreeServiceCallback>(id);
    }
}

namespace wf
{
    namespace
    {
        // One per Explorer, never destroyed: at process exit other threads may still be using it.
        struct Runtime
        {
            Painter painter;
            TaskbarServer server{painter};
            std::mutex lock;
            bool serving = false; // guarded by lock

            static Runtime& Get()
            {
                static Runtime* runtime = new Runtime();
                return *runtime;
            }
        };

        // The XAML runtime allocates these strings for every report and leaves freeing them to the callback.
        struct ElementStrings
        {
            const VisualElement& element;
            ~ElementStrings()
            {
                SysFreeString(element.Type);
                SysFreeString(element.Name);
                SysFreeString(element.SrcInfo.FileName);
                SysFreeString(element.SrcInfo.Hash);
            }
        };

        // Reports every element that enters or leaves any XAML tree of the process, on the UI thread it happens on.
        struct TreeWatcher : winrt::implements<TreeWatcher, IVisualTreeServiceCallback2>
        {
            explicit TreeWatcher(winrt::com_ptr<IXamlDiagnostics> diagnostics) : diagnostics_(std::move(diagnostics)) {}

            HRESULT STDMETHODCALLTYPE OnVisualTreeChange(ParentChildRelation, VisualElement element,
                VisualMutationType change) noexcept override
            {
                const ElementStrings owned{element};
                try
                {
                    Painter& painter = Runtime::Get().painter;
                    if (change == Remove)
                        painter.ElementRemoved(element.Handle);
                    else if (const auto part = PartFromName(element.Name ? element.Name : L""))
                    {
                        if (const auto shape = Object(element.Handle).try_as<winrt::Windows::UI::Xaml::Shapes::Shape>())
                            painter.ShapeAdded(element.Handle, *part, shape);
                    }
                    else if (element.Type && wcscmp(element.Type, winrt::name_of<Source>().data()) == 0)
                        painter.SourceAdded(Object(element.Handle).as<Source>());
                }
                catch (...)
                {
                }
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE OnElementStateChanged(InstanceHandle, VisualElementState, LPCWSTR) noexcept override
            {
                return S_OK;
            }

        private:
            using Source = winrt::Windows::UI::Xaml::Hosting::DesktopWindowXamlSource;

            winrt::Windows::Foundation::IInspectable Object(InstanceHandle handle) const
            {
                winrt::Windows::Foundation::IInspectable object{nullptr};
                winrt::check_hresult(diagnostics_->GetIInspectableFromHandle(handle,
                    reinterpret_cast<::IInspectable**>(winrt::put_abi(object))));
                return object;
            }

            winrt::com_ptr<IXamlDiagnostics> diagnostics_;
        };

        DWORD WINAPI ServeThread(void*)
        {
            const HRESULT apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            Runtime& runtime = Runtime::Get();
            try
            {
                runtime.server.Run();
            }
            catch (...)
            {
            }
            if (SUCCEEDED(apartment))
                CoUninitialize();
            const std::scoped_lock hold(runtime.lock);
            runtime.serving = false;
            return 0;
        }

        // Not on a UI thread: this waits until every UI thread has walked its tree.
        DWORD WINAPI WatchThread(void* site)
        {
            Runtime& runtime = Runtime::Get();
            const HRESULT apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            HRESULT result = E_FAIL;
            try
            {
                winrt::com_ptr<IXamlDiagnostics> diagnostics;
                diagnostics.attach(static_cast<IXamlDiagnostics*>(site));
                const auto service = diagnostics.as<IVisualTreeService>();
                const auto watcher = winrt::make<TreeWatcher>(diagnostics);
                result = service->AdviseVisualTreeChange(watcher.as<IVisualTreeServiceCallback>().get());
            }
            catch (...)
            {
            }
            runtime.painter.WatchFailed(FAILED(result));
            if (SUCCEEDED(apartment))
                CoUninitialize();
            return 0;
        }

        bool StartThread(LPTHREAD_START_ROUTINE body, void* parameter)
        {
            const HANDLE thread = CreateThread(nullptr, 0, body, parameter, 0, nullptr);
            if (thread)
                CloseHandle(thread);
            return thread != nullptr;
        }

        void Start(IUnknown* site)
        {
            // XAML reports changes only to its newest diagnostics object, and that object ends the reports when it is
            // released. So it stays for the life of Explorer, even when something below fails.
            site->AddRef();
            // The XAML runtime drops its own reference to the DLL. Our threads and handlers live as long as Explorer.
            HMODULE self = nullptr;
            winrt::check_bool(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                reinterpret_cast<LPCWSTR>(&ServeThread), &self));

            Runtime& runtime = Runtime::Get();
            {
                const std::scoped_lock hold(runtime.lock);
                if (!runtime.serving)
                    runtime.serving = StartThread(ServeThread, nullptr);
            }
            // Watch even when an earlier connection does already: that one, for example from a slow first attempt, gets
            // no more reports. The painter knows the elements that are reported twice by their handle.
            winrt::com_ptr<IXamlDiagnostics> diagnostics;
            const HRESULT usable = site->QueryInterface(IID_PPV_ARGS(diagnostics.put()));
            runtime.painter.WatchFailed(false);
            if (SUCCEEDED(usable) && StartThread(WatchThread, diagnostics.get()))
                diagnostics.detach(); // now owned by the thread
            else
                runtime.painter.WatchFailed(true);
        }

        struct Tap : winrt::implements<Tap, IObjectWithSite>
        {
            HRESULT STDMETHODCALLTYPE SetSite(IUnknown* site) noexcept override
            {
                try
                {
                    if (site)
                        Start(site);
                    return S_OK;
                }
                catch (...)
                {
                    return winrt::to_hresult();
                }
            }

            HRESULT STDMETHODCALLTYPE GetSite(REFIID, void** site) noexcept override
            {
                if (site)
                    *site = nullptr;
                return E_NOTIMPL;
            }
        };

        struct TapFactory : winrt::implements<TapFactory, IClassFactory>
        {
            HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer, REFIID id, void** object) noexcept override
            {
                if (!object)
                    return E_POINTER;
                *object = nullptr;
                if (outer)
                    return CLASS_E_NOAGGREGATION;
                try
                {
                    return winrt::make<Tap>()->QueryInterface(id, object);
                }
                catch (...)
                {
                    return winrt::to_hresult();
                }
            }

            HRESULT STDMETHODCALLTYPE LockServer(BOOL) noexcept override { return S_OK; }
        };
    }
}

STDAPI DllGetClassObject(_In_ REFCLSID classId, _In_ REFIID id, _Outptr_ LPVOID* object)
{
    if (!object)
        return E_POINTER;
    *object = nullptr;
    if (classId != wf::kTapClsid)
        return CLASS_E_CLASSNOTAVAILABLE;
    try
    {
        return winrt::make<wf::TapFactory>()->QueryInterface(id, object);
    }
    catch (...)
    {
        return winrt::to_hresult();
    }
}

STDAPI DllCanUnloadNow()
{
    return S_FALSE; // Explorer may be executing our handlers at any time
}
