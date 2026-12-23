#include "host_client.h"

namespace wf
{
    HWND FindServer(DWORD) { return nullptr; }
    HRESULT HostClient::Attach(HWND, DWORD, DWORD, LoadTap) { return E_NOTIMPL; }
    HRESULT HostClient::Apply(const WfTaskbarAppearance&) { return E_NOTIMPL; }
    HRESULT HostClient::Restore() { return E_NOTIMPL; }
}
