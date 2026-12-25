// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

// Each executable target compiles this file with its own settings, so it must stand alone.
namespace NMib::NPlatform
{
	extern bool g_bUnixPermissions;
	constinit bool g_bUnixPermissions = true;
}
