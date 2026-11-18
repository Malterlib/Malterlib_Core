// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include "Malterlib_Core_Platform_Windows_UnixPermissions.h"
#include "Malterlib_Core_Platform_Windows.h"
#include "Malterlib_Core_Platform_Windows_Error.h"

#include <Mib/File/File>

#include <AclAPI.h>
#include <sddl.h>

namespace NMib::NPlatform
{
	using namespace NMib::NFile;

	namespace
	{
		constexpr uint32 gc_Read = 4;
		constexpr uint32 gc_Write = 2;
		constexpr uint32 gc_Execute = 1;

		// Windows must accept the NULL SID markers as file rights.
		constexpr DWORD gc_StoredMode = READ_CONTROL;
		constexpr DWORD gc_StoredLink = SYNCHRONIZE; // Link marker independent of the attribute stream.
		constexpr DWORD gc_StoredDirectoryLink = DELETE; // Directory flag for an emulated link.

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
		constexpr TCWellKnownSid<SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_GUESTS> gc_Guests{SECURITY_NT_AUTHORITY};
		constexpr TCWellKnownSid<SECURITY_SERVICE_ID_BASE_RID, 956008885u, 3418522649u, 1831038044u, 1853292631u, 2271478464u> gc_TrustedInstaller{SECURITY_NT_AUTHORITY};

		constexpr DWORD gc_MaxPath = 1024;
		constexpr DWORD gc_OpenedPath = FILE_NAME_OPENED | VOLUME_NAME_NT; // Path comparisons need no drive letter or normalization.

		struct CFileSecurity
		{
			CFileSecurity() = default;
			CFileSecurity(CFileSecurity const &_Other) = delete;
			~CFileSecurity();

			CFileSecurity &operator = (CFileSecurity const &_Other) = delete;

			DWORD f_Read(CUnixPermissionsFile const &_File);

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

		DWORD CFileSecurity::f_Read(CUnixPermissionsFile const &_File)
		{
			constexpr SECURITY_INFORMATION c_Information = OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION;

			if (!(_File.m_Access & READ_CONTROL))
				return _File.m_Error ? _File.m_Error : ERROR_ACCESS_DENIED;

			if (mp_bAllocated)
				LocalFree(m_pDescriptor);
			mp_bAllocated = false;

			DWORD nBytes = 0;
			m_pDescriptor = mp_Data;
			if (!GetKernelObjectSecurity(_File.m_pFile, c_Information, m_pDescriptor, sizeof(mp_Data), &nBytes))
			{
				if (DWORD Error = GetLastError(); Error != ERROR_INSUFFICIENT_BUFFER)
					return Error;

				m_pDescriptor = LocalAlloc(LMEM_FIXED, nBytes);
				if (!m_pDescriptor)
					return ERROR_NOT_ENOUGH_MEMORY;

				mp_bAllocated = true;
				if (!GetKernelObjectSecurity(_File.m_pFile, c_Information, m_pDescriptor, nBytes, &nBytes))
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

			// Some shares omit the owner or group. A null DACL can also indicate a volume without persistent ACLs.
			return m_pOwner && m_pGroup && (m_pAcl || _File.f_HasPermissions()) ? ERROR_SUCCESS : ERROR_NOT_SUPPORTED;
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
			void f_Read(CUnixPermissionsFile const &_File, ch16 const *_pPath, PSID _pGroup, bool _bOnLink, bool _bRemote);
			bool f_ReadParent(ch16 (&_Path)[gc_MaxPath], PSID _pGroup, CUnixPermissionsFile &o_Directory);
			void f_Add(CAce const &_Ace, PSID _pGroup);

			static constexpr umint mc_MaxAccounts = 16;

			bool m_bEveryone = false;
			bool m_bGroup = false;
			PSID m_Accounts[mc_MaxAccounts]; // SIDs eligible for the other bits, borrowed from mp_Directory.
			umint m_nAccounts = 0;

		private:
			CFileSecurity mp_Directory;
		};

		void CReachable::f_Read(CUnixPermissionsFile const &_File, ch16 const *_pPath, PSID _pGroup, bool _bOnLink, bool _bRemote)
		{
			if (!_bOnLink && _File.f_IsVolumeRoot(_bRemote))
			{
				m_bEveryone = true;
				m_bGroup = true;
				return;
			}

			ch16 Path[gc_MaxPath];
			CUnixPermissionsFile Directory;
			// The link's parent may allow broader access than the target's parent.
			if (!_File.m_bFollowed)
			{
				DWORD nCharacters = GetFullPathNameW(_pPath, gc_MaxPath, Path, nullptr);
				if (nCharacters && nCharacters < gc_MaxPath && f_ReadParent(Path, _pGroup, Directory))
					return;
			}

			// The handle path can reveal the parent of a subst drive root. A volume without a drive letter may need a GUID path.
			if (_File.f_GetPath(Path) || _File.f_GetPath(Path, FILE_NAME_NORMALIZED | VOLUME_NAME_GUID))
				f_ReadParent(Path, _pGroup, Directory);
		}

		// Truncates _Path to its parent. Returns false if the parent cannot be found or its security descriptor read.
		bool CReachable::f_ReadParent(ch16 (&_Path)[gc_MaxPath], PSID _pGroup, CUnixPermissionsFile &o_Directory)
		{
			aint nPath = NStr::fg_StrLen(_Path);
			if (nPath && _Path[nPath - 1] == '\\')
				--nPath;
			while (nPath > 0 && _Path[nPath - 1] != '\\')
				--nPath;
			if (!nPath)
				return false;
			_Path[nPath] = 0; // A drive root needs the trailing separator.

			if (o_Directory.f_OpenTarget(_Path, READ_CONTROL | FILE_READ_ATTRIBUTES) != ERROR_SUCCESS || mp_Directory.f_Read(o_Directory) != ERROR_SUCCESS)
				return false;

			PACL pAcl = mp_Directory.m_pAcl;
			if (!pAcl)
			{
				m_bEveryone = true;
				m_bGroup = true;
				return true;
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
					return true;
				}

				f_Add(Ace, _pGroup);
			}

			return true;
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
			// Users and Authenticated Users need not include all members of Guests or Everyone.
			bool bUsers = Ace.f_Is(gc_AuthenticatedUsers.f_Get()) || Ace.f_Is(gc_Users.f_Get());
			m_bGroup = m_bGroup || bEveryone || Ace.f_Is(_pGroup) || (bUsers && !EqualSid(_pGroup, gc_Everyone.f_Get()) && !EqualSid(_pGroup, gc_Guests.f_Get()));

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

		enum class EObject : uint8
		{
			mc_File
			, mc_Directory
			, mc_Link
			, mc_DirectoryLink
		};

		bool fg_IsLinkObject(EObject _Object)
		{
			return _Object == EObject::mc_Link || _Object == EObject::mc_DirectoryLink;
		}

		EObject fg_GetObject(EUnixPermissionsLink _Link, DWORD _FileAttributes)
		{
			switch (_Link)
			{
			case EUnixPermissionsLink::mc_EmulatedDirectory: return EObject::mc_DirectoryLink;
			case EUnixPermissionsLink::mc_Emulated: return EObject::mc_Link;
			case EUnixPermissionsLink::mc_Native: return EObject::mc_Link;
			case EUnixPermissionsLink::mc_None: break;
			}

			return (_FileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? EObject::mc_Directory : EObject::mc_File;
		}

		DWORD fg_Create(CUnixPermissionsSecurity &o_Security, uint32 _Mode, CReachable const &_Reachable, EObject _Object, PSID _pOwner, PSID _pGroup)
		{
			// Write access to the link can allow replacement even without write access to its directory.
			uint32 Granted = fg_IsLinkObject(_Object) ? _Mode & ~0022u : _Mode;
			bool bDirectory = _Object == EObject::mc_Directory;

			uint32 User = (Granted >> 6) & 7;
			uint32 Group = _Reachable.m_bGroup ? (Granted >> 3) & 7 : 0;
			uint32 Everyone = _Reachable.m_bEveryone || _Reachable.m_nAccounts ? Granted & 7 : 0;

			PACL pAcl = reinterpret_cast<PACL>(o_Security.m_AclData);
			DWORD Flags = bDirectory ? OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE : 0;
			DWORD BasicRights = READ_CONTROL | SYNCHRONIZE | FILE_READ_ATTRIBUTES;
			// WRITE_OWNER lets the owner set the group. SYSTEM and Administrators already have full access.
			// Keep their owner entry distinct so the mode can be read back.
			bool bRootOwns = EqualSid(_pOwner, gc_System.f_Get()) || EqualSid(_pOwner, gc_Administrators.f_Get());
			DWORD OwnerRights = BasicRights | DELETE | WRITE_DAC | (bRootOwns ? 0 : WRITE_OWNER) | FILE_WRITE_ATTRIBUTES | FILE_READ_EA | FILE_WRITE_EA | fg_BitsToRights(User, bDirectory);

			// Windows combines matching grants. Deny data rights a later class would add to an earlier one.
			auto fDeny = [&](uint32 _Bits, PSID _pSid) -> bool
				{
					return !_Bits || AddAccessDeniedAceEx(pAcl, ACL_REVISION, Flags, fg_BitsToDeniedRights(_Bits, bDirectory), _pSid);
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
				|| !fDeny(Everyone & ~(Granted >> 3), _pGroup)
				|| !fAllow(BasicRights | fg_BitsToRights(Group, bDirectory), _pGroup)
			)
			{
				return GetLastError();
			}

			bool bGrantsMode = false;
			if (_Reachable.m_bEveryone && !EqualSid(_pGroup, gc_Everyone.f_Get()))
			{
				if (!fAllow(fg_BitsToRights(Everyone, bDirectory), gc_Everyone.f_Get()))
					return GetLastError();
				bGrantsMode = !fg_IsLinkObject(_Object);
			}
			else
			{
				for (umint iAccount = 0; iAccount < _Reachable.m_nAccounts; ++iAccount)
				{
					if (!fAllow(fg_BitsToRights(Everyone, bDirectory), _Reachable.m_Accounts[iAccount]))
						return GetLastError();
				}
			}

			// The NULL SID records the requested mode when grants alone would lose bits.
			DWORD Stored = gc_StoredMode | (fg_IsLinkObject(_Object) ? gc_StoredLink : 0) | (_Object == EObject::mc_DirectoryLink ? gc_StoredDirectoryLink : 0) | _Mode;
			if (!bGrantsMode && !AddAccessAllowedAceEx(pAcl, ACL_REVISION, 0, Stored, gc_Nobody.f_Get()))
				return GetLastError();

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
					if (!Ace.m_pSid || (Ace.m_Flags & INHERIT_ONLY_ACE) || !Ace.f_Is(_Type, _pSid ? _pSid : Ace.m_pSid))
						return false;
					if (!_pSid && !Ace.f_Is(_Security.m_pGroup) && (Ace.f_Is(gc_Everyone.f_Get()) || Ace.f_Is(gc_Users.f_Get()) || Ace.f_Is(gc_AuthenticatedUsers.f_Get())))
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
			if (fTake(ACCESS_ALLOWED_ACE_TYPE, gc_Everyone.f_Get()) && iAce == pAcl->AceCount)
				return aint(Mode | fg_RightsToBits(Rights));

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
		uint32 fg_GetEffectiveMode(PACL _pAcl, PSID _pOwner, PSID _pGroup)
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

			// Counting owner or privileged grants here could give a new group write access.
			PSID pGroup = _pGroup;
			for (PSID pOther : {_pOwner, gc_System.f_Get(), gc_Administrators.f_Get(), gc_TrustedInstaller.f_Get()})
			{
				if (EqualSid(_pGroup, pOther))
					pGroup = pEveryone;
			}

			return (fg_RightsToBits(Anyone) << 6)
				| (fg_GetEffectiveBits(_pAcl, {pGroup, pEveryone, pAuthenticatedUsers, pUsers}) << 3)
				| fg_GetEffectiveBits(_pAcl, {pEveryone, pAuthenticatedUsers, pUsers})
			;
		}

		// GetVolumePathNameW can open every directory along the path. Use this fallback only if the open fails.
		// Assume ACL support on lookup failure so callers propagate permission errors.
		bool fg_PathHasPermissions(ch16 const *_pPath, bool _bOnLink)
		{
			ch16 Parent[gc_MaxPath];
			if (_bOnLink)
			{
				// GetVolumePathNameW can follow a directory link to a different volume.
				auto fIsSeparator = [](ch16 _Character)
					{
						return _Character == '\\' || _Character == '/';
					}
				;
				umint nCharacters = NStr::fg_StrLen(_pPath);
				while (nCharacters && fIsSeparator(_pPath[nCharacters - 1]))
					--nCharacters;
				while (nCharacters && !fIsSeparator(_pPath[nCharacters - 1]) && _pPath[nCharacters - 1] != ':')
					--nCharacters;
				if (nCharacters >= gc_MaxPath)
					return true;

				for (umint iCharacter = 0; iCharacter < nCharacters; ++iCharacter)
					Parent[iCharacter] = _pPath[iCharacter];
				if (!nCharacters)
					Parent[nCharacters++] = '.';
				Parent[nCharacters] = 0;
				_pPath = Parent;
			}

			ch16 Root[gc_MaxPath];
			DWORD Flags = 0;
			if (!GetVolumePathNameW(_pPath, Root, gc_MaxPath) || !GetVolumeInformationW(Root, nullptr, 0, nullptr, nullptr, &Flags, nullptr, 0))
				return true;

			return (Flags & FILE_PERSISTENT_ACLS) != 0;
		}

		bool fg_PathIsRemote(ch16 const *_pPath)
		{
			ch16 Root[gc_MaxPath];

			return GetVolumePathNameW(_pPath, Root, gc_MaxPath) && GetDriveTypeW(Root) == DRIVE_REMOTE;
		}

		// On shares, OWNER RIGHTS follows the owner chosen by the server.
		PSID fg_GetUser(bool _bRemote, PSID _pOwner)
		{
			return _bRemote ? gc_OwnerRights.f_Get() : _pOwner;
		}

		// Restricted tokens and app containers can require more than a matching SID.
		bool fg_ActsAs(std::initializer_list<PSID> _Accounts)
		{
			alignas(void *) uint8 Data[8192];
			DWORD nBytes = 0;
			if (!GetTokenInformation(GetCurrentThreadEffectiveToken(), TokenAccessInformation, Data, sizeof(Data), &nBytes))
				return false;

			auto &Info = *reinterpret_cast<TOKEN_ACCESS_INFORMATION const *>(Data);
			if (!Info.SidHash || Info.PackageSid || (Info.RestrictedSidHash && Info.RestrictedSidHash->SidCount))
				return false;

			for (DWORD iSid = 0; iSid < Info.SidHash->SidCount; ++iSid)
			{
				// The first SID is the user. Only groups need SE_GROUP_ENABLED.
				auto &Entry = Info.SidHash->SidAttr[iSid];
				if ((Entry.Attributes & SE_GROUP_USE_FOR_DENY_ONLY) || (iSid && !(Entry.Attributes & SE_GROUP_ENABLED)))
					continue;

				for (PSID pAccount : _Accounts)
				{
					if (EqualSid(Entry.Sid, pAccount))
						return true;
				}
			}

			return false;
		}

		// Defer to Windows on remote drives or if the local WRITE_DAC check cannot run.
		bool fg_KeepsControl(bool _bRemote, CUnixPermissionsSecurity &_New, CFileSecurity const &_Old)
		{
			if (_bRemote)
				return true;

			// The new DACL grants WRITE_DAC to these accounts regardless of the mode.
			if (fg_ActsAs({_Old.m_pOwner, gc_System.f_Get(), gc_Administrators.f_Get()}))
				return true;

			HANDLE pToken = nullptr;
			HANDLE pIdentity = nullptr;
			auto Cleanup = g_OnScopeExit / [&]
				{
					if (pIdentity)
						CloseHandle(pIdentity);
					if (pToken)
						CloseHandle(pToken);
				}
			;
			constexpr DWORD c_Access = TOKEN_QUERY | TOKEN_DUPLICATE;
			if (!OpenThreadToken(GetCurrentThread(), c_Access, TRUE, &pToken) && (GetLastError() != ERROR_NO_TOKEN || !OpenProcessToken(GetCurrentProcess(), c_Access, &pToken)))
				return true;

			if
			(
				!DuplicateToken(pToken, SecurityIdentification, &pIdentity)
				|| !SetSecurityDescriptorOwner(&_New.m_Descriptor, _Old.m_pOwner, FALSE)
				|| !SetSecurityDescriptorGroup(&_New.m_Descriptor, _Old.m_pGroup, FALSE)
			)
			{
				return true;
			}

			auto fAllows = [&](PSECURITY_DESCRIPTOR _pDescriptor, bool _bOnError) -> bool
				{
					GENERIC_MAPPING Mapping{FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS};
					PRIVILEGE_SET Privileges{};
					DWORD nPrivileges = sizeof(Privileges);
					DWORD Granted = 0;
					BOOL bAllowed = FALSE;
					if (!AccessCheck(_pDescriptor, pIdentity, WRITE_DAC, &Mapping, &Privileges, &nPrivileges, &Granted, &bAllowed))
						return _bOnError;

					return bAllowed;
				}
			;

			// AccessCheck can deny an existing right because both descriptors omit mandatory labels.
			return fAllows(&_New.m_Descriptor, true) || !fAllows(_Old.m_pDescriptor, false);
		}

		// SetSecurityInfo can reopen directories to propagate entries to existing children.
		// Do not propagate a link's permissions to the target's children.
		DWORD fg_Apply(HANDLE _pFile, SECURITY_INFORMATION _Information, CUnixPermissionsSecurity &_New, PSID _pOwner, PSID _pGroup, EObject _Object)
		{
			if (_Object == EObject::mc_Directory)
				return SetSecurityInfo(_pFile, SE_FILE_OBJECT, _Information, _pOwner, _pGroup, reinterpret_cast<PACL>(_New.m_AclData), nullptr);

			if
			(
				!SetSecurityDescriptorOwner(&_New.m_Descriptor, _pOwner, FALSE)
				|| !SetSecurityDescriptorGroup(&_New.m_Descriptor, _pGroup, FALSE)
				|| !SetKernelObjectSecurity(_pFile, _Information, &_New.m_Descriptor)
			)
			{
				return GetLastError();
			}

			return ERROR_SUCCESS;
		}

		enum class ESameAcl : uint8
		{
			mc_No
			, mc_ExceptGroup // Where SIDs differ, the desired entry names the file's group.
			, mc_Yes
		};

		ESameAcl fg_CompareAcl(CFileSecurity const &_Security, CUnixPermissionsSecurity const &_Wanted)
		{
			SECURITY_DESCRIPTOR_CONTROL Control = 0;
			DWORD Revision = 0;
			PACL pWanted = const_cast<PACL>(reinterpret_cast<ACL const *>(_Wanted.m_AclData));
			if
			(
				!_Security.m_pAcl
				|| !GetSecurityDescriptorControl(_Security.m_pDescriptor, &Control, &Revision)
				|| !(Control & SE_DACL_PROTECTED)
				|| pWanted->AceCount != _Security.m_pAcl->AceCount
			)
			{
				return ESameAcl::mc_No;
			}

			ESameAcl Result = ESameAcl::mc_Yes;
			for (DWORD iAce = 0; iAce < pWanted->AceCount; ++iAce)
			{
				CAce Old = fg_GetAce(_Security.m_pAcl, iAce);
				CAce Wanted = fg_GetAce(pWanted, iAce);
				if (Old.m_Type != Wanted.m_Type || Old.m_Rights != Wanted.m_Rights || Old.m_Flags != Wanted.m_Flags)
					return ESameAcl::mc_No;
				if (Old.f_Is(Wanted.m_pSid))
					continue;
				if (!Wanted.f_Is(_Security.m_pGroup))
					return ESameAcl::mc_No;
				Result = ESameAcl::mc_ExceptGroup;
			}

			return Result;
		}

		// Other threads may share an existing impersonation token. Restore its previous privileges.
		struct CRestorePrivilege
		{
			CRestorePrivilege();
			CRestorePrivilege(CRestorePrivilege const &_Other) = delete;
			~CRestorePrivilege();

			CRestorePrivilege &operator = (CRestorePrivilege const &_Other) = delete;

		private:
			HANDLE mp_pToken = nullptr;
			TOKEN_PRIVILEGES mp_Previous{};
			bool mp_bImpersonating = false;
		};

		CRestorePrivilege::CRestorePrivilege()
		{
			constexpr DWORD c_Access = TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY;
			if (!OpenThreadToken(GetCurrentThread(), c_Access, TRUE, &mp_pToken))
			{
				mp_pToken = nullptr;
				if (GetLastError() != ERROR_NO_TOKEN || !ImpersonateSelf(SecurityImpersonation))
					return;

				mp_bImpersonating = true;
				if (!OpenThreadToken(GetCurrentThread(), c_Access, TRUE, &mp_pToken))
				{
					mp_pToken = nullptr;
					return;
				}
			}

			TOKEN_PRIVILEGES Privileges{};
			Privileges.PrivilegeCount = 1;
			Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
			DWORD nBytes = 0;
			if (LookupPrivilegeValueW(nullptr, L"SeRestorePrivilege", &Privileges.Privileges[0].Luid))
				AdjustTokenPrivileges(mp_pToken, FALSE, &Privileges, sizeof(mp_Previous), &mp_Previous, &nBytes);
		}

		CRestorePrivilege::~CRestorePrivilege()
		{
			if (mp_bImpersonating)
				RevertToSelf();
			else if (mp_pToken && mp_Previous.PrivilegeCount)
				AdjustTokenPrivileges(mp_pToken, FALSE, &mp_Previous, 0, nullptr, nullptr);

			if (mp_pToken)
				CloseHandle(mp_pToken);
		}

		bool fg_IsCurrentUser(PSID _pSid)
		{
			BOOL bIsMember = FALSE;
			return CheckTokenMembership(nullptr, _pSid, &bIsMember) && bIsMember;
		}

		struct CAccountSid
		{
			alignas(void *) uint8 m_Data[SECURITY_MAX_SID_SIZE];
		};

		constexpr DWORD gc_MaxAccountName = 512;

		// Omit the computer prefix so the receiver can resolve local names on its own machine.
		NStr::CStr fg_GetAccountName(PSID _pSid)
		{
			using namespace NMib::NStr;

			ch16 Name[gc_MaxAccountName];
			ch16 Domain[gc_MaxAccountName];
			DWORD nName = gc_MaxAccountName;
			DWORD nDomain = gc_MaxAccountName;
			SID_NAME_USE Use = SidTypeUnknown;
			if (!LookupAccountSidW(nullptr, _pSid, Name, &nName, Domain, &nDomain, &Use))
			{
				LPWSTR pString = nullptr;
				if (!ConvertSidToStringSidW(_pSid, &pString))
					return {};

				CStr Sid = CWStr(pString);
				LocalFree(pString);

				return Sid;
			}

			ch16 Computer[gc_MaxAccountName];
			DWORD nComputer = gc_MaxAccountName;
			if (!Domain[0] || (GetComputerNameW(Computer, &nComputer) && NStr::fg_StrCmpNoCase(Domain, Computer) == 0))
				return CWStr(Name);

			return "{}\\{}"_f << CWStr(Domain) << CWStr(Name);
		}

		DWORD fg_FindAccount(NStr::CStr const &_Name, CAccountSid &o_Sid)
		{
			using namespace NMib::NStr;

			// A name starting with S-1- need not be a valid SID.
			PSID pSid = nullptr;
			if (_Name.f_StartsWith("S-1-") && ConvertStringSidToSidW(CWStr(_Name), &pSid))
			{
				BOOL bCopied = CopySid(sizeof(o_Sid.m_Data), o_Sid.m_Data, pSid);
				DWORD Error = bCopied ? ERROR_SUCCESS : GetLastError();
				LocalFree(pSid);

				return Error;
			}

			auto fLookup = [&](CStr const &_AccountName) -> DWORD
				{
					CWStr AccountName = _AccountName;
					ch16 Domain[gc_MaxAccountName];
					DWORD nDomain = gc_MaxAccountName;
					DWORD nSid = sizeof(o_Sid.m_Data);
					SID_NAME_USE Use = SidTypeUnknown;

					if (!LookupAccountNameW(nullptr, AccountName, o_Sid.m_Data, &nSid, Domain, &nDomain, &Use))
						return GetLastError();

					return Use == SidTypeDomain ? ERROR_NONE_MAPPED : ERROR_SUCCESS;
				}
			;

			ch16 Computer[gc_MaxAccountName];
			DWORD nComputer = gc_MaxAccountName;
			if (_Name.f_FindChar('\\') < 0 && GetComputerNameW(Computer, &nComputer) && fLookup("{}\\{}"_f << CWStr(Computer) << _Name) == ERROR_SUCCESS)
				return ERROR_SUCCESS;

			return fLookup(_Name);
		}
	}

	NStr::CStr fg_UnixPermissions_GetErrorStr(DWORD _Error)
	{
		if (_Error == gc_UnixPermissions_DifferentFile)
			return "the path and the open handle refer to different files";

		return fg_Win32_GetLastErrorStr(_Error);
	}

	CUnixPermissionsFile::~CUnixPermissionsFile()
	{
		f_Close();
	}

	void CUnixPermissionsFile::f_Close()
	{
		if (mp_bOwnsHandle)
			CloseHandle(m_pFile);
		mp_bOwnsHandle = false;
		m_pFile = INVALID_HANDLE_VALUE;
		m_Access = 0;
		m_Attributes = 0;
		m_ReparseTag = 0;
		m_Error = 0;
		m_bFollowed = false;
	}

	// Check m_Access after a successful open. Retries can drop optional rights.
	DWORD CUnixPermissionsFile::fp_Open(ch16 const *_pPath, DWORD _Access, DWORD _Flags)
	{
		DWORD Access = _Access;
		DWORD FirstError = ERROR_SUCCESS;
		for (DWORD Optional : {DWORD(0), DWORD(WRITE_DAC | WRITE_OWNER), DWORD(FILE_WRITE_ATTRIBUTES), DWORD(READ_CONTROL)})
		{
			if (Optional && !(Access & Optional))
				continue;
			Access &= ~Optional;

			DWORD Share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
			HANDLE pFile = CreateFileW(_pPath, Access, Share, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | _Flags, nullptr);
			if (pFile != INVALID_HANDLE_VALUE)
			{
				f_Close();
				m_pFile = pFile;
				m_Access = Access;
				m_Error = FirstError;
				mp_bOwnsHandle = true;

				return ERROR_SUCCESS;
			}

			DWORD Error = GetLastError();
			if (!FirstError)
				FirstError = Error;
			if (Error == ERROR_FILE_NOT_FOUND || Error == ERROR_PATH_NOT_FOUND || Error == ERROR_CANT_ACCESS_FILE)
				return Error;
		}

		return FirstError;
	}

	// Follow links without querying attributes. m_Attributes and m_ReparseTag remain zero.
	DWORD CUnixPermissionsFile::f_OpenTarget(ch16 const *_pPath, DWORD _Access)
	{
		f_Close();
		if (DWORD Error = fp_Open(_pPath, _Access, 0))
			return Error;
		m_bFollowed = true;

		return ERROR_SUCCESS;
	}

	// A listing's reparse point flag alone cannot distinguish links from sockets.
	DWORD CUnixPermissionsFile::f_Open(ch16 const *_pPath, DWORD _Access, EFollow _Follow, DWORD _KnownAttributes)
	{
		f_Close();

		auto fOpen = [&](DWORD _Flags) -> DWORD
			{
				if (DWORD Error = fp_Open(_pPath, _Access, _Flags))
					return Error;

				return fp_ReadAttributes();
			}
		;

		if (_KnownAttributes != INVALID_FILE_ATTRIBUTES && !(_KnownAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
		{
			if (DWORD Error = fp_Open(_pPath, _Access, FILE_FLAG_OPEN_REPARSE_POINT))
				return Error;
			m_Attributes = _KnownAttributes;

			return ERROR_SUCCESS;
		}

		if (DWORD Error = fOpen(FILE_FLAG_OPEN_REPARSE_POINT))
		{
			f_Close();
			if (_Follow != EFollow::mc_All || Error != ERROR_ACCESS_DENIED)
				return Error;

			// Windows can deny access to the link while allowing access to its target.
			Error = fOpen(0);
			if (Error)
				f_Close();
			m_bFollowed = !Error;

			return Error;
		}
		bool bIsLink = f_IsNativeLink();
		if (!f_IsReparsePoint() || _Follow == EFollow::mc_None || (_Follow == EFollow::mc_ExceptLinks && bIsLink))
			return ERROR_SUCCESS;

		// ERROR_CANT_ACCESS_FILE can mean a Unix socket. Falling back to a native link would change the wrong object.
		DWORD Error = fOpen(0);
		m_bFollowed = !Error;
		if (!Error || (Error == ERROR_CANT_ACCESS_FILE && !bIsLink))
			return ERROR_SUCCESS;

		f_Close();

		return Error;
	}

	// On failure the original handle remains open.
	DWORD CUnixPermissionsFile::f_Reopen(ch16 const *_pPath, DWORD _Access, EFollow _Follow)
	{
		CUnixPermissionsFile File;
		if (DWORD Error = File.f_Open(_pPath, _Access, _Follow))
			return Error;
		if (!File.f_IsSameFile(m_pFile))
			return gc_UnixPermissions_DifferentFile;

		fg_Swap(m_pFile, File.m_pFile);
		fg_Swap(m_Access, File.m_Access);
		fg_Swap(m_Attributes, File.m_Attributes);
		fg_Swap(m_ReparseTag, File.m_ReparseTag);
		fg_Swap(m_Error, File.m_Error);
		fg_Swap(m_bFollowed, File.m_bFollowed);
		fg_Swap(mp_bOwnsHandle, File.mp_bOwnsHandle);

		return ERROR_SUCCESS;
	}

	// The caller owns _pFile and must keep it open while borrowed.
	DWORD CUnixPermissionsFile::f_Borrow(HANDLE _pFile, DWORD _Access)
	{
		f_Close();
		m_pFile = _pFile;
		m_Access = _Access;

		return fp_ReadAttributes();
	}

	DWORD CUnixPermissionsFile::fp_ReadAttributes()
	{
		FILE_ATTRIBUTE_TAG_INFO Info{};
		if (GetFileInformationByHandleEx(m_pFile, FileAttributeTagInfo, &Info, sizeof(Info)))
		{
			m_Attributes = Info.FileAttributes;
			m_ReparseTag = Info.ReparseTag;

			return ERROR_SUCCESS;
		}

		BY_HANDLE_FILE_INFORMATION FileInfo;
		if (!GetFileInformationByHandle(m_pFile, &FileInfo))
			return GetLastError();

		// Without a tag, treat the reparse point as a link so mc_ExceptLinks leaves it open.
		m_Attributes = FileInfo.dwFileAttributes;
		m_ReparseTag = f_IsReparsePoint() ? IO_REPARSE_TAG_SYMLINK : 0;

		return ERROR_SUCCESS;
	}

	bool CUnixPermissionsFile::f_IsReparsePoint() const
	{
		return (m_Attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
	}

	bool CUnixPermissionsFile::f_IsNativeLink() const
	{
		return f_IsReparsePoint() && IsReparseTagNameSurrogate(m_ReparseTag);
	}

	bool CUnixPermissionsFile::f_IsRemote() const
	{
		struct CDeviceInformation
		{
			ULONG m_DeviceType;
			ULONG m_Characteristics;
		};

		struct CStatusBlock
		{
			void *m_pStatus;
			ULONG_PTR m_Information;
		};

		using FQuery = LONG (NTAPI *)(HANDLE _pFile, CStatusBlock *o_pStatus, void *o_pInformation, ULONG _nBytes, int _Class);
		static FQuery const s_fQuery = reinterpret_cast<FQuery>(reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryVolumeInformationFile")));

		// Querying the handle avoids opening the volume root.
		constexpr int c_FileFsDeviceInformation = 4;
		constexpr ULONG c_RemoteDevice = 0x10;
		CDeviceInformation Info{};
		CStatusBlock Status{};
		if (s_fQuery && s_fQuery(m_pFile, &Status, &Info, sizeof(Info), c_FileFsDeviceInformation) >= 0)
			return (Info.m_Characteristics & c_RemoteDevice) != 0;

		ch16 Path[gc_MaxPath];
		return f_GetPath(Path) && CompareStringOrdinal(Path, 8, L"\\\\?\\UNC\\", 8, TRUE) == CSTR_EQUAL;
	}

	// Assume ACL support on failure so callers propagate permission errors.
	bool CUnixPermissionsFile::f_HasPermissions() const
	{
		DWORD Flags = 0;
		return !GetVolumeInformationByHandleW(m_pFile, nullptr, 0, nullptr, nullptr, &Flags, nullptr, 0) || (Flags & FILE_PERSISTENT_ACLS);
	}

	CUnixPermissionsFile::EStream CUnixPermissionsFile::f_FindStream(ch16 const *_pName) const
	{
		alignas(FILE_STREAM_INFO) uint8 Data[1024];
		if (!GetFileInformationByHandleEx(m_pFile, FileStreamInfo, Data, sizeof(Data)))
			return GetLastError() == ERROR_HANDLE_EOF ? EStream::mc_Missing : EStream::mc_Unknown;

		umint nName = NStr::fg_StrLen(_pName);
		for (umint iByte = 0;;)
		{
			auto *pStream = reinterpret_cast<FILE_STREAM_INFO const *>(Data + iByte);
			if (pStream->StreamNameLength == nName * sizeof(ch16) && CompareStringOrdinal(pStream->StreamName, int(nName), _pName, int(nName), TRUE) == CSTR_EQUAL)
				return EStream::mc_Exists;
			if (!pStream->NextEntryOffset)
				return EStream::mc_Missing;
			iByte += pStream->NextEntryOffset;
		}
	}

	bool CUnixPermissionsFile::f_GetPath(ch16 (&o_Path)[1024], DWORD _Flags) const
	{
		DWORD nCharacters = GetFinalPathNameByHandleW(m_pFile, o_Path, 1024, _Flags);

		return nCharacters && nCharacters < 1024;
	}

	bool CUnixPermissionsFile::f_IsVolumeRoot(bool _bRemote) const
	{
		if (!(m_Attributes & FILE_ATTRIBUTE_DIRECTORY))
			return false;

		alignas(FILE_NAME_INFO) uint8 Data[sizeof(FILE_NAME_INFO) + gc_MaxPath * sizeof(ch16)];
		if (!GetFileInformationByHandleEx(m_pFile, FileNameInfo, Data, sizeof(Data)))
			return false;

		// FileNameInfo can report \server\share for a remote root and a single backslash for a local root.
		auto *pInfo = reinterpret_cast<FILE_NAME_INFO const *>(Data);
		DWORD nCharacters = pInfo->FileNameLength / sizeof(ch16);
		if (nCharacters > 1 && pInfo->FileName[nCharacters - 1] == '\\')
			--nCharacters;
		if (!_bRemote)
			return nCharacters == 1 && pInfo->FileName[0] == '\\';

		umint nSeparators = 0;
		for (DWORD iCharacter = 0; iCharacter < nCharacters; ++iCharacter)
			nSeparators += pInfo->FileName[iCharacter] == '\\';

		return nSeparators <= 2;
	}

	// Assume a match if either identifier is unavailable.
	bool CUnixPermissionsFile::f_IsSameFile(HANDLE _pFile) const
	{
		CUniqueFileIdentifier This;
		CUniqueFileIdentifier Other;

		return !fg_GetUniqueFileIdentifier(m_pFile, This) || !fg_GetUniqueFileIdentifier(_pFile, Other) || This == Other;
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
	DWORD CUnixPermissionsSecurity::f_CreateForNew(ch16 const *_pPath, EFileAttrib _Attributes, bool _bDirectory)
	{
		HANDLE pToken = GetCurrentThreadEffectiveToken(); // Pseudo-handle. Do not close it.
		alignas(void *) uint8 OwnerData[sizeof(TOKEN_OWNER) + SECURITY_MAX_SID_SIZE];
		alignas(void *) uint8 GroupData[sizeof(TOKEN_PRIMARY_GROUP) + SECURITY_MAX_SID_SIZE];
		DWORD nBytes = 0;
		if (!GetTokenInformation(pToken, TokenOwner, OwnerData, sizeof(OwnerData), &nBytes) || !GetTokenInformation(pToken, TokenPrimaryGroup, GroupData, sizeof(GroupData), &nBytes))
			return GetLastError();

		PSID pOwner = reinterpret_cast<TOKEN_OWNER *>(OwnerData)->Owner;
		PSID pGroup = reinterpret_cast<TOKEN_PRIMARY_GROUP *>(GroupData)->PrimaryGroup;
		if (!CopySid(sizeof(m_Group), m_Group, pGroup))
			return GetLastError();

		// Creating through a dangling link can put the file under a different parent.
		CReachable Reachable;
		CUnixPermissionsFile Directory;
		ch16 Path[gc_MaxPath];
		DWORD nCharacters = GetFullPathNameW(_pPath, gc_MaxPath, Path, nullptr);
		if (!nCharacters || nCharacters >= gc_MaxPath || !Reachable.f_ReadParent(Path, pGroup, Directory) || !Directory.f_GetPath(m_Directory, gc_OpenedPath))
			m_Directory[0] = 0;

		EObject Object = _bDirectory ? EObject::mc_Directory : fg_GetObject(fg_UnixPermissions_LinkFromFlags(_Attributes), 0);
		bool bRemote = Directory.m_pFile != INVALID_HANDLE_VALUE ? Directory.f_IsRemote() : fg_PathIsRemote(_pPath);
		return fg_Create(*this, fg_UnixPermissions_ToMode(_Attributes), Reachable, Object, fg_GetUser(bRemote, pOwner), pGroup);
	}

	bool CUnixPermissionsSecurity::f_IsAppliedTo(CUnixPermissionsFile const &_File, EFileAttrib _Attributes) const
	{
		CFileSecurity Security;
		if (!m_Directory[0] || Security.f_Read(_File) != ERROR_SUCCESS || fg_CompareAcl(Security, *this) != ESameAcl::mc_Yes)
			return false;
		// A server can keep the requested DACL but assign a different primary group.
		if (!EqualSid(Security.m_pGroup, const_cast<uint8 *>(m_Group)))
			return false;
		// An unexpected owner can prevent us from decoding the mode.
		if (fg_GetOwnMode(Security) != aint(fg_UnixPermissions_ToMode(_Attributes)))
			return false;

		ch16 Path[gc_MaxPath];
		if (!_File.f_GetPath(Path, gc_OpenedPath))
			return false;

		umint nDirectory = NStr::fg_StrLen(m_Directory);
		if (m_Directory[nDirectory - 1] == '\\')
			--nDirectory;
		umint nPath = NStr::fg_StrLen(Path);
		while (nPath && Path[nPath - 1] != '\\')
			--nPath;

		return nPath == nDirectory + 1 && CompareStringOrdinal(Path, int(nDirectory), m_Directory, int(nDirectory), FALSE) == CSTR_EQUAL;
	}

	// Whether the file system of the path stores permissions, also if the file cannot be opened. With _bOnLink the last component is not followed.
	bool fg_UnixPermissions_HasPermissions(ch16 const *_pPath, bool _bOnLink)
	{
		return fg_PathHasPermissions(_pPath, _bOnLink);
	}

	DWORD fg_UnixPermissions_Set(ch16 const *_pPath, EFileAttrib _Attributes, EUnixPermissionsLink _Link, HANDLE _pOpenFile)
	{
		bool bOnLink = _Link == EUnixPermissionsLink::mc_Native;
		CUnixPermissionsFile File;
		if (DWORD Error = File.f_Open(_pPath, READ_CONTROL | FILE_READ_ATTRIBUTES | WRITE_DAC, bOnLink ? CUnixPermissionsFile::EFollow::mc_None : CUnixPermissionsFile::EFollow::mc_All))
			return fg_PathHasPermissions(_pPath, bOnLink) ? Error : ERROR_SUCCESS;
		if (_pOpenFile && !File.f_IsSameFile(_pOpenFile))
			return gc_UnixPermissions_DifferentFile;

		return fg_UnixPermissions_Set(File, _pPath, _Attributes, _Link);
	}

	// The handle needs READ_CONTROL to compare DACLs and WRITE_DAC to replace one.
	DWORD fg_UnixPermissions_Set(CUnixPermissionsFile &_File, ch16 const *_pPath, EFileAttrib _Attributes, EUnixPermissionsLink _Link)
	{
		CFileSecurity Security;
		if (DWORD Error = Security.f_Read(_File))
			return _File.f_HasPermissions() ? Error : ERROR_SUCCESS;

		bool bRemote = _File.f_IsRemote();
		CReachable Reachable;
		Reachable.f_Read(_File, _pPath, Security.m_pGroup, _Link == EUnixPermissionsLink::mc_Native, bRemote);

		CUnixPermissionsSecurity New;
		EObject Object = fg_GetObject(_Link, _File.m_Attributes);
		if (DWORD Error = fg_Create(New, fg_UnixPermissions_ToMode(_Attributes), Reachable, Object, fg_GetUser(bRemote, Security.m_pOwner), Security.m_pGroup))
			return Error;

		// A server can assign a different primary group and refuse a second DACL write.
		ESameAcl Same = fg_CompareAcl(Security, New);
		if (Same == ESameAcl::mc_Yes)
			return ERROR_SUCCESS;
		if (!(_File.m_Access & WRITE_DAC))
		{
			DWORD Error = _File.m_Error ? _File.m_Error : ERROR_ACCESS_DENIED;
			return Error == ERROR_ACCESS_DENIED && Same == ESameAcl::mc_ExceptGroup ? ERROR_SUCCESS : Error;
		}

		if (!fg_KeepsControl(bRemote, New, Security))
			return ERROR_ACCESS_DENIED;

		DWORD Error = fg_Apply(_File.m_pFile, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, New, Security.m_pOwner, Security.m_pGroup, Object);

		return Error && _File.f_HasPermissions() ? Error : ERROR_SUCCESS;
	}

	// _LinkFlags can identify an emulated link if its stream has become unreadable since the listing.
	DWORD fg_UnixPermissions_SetMode(ch16 const *_pPath, EFileAttrib _Attributes, bool _bOnLink, EFileAttrib _LinkFlags, HANDLE _pOpenFile)
	{
		CUnixPermissionsFile File;
		if
		(
			DWORD Error
			= File.f_Open(_pPath, READ_CONTROL | FILE_READ_ATTRIBUTES | WRITE_DAC, _bOnLink ? CUnixPermissionsFile::EFollow::mc_ExceptLinks : CUnixPermissionsFile::EFollow::mc_All)
		)
		{
			return fg_PathHasPermissions(_pPath, _bOnLink) ? Error : ERROR_SUCCESS;
		}
		if (_pOpenFile && !File.f_IsSameFile(_pOpenFile))
			return gc_UnixPermissions_DifferentFile;

		auto Link = fg_UnixPermissions_GetLink(File, _pPath);
		if (Link == EUnixPermissionsLink::mc_None)
			Link = fg_UnixPermissions_LinkFromFlags(_LinkFlags);

		return fg_UnixPermissions_Set(File, _pPath, _Attributes, Link);
	}

	DWORD fg_UnixPermissions_Get(ch16 const *_pPath, EFileAttrib &o_Attributes, bool _bOnLink)
	{
		CUnixPermissionsFile File;
		if (DWORD Error = File.f_Open(_pPath, READ_CONTROL | FILE_READ_ATTRIBUTES, _bOnLink ? CUnixPermissionsFile::EFollow::mc_None : CUnixPermissionsFile::EFollow::mc_All))
		{
			if (fg_PathHasPermissions(_pPath, _bOnLink))
				return Error;

			o_Attributes = EFileAttrib_AllUnixPermissions;
			return ERROR_SUCCESS;
		}

		return fg_UnixPermissions_Get(File, o_Attributes);
	}

	// Unrecognized DACLs yield estimates of the three Unix permission classes.
	DWORD fg_UnixPermissions_Get(CUnixPermissionsFile const &_File, EFileAttrib &o_Attributes)
	{
		CFileSecurity Security;
		if (DWORD Error = Security.f_Read(_File))
		{
			if (_File.f_HasPermissions())
				return Error;

			o_Attributes = EFileAttrib_AllUnixPermissions;
			return ERROR_SUCCESS;
		}

		aint Mode = fg_GetOwnMode(Security);
		if (Mode < 0)
			Mode = fg_GetEffectiveMode(Security.m_pAcl, Security.m_pOwner, Security.m_pGroup);

		o_Attributes = fg_UnixPermissions_FromMode(uint32(Mode));

		return ERROR_SUCCESS;
	}

	// An inherited DACL can also match the layout of an explicit mode.
	bool fg_UnixPermissions_HasExplicit(CUnixPermissionsFile const &_File)
	{
		CFileSecurity Security;
		SECURITY_DESCRIPTOR_CONTROL Control = 0;
		DWORD Revision = 0;

		return Security.f_Read(_File) == ERROR_SUCCESS
			&& GetSecurityDescriptorControl(Security.m_pDescriptor, &Control, &Revision)
			&& (Control & SE_DACL_PROTECTED)
			&& fg_GetOwnMode(Security) >= 0
		;
	}

	EFileAttrib fg_UnixPermissions_GetEmulatedLinkFlags(ch16 const *_pPath)
	{
		CUnixPermissionsFile File;
		if (File.f_Open(_pPath, READ_CONTROL | FILE_READ_ATTRIBUTES, CUnixPermissionsFile::EFollow::mc_None) != ERROR_SUCCESS)
			return EFileAttrib_None;

		return fg_UnixPermissions_GetEmulatedLinkFlags(File);
	}

	EFileAttrib fg_UnixPermissions_GetEmulatedLinkFlags(CUnixPermissionsFile const &_File)
	{
		CFileSecurity Security;
		if (_File.f_IsNativeLink() || Security.f_Read(_File) != ERROR_SUCCESS || !Security.m_pAcl || !Security.m_pAcl->AceCount)
			return EFileAttrib_None;

		constexpr DWORD c_Marker = gc_StoredMode | gc_StoredLink;
		CAce Ace = fg_GetAce(Security.m_pAcl, Security.m_pAcl->AceCount - 1);

		if (!Ace.f_Is(ACCESS_ALLOWED_ACE_TYPE, gc_Nobody.f_Get()) || (Ace.m_Rights & c_Marker) != c_Marker)
			return EFileAttrib_None;

		return EFileAttrib_Link | EFileAttrib_EmulatedLink | ((Ace.m_Rights & gc_StoredDirectoryLink) ? EFileAttrib_Directory : EFileAttrib_None);
	}

	EUnixPermissionsLink fg_UnixPermissions_LinkFromFlags(EFileAttrib _Attributes)
	{
		if (!(_Attributes & EFileAttrib_EmulatedLink))
			return EUnixPermissionsLink::mc_None;

		return (_Attributes & EFileAttrib_Directory) ? EUnixPermissionsLink::mc_EmulatedDirectory : EUnixPermissionsLink::mc_Emulated;
	}

	// Treat an inaccessible entry as a possible link.
	bool fg_UnixPermissions_IsNativeLink(ch16 const *_pPath)
	{
		CUnixPermissionsFile File;
		if (DWORD Error = File.f_Open(_pPath, FILE_READ_ATTRIBUTES, CUnixPermissionsFile::EFollow::mc_None))
			return Error != ERROR_FILE_NOT_FOUND && Error != ERROR_PATH_NOT_FOUND;

		return File.f_IsNativeLink();
	}

	// Leave the name empty if the security descriptor is unavailable on a volume without persistent ACLs.
	DWORD fg_UnixPermissions_GetAccount(ch16 const *_pPath, bool _bOnLink, EUnixPermissionsClass _Class, NStr::CStr &o_Name)
	{
		o_Name.f_Clear();

		CUnixPermissionsFile File;
		if (DWORD Error = File.f_Open(_pPath, READ_CONTROL | FILE_READ_ATTRIBUTES, _bOnLink ? CUnixPermissionsFile::EFollow::mc_None : CUnixPermissionsFile::EFollow::mc_All))
			return fg_PathHasPermissions(_pPath, _bOnLink) ? Error : ERROR_SUCCESS;

		CFileSecurity Security;
		if (DWORD Error = Security.f_Read(File))
			return File.f_HasPermissions() ? Error : ERROR_SUCCESS;

		o_Name = fg_GetAccountName(_Class == EUnixPermissionsClass::mc_User ? Security.m_pOwner : Security.m_pGroup);

		return ERROR_SUCCESS;
	}

	// Changing the account alone can leave grants for the old SID.
	DWORD fg_UnixPermissions_SetAccount(ch16 const *_pPath, bool _bOnLink, EUnixPermissionsClass _Class, NStr::CStr const &_Name, HANDLE _pOpenFile)
	{
		CAccountSid Account;
		if (DWORD Error = fg_FindAccount(_Name, Account))
			return Error;

		CRestorePrivilege Privilege;

		constexpr DWORD c_Access = READ_CONTROL | FILE_READ_ATTRIBUTES | WRITE_DAC | WRITE_OWNER;
		auto Follow = _bOnLink ? CUnixPermissionsFile::EFollow::mc_ExceptLinks : CUnixPermissionsFile::EFollow::mc_All;
		CUnixPermissionsFile File;
		if (DWORD Error = File.f_Open(_pPath, c_Access, Follow))
			return fg_PathHasPermissions(_pPath, _bOnLink) ? Error : ERROR_SUCCESS;
		if (_pOpenFile && !File.f_IsSameFile(_pOpenFile))
			return gc_UnixPermissions_DifferentFile;

		CFileSecurity Security;
		if (DWORD Error = Security.f_Read(File))
			return File.f_HasPermissions() ? Error : ERROR_SUCCESS;

		bool bUser = _Class == EUnixPermissionsClass::mc_User;
		PSID pAccount = Account.m_Data;
		if (EqualSid(pAccount, bUser ? Security.m_pOwner : Security.m_pGroup))
			return ERROR_SUCCESS;

		PSID pOwner = bUser ? pAccount : Security.m_pOwner;
		PSID pGroup = bUser ? Security.m_pGroup : pAccount;
		SECURITY_INFORMATION Information = bUser ? OWNER_SECURITY_INFORMATION : GROUP_SECURITY_INFORMATION;

		aint Mode = fg_GetOwnMode(Security);
		if (Mode < 0)
			Mode = fg_GetEffectiveMode(Security.m_pAcl, Security.m_pOwner, Security.m_pGroup);

		EUnixPermissionsLink Link = fg_UnixPermissions_GetLink(File, _pPath);
		bool bOnLink = Link == EUnixPermissionsLink::mc_Native;
		bool bRemote = File.f_IsRemote();
		CReachable Reachable;
		Reachable.f_Read(File, _pPath, pGroup, bOnLink, bRemote);

		CUnixPermissionsSecurity New;
		EObject Object = fg_GetObject(Link, File.m_Attributes);
		if (DWORD Error = fg_Create(New, uint32(Mode), Reachable, Object, fg_GetUser(bRemote, pOwner), pGroup))
			return Error;

		// Reapplying the mode can give the owner WRITE_OWNER for the group change.
		if (!bUser && !(File.m_Access & WRITE_OWNER) && File.m_Error == ERROR_ACCESS_DENIED && fg_IsCurrentUser(Security.m_pOwner))
		{
			if (DWORD Error = File.f_Reopen(_pPath, READ_CONTROL | FILE_READ_ATTRIBUTES | WRITE_DAC, Follow))
				return Error;
			if (DWORD Error = fg_UnixPermissions_Set(File, _pPath, fg_UnixPermissions_FromMode(uint32(Mode)), Link))
				return Error;

			if (DWORD Error = File.f_Reopen(_pPath, c_Access, Follow))
				return Error;
		}
		if (!(File.m_Access & WRITE_OWNER))
			return File.m_Error;

		if (!bUser && !fg_KeepsControl(bRemote, New, Security))
			return ERROR_ACCESS_DENIED;

		Information |= DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION;
		DWORD Error = fg_Apply(File.m_pFile, Information, New, pOwner, pGroup, Object);

		return Error;
	}
}
