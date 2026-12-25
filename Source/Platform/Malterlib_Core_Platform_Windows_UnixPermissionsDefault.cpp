// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include "Malterlib_Core_Platform_Windows_UnixPermissions.h"

// Keep the fallback in a separate object so the linker pulls it in only if the executable omits its own definition.
namespace NMib::NPlatform
{
	constinit bool g_bUnixPermissions = false;
}
