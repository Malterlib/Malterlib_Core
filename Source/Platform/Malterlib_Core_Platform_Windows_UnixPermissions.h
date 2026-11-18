// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once

#include <Mib/Core/Core>
#include <Windows.h>

namespace NMib::NPlatform
{
	// Windows executable targets enable this by default. See Documentation/WindowsUnixPermissions.md.
	extern bool g_bUnixPermissions;

	inline constexpr DWORD gc_UnixPermissions_DifferentFile = 0x20000001; // Bit 29 marks application-defined errors.
	NStr::CStr fg_UnixPermissions_GetErrorStr(DWORD _Error);

	struct CUnixPermissionsFile
	{
		enum class EFollow : uint8
		{
			mc_All
			, mc_ExceptLinks // Open native links themselves and try to follow other reparse points.
			, mc_None
		};

		enum class EStream : uint8
		{
			mc_Missing
			, mc_Unknown // Check by name if the caller needs to know whether the stream exists.
			, mc_Exists
		};

		CUnixPermissionsFile() = default;
		CUnixPermissionsFile(CUnixPermissionsFile const &_Other) = delete;
		~CUnixPermissionsFile();

		CUnixPermissionsFile &operator = (CUnixPermissionsFile const &_Other) = delete;

		DWORD f_Open(ch16 const *_pPath, DWORD _Access, EFollow _Follow, DWORD _KnownAttributes = INVALID_FILE_ATTRIBUTES);
		DWORD f_OpenTarget(ch16 const *_pPath, DWORD _Access);
		DWORD f_Reopen(ch16 const *_pPath, DWORD _Access, EFollow _Follow);
		DWORD f_Borrow(HANDLE _pFile, DWORD _Access);
		void f_Close();

		bool f_IsReparsePoint() const;
		bool f_IsNativeLink() const;
		bool f_IsRemote() const;
		bool f_HasPermissions() const;
		EStream f_FindStream(ch16 const *_pName) const;
		bool f_GetPath(ch16 (&o_Path)[1024], DWORD _Flags = FILE_NAME_NORMALIZED | VOLUME_NAME_DOS) const;
		bool f_IsVolumeRoot(bool _bRemote) const;
		bool f_IsSameFile(HANDLE _pFile) const;

		HANDLE m_pFile = INVALID_HANDLE_VALUE;
		DWORD m_Access = 0;       // Requested access on the successful open, or the mask supplied to f_Borrow.
		DWORD m_Attributes = 0;
		DWORD m_ReparseTag = 0;
		DWORD m_Error = 0;        // First open error if a retry succeeded with fewer rights.
		bool m_bFollowed = false; // Set for owned handles opened without FILE_FLAG_OPEN_REPARSE_POINT.

	private:
		DWORD fp_Open(ch16 const *_pPath, DWORD _Access, DWORD _Flags);
		DWORD fp_ReadAttributes();

		bool mp_bOwnsHandle = false;
	};

	// File creation can precede memory manager initialization, so the ACL must fit inline.
	struct CUnixPermissionsSecurity
	{
		DWORD f_CreateForNew(ch16 const *_pPath, NFile::EFileAttrib _Attributes, bool _bDirectory = false);
		bool f_IsAppliedTo(CUnixPermissionsFile const &_File, NFile::EFileAttrib _Attributes) const;

		SECURITY_DESCRIPTOR m_Descriptor;
		alignas(DWORD) uint8 m_AclData[2048];
		alignas(DWORD) uint8 m_Group[SECURITY_MAX_SID_SIZE]; // Primary group SID used to build the initial DACL.
		ch16 m_Directory[1024]; // NT path of the parent used for the DACL, or empty.
	};

	uint32 fg_UnixPermissions_ToMode(NFile::EFileAttrib _Attributes);
	NFile::EFileAttrib fg_UnixPermissions_FromMode(uint32 _Mode);

	enum class EUnixPermissionsLink : uint8
	{
		mc_None
		, mc_Emulated // Emulated link without the directory flag
		, mc_EmulatedDirectory
		, mc_Native   // Change the native link itself instead of its target
	};

	bool fg_UnixPermissions_HasPermissions(ch16 const *_pPath, bool _bOnLink);
	DWORD fg_UnixPermissions_Set(ch16 const *_pPath, NFile::EFileAttrib _Attributes, EUnixPermissionsLink _Link = EUnixPermissionsLink::mc_None, HANDLE _pOpenFile = nullptr);
	DWORD fg_UnixPermissions_Set(CUnixPermissionsFile &_File, ch16 const *_pPath, NFile::EFileAttrib _Attributes, EUnixPermissionsLink _Link);
	DWORD fg_UnixPermissions_SetMode(ch16 const *_pPath, NFile::EFileAttrib _Attributes, bool _bOnLink, NFile::EFileAttrib _LinkFlags = NFile::EFileAttrib_None, HANDLE _pOpenFile = nullptr);
	DWORD fg_UnixPermissions_Get(ch16 const *_pPath, NFile::EFileAttrib &o_Attributes, bool _bOnLink = false);
	DWORD fg_UnixPermissions_Get(CUnixPermissionsFile const &_File, NFile::EFileAttrib &o_Attributes);
	bool fg_UnixPermissions_HasExplicit(CUnixPermissionsFile const &_File);
	bool fg_UnixPermissions_IsNativeLink(ch16 const *_pPath);
	NFile::EFileAttrib fg_UnixPermissions_GetEmulatedLinkFlags(ch16 const *_pPath);
	NFile::EFileAttrib fg_UnixPermissions_GetEmulatedLinkFlags(CUnixPermissionsFile const &_File);
	EUnixPermissionsLink fg_UnixPermissions_LinkFromFlags(NFile::EFileAttrib _Attributes);
	EUnixPermissionsLink fg_UnixPermissions_GetLink(ch16 const *_pPath, bool _bFollowLinks);
	EUnixPermissionsLink fg_UnixPermissions_GetLink(CUnixPermissionsFile const &_File, ch16 const *_pPath);
	EUnixPermissionsLink fg_UnixPermissions_GetLink(CUnixPermissionsFile const &_File, ch16 const *_pPath, CUnixPermissionsFile::EStream _Stream);

	inline constexpr ch16 gc_AttributeStream[] = L":IdsExtAttribs:$DATA";

	enum class EUnixPermissionsClass : uint8
	{
		mc_User
		, mc_Group
	};

	DWORD fg_UnixPermissions_GetAccount(ch16 const *_pPath, bool _bOnLink, EUnixPermissionsClass _Class, NStr::CStr &o_Name);
	DWORD fg_UnixPermissions_SetAccount(ch16 const *_pPath, bool _bOnLink, EUnixPermissionsClass _Class, NStr::CStr const &_Name, HANDLE _pOpenFile = nullptr);
}
