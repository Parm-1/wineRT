/* WinRT activation entry points for Windows.UI.Composition. */

#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "winstring.h"
#include "activation.h"
#include "wine/debug.h"

HRESULT dcomp_compositor_get_factory(IActivationFactory **out);
HRESULT dcomp_capabilities_get_factory(IActivationFactory **out);

WINE_DEFAULT_DEBUG_CHANNEL(dcomp);

HRESULT WINAPI DllGetActivationFactory(HSTRING classid, IActivationFactory **factory)
{
    const WCHAR *name;

    TRACE("classid %s, factory %p.\n", debugstr_hstring(classid), factory);
    if (!factory) return E_POINTER;
    *factory = NULL;
    if (!classid) return CLASS_E_CLASSNOTAVAILABLE;

    name = WindowsGetStringRawBuffer(classid, NULL);
    if (!lstrcmpW(name, L"Windows.UI.Composition.Compositor"))
        return dcomp_compositor_get_factory(factory);
    if (!lstrcmpW(name, L"Windows.UI.Composition.CompositionCapabilities"))
        return dcomp_capabilities_get_factory(factory);
    return CLASS_E_CLASSNOTAVAILABLE;
}
