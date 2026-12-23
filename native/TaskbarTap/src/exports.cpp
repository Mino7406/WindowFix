// The five functions WindowFix calls. They run inside WindowFix, not inside Explorer.
#include "host_client.h"
#include "injector.h"
#include "wf_taskbar.h"

static_assert(sizeof(WfTaskbarAppearance) == 16);

namespace
{
    wf::HostClient client; // nothing to clean up at exit

    bool Valid(const WfTaskbarAppearance* look)
    {
        return look && look->size == sizeof(WfTaskbarAppearance) && look->style <= WfTaskbarStyle_Normal;
    }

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
    if (!Valid(appearance))
        return E_INVALIDARG;
    return Guarded([&] { return client.Apply(*appearance); });
}

HRESULT __stdcall WfTaskbar_ApplyTo(HWND taskbar, const WfTaskbarAppearance* appearance)
{
    if (!taskbar || !Valid(appearance))
        return E_INVALIDARG;
    return Guarded([&] { return client.ApplyTo(taskbar, *appearance); });
}

HRESULT __stdcall WfTaskbar_Restore()
{
    return Guarded([] { return client.Restore(); });
}
