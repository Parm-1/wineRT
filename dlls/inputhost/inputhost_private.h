/*
 * Copyright 2026 Parm-1
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "wine/inputhost.h"

static const WCHAR site_name[] = L"Windows.UI.Internal.Input.InputSite";
static const WCHAR configuration_name[] = L"Windows.UI.Internal.Input.ActivationConfigurationInputObject";

HRESULT WINAPI get_input_site( IInspectable *iface, IInspectable *host, IInspectable **out );
HRESULT WINAPI get_input_configuration( IInspectable *iface, IInspectable *site, IInspectable **out );
