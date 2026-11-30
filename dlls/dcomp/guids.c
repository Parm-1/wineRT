/*
 * DirectComposition interface identifiers
 *
 * Copyright 2026 Parminder Sandhal
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include "initguid.h"
#include "dcomp_private.h"
#include "d3d11.h"
#include "dcomp.h"
#include "d2d1_3.h"

#define WIDL_using_Windows_UI_Composition
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_System
#include "activation.h"
#include "windows.ui.composition.h"
#include "windows.system.h"
