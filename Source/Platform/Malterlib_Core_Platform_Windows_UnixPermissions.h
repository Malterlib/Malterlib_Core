// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once

#include <Mib/Core/Core>
#include <Windows.h>

namespace NMib::NPlatform
{
	// Windows executable targets enable this by default. See Documentation/WindowsUnixPermissions.md.
	extern bool g_bUnixPermissions;

	// File creation can precede memory manager initialization, so the ACL must fit inline.
	struct CUnixPermissionsSecurity
	{
		DWORD f_CreateForNew(ch16 const *_pPath, NFile::EFileAttrib _Attributes);

		SECURITY_DESCRIPTOR m_Descriptor;
		alignas(DWORD) uint8 m_AclData[2048];
	};

	uint32 fg_UnixPermissions_ToMode(NFile::EFileAttrib _Attributes);
	NFile::EFileAttrib fg_UnixPermissions_FromMode(uint32 _Mode);

	DWORD fg_UnixPermissions_Set(ch16 const *_pPath, NFile::EFileAttrib _Attributes);
	DWORD fg_UnixPermissions_Get(ch16 const *_pPath, NFile::EFileAttrib &o_Attributes);
	bool fg_UnixPermissions_Has(ch16 const *_pPath);
}
