// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include "Malterlib_Core_Platform_Windows_UnixPermissions.h"

#include <AclAPI.h>

namespace NMib::NPlatform
{
	using namespace NMib::NFile;

	namespace
	{
		constexpr uint32 gc_Read = 4;
		constexpr uint32 gc_Write = 2;
		constexpr uint32 gc_Execute = 1;

		constexpr DWORD gc_StoredMode = READ_CONTROL; // The NULL SID entry needs a marker that Windows preserves as a valid file right.

		template <DWORD ...tp_SubAuthorities>
		struct TCWellKnownSid
		{
			PSID f_Get() const;

			SID_IDENTIFIER_AUTHORITY m_Authority;
			struct
			{
				BYTE m_Revision;
				BYTE m_nSubAuthorities;
				SID_IDENTIFIER_AUTHORITY m_Authority;
				DWORD m_SubAuthorities[sizeof...(tp_SubAuthorities)];
			}
			m_Sid{SID_REVISION, sizeof...(tp_SubAuthorities), m_Authority, {tp_SubAuthorities...}};
		};

		template <DWORD ...tp_SubAuthorities>
		PSID TCWellKnownSid<tp_SubAuthorities...>::f_Get() const
		{
			return const_cast<void *>(static_cast<void const *>(&m_Sid));
		}

		constexpr TCWellKnownSid<SECURITY_NULL_RID> gc_Nobody{SECURITY_NULL_SID_AUTHORITY};
		constexpr TCWellKnownSid<SECURITY_WORLD_RID> gc_Everyone{SECURITY_WORLD_SID_AUTHORITY};
		constexpr TCWellKnownSid<SECURITY_CREATOR_OWNER_RIGHTS_RID> gc_OwnerRights{SECURITY_CREATOR_SID_AUTHORITY};
		constexpr TCWellKnownSid<SECURITY_LOCAL_SYSTEM_RID> gc_System{SECURITY_NT_AUTHORITY};
		constexpr TCWellKnownSid<SECURITY_AUTHENTICATED_USER_RID> gc_AuthenticatedUsers{SECURITY_NT_AUTHORITY};
		constexpr TCWellKnownSid<SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS> gc_Administrators{SECURITY_NT_AUTHORITY};
		constexpr TCWellKnownSid<SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_USERS> gc_Users{SECURITY_NT_AUTHORITY};

		// Follow native links first. On ERROR_CANT_ACCESS_FILE, retry on the reparse point itself to support Unix sockets.
		// On failure, return INVALID_HANDLE_VALUE and leave the Windows error for GetLastError().
		HANDLE fg_OpenSecurity(ch16 const *_pPath, DWORD _Access)
		{
			HANDLE pFile = INVALID_HANDLE_VALUE;
			for (DWORD Flags : {FILE_FLAG_BACKUP_SEMANTICS, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT})
			{
				pFile = CreateFileW(_pPath, _Access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, Flags, nullptr);
				if (pFile != INVALID_HANDLE_VALUE || GetLastError() != ERROR_CANT_ACCESS_FILE)
					break;
			}

			return pFile;
		}

		constexpr DWORD gc_MaxPath = 1024;

		// Prefer the target path so its parent controls access. Fall back to the absolute input path, for example before creation.
		bool fg_GetRealPath(ch16 const *_pPath, ch16 (&o_Path)[gc_MaxPath])
		{
			DWORD nCharacters = 0;
			HANDLE pFile = CreateFileW(_pPath, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
			if (pFile != INVALID_HANDLE_VALUE)
			{
				nCharacters = GetFinalPathNameByHandleW(pFile, o_Path, gc_MaxPath, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
				CloseHandle(pFile);
			}
			if (!nCharacters)
				nCharacters = GetFullPathNameW(_pPath, gc_MaxPath, o_Path, nullptr);

			return nCharacters && nCharacters < gc_MaxPath;
		}

		struct CFileSecurity
		{
			CFileSecurity() = default;
			CFileSecurity(CFileSecurity const &_Other) = delete;
			~CFileSecurity();

			CFileSecurity &operator = (CFileSecurity const &_Other) = delete;

			DWORD f_Read(ch16 const *_pPath);

			PSID m_pOwner = nullptr;
			PSID m_pGroup = nullptr;
			PACL m_pAcl = nullptr; // A missing or null DACL allows full access. An empty DACL does not.
			PSECURITY_DESCRIPTOR m_pDescriptor = nullptr;

		private:
			alignas(void *) uint8 mp_Data[1024];
			bool mp_bAllocated = false;
		};

		CFileSecurity::~CFileSecurity()
		{
			if (mp_bAllocated)
				LocalFree(m_pDescriptor);
		}

		DWORD CFileSecurity::f_Read(ch16 const *_pPath)
		{
			constexpr SECURITY_INFORMATION c_Information = OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION;

			HANDLE pFile = fg_OpenSecurity(_pPath, READ_CONTROL);
			if (pFile == INVALID_HANDLE_VALUE)
				return GetLastError();

			auto Cleanup = g_OnScopeExit / [&]
				{
					CloseHandle(pFile);
				}
			;

			DWORD nBytes = 0;
			m_pDescriptor = mp_Data;
			if (!GetKernelObjectSecurity(pFile, c_Information, m_pDescriptor, sizeof(mp_Data), &nBytes))
			{
				if (DWORD Error = GetLastError(); Error != ERROR_INSUFFICIENT_BUFFER)
					return Error;

				m_pDescriptor = LocalAlloc(LMEM_FIXED, nBytes);
				if (!m_pDescriptor)
					return ERROR_NOT_ENOUGH_MEMORY;

				mp_bAllocated = true;
				if (!GetKernelObjectSecurity(pFile, c_Information, m_pDescriptor, nBytes, &nBytes))
					return GetLastError();
			}

			BOOL bDefaulted = FALSE;
			BOOL bPresent = FALSE;
			if
			(
				!GetSecurityDescriptorOwner(m_pDescriptor, &m_pOwner, &bDefaulted)
				|| !GetSecurityDescriptorGroup(m_pDescriptor, &m_pGroup, &bDefaulted)
				|| !GetSecurityDescriptorDacl(m_pDescriptor, &bPresent, &m_pAcl, &bDefaulted)
			)
			{
				return GetLastError();
			}

			if (!bPresent)
				m_pAcl = nullptr;

			// Some network file systems don't have them
			return m_pOwner && m_pGroup ? ERROR_SUCCESS : ERROR_NOT_SUPPORTED;
		}

		DWORD fg_BitsToRights(uint32 _Bits, bool _bDirectory)
		{
			DWORD Rights = 0;
			if (_Bits & gc_Read)
				Rights |= FILE_GENERIC_READ;
			if (_Bits & gc_Write)
				Rights |= FILE_GENERIC_WRITE | (_bDirectory ? FILE_DELETE_CHILD : 0);
			if (_Bits & gc_Execute)
				Rights |= FILE_GENERIC_EXECUTE;

			return Rights;
		}

		// Generic deny masks would also block shared rights such as FILE_READ_ATTRIBUTES.
		DWORD fg_BitsToDeniedRights(uint32 _Bits, bool _bDirectory)
		{
			DWORD Rights = 0;
			if (_Bits & gc_Read)
				Rights |= FILE_READ_DATA;
			if (_Bits & gc_Write)
				Rights |= FILE_WRITE_DATA | FILE_APPEND_DATA | (_bDirectory ? FILE_DELETE_CHILD : 0);
			if (_Bits & gc_Execute)
				Rights |= FILE_EXECUTE;

			return Rights;
		}

		uint32 fg_RightsToBits(DWORD _Rights)
		{
			// On directories these bits mean list, add file and traverse.
			uint32 Bits = 0;
			if (_Rights & FILE_READ_DATA)
				Bits |= gc_Read;
			if (_Rights & FILE_WRITE_DATA)
				Bits |= gc_Write;
			if (_Rights & FILE_EXECUTE)
				Bits |= gc_Execute;

			return Bits;
		}

		struct CAce
		{
			bool f_Is(PSID _pSid) const;
			bool f_Is(BYTE _Type, PSID _pSid) const;

			PSID m_pSid = nullptr; // Null for unsupported entry types or an unavailable entry.
			DWORD m_Rights = 0;
			BYTE m_Type = 0;
			BYTE m_Flags = 0;
		};

		bool CAce::f_Is(PSID _pSid) const
		{
			return m_pSid && EqualSid(m_pSid, _pSid);
		}

		bool CAce::f_Is(BYTE _Type, PSID _pSid) const
		{
			return m_Type == _Type && f_Is(_pSid);
		}

		CAce fg_GetAce(PACL _pAcl, DWORD _iAce)
		{
			CAce Result;
			void *pAce = nullptr;
			if (_iAce >= _pAcl->AceCount || !GetAce(_pAcl, _iAce, &pAce))
				return Result;

			// Allow and deny entries share the mask and SID layout.
			auto *pAllowedAce = static_cast<ACCESS_ALLOWED_ACE *>(pAce);
			Result.m_Type = pAllowedAce->Header.AceType;
			Result.m_Flags = pAllowedAce->Header.AceFlags;
			if (Result.m_Type != ACCESS_ALLOWED_ACE_TYPE && Result.m_Type != ACCESS_DENIED_ACE_TYPE)
				return Result;

			GENERIC_MAPPING Mapping{FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS};
			Result.m_Rights = pAllowedAce->Mask;
			MapGenericMask(&Result.m_Rights, &Mapping);
			Result.m_pSid = &pAllowedAce->SidStart;

			return Result;
		}

		// Callers can bypass Windows traversal checks. Use the parent's traverse grants to limit access to the child.
		struct CReachable
		{
			void f_Read(ch16 const *_pPath, PSID _pGroup);
			void f_Add(CAce const &_Ace, PSID _pGroup);

			static constexpr umint mc_MaxAccounts = 16;

			bool m_bEveryone = false;
			bool m_bGroup = false;
			PSID m_Accounts[mc_MaxAccounts]; // SIDs eligible for the other bits, borrowed from mp_Directory.
			umint m_nAccounts = 0;

		private:
			CFileSecurity mp_Directory;
		};

		void CReachable::f_Read(ch16 const *_pPath, PSID _pGroup)
		{
			auto fGetLength = [](ch16 const *_pString) -> aint
				{
					aint nCharacters = NStr::fg_StrLen(_pString);
					return nCharacters && _pString[nCharacters - 1] == '\\' ? nCharacters - 1 : nCharacters;
				}
			;

			ch16 Directory[gc_MaxPath];
			ch16 Root[gc_MaxPath];
			if (!fg_GetRealPath(_pPath, Directory))
				return;

			aint nPath = fGetLength(Directory);
			if (GetVolumePathNameW(Directory, Root, gc_MaxPath) && fGetLength(Root) == nPath && NStr::fg_StrCmpNoCase(Directory, Root, nPath) == 0)
			{
				m_bEveryone = true;
				m_bGroup = true;
				return;
			}

			while (nPath > 0 && Directory[nPath - 1] != '\\')
				--nPath;
			if (!nPath)
				return;
			Directory[nPath] = 0; // A drive root needs the trailing separator.

			if (mp_Directory.f_Read(Directory) != ERROR_SUCCESS)
				return;

			PACL pAcl = mp_Directory.m_pAcl;
			if (!pAcl)
			{
				m_bEveryone = true;
				m_bGroup = true;
				return;
			}

			for (DWORD iAce = 0; iAce < pAcl->AceCount; ++iAce)
			{
				CAce Ace = fg_GetAce(pAcl, iAce);
				if (!Ace.m_pSid || (Ace.m_Flags & INHERIT_ONLY_ACE) || !(Ace.m_Rights & FILE_TRAVERSE))
					continue;

				// A denied account may also belong to an allowed group.
				if (Ace.m_Type == ACCESS_DENIED_ACE_TYPE)
				{
					m_bEveryone = false;
					m_bGroup = false;
					m_nAccounts = 0;
					return;
				}

				f_Add(Ace, _pGroup);
			}
		}

		void CReachable::f_Add(CAce const &_Ace, PSID _pGroup)
		{
			// An unresolved OWNER RIGHTS entry would refer to the child's owner.
			CAce Ace = _Ace;
			if (Ace.f_Is(gc_OwnerRights.f_Get()))
				Ace.m_pSid = mp_Directory.m_pOwner;

			// The stored mode in the NULL SID entry can include the FILE_TRAVERSE bit.
			if (Ace.f_Is(gc_System.f_Get()) || Ace.f_Is(gc_Administrators.f_Get()) || Ace.f_Is(gc_Nobody.f_Get()))
				return;

			bool bEveryone = Ace.f_Is(gc_Everyone.f_Get());
			m_bEveryone = m_bEveryone || bEveryone;
			m_bGroup = m_bGroup || bEveryone || Ace.f_Is(_pGroup) || Ace.f_Is(gc_AuthenticatedUsers.f_Get()) || Ace.f_Is(gc_Users.f_Get());

			// A server can change the owner at creation, so the current owner's SID may still need a separate grant.
			if (bEveryone || Ace.f_Is(_pGroup))
				return;

			// OWNER RIGHTS can duplicate a named SID and break ACL comparisons.
			for (umint iAccount = 0; iAccount < m_nAccounts; ++iAccount)
			{
				if (Ace.f_Is(m_Accounts[iAccount]))
					return;
			}

			if (m_nAccounts < mc_MaxAccounts)
				m_Accounts[m_nAccounts++] = Ace.m_pSid;
		}
		DWORD fg_Create(CUnixPermissionsSecurity &o_Security, uint32 _Mode, CReachable const &_Reachable, bool _bDirectory, PSID _pOwner, PSID _pGroup)
		{
			uint32 User = (_Mode >> 6) & 7;
			uint32 Group = _Reachable.m_bGroup ? (_Mode >> 3) & 7 : 0;
			uint32 Everyone = _Reachable.m_bEveryone || _Reachable.m_nAccounts ? _Mode & 7 : 0;

			PACL pAcl = reinterpret_cast<PACL>(o_Security.m_AclData);
			DWORD Flags = _bDirectory ? OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE : 0;
			DWORD BasicRights = READ_CONTROL | SYNCHRONIZE | FILE_READ_ATTRIBUTES;
			// On Unix the directory decides who can delete a file, and the owner can always change its permissions
			DWORD OwnerRights = BasicRights | DELETE | WRITE_DAC | FILE_WRITE_ATTRIBUTES | FILE_READ_EA | FILE_WRITE_EA | fg_BitsToRights(User, _bDirectory);

			// Windows combines matching grants. Deny data rights a later class would add to an earlier one.
			auto fDeny = [&](uint32 _Bits, PSID _pSid) -> bool
				{
					return !_Bits || AddAccessDeniedAceEx(pAcl, ACL_REVISION, Flags, fg_BitsToDeniedRights(_Bits, _bDirectory), _pSid);
				}
			;
			auto fAllow = [&](DWORD _Rights, PSID _pSid) -> bool
				{
					return !_Rights || AddAccessAllowedAceEx(pAcl, ACL_REVISION, Flags, _Rights, _pSid);
				}
			;

			if
			(
				!InitializeAcl(pAcl, sizeof(o_Security.m_AclData), ACL_REVISION)
				|| !fAllow(FILE_ALL_ACCESS, gc_System.f_Get())
				|| !fAllow(FILE_ALL_ACCESS, gc_Administrators.f_Get())
				|| !fDeny((Group | Everyone) & ~User, _pOwner)
				|| !fAllow(OwnerRights, _pOwner)
				|| !fDeny(Everyone & ~(_Mode >> 3), _pGroup)
				|| !fAllow(BasicRights | fg_BitsToRights(Group, _bDirectory), _pGroup)
			)
			{
				return GetLastError();
			}

			if (_Reachable.m_bEveryone)
			{
				if (!fAllow(fg_BitsToRights(Everyone, _bDirectory), gc_Everyone.f_Get()))
					return GetLastError();
			}
			else
			{
				for (umint iAccount = 0; iAccount < _Reachable.m_nAccounts; ++iAccount)
				{
					if (!fAllow(fg_BitsToRights(Everyone, _bDirectory), _Reachable.m_Accounts[iAccount]))
						return GetLastError();
				}

				// The filtered grants cannot recover the requested mode. Store it on the NULL SID, which matches no account.
				if (!AddAccessAllowedAceEx(pAcl, ACL_REVISION, 0, gc_StoredMode | _Mode, gc_Nobody.f_Get()))
					return GetLastError();
			}

			if
			(
				!InitializeSecurityDescriptor(&o_Security.m_Descriptor, SECURITY_DESCRIPTOR_REVISION)
				|| !SetSecurityDescriptorDacl(&o_Security.m_Descriptor, TRUE, pAcl, FALSE)
				|| !SetSecurityDescriptorControl(&o_Security.m_Descriptor, SE_DACL_PROTECTED, SE_DACL_PROTECTED)
			)
			{
				return GetLastError();
			}

			return ERROR_SUCCESS;
		}

		// Return the mode or -1 for an unrecognized DACL. Entry order distinguishes classes that share a SID.
		aint fg_GetOwnMode(CFileSecurity const &_Security)
		{
			PACL pAcl = _Security.m_pAcl;
			if (!pAcl)
				return -1;

			DWORD iAce = 0;
			DWORD Rights = 0;
			auto fTake = [&](BYTE _Type, PSID _pSid) -> bool // A null pointer allows a server-selected group.
				{
					CAce Ace = fg_GetAce(pAcl, iAce);
					if (!Ace.m_pSid || !Ace.f_Is(_Type, _pSid ? _pSid : Ace.m_pSid))
						return false;
					if (!_pSid && (Ace.f_Is(gc_Everyone.f_Get()) || Ace.f_Is(gc_Users.f_Get()) || Ace.f_Is(gc_AuthenticatedUsers.f_Get())))
						return false;

					Rights = Ace.m_Rights;
					++iAce;
					return true;
				}
			;

			for (PSID pRoot : {gc_System.f_Get(), gc_Administrators.f_Get()})
			{
				if (!fTake(ACCESS_ALLOWED_ACE_TYPE, pRoot) || Rights != FILE_ALL_ACCESS)
					return -1;
			}

			uint32 Mode = 0;
			bool bOwnerRights = fg_GetAce(pAcl, iAce).f_Is(gc_OwnerRights.f_Get());
			// With OWNER RIGHTS the server may have assigned a different primary group.
			for (PSID pClass : {bOwnerRights ? gc_OwnerRights.f_Get() : _Security.m_pOwner, bOwnerRights ? nullptr : _Security.m_pGroup})
			{
				fTake(ACCESS_DENIED_ACE_TYPE, pClass);
				if (!fTake(ACCESS_ALLOWED_ACE_TYPE, pClass))
					return -1;
				Mode = (Mode << 3) | fg_RightsToBits(Rights);
			}

			Mode <<= 3;
			if (iAce == pAcl->AceCount)
				return aint(Mode);
			if (fTake(ACCESS_ALLOWED_ACE_TYPE, gc_Everyone.f_Get()))
				return iAce == pAcl->AceCount ? aint(Mode | fg_RightsToBits(Rights)) : -1;

			// The mode marker follows any individual grants.
			iAce = pAcl->AceCount - 1;
			if (fTake(ACCESS_ALLOWED_ACE_TYPE, gc_Nobody.f_Get()) && (Rights & gc_StoredMode))
				return aint(Rights & 0777);

			return -1;
		}

		uint32 fg_GetEffectiveBits(PACL _pAcl, std::initializer_list<PSID> _Identities)
		{
			DWORD Allowed = 0;
			DWORD Denied = 0;
			for (DWORD iAce = 0; iAce < _pAcl->AceCount; ++iAce)
			{
				CAce Ace = fg_GetAce(_pAcl, iAce);
				if (Ace.m_Flags & INHERIT_ONLY_ACE)
					continue;

				bool bMatches = false;
				for (PSID pIdentity : _Identities)
					bMatches = bMatches || Ace.f_Is(pIdentity);
				if (!bMatches)
					continue;

				if (Ace.m_Type == ACCESS_ALLOWED_ACE_TYPE)
					Allowed |= Ace.m_Rights & ~Denied;
				else
					Denied |= Ace.m_Rights & ~Allowed;
			}

			return fg_RightsToBits(Allowed);
		}

		// The owner's group memberships are unknown. Estimate the user bits from allow entries.
		uint32 fg_GetEffectiveMode(PACL _pAcl, PSID _pGroup)
		{
			if (!_pAcl)
				return 0777;

			DWORD Anyone = 0;
			for (DWORD iAce = 0; iAce < _pAcl->AceCount; ++iAce)
			{
				CAce Ace = fg_GetAce(_pAcl, iAce);
				if (Ace.m_pSid && Ace.m_Type == ACCESS_ALLOWED_ACE_TYPE && !(Ace.m_Flags & INHERIT_ONLY_ACE) && !Ace.f_Is(gc_Nobody.f_Get()))
					Anyone |= Ace.m_Rights;
			}

			PSID pEveryone = gc_Everyone.f_Get();
			PSID pAuthenticatedUsers = gc_AuthenticatedUsers.f_Get();
			PSID pUsers = gc_Users.f_Get();

			return (fg_RightsToBits(Anyone) << 6)
				| (fg_GetEffectiveBits(_pAcl, {_pGroup, pEveryone, pAuthenticatedUsers, pUsers}) << 3)
				| fg_GetEffectiveBits(_pAcl, {pEveryone, pAuthenticatedUsers, pUsers})
			;
		}

		// Assume ACL support on lookup failure so callers propagate permission errors.
		bool fg_HasPermissions(ch16 const *_pPath)
		{
			ch16 Root[1024];
			DWORD Flags = 0;
			if (!GetVolumePathNameW(_pPath, Root, sizeof(Root) / sizeof(Root[0])) || !GetVolumeInformationW(Root, nullptr, 0, nullptr, nullptr, &Flags, nullptr, 0))
				return true;

			return (Flags & FILE_PERSISTENT_ACLS) != 0;
		}

		// On a share, OWNER RIGHTS tracks the owner chosen by the server, even if the client cannot update the ACL later.
		PSID fg_GetUser(ch16 const *_pPath, PSID _pOwner)
		{
			ch16 Root[gc_MaxPath];
			if (GetVolumePathNameW(_pPath, Root, gc_MaxPath) && GetDriveTypeW(Root) == DRIVE_REMOTE)
				return gc_OwnerRights.f_Get();

			return _pOwner;
		}
	}

	uint32 fg_UnixPermissions_ToMode(EFileAttrib _Attributes)
	{
		uint32 Mode = 0;
		auto fAdd = [&](EFileAttrib _Attribute, uint32 _Bit)
			{
				if (_Attributes & _Attribute)
					Mode |= _Bit;
			}
		;
		fAdd(EFileAttrib_UserRead, 0400);
		fAdd(EFileAttrib_UserWrite, 0200);
		fAdd(EFileAttrib_UserExecute, 0100);
		fAdd(EFileAttrib_GroupRead, 0040);
		fAdd(EFileAttrib_GroupWrite, 0020);
		fAdd(EFileAttrib_GroupExecute, 0010);
		fAdd(EFileAttrib_EveryoneRead, 0004);
		fAdd(EFileAttrib_EveryoneWrite, 0002);
		fAdd(EFileAttrib_EveryoneExecute, 0001);

		return Mode;
	}

	EFileAttrib fg_UnixPermissions_FromMode(uint32 _Mode)
	{
		EFileAttrib Attributes = EFileAttrib_None;
		auto fAdd = [&](uint32 _Bit, EFileAttrib _Attribute)
			{
				if (_Mode & _Bit)
					Attributes |= _Attribute;
			}
		;
		fAdd(0400, EFileAttrib_UserRead);
		fAdd(0200, EFileAttrib_UserWrite);
		fAdd(0100, EFileAttrib_UserExecute);
		fAdd(0040, EFileAttrib_GroupRead);
		fAdd(0020, EFileAttrib_GroupWrite);
		fAdd(0010, EFileAttrib_GroupExecute);
		fAdd(0004, EFileAttrib_EveryoneRead);
		fAdd(0002, EFileAttrib_EveryoneWrite);
		fAdd(0001, EFileAttrib_EveryoneExecute);

		return Attributes;
	}

	// An elevated token may name Administrators as owner. Using the interactive user would give that user control of the ACL.
	DWORD CUnixPermissionsSecurity::f_CreateForNew(ch16 const *_pPath, EFileAttrib _Attributes)
	{
		HANDLE pToken = nullptr;
		if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &pToken) && !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &pToken))
			return GetLastError();

		auto Cleanup = g_OnScopeExit / [&]
			{
				CloseHandle(pToken);
			}
		;

		alignas(void *) uint8 OwnerData[sizeof(TOKEN_OWNER) + SECURITY_MAX_SID_SIZE];
		alignas(void *) uint8 GroupData[sizeof(TOKEN_PRIMARY_GROUP) + SECURITY_MAX_SID_SIZE];
		DWORD nBytes = 0;
		if (!GetTokenInformation(pToken, TokenOwner, OwnerData, sizeof(OwnerData), &nBytes) || !GetTokenInformation(pToken, TokenPrimaryGroup, GroupData, sizeof(GroupData), &nBytes))
			return GetLastError();

		PSID pOwner = reinterpret_cast<TOKEN_OWNER *>(OwnerData)->Owner;
		PSID pGroup = reinterpret_cast<TOKEN_PRIMARY_GROUP *>(GroupData)->PrimaryGroup;

		CReachable Reachable;
		Reachable.f_Read(_pPath, pGroup);

		return fg_Create(*this, fg_UnixPermissions_ToMode(_Attributes), Reachable, false, fg_GetUser(_pPath, pOwner), pGroup);
	}

	DWORD fg_UnixPermissions_Set(ch16 const *_pPath, EFileAttrib _Attributes)
	{
		DWORD FileAttributes = GetFileAttributesW(_pPath);
		if (FileAttributes == INVALID_FILE_ATTRIBUTES)
			return GetLastError();

		CFileSecurity Security;
		if (DWORD Error = Security.f_Read(_pPath))
			return fg_HasPermissions(_pPath) ? Error : ERROR_SUCCESS;

		CReachable Reachable;
		Reachable.f_Read(_pPath, Security.m_pGroup);

		CUnixPermissionsSecurity New;
		bool bDirectory = (FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
		if (DWORD Error = fg_Create(New, fg_UnixPermissions_ToMode(_Attributes), Reachable, bDirectory, fg_GetUser(_pPath, Security.m_pOwner), Security.m_pGroup))
			return Error;

		// An unchanged protected ACL needs no WRITE_DAC access. If only the group SID differs, tolerate access denied
		// when opening the file for the update. A server may have assigned a different group at creation.
		bool bSameExceptGroup = false;
		PACL pNewAcl = reinterpret_cast<PACL>(New.m_AclData);
		SECURITY_DESCRIPTOR_CONTROL Control = 0;
		DWORD Revision = 0;
		if (Security.m_pAcl && GetSecurityDescriptorControl(Security.m_pDescriptor, &Control, &Revision) && (Control & SE_DACL_PROTECTED))
		{
			bool bSame = pNewAcl->AceCount == Security.m_pAcl->AceCount;
			for (DWORD iAce = 0; bSame && iAce < pNewAcl->AceCount; ++iAce)
			{
				CAce Old = fg_GetAce(Security.m_pAcl, iAce);
				CAce Wanted = fg_GetAce(pNewAcl, iAce);
				bool bSameAccount = Old.f_Is(Wanted.m_pSid);
				bSameExceptGroup = bSameExceptGroup || (!bSameAccount && Wanted.f_Is(Security.m_pGroup));
				bSame = (bSameAccount || Wanted.f_Is(Security.m_pGroup)) && Old.m_Type == Wanted.m_Type && Old.m_Rights == Wanted.m_Rights && Old.m_Flags == Wanted.m_Flags;
			}
			if (bSame && !bSameExceptGroup)
				return ERROR_SUCCESS;
			bSameExceptGroup = bSameExceptGroup && bSame;
		}

		HANDLE pFile = fg_OpenSecurity(_pPath, READ_CONTROL | WRITE_DAC | (bDirectory ? FILE_LIST_DIRECTORY : 0));
		// The caller may be able to set the ACL without being able to list the directory.
		if (pFile == INVALID_HANDLE_VALUE && bDirectory && GetLastError() == ERROR_ACCESS_DENIED)
			pFile = fg_OpenSecurity(_pPath, READ_CONTROL | WRITE_DAC);
		if (pFile == INVALID_HANDLE_VALUE)
		{
			DWORD Error = GetLastError();
			return Error == ERROR_ACCESS_DENIED && bSameExceptGroup ? ERROR_SUCCESS : Error;
		}

		// Inheritable entries can also change access to existing children.
		DWORD Error = SetSecurityInfo(pFile, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, pNewAcl, nullptr);
		CloseHandle(pFile);

		return Error && fg_HasPermissions(_pPath) ? Error : ERROR_SUCCESS;
	}

	// Unrecognized DACLs yield estimates of the three Unix permission classes.
	DWORD fg_UnixPermissions_Get(ch16 const *_pPath, EFileAttrib &o_Attributes)
	{
		CFileSecurity Security;
		if (DWORD Error = Security.f_Read(_pPath))
		{
			if (fg_HasPermissions(_pPath))
				return Error;

			o_Attributes = EFileAttrib_AllUnixPermissions;
			return ERROR_SUCCESS;
		}

		aint Mode = fg_GetOwnMode(Security);
		if (Mode < 0)
			Mode = fg_GetEffectiveMode(Security.m_pAcl, Security.m_pGroup);

		o_Attributes = fg_UnixPermissions_FromMode(uint32(Mode));

		return ERROR_SUCCESS;
	}

	// Recognize the ACL by layout. An inherited ACL can match too.
	bool fg_UnixPermissions_Has(ch16 const *_pPath)
	{
		CFileSecurity Security;
		return Security.f_Read(_pPath) == ERROR_SUCCESS && fg_GetOwnMode(Security) >= 0;
	}
}
