#include <windows.h>
#include <objbase.h>

STDAPI DllGetClassObject(_In_ REFCLSID, _In_ REFIID, _Outptr_ LPVOID*) { return CLASS_E_CLASSNOTAVAILABLE; }
STDAPI DllCanUnloadNow() { return S_FALSE; }
