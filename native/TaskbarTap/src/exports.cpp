// The four functions WindowFix calls. They run inside WindowFix, not inside Explorer.
#include "host_client.h"
#include "injector.h"
#include "wf_taskbar.h"

static_assert(sizeof(WfTaskbarAppearance) == 16);

namespace
{
    wf::HostClient client; // nothing to clean up at exit

    template <typename F>
    HRESULT Guarded(F&& body) noexcept
    {
        try
        {
            return body();
        }
        catch (...)
        {
            return E_FAIL;
        }
    }
}

HRESULT __stdcall WfTaskbar_GetVersion(uint32_t* version)
{
    if (!version)
        return E_INVALIDARG;
    *version = WF_TASKBAR_API_VERSION;
    return S_OK;
}

HRESULT __stdcall WfTaskbar_Attach(HWND taskbar, DWORD hostPid, DWORD timeoutMs)
{
    if (!taskbar || hostPid == 0)
        return E_INVALIDARG;
    return Guarded([&] { return client.Attach(taskbar, hostPid, timeoutMs, wf::LoadTapInto); });
}

HRESULT __stdcall WfTaskbar_Apply(const WfTaskbarAppearance* appearance)
{
    if (!appearance || appearance->size != sizeof(WfTaskbarAppearance) || appearance->style > WfTaskbarStyle_Glass)
        return E_INVALIDARG;
    return Guarded([&] { return client.Apply(*appearance); });
}

HRESULT __stdcall WfTaskbar_ApplyTo(HWND, const WfTaskbarAppearance*)
{
    return E_NOTIMPL;
}

HRESULT __stdcall WfTaskbar_Restore()
{
    return Guarded([] { return client.Restore(); });
}
