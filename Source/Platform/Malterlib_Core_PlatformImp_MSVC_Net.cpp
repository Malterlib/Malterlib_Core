// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include "Malterlib_Core_PlatformImp_MSVC_Net.h"
#include "Malterlib_Core_Platform_Windows.h"
#include "Malterlib_Core_Platform_Windows_IoLoop_Iocp_Internal.h"

#include <AclAPI.h>
#include <mstcpip.h>

#include <Mib/Core/PlatformSpecific/WindowsFilePath>
#include <Mib/Core/PlatformSpecific/WindowsUnixPermissions>

// Apply Unix socket permission flags as Windows ACLs on the socket file
static void fg_ApplyUnixSocketPermissions(CUnixAddress const &_UnixAddress)
{
	if (!_UnixAddress.m_Permissions)
		return;

	using namespace NMib::NStr;
	using namespace NMib::NFile;

	if (NMib::NPlatform::g_bUnixPermissions)
	{
		auto Path = NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(CStr(_UnixAddress.f_GetPath()));
		if (DWORD Error = NMib::NPlatform::fg_UnixPermissions_Set(Path, _UnixAddress.m_Permissions))
			DMibErrorNet(("Could not set permissions on Unix socket '{}' (error {})"_f << _UnixAddress.f_GetPath() << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)));

		return;
	}

	// Map Unix "everyone" permission flags to Windows generic access rights
	DWORD EveryoneAccess = 0;
	if (_UnixAddress.m_Permissions & EFileAttrib_EveryoneRead)
		EveryoneAccess |= GENERIC_READ;
	if (_UnixAddress.m_Permissions & EFileAttrib_EveryoneWrite)
		EveryoneAccess |= GENERIC_WRITE;
	if (_UnixAddress.m_Permissions & EFileAttrib_EveryoneExecute)
		EveryoneAccess |= GENERIC_EXECUTE;

	if (!EveryoneAccess)
		return;

	// Create SID for Everyone (S-1-1-0)
	SID_IDENTIFIER_AUTHORITY WorldAuthority = SECURITY_WORLD_SID_AUTHORITY;
	PSID pEveryoneSid = nullptr;
	if (!AllocateAndInitializeSid(&WorldAuthority, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &pEveryoneSid))
	{
		DMibErrorNet
			(
				"Could not allocate Everyone SID for unix socket permissions on '{}', windows returned: {}"_f
				<< _UnixAddress.f_GetPath()
				<< NMib::NPlatform::fg_Win32_GetLastErrorStr(GetLastError())
			)
		;
	}

	auto SidCleanup = g_OnScopeExit / [&]
		{
			FreeSid(pEveryoneSid);
		}
	;

	EXPLICIT_ACCESS_A ExplicitAccess = {};
	ExplicitAccess.grfAccessPermissions = EveryoneAccess;
	ExplicitAccess.grfAccessMode = SET_ACCESS;
	ExplicitAccess.grfInheritance = NO_INHERITANCE;
	ExplicitAccess.Trustee.TrusteeForm = TRUSTEE_IS_SID;
	ExplicitAccess.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
	ExplicitAccess.Trustee.ptstrName = (LPSTR)pEveryoneSid;

	// Get existing DACL on the socket file
	PACL pOldDacl = nullptr;
	PSECURITY_DESCRIPTOR pSD = nullptr;
	DWORD Result = GetNamedSecurityInfoA(_UnixAddress.f_GetPath(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &pOldDacl, nullptr, &pSD);
	if (Result != ERROR_SUCCESS)
		DMibErrorNet(("Could not get security info for unix socket '{}', windows returned: {}"_f << _UnixAddress.f_GetPath() << NMib::NPlatform::fg_Win32_GetLastErrorStr(Result)));

	auto SDCleanup = g_OnScopeExit / [&]
		{
			if (pSD)
				LocalFree(pSD);
		}
	;

	// Merge new ACE into existing DACL
	PACL pNewDacl = nullptr;
	Result = SetEntriesInAclA(1, &ExplicitAccess, pOldDacl, &pNewDacl);
	if (Result != ERROR_SUCCESS)
		DMibErrorNet(("Could not build ACL for unix socket '{}', windows returned: {}"_f << _UnixAddress.f_GetPath() << NMib::NPlatform::fg_Win32_GetLastErrorStr(Result)));

	auto DaclCleanup = g_OnScopeExit / [&]
		{
			if (pNewDacl)
				LocalFree(pNewDacl);
		}
	;

	// Apply updated DACL to the socket file
	Result = SetNamedSecurityInfoA(const_cast<char *>(_UnixAddress.f_GetPath()), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, pNewDacl, nullptr);
	if (Result != ERROR_SUCCESS)
		DMibErrorNet(("Could not set permissions on unix socket '{}', windows returned: {}"_f << _UnixAddress.f_GetPath() << NMib::NPlatform::fg_Win32_GetLastErrorStr(Result)));
}

// *************************************************************************************************************************
// CWindowsSocket Implementation
// *************************************************************************************************************************

CWindowsSocket::CUnixListenState::~CUnixListenState()
{
	try
	{
		if (m_UnixFile.f_IsValid())
		{
			m_UnixFile.f_Close();
			CFile::fs_DeleteFile(m_UnixFileName);
		}
	}
	catch (NFile::CExceptionFile const &)
	{
	}
}

CWindowsSocket::CWindowsSocket
	(
		SOCKET _Socket
		, EWindowsSocketMode _Mode
		, EWindowsSocketEvent _Events
		, NMib::NFunction::TCFunctionMovable<void (::NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange
	)
	: m_Socket(_Socket)
	, m_Mode(_Mode)
	, m_RegisteredEvents(_Events)
	, m_bInitialWriteNotification(true)
	, m_fOnStateChange(fg_Move(_fOnStateChange))
	, m_StateAtomic(NMib::NNetwork::ENetTCPState_Write)
	, m_CloseError(0)
{
}

#if DMibConfig_IoDebug_Enable
// Null when the statistics are off, so a recording site asks and finds the counters in one read
NSys::CSocketIoStats *fg_SocketIoStats()
{
	auto &Io = NSys::fg_IoSubSystem();
	if (!Io.f_StatsEnabled())
		return nullptr;

	return &Io.m_SocketIoStats;
}

static void fg_SocketIoStatsCountSend(umint _nRequested, umint _nSent, bool _bWouldBlock)
{
	auto *pStats = fg_SocketIoStats();
	if (!pStats)
		return;

	pStats->m_nSendCalls.f_FetchAdd(1, NAtomic::gc_MemoryOrder_Relaxed);
	pStats->m_nSendBytesRequested.f_FetchAdd(_nRequested, NAtomic::gc_MemoryOrder_Relaxed);
	pStats->m_nSendBytesSent.f_FetchAdd(_nSent, NAtomic::gc_MemoryOrder_Relaxed);
	if (_nRequested)
		pStats->m_SendSizeBuckets[fg_Min(umint(fg_GetHighestBitSet(_nRequested)), umint(32))].f_FetchAdd(1, NAtomic::gc_MemoryOrder_Relaxed);
	if (_bWouldBlock)
		pStats->m_nSendWouldBlock.f_FetchAdd(1, NAtomic::gc_MemoryOrder_Relaxed);
	else if (_nSent < _nRequested)
		pStats->m_nSendShort.f_FetchAdd(1, NAtomic::gc_MemoryOrder_Relaxed);
}
#endif

CWindowsSocketContext::CWindowsSocketContext()
{
	mp_pIo = &fg_IoSubSystem_Windows();
	mp_bInitFailed = false;

	{
		WORD VersionRequested;
		WSADATA WsaData;
		aint Error;

		VersionRequested = MAKEWORD(2, 2);

		Error = WSAStartup(VersionRequested, &WsaData);

		if (Error != 0)
			mp_bInitFailed = true;

		if (LOBYTE(WsaData.wVersion) != 2 || HIBYTE(WsaData.wVersion) != 2)
		{
			WSACleanup();
			mp_bInitFailed = true;
		}
		else if (Error == 0)
			mp_bWsaStarted = true;
	}
}

CWindowsSocketContext::~CWindowsSocketContext()
{
	// Socket deregistrations must finish before Winsock cleanup; the shared loop outlives this context.

	// Stop the resolver before balancing WSAStartup so no GetAddrInfoW call outlives Winsock.
	// The final WSACleanup retires the provider helper thread before process teardown. Never call under loader lock:
	// provider unloading and thread detach require that lock; hosts bypassing external teardown defer cleanup to process exit.
	mp_Resolver.f_Stop();

	if (mp_bWsaStarted && !NMib::NPlatform::fg_ThisThreadOwnsDllLock())
		WSACleanup();
}

void CWindowsSocketContext::f_CheckFailed()
{
	if (mp_bInitFailed)
		DMibErrorNet("Initziation of WinSock has faild, cannot use net");
}

// *************************************************************************************************************************
// WindowsSocketContext Address Methods
// *************************************************************************************************************************

CWindowsAddress *CWindowsSocketContext::f_CreateAddress(NMib::NNetwork::ENetAddressType _Type, void const *_pData, umint _nDataBytes)
{
	switch (_Type)
	{
	case NMib::NNetwork::ENetAddressType_TCPv4:
		{
			if (_nDataBytes != sizeof(NMib::NNetwork::CNetAddressTCPv4))
				return nullptr;

			sockaddr_in NativeAddr;
			fp_ToNative(*(NMib::NNetwork::CNetAddressTCPv4 *)_pData, NativeAddr);

			return fg_ConstructObject<CWindowsAddress>(NMemory::CDefaultAllocator(), NativeAddr);
		}
		break;

	case NMib::NNetwork::ENetAddressType_TCPv6:
		{
			if (_nDataBytes != sizeof(NMib::NNetwork::CNetAddressTCPv6))
				return nullptr;

			sockaddr_in6 NativeAddr;
			fp_ToNative(*(NMib::NNetwork::CNetAddressTCPv6 *)_pData, NativeAddr);

			return fg_ConstructObject<CWindowsAddress>(NMemory::CDefaultAllocator(), NativeAddr);
		}
		break;

	case NMib::NNetwork::ENetAddressType_VSock:
		{
			if (_nDataBytes != sizeof(NMib::NNetwork::CNetAddressVSock))
				return nullptr;

			return fg_ConstructObject<CWindowsAddress>(NMemory::CDefaultAllocator(), CVSockAddress(*(NMib::NNetwork::CNetAddressVSock const *)_pData));
		}
		break;

	case NMib::NNetwork::ENetAddressType_Unix:
	default:
		{
			return nullptr;
		}
	}
}

CWindowsAddress *CWindowsSocketContext::f_DuplicateAddress(CWindowsAddress *_pAddress)
{
	TCUniquePointer<CWindowsAddress> pNew = fg_Construct(*_pAddress);
	return pNew.f_Detach();
}

NMib::NNetwork::ENetAddressType CWindowsSocketContext::f_GetAddressType(CWindowsAddress const &_Address)
{
	return _Address.f_GetType();
}

bool CWindowsSocketContext::f_GetAddressRaw(CWindowsAddress const &_Address, NMib::NNetwork::ENetAddressType _ExpectedType, void *o_pRawData, umint _nDataBytes)
{
	NMib::NNetwork::ENetAddressType Type = _Address.f_GetType();

	if (Type != _ExpectedType)
		return false;

	switch (Type)
	{
	case NMib::NNetwork::ENetAddressType_TCPv4:
		{
			if (_nDataBytes != sizeof(NMib::NNetwork::CNetAddressTCPv4))
				return false;

			NMib::NNetwork::CNetAddressTCPv4 &Addr = *(NMib::NNetwork::CNetAddressTCPv4 *)o_pRawData;
			fp_FromNative(_Address.f_GetTCPv4(), Addr);

			return true;
		}
		break;

	case NMib::NNetwork::ENetAddressType_TCPv6:
		{
			if (_nDataBytes != sizeof(NMib::NNetwork::CNetAddressTCPv6))
				return false;

			NMib::NNetwork::CNetAddressTCPv6 &Addr = *(NMib::NNetwork::CNetAddressTCPv6 *)o_pRawData;
			fp_FromNative(_Address.f_GetTCPv6(), Addr);

			return true;
		}
		break;

	case NMib::NNetwork::ENetAddressType_VSock:
		{
			if (_nDataBytes != sizeof(NMib::NNetwork::CNetAddressVSock))
				return false;

			*(NMib::NNetwork::CNetAddressVSock *)o_pRawData = _Address.f_GetVSock().f_GetAddress();

			return true;
		}
		break;

	case NMib::NNetwork::ENetAddressType_Unix:
	default:
		{
			return false;
		}
	}
}

CWindowsAddress *CWindowsSocketContext::f_SetAddressRaw(CWindowsAddress *_pAddress, ::NMib::NNetwork::ENetAddressType _Type, void const *_pRawData, umint _nDataBytes)
{
	if (_Type != _pAddress->f_GetType())
	{
		f_FreeAddress(_pAddress);
		return f_CreateAddress(_Type, _pRawData, _nDataBytes);
	}

	NMib::NNetwork::ENetAddressType Type = _pAddress->f_GetType();

	switch (Type)
	{
	case NMib::NNetwork::ENetAddressType_TCPv4:
		{
			NMib::NNetwork::CNetAddressTCPv4 const &Addr = *(NMib::NNetwork::CNetAddressTCPv4 const *)_pRawData;
			fp_ToNative(Addr, _pAddress->f_GetTCPv4());

			return _pAddress;
		}
		break;

	case NMib::NNetwork::ENetAddressType_TCPv6:
		{
			NMib::NNetwork::CNetAddressTCPv6 const &Addr = *(NMib::NNetwork::CNetAddressTCPv6 const *)_pRawData;
			fp_ToNative(Addr, _pAddress->f_GetTCPv6());

			return _pAddress;
		}
		break;
	case NMib::NNetwork::ENetAddressType_VSock:
		{
			if (_nDataBytes != sizeof(NMib::NNetwork::CNetAddressVSock))
			{
				f_FreeAddress(_pAddress);
				return nullptr;
			}

			_pAddress->f_Set(CVSockAddress(*(NMib::NNetwork::CNetAddressVSock const *)_pRawData));

			return _pAddress;
		}
		break;
	case NMib::NNetwork::ENetAddressType_Unix:
	default:
		{
			f_FreeAddress(_pAddress);
			return nullptr;
		}
	}
}

CWindowsAddress *CWindowsSocketContext::f_ResolveAddress(NMib::NStr::CStr const &_Address, NMib::NNetwork::ENetAddressType _PreferType)
{
	return f_ResolveAddress(_Address, _PreferType, true);
}

CWindowsAddress *CWindowsSocketContext::f_ResolveAddress(NMib::NStr::CStr const &_Address, NMib::NNetwork::ENetAddressType _PreferType, bool _bThrowOnError)
{
	auto Addresses = f_ResolveAddresses(_Address, _PreferType, _bThrowOnError);
	auto Cleanup = g_OnScopeExit / [&Addresses]
		{
			for (auto pResolvedAddress : Addresses)
				NStorage::TCUniquePointer<CWindowsAddress> pAddress = fg_Explicit(static_cast<CWindowsAddress *>(pResolvedAddress));
		}
	;

	if (Addresses.f_IsEmpty())
		return nullptr;

	return static_cast<CWindowsAddress *>(fg_Exchange(Addresses[0], nullptr));
}

// Returns an owned local/numeric address, or a hostname and port for DNS. No DNS is performed.
// Service database and platform-specific address operations may block.
auto CWindowsSocketContext::f_PrepareResolveAddress(NStr::CStr const &_Address, NSys::NNetwork::CResolveAddressParameters &o_Parameters, bool _bThrowOnError) -> NSys::NNetwork::CAddress
{
	o_Parameters.m_Host.f_Clear();
	o_Parameters.m_Port = 0;

	f_CheckFailed();

	CWindowsAddress ResolvedAddress;

	if (_Address.f_StartsWith("UNIX(") || _Address.f_StartsWith("UNIX:"))
	{
		auto Address = CUnixAddress::fs_Parse(_Address, _bThrowOnError);
		if (!Address)
			return nullptr;

		ResolvedAddress.f_Set(fg_Move(*Address));
		NStorage::TCUniquePointer<CWindowsAddress> pAddress = fg_Construct(fg_Move(ResolvedAddress));

		return pAddress.f_Detach();
	}
	else if (_Address.f_StartsWith("VSOCK:"))
	{
		// The VSOCK: prefix takes precedence over host name lookup, even in an address such as VSOCK:80.
		auto Address = CVSockAddress::fs_Parse(_Address, _bThrowOnError);
		if (!Address)
			return nullptr;

		NStorage::TCUniquePointer<CWindowsAddress> pAddress = fg_Construct(*Address);

		return pAddress.f_Detach();
	}

	NStr::CStr Service;
	CWindowsAddress::fs_ParseEndpoint(_Address, o_Parameters, Service);

	ADDRINFOW Hints{};
	Hints.ai_family = o_Parameters.m_PreferType == ENetAddressType_TCPv6 ? AF_INET6 : AF_INET;
	Hints.ai_socktype = SOCK_STREAM;
	Hints.ai_flags = AI_NUMERICHOST;
	ADDRINFOW *pResults = nullptr;
	auto Cleanup = g_OnScopeExit / [&pResults]
		{
			if (pResults)
				FreeAddrInfoW(pResults);
		}
	;

	CWStr Host = NStr::NPlatform::fg_StrToWindows(o_Parameters.m_Host);
	CWStr NativeService = NStr::NPlatform::fg_StrToWindows(Service);
	int Error = GetAddrInfoW(Host.f_GetStr(), NativeService.f_GetStr(), &Hints, &pResults);
	if (Error && o_Parameters.m_PreferType == ENetAddressType_None)
	{
		if (pResults)
			FreeAddrInfoW(pResults);
		pResults = nullptr;
		Hints.ai_family = AF_INET6;
		Error = GetAddrInfoW(Host.f_GetStr(), NativeService.f_GetStr(), &Hints, &pResults);
	}

	if (!Error && pResults)
	{
		auto pAddress = CWindowsAddress::fs_FromNative(pResults->ai_addr, pResults->ai_addrlen);
		o_Parameters.m_Host.f_Clear();

		return pAddress.f_Detach();
	}

	if (Service.f_IsEmpty())
		return nullptr;

	if (pResults)
		FreeAddrInfoW(pResults);
	pResults = nullptr;
	Hints.ai_family = AF_INET;
	Hints.ai_flags = AI_NUMERICHOST | AI_PASSIVE;
	Error = GetAddrInfoW(nullptr, NativeService.f_GetStr(), &Hints, &pResults);
	if (Error || !pResults)
	{
		o_Parameters.m_Host.f_Clear();
		if (_bThrowOnError)
			DMibErrorNet(NStr::fg_Format("Could not resolve service '{}': {}", Service, NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)));

		return nullptr;
	}

	o_Parameters.m_Port = ntohs(reinterpret_cast<sockaddr_in const *>(pResults->ai_addr)->sin_port);

	return nullptr;
}

auto CWindowsSocketContext::f_ResolveAddresses(NStr::CStr const &_Address, NMib::NNetwork::ENetAddressType _PreferType, bool _bThrowOnError) -> NContainer::TCVector<NSys::NNetwork::CAddress>
{
	NSys::NNetwork::CResolveAddressParameters Parameters;
	Parameters.m_PreferType = _PreferType;
	NStorage::TCUniquePointer<CWindowsAddress> pAddress = fg_Explicit(static_cast<CWindowsAddress *>(f_PrepareResolveAddress(_Address, Parameters, _bThrowOnError)));
	if (pAddress)
	{
		NContainer::TCVector<NSys::NNetwork::CAddress> Addresses{pAddress.f_Get()};
		pAddress.f_Detach();

		return Addresses;
	}
	if (Parameters.m_Host.f_IsEmpty())
		return {};

	_PreferType = Parameters.m_PreferType;
	auto const &AddressStr = Parameters.m_Host;
	CWStr Service = NStr::NPlatform::fg_StrToWindows(NStr::fg_Format("{}", Parameters.m_Port));
	ADDRINFOW AddrHint{};
	AddrHint.ai_family = _PreferType == ENetAddressType_TCPv6 ? AF_INET6 : AF_INET;
	AddrHint.ai_socktype = SOCK_STREAM;
	AddrHint.ai_flags = AI_ADDRCONFIG | AI_NUMERICSERV;

	ADDRINFOW *pAddresses = nullptr;

	auto Cleanup = g_OnScopeExit / [&pAddresses]
		{
			if (pAddresses)
				FreeAddrInfoW(pAddresses);
		}
	;

	CWStr AddressStrWin = NStr::NPlatform::fg_StrToWindows(AddressStr);

	int Result = GetAddrInfoW(AddressStrWin.f_GetStr(), Service.f_GetStr(), &AddrHint, &pAddresses);

	// Try TCPv4 first, then v6.
	if (_PreferType == ENetAddressType_None && Result != 0)
	{
		if (pAddresses)
			FreeAddrInfoW(pAddresses);
		pAddresses = nullptr;

		AddrHint.ai_family = AF_INET6;
		Result = GetAddrInfoW(AddressStrWin.f_GetStr(), Service.f_GetStr(), &AddrHint, &pAddresses);
	}

	if (Result != 0)
	{
		if (!_bThrowOnError && Result == EAI_NONAME)
			return {};
		else
		{
			uint32 Error = WSAGetLastError();
			DMibErrorNet((CStr::CFormat("Could not resolve address, windows returned: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());
		}
	}

	// Keep the first supported native result first, matching the single-address API.
	ADDRINFOW *pChosenAddress = pAddresses;
	while (pChosenAddress && pChosenAddress->ai_family != AF_INET && pChosenAddress->ai_family != AF_INET6)
		pChosenAddress = pChosenAddress->ai_next;

	if (!pChosenAddress)
	{
		if (_bThrowOnError)
			DMibErrorNet("No supported valid address found");

		return {};
	}

	return CWindowsAddress::fs_FromResolved(pChosenAddress);
}

auto CWindowsSocketContext::f_ResolveHost(NStr::CStr const &_Host, NMib::NNetwork::ENetAddressType _PreferType) -> NContainer::TCVector<NSys::NNetwork::CAddress>
{
	using namespace NMib::NNetwork;

	f_CheckFailed();

	ADDRINFOW Hints{};
	Hints.ai_family = _PreferType == ENetAddressType_TCPv4 ? AF_INET : _PreferType == ENetAddressType_TCPv6 ? AF_INET6 : AF_UNSPEC;
	Hints.ai_socktype = SOCK_STREAM;

	CWStr Host = NStr::NPlatform::fg_StrToWindows(_Host);
	ADDRINFOW *pResults = nullptr;
	int Error = GetAddrInfoW(Host.f_GetStr(), nullptr, &Hints, &pResults);
	if (Error)
		DMibErrorNet(NStr::fg_Format("Could not resolve '{}': {}", _Host, Error));

	auto Cleanup = g_OnScopeExit / [pResults]
		{
			FreeAddrInfoW(pResults);
		}
	;

	auto Addresses = CWindowsAddress::fs_FromResolved(pResults);

	if (Addresses.f_IsEmpty())
		DMibErrorNet("Name resolution returned no IP addresses");

	return Addresses;
}

auto CWindowsSocketContext::f_AsyncResolveAddress_Open
	(
		NMib::NStr::CStr const &_Address
		, ::NMib::NNetwork::ENetAddressType _PreferType
		, NMib::NFunction::TCFunctionMutable<void ()> &&_fOnFinish
	)
	-> void *
{
	return mp_Resolver.f_Open(_Address, _PreferType, fg_Move(_fOnFinish));
}

bool CWindowsSocketContext::f_AsyncResolveAddress_GetResult(void *_pResolver, CWindowsAddress * &o_pAddress, NMib::NStr::CStr &_Error)
{
	return mp_Resolver.f_GetResult(_pResolver, (NMib::NSys::NNetwork::CAddress &)o_pAddress, _Error);
}

void CWindowsSocketContext::f_AsyncResolveAddress_Close(void *_pResolver)
{
	return mp_Resolver.f_Close(_pResolver);
}

void CWindowsSocketContext::f_AsyncResolveAddress_CloseAsync(void *_pResolver, NMib::NFunction::TCFunctionMovable<void ()> &&_fOnClosed)
{
	mp_Resolver.f_CloseAsync(_pResolver, fg_Move(_fOnClosed));
}

int CWindowsSocketContext::f_CompareAddresses(CWindowsAddress const &_First, CWindowsAddress const &_Second)
{
	return _First.f_Compare(_Second);
}

void CWindowsSocketContext::f_FreeAddress(CWindowsAddress *_pAddress) // It is OK to free a nullptr address.
{
	if (!_pAddress)
		return;

	fg_DeleteObject(NMemory::CDefaultAllocator(), _pAddress);
}

NMib::NStr::CStr CWindowsSocketContext::f_GetAddressString(CWindowsAddress const &_Address, ENetAddressStringFlag _Flags)
{
	using namespace NMib::NStr;

	CStr AddressStr;

	switch (_Address.f_GetType())
	{
	case ENetAddressType_TCPv4:
		{
			if (_Flags & ENetAddressStringFlag_IncludeType)
				AddressStr += "TCPv4:";

			CNetAddressTCPv4 IPv4TCP;
			f_GetAddressRaw(_Address, ENetAddressType_TCPv4, &IPv4TCP, sizeof(IPv4TCP));

			AddressStr += "{}.{}.{}.{}"_f << IPv4TCP.m_IP[0] << IPv4TCP.m_IP[1] << IPv4TCP.m_IP[2] << IPv4TCP.m_IP[3];

			if (_Flags & ENetAddressStringFlag_IncludePort)
				AddressStr += ":{}"_f << IPv4TCP.m_Port;

			break;
		}
	case ENetAddressType_TCPv6:
		{
			if (_Flags & ENetAddressStringFlag_IncludeType)
				AddressStr += "TCPv6:";

			CNetAddressTCPv6 IPv6TCP;
			f_GetAddressRaw(_Address, ENetAddressType_TCPv6, &IPv6TCP, sizeof(IPv6TCP));

			AddressStr += "[{nfh,sj2,sf0}{nfh,sj2,sf0}:{nfh,sj2,sf0}{nfh,sj2,sf0}:{nfh,sj2,sf0}{nfh,sj2,sf0}:{nfh,sj2,sf0}{nfh,sj2,sf0}:"
				"{nfh,sj2,sf0}{nfh,sj2,sf0}:{nfh,sj2,sf0}{nfh,sj2,sf0}:{nfh,sj2,sf0}{nfh,sj2,sf0}:{nfh,sj2,sf0}{nfh,sj2,sf0}]"_f
				<< IPv6TCP.m_IP[0]
				<< IPv6TCP.m_IP[1]
				<< IPv6TCP.m_IP[2]
				<< IPv6TCP.m_IP[3]
				<< IPv6TCP.m_IP[4]
				<< IPv6TCP.m_IP[5]
				<< IPv6TCP.m_IP[6]
				<< IPv6TCP.m_IP[7]
				<< IPv6TCP.m_IP[8]
				<< IPv6TCP.m_IP[9]
				<< IPv6TCP.m_IP[10]
				<< IPv6TCP.m_IP[11]
				<< IPv6TCP.m_IP[12]
				<< IPv6TCP.m_IP[13]
				<< IPv6TCP.m_IP[14]
				<< IPv6TCP.m_IP[15]
			;

			if (_Flags & ENetAddressStringFlag_IncludePort)
				AddressStr += ":{}"_f << IPv6TCP.m_Port;

			break;
		}
	case NMib::NNetwork::ENetAddressType_Unix:
		{
			auto &Address = _Address.f_GetUnix();

			using namespace NMib::NFile;

			EFileAttrib Permissions = Address.m_Permissions;

			uint32 UnixPermissions = 0;

			if (Permissions & EFileAttrib_UserExecute)
				UnixPermissions |= 0100;
			if (Permissions & EFileAttrib_UserWrite)
				UnixPermissions |= 0200;
			if (Permissions & EFileAttrib_UserRead)
				UnixPermissions |= 0400;

			if (Permissions & EFileAttrib_GroupExecute)
				UnixPermissions |= 010;
			if (Permissions & EFileAttrib_GroupWrite)
				UnixPermissions |= 020;
			if (Permissions & EFileAttrib_GroupRead)
				UnixPermissions |= 040;

			if (Permissions & EFileAttrib_EveryoneExecute)
				UnixPermissions |= 01;
			if (Permissions & EFileAttrib_EveryoneWrite)
				UnixPermissions |= 02;
			if (Permissions & EFileAttrib_EveryoneRead)
				UnixPermissions |= 04;

			if (_Flags & ENetAddressStringFlag_IncludeType)
			{
				if (UnixPermissions)
					AddressStr += "UNIX({nfo,sj3,sf0}):"_f << UnixPermissions;
				else
					AddressStr += "UNIX:";
			}

			AddressStr += Address.f_GetPath();
			break;
		}
	case NMib::NNetwork::ENetAddressType_VSock: AddressStr = _Address.f_GetVSock().f_GetString(_Flags); break;

	case ENetAddressType_None: break;
	default: break;
	}

	return AddressStr;
}

// *************************************************************************************************************************
// WindowsSocketContext Connection Operations
// *************************************************************************************************************************

static bool fg_UnixSocketsSupported()
{
	return CSystem::ms_PlatformVersion >= 10'0'017063;
}

// Windows can parse and format a virtio address even though the socket implementation cannot connect or listen on one.
static void fsg_CheckNotVSock(CWindowsAddress const &_Address)
{
	if (_Address.f_GetType() == ENetAddressType_VSock)
		DMibErrorNet("Virtio sockets (VSOCK:) are not supported on Windows");
}

namespace
{
	// Both loopback endpoints must opt in; newer kernels may already provide this fast path.
	void fg_EnableLoopbackFastPath(CIoSubSystem_Windows *_pIo, SOCKET _Socket)
	{
		if (!_pIo->f_LoopbackFastPathEnabled())
			return;

		int bEnable = 1;
		DWORD nBytes = 0;
		WSAIoctl(_Socket, SIO_LOOPBACK_FAST_PATH, &bEnable, sizeof(bEnable), nullptr, 0, &nBytes, nullptr, nullptr);
	}

	bool fg_IsLoopbackSockAddr(sockaddr const *_pAddress)
	{
		if (_pAddress->sa_family == AF_INET)
		{
			auto const &Native = *(sockaddr_in const *)_pAddress;
			return ((uint8 const *)&Native.sin_addr.s_addr)[0] == 127;
		}

		if (_pAddress->sa_family == AF_INET6)
		{
			auto const &Native = *(sockaddr_in6 const *)_pAddress;
			if (IN6_IS_ADDR_LOOPBACK(&Native.sin6_addr))
				return true;
			if (IN6_IS_ADDR_V4MAPPED(&Native.sin6_addr))
				return Native.sin6_addr.s6_addr[12] == 127;
		}

		return false;
	}

	bool fg_IsLoopbackAddress(CWindowsAddress const &_Address)
	{
		if (_Address.f_GetType() != ENetAddressType_TCPv4 && _Address.f_GetType() != ENetAddressType_TCPv6)
			return false;

		return fg_IsLoopbackSockAddr((sockaddr const *)_Address.f_Get());
	}

	bool fg_IsLoopbackPeer(SOCKET _Socket)
	{
		sockaddr_storage Peer;
		int nBytes = sizeof(Peer);
		if (getpeername(_Socket, (sockaddr *)&Peer, &nBytes) != 0)
			return false;

		return fg_IsLoopbackSockAddr((sockaddr const *)&Peer);
	}

	// Loopback lacks receive-window autotuning; larger buffers avoid wake-sized bursts.
	// Do not apply to remote peers, where fixed receive buffers disable needed autotuning.
	constexpr int gc_LoopbackTcpSocketBufferBytes = 1024 * 1024;

	void fg_SizeLoopbackTcpBuffers(SOCKET _Socket)
	{
		int BufferSize = gc_LoopbackTcpSocketBufferBytes;
		if
		(
			setsockopt(_Socket, SOL_SOCKET, SO_SNDBUF, (char const *)&BufferSize, sizeof(BufferSize)) != 0
			|| setsockopt(_Socket, SOL_SOCKET, SO_RCVBUF, (char const *)&BufferSize, sizeof(BufferSize)) != 0
		)
		{
			uint32 Error = WSAGetLastError();
			DMibErrorNet((CStr::CFormat("Could not size the buffers of a loopback TCP socket, windows returned: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());
		}
	}

	void fg_SetNonBlocking(SOCKET _Socket, char const *_pWhat)
	{
		u_long bNonBlocking = 1;
		if (ioctlsocket(_Socket, FIONBIO, &bNonBlocking) != 0)
		{
			uint32 Error = WSAGetLastError();
			DMibErrorNet((CStr::CFormat("Could not set socket non-blocking ({}), windows returned: {}") << _pWhat << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());
		}
	}

	constexpr NSys::EIoLoopEvent fg_IoLoopMaskFromSocketEvents(EWindowsSocketEvent _Events)
	{
		return ((_Events & EWindowsSocketEvent_Read) ? NSys::EIoLoopEvent::mc_Read : NSys::EIoLoopEvent::mc_None)
			| ((_Events & EWindowsSocketEvent_Write) ? NSys::EIoLoopEvent::mc_Write : NSys::EIoLoopEvent::mc_None)
		;
	}
}

// Decode on the driving thread so readiness preserves ordering with the rest of the dispatch pass.
static void fg_DispatchSocketIoEvent(void *_pToken, NSys::EIoLoopEvent _Events, int _Error)
{
	CWindowsSocket *pSocket = (CWindowsSocket *)_pToken;

	DMibLock(pSocket->m_Lock);

	if (_Events == NSys::EIoLoopEvent::mc_None)
	{
		// Replay readiness predating registration; no new edge may arrive.
		if (pSocket->m_fOnStateChange)
			pSocket->m_fOnStateChange((ENetTCPState)pSocket->m_StateAtomic.f_Load());

		return;
	}

#if DMibConfig_IoDebug_Enable
	if (auto *pStats = fg_SocketIoStats())
	{
		if (fg_IsSet(_Events, NSys::EIoLoopEvent::mc_Read))
			pStats->m_nReadinessReportsRead.f_FetchAdd(1, NAtomic::gc_MemoryOrder_Relaxed);
		if (fg_IsSet(_Events, NSys::EIoLoopEvent::mc_Write))
			pStats->m_nReadinessReportsWrite.f_FetchAdd(1, NAtomic::gc_MemoryOrder_Relaxed);
	}
#endif

	if (pSocket->m_CloseError || pSocket->m_bNonErrorClose)
		return;

	ENetTCPState AddedState = ENetTCPState_None;

	auto fAddState = [&]
		{
			if (AddedState)
			{
				pSocket->m_StateAtomic.f_FetchOr(AddedState);
				if (pSocket->m_fOnStateChange)
					pSocket->m_fOnStateChange(AddedState);
			}
		}
	;

	auto fSocketError = [&]() -> int
		{
			int Error = 0;
			int ErrorLen = sizeof(Error);
			if (getsockopt(pSocket->m_Socket, SOL_SOCKET, SO_ERROR, (char *)&Error, &ErrorLen) != 0)
				return WSAGetLastError();

			return Error;
		}
	;

	if (fg_IsSet(_Events, NSys::EIoLoopEvent::mc_Error))
	{
		if (_Error)
			pSocket->m_CloseError = _Error;
		else
		{
			// The backend has no error value for this event; the socket error answers, with -1
			// standing in when even that is empty so the close still reads as an error close
			pSocket->m_CloseError = fSocketError();
			if (!pSocket->m_CloseError)
				pSocket->m_CloseError = -1;
		}

		AddedState |= ENetTCPState_Closed;
		fAddState();

		return;
	}

	if (fg_IsSet(_Events, NSys::EIoLoopEvent::mc_WriteClosed))
	{
		int Error = fSocketError();
		if (Error)
			pSocket->m_CloseError = Error;
		else
			pSocket->m_bNonErrorClose = true;

		AddedState |= ENetTCPState_Closed;
		fAddState();

		return;
	}

	if (fg_IsSet(_Events, NSys::EIoLoopEvent::mc_Hup))
	{
		int Error = fSocketError();
		if (Error)
			pSocket->m_CloseError = Error;
		else
			pSocket->m_bNonErrorClose = true;

		AddedState |= ENetTCPState_Closed;
		fAddState();

		return;
	}

	if (fg_IsSet(_Events, NSys::EIoLoopEvent::mc_ReadClosed))
	{
		// AFD has no event for the completed pair of half-closes. Track local shutdown and report readable too,
		// so consumers drain any final payload before observing EOF.
		if (pSocket->m_bShutdownCalled)
		{
			int Error = fSocketError();
			if (Error)
				pSocket->m_CloseError = Error;
			else
				pSocket->m_bNonErrorClose = true;

			AddedState |= ENetTCPState_Closed | ENetTCPState_Read;
			fAddState();

			return;
		}

		if (!pSocket->m_bRemoteCloseSignalled)
		{
			pSocket->m_bRemoteCloseSignalled = true;
			AddedState |= ENetTCPState_RemoteClosed | ENetTCPState_Read;
		}
	}

	if (fg_IsSet(_Events, NSys::EIoLoopEvent::mc_Read))
	{
		if (pSocket->m_Mode == EWindowsSocketMode_Connect || pSocket->m_Mode == EWindowsSocketMode_Datagram)
			AddedState |= ENetTCPState_Read;
		else if (pSocket->m_Mode == EWindowsSocketMode_Listen)
			AddedState |= ENetTCPState_Connection;
	}

	if (fg_IsSet(_Events, NSys::EIoLoopEvent::mc_Write))
	{
		if (pSocket->m_Mode == EWindowsSocketMode_Connect || pSocket->m_Mode == EWindowsSocketMode_Datagram)
			AddedState |= ENetTCPState_Write;
		else if (pSocket->m_Mode == EWindowsSocketMode_Connecting)
		{
			// Writability arrives for a settled connect either way; the socket error is what
			// distinguishes success from failure
			int Error = fSocketError();
			if (Error)
			{
				pSocket->m_CloseError = Error;
				AddedState |= ENetTCPState_Closed;
			}
			else
			{
				pSocket->m_Mode = EWindowsSocketMode_Connect;
				AddedState |= ENetTCPState_Connected;
			}
		}
	}

	fAddState();
}

static ENetAddressType fsg_AddressTypeOfSocket(SOCKET _Socket)
{
	sockaddr_storage Address;
	int nAddress = sizeof(Address);
	fg_MemClear(&Address, sizeof(Address));

	if (getsockname(_Socket, (sockaddr *)&Address, &nAddress) != 0)
		return ENetAddressType_None;

	if (Address.ss_family == AF_UNIX)
		return ENetAddressType_Unix;
	if (Address.ss_family == AF_INET)
		return ENetAddressType_TCPv4;
	if (Address.ss_family == AF_INET6)
		return ENetAddressType_TCPv6;

	return ENetAddressType_None;
}

void CWindowsSocketContext::fp_ToNative(NMib::NNetwork::CNetAddressTCPv4 const &_InAddr, sockaddr_in &_OutAddr) const
{
	fg_MemClear(_OutAddr);
	_OutAddr.sin_family = AF_INET;

	_OutAddr.sin_addr.s_addr = _InAddr.m_IP[3] << 24 | _InAddr.m_IP[2] << 16 | _InAddr.m_IP[1] << 8 | _InAddr.m_IP[0];

	_OutAddr.sin_port = htons(_InAddr.m_Port);
}

void CWindowsSocketContext::fp_ToNative(NMib::NNetwork::CNetAddressTCPv6 const &_InAddr, sockaddr_in6 &_OutAddr) const
{
	fg_MemClear(_OutAddr);
	_OutAddr.sin6_family = AF_INET6;

	fg_MemCopy(&_OutAddr.sin6_addr.s6_addr, &_InAddr.m_IP, sizeof(uint8) * 16);

	_OutAddr.sin6_port = htons(_InAddr.m_Port);
}

void CWindowsSocketContext::fp_FromNative(sockaddr_in const &_InAddr, NMib::NNetwork::CNetAddressTCPv4 &_OutAddr) const
{
	uint32 IP = _InAddr.sin_addr.s_addr;
	_OutAddr.m_IP[0] = 0xFF & (IP);
	_OutAddr.m_IP[1] = 0xFF & (IP >> 8);
	_OutAddr.m_IP[2] = 0xFF & (IP >> 16);
	_OutAddr.m_IP[3] = 0xFF & (IP >> 24);
	_OutAddr.m_Port = ntohs(_InAddr.sin_port);
}

void CWindowsSocketContext::fp_FromNative(sockaddr_in6 const &_InAddr, NMib::NNetwork::CNetAddressTCPv6 &_OutAddr) const
{
	fg_MemCopy(&_OutAddr.m_IP, &_InAddr.sin6_addr.s6_addr, sizeof(uint8) * 16);
	_OutAddr.m_Port = ntohs(_InAddr.sin6_port);
}

auto CWindowsSocketContext::fp_CreateSocket
	(
		SOCKET _Socket
		, EWindowsSocketMode _Mode
		, EWindowsSocketEvent _Events
		, NMib::NFunction::TCFunctionMovable<void (::NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange
		, bool _bFromInherit
	)
	-> CWindowsSocket *
{
	NMib::NStorage::TCUniquePointer<CWindowsSocket> pNewSocket = fg_Construct(_Socket, _Mode, _Events, fg_Move(_fOnStateChange));
	pNewSocket->m_pIo = mp_pIo;

	if (_bFromInherit)
	{
		pNewSocket->m_bInitialWriteNotification = false;
		pNewSocket->m_bFromInherit = true;
	}

	NMib::NNetwork::ENetTCPState StateAdded = NMib::NNetwork::ENetTCPState_Read | NMib::NNetwork::ENetTCPState_Write;

	if (_Mode == EWindowsSocketMode_Connect)
		StateAdded |= NMib::NNetwork::ENetTCPState_Connected;
	else if (_Mode == EWindowsSocketMode_Connecting)
		pNewSocket->m_bInitialWriteNotification = false;

	pNewSocket->m_StateAtomic.f_FetchOr(StateAdded);

	return pNewSocket.f_Detach();
}

auto CWindowsSocketContext::fp_Connect
	(
		CWindowsAddress const &_Address
		, NMib::NFunction::TCFunctionMovable<void (::NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange
		, CWindowsAddress const *_pBindAddress
	)
	-> CWindowsSocket *
{
	f_CheckFailed();
	fsg_CheckNotVSock(_Address);

	CWindowsAddress Address = _Address;

	if (Address.f_GetType() == ENetAddressType_Unix)
	{
		CUnixAddress const &UnixAddress = Address.f_GetUnix();

		if (!fg_UnixSocketsSupported())
		{
			CStr UnixFileName = UnixAddress.f_GetPath();
			if (!CFile::fs_FileExists(UnixFileName))
				DMibErrorNet(fg_Format("Unix socket '{}' does not exist", UnixFileName));

			uint16 Port;

			try
			{
				TCBinaryStreamFile<> UnixFile;
				UnixFile.f_Open(UnixFileName, EFileOpen_Read | EFileOpen_NoLocalCache | EFileOpen_ShareRead | EFileOpen_ShareWrite);
				UnixFile >> Port;
			}
			catch (CException const &_Exception)
			{
				DMibErrorNet(fg_Format("Failed to get port for unix socket: {}", _Exception.f_GetErrorStr()));
			}

			CNetAddressTCPv4 ConnectAddress{{127, 0, 0, 1}, Port};

			NNetwork::CNetAddress NetAddress{ConnectAddress};

			Address = *((CWindowsAddress *)NetAddress.f_AccessRaw());
		}
	}

	ENetAddressType AddressType = Address.f_GetType();
	SOCKET Socket = INVALID_SOCKET;

	if (AddressType != ENetAddressType_TCPv4 && AddressType != ENetAddressType_TCPv6 && AddressType != ENetAddressType_Unix)
		DMibErrorNet("Invalid address type.");

	int Family = (AddressType == ENetAddressType_TCPv4) ? PF_INET : PF_INET6;
	if (AddressType == ENetAddressType_Unix)
		Family = PF_UNIX;

	Socket = socket(Family, SOCK_STREAM, 0);

	if (Socket == INVALID_SOCKET)
	{
		uint32 Error = WSAGetLastError();
		DMibErrorNet((CStr::CFormat("Could not create a socket for connection, windows returned: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());
	}

	auto SocketCleanup = g_OnScopeExit / [&]
		{
			closesocket(Socket);
		}
	;

	if (AddressType != ENetAddressType_Unix)
	{
		BOOL NoDelay = true;
		if (setsockopt(Socket, IPPROTO_TCP, TCP_NODELAY, (char *)&NoDelay, sizeof(NoDelay)))
		{
			uint32 Error = WSAGetLastError();
			DMibErrorNet((CStr::CFormat("Could not set connect socket NoDelay setting, windows returned: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());
		}

		if (fg_IsLoopbackAddress(Address))
		{
			fg_EnableLoopbackFastPath(mp_pIo, Socket);
			fg_SizeLoopbackTcpBuffers(Socket);
		}
	}

	if (_pBindAddress)
	{
		int Result = bind(Socket, (sockaddr const *)_pBindAddress->f_Get(), _pBindAddress->f_GetSockAddrLen());
		if (Result != 0)
		{
			uint32 Error = WSAGetLastError();
			DMibErrorNet((CStr::CFormat("Could not bind socket, windows returned: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());
		}
	}

	fg_SetNonBlocking(Socket, "connect");

	EWindowsSocketMode Mode = EWindowsSocketMode_Connect;

	int Result = connect(Socket, (sockaddr const *)Address.f_Get(), Address.f_GetSockAddrLen());
	if (Result != 0)
	{
		uint32 Error = WSAGetLastError();

		if (Error != WSAEWOULDBLOCK)
		{
			if (_Address.f_GetType() == ENetAddressType_Unix)
			{
				auto &Unix = _Address.f_GetUnix();
				DMibErrorNet((CStr::CFormat("Could not connect socket ('{}'), windows returned: {}") << Unix.f_GetPath() << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());
			}
			else
				DMibErrorNet((CStr::CFormat("Could not connect socket, windows returned: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());
		}

		Mode = EWindowsSocketMode_Connecting;
	}

	SocketCleanup.f_Clear();

	auto *pSocket = fp_CreateSocket(Socket, Mode, EWindowsSocketEvent(EWindowsSocketEvent_Read | EWindowsSocketEvent_Write), fg_Move(_fOnStateChange));
	pSocket->m_AddressType = AddressType;
	if (AddressType == ENetAddressType_Unix)
	{
		pSocket->m_PeerUnixFilePath = Address.f_GetUnix().f_GetPath();
		pSocket->m_bPeerIsUnixListener = true;
	}

	return pSocket;
}

auto CWindowsSocketContext::f_AsyncConnect
	(
		CWindowsAddress const &_Address
		, NMib::NFunction::TCFunctionMovable<void (::NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange
		, CWindowsAddress const *_pBindAddress
	)
	-> CWindowsSocket *
{
	return fp_Connect(_Address, fg_Move(_fOnStateChange), _pBindAddress);
}

void CWindowsSocketContext::f_StartSocket(CWindowsSocket *_pSocket)
{
	if (umint nBufferBytes = mp_pIo->f_SocketBufferBytesOverride(); nBufferBytes && _pSocket->m_Socket != INVALID_SOCKET)
	{
		int BufferSize = (int)fg_Min(nBufferBytes, umint(INT_MAX));
		if
		(
			setsockopt(_pSocket->m_Socket, SOL_SOCKET, SO_SNDBUF, (char const *)&BufferSize, sizeof(BufferSize)) != 0
			|| setsockopt(_pSocket->m_Socket, SOL_SOCKET, SO_RCVBUF, (char const *)&BufferSize, sizeof(BufferSize)) != 0
		)
		{
			uint32 Error = WSAGetLastError();
			DMibErrorNet((CStr::CFormat("Could not apply MalterlibSocketBufferSize, windows returned: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());
		}
	}

	if (_pSocket->m_pIoRegistration)
		DMibErrorNet("Windows socket already registered");

	NSys::EIoLoopEvent EventMask = fg_IoLoopMaskFromSocketEvents(_pSocket->m_RegisteredEvents);
	if (EventMask == NSys::EIoLoopEvent::mc_None)
		DMibErrorNet("Failed to register Windows socket.");

	NSys::ICIoLoop *pThreadLoop = NSys::fg_GetThreadIoLoop();
	_pSocket->m_pOwningLoop = pThreadLoop ? pThreadLoop : NSys::fg_GetSharedIoLoop();
	if (!_pSocket->m_pOwningLoop)
		DMibErrorNet("No I/O loop is available to register the Windows socket");

	NSys::CIoLoopRegisterOptions RegisterOptions;
	RegisterOptions.m_bReadinessOnly = _pSocket->m_bInheritable;
	RegisterOptions.m_bInheritedHandle = _pSocket->m_bFromInherit;
	RegisterOptions.m_bUnixSocket = _pSocket->m_AddressType == ENetAddressType_Unix;

	// Decide release semantics before publishing registration: its callback can immediately activate completion I/O.
	// Apply SO_SNDBUF only on the first completion send so readiness handshakes retain buffering.
	_pSocket->m_nSendBufferBytesToApply = mp_pIo->f_SocketSendBufferBytesOverride();
	// Unbuffered TCP needs SIO_TCP_INFO for window sizing. Inheritable sockets retain buffers for readiness sends.
	if
	(
		_pSocket->m_nSendBufferBytesToApply == umint(-1)
		&& !_pSocket->m_bInheritable
		&& mp_pIo->f_DirectSendEnabled()
		&& _pSocket->m_Mode != EWindowsSocketMode_Datagram
		&& (_pSocket->m_AddressType == ENetAddressType_Unix || fg_WindowsTcpInfoSupported())
	)
	{
		_pSocket->m_nSendBufferBytesToApply = 0;
	}
	if (_pSocket->m_nSendBufferBytesToApply == 0 && _pSocket->m_AddressType != ENetAddressType_Unix)
		RegisterOptions.m_bSendCompletesOnAck = true;

	_pSocket->m_pIoRegistration = _pSocket->m_pOwningLoop->f_Register
		(
			(NSys::CIoLoopHandle)_pSocket->m_Socket
			, _pSocket
			, EventMask
			, &fg_DispatchSocketIoEvent
			, fg_IsSet(EventMask, NSys::EIoLoopEvent::mc_Read) != 0
			, RegisterOptions
		)
	;

	if (_pSocket->m_nSendWindowBytes)
		_pSocket->m_pOwningLoop->f_SetSendWindow(_pSocket->m_pIoRegistration, _pSocket->m_nSendWindowBytes);
}

// Arm after would-block or a short stream transfer, which proves the queue exhausted.
// EOF must not rearm; datagrams require an actual would-block observation.
static void fg_RequestSocketReadiness(CWindowsSocket *_pSocket, NSys::EIoLoopEvent _EventMask)
{
	if (!_pSocket->m_pOwningLoop || !_pSocket->m_pIoRegistration)
		return;

#if DMibConfig_IoDebug_Enable
	if (auto *pStats = fg_SocketIoStats())
	{
		if (fg_IsSet(_EventMask, NSys::EIoLoopEvent::mc_Read))
			pStats->m_nReadinessArmsRead.f_FetchAdd(1, NAtomic::gc_MemoryOrder_Relaxed);
		if (fg_IsSet(_EventMask, NSys::EIoLoopEvent::mc_Write))
			pStats->m_nReadinessArmsWrite.f_FetchAdd(1, NAtomic::gc_MemoryOrder_Relaxed);
	}
#endif

	_pSocket->m_pOwningLoop->f_RequestReadiness(_pSocket->m_pIoRegistration, _EventMask);
}

void NSys::NNetwork::fg_RequestReadiness(void *_pSocket, bool _bRead, bool _bWrite)
{
	CWindowsSocket *pSocket = (CWindowsSocket *)_pSocket;

	NSys::EIoLoopEvent EventMask = (_bRead ? NSys::EIoLoopEvent::mc_Read : NSys::EIoLoopEvent::mc_None) | (_bWrite ? NSys::EIoLoopEvent::mc_Write : NSys::EIoLoopEvent::mc_None);
	if (EventMask != NSys::EIoLoopEvent::mc_None)
		fg_RequestSocketReadiness(pSocket, EventMask);
}

NSys::ICIoLoop *NSys::NNetwork::fg_GetOwningIoLoop(void *_pSocket)
{
	CWindowsSocket *pSocket = (CWindowsSocket *)_pSocket;

	// Only caller-created loops are restorable bindings; nullptr already selects the shared poller.
	NSys::ICIoLoop *pOwningLoop = pSocket->m_pOwningLoop;
	if (!pOwningLoop || !pOwningLoop->m_bCreatedAsLoop)
		return nullptr;

	return pOwningLoop;
}

namespace
{
	// Submissions follow registration changes on the loop queue, so binding precedes kernel submission.
	// Read only immutable registration options here; failed binding cancels pending work.
	bool fg_CompletionPortIsOwningLoops(CWindowsSocket *_pSocket)
	{
		if (!_pSocket->m_pIoRegistration)
			return false;

		return !static_cast<CIocpRegistration const *>(_pSocket->m_pIoRegistration)->m_Options.m_bReadinessOnly;
	}
}

// Windows readiness requires an extra poll per arm; completion I/O also benefits local streams.
bool NSys::NNetwork::fg_SupportsCompletionIo(void *_pSocket)
{
	CWindowsSocket *pSocket = (CWindowsSocket *)_pSocket;

	if (pSocket->m_Mode != EWindowsSocketMode_Connect && pSocket->m_Mode != EWindowsSocketMode_Connecting)
		return false;

	if (!pSocket->m_pOwningLoop || !pSocket->m_pOwningLoop->f_SupportsCompletionIo())
		return false;

	return fg_CompletionPortIsOwningLoops(pSocket);
}

bool NSys::NNetwork::fg_SupportsReceiveStream(void *_pSocket)
{
	CWindowsSocket *pSocket = (CWindowsSocket *)_pSocket;

	if (pSocket->m_Mode != EWindowsSocketMode_Connect && pSocket->m_Mode != EWindowsSocketMode_Connecting)
		return false;

	if (!pSocket->m_pOwningLoop || !pSocket->m_pOwningLoop->f_SupportsReceiveStream())
		return false;

	return fg_CompletionPortIsOwningLoops(pSocket);
}

bool NSys::NNetwork::fg_SendReleaseIsPrompt(void *_pSocket)
{
	CWindowsSocket *pSocket = (CWindowsSocket *)_pSocket;
	if (!pSocket->m_pOwningLoop || !pSocket->m_pIoRegistration)
		return true;

	return pSocket->m_pOwningLoop->f_SendReleaseIsPrompt(pSocket->m_pIoRegistration);
}

bool NSys::NNetwork::fg_StartReceiveStream(void *_pSocket, umint _nBufferBytes, NStorage::TCSharedPointer<NSys::CIoStreamBackpressure> &&_pBackpressure, NSys::FIoStreamSink &&_fSink)
{
	CWindowsSocket *pSocket = (CWindowsSocket *)_pSocket;
	if (!pSocket->m_pOwningLoop || !pSocket->m_pIoRegistration)
		return false;

	return pSocket->m_pOwningLoop->f_StartReceiveStream(pSocket->m_pIoRegistration, _nBufferBytes, fg_Move(_pBackpressure), fg_Move(_fSink));
}

void NSys::NNetwork::fg_ResumeReceiveStream(void *_pSocket)
{
	CWindowsSocket *pSocket = (CWindowsSocket *)_pSocket;
	if (!pSocket->m_pOwningLoop || !pSocket->m_pIoRegistration)
		return;

	pSocket->m_pOwningLoop->f_ResumeReceiveStream(pSocket->m_pIoRegistration);
}

// Set before starting: readiness-only registration avoids permanent completion-port binding for the next owner.
void NSys::NNetwork::fg_SetInheritable(void *_pSocket)
{
	CWindowsSocket *pSocket = (CWindowsSocket *)_pSocket;
	if (pSocket->m_pIoRegistration)
		DMibErrorNet("A socket can only be made inheritable before it is started");

	pSocket->m_bInheritable = true;
}

// Transport upgrades retain the existing registration and kernel connection.
void NSys::NNetwork::fg_ReownSocket(void *_pSocket, NMib::NFunction::TCFunctionMovable<void (::NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange)
{
	CWindowsSocket *pSocket = (CWindowsSocket *)_pSocket;
	{
		DMibLock(pSocket->m_Lock);
		pSocket->m_fOnStateChange = fg_Move(_fOnStateChange);
		pSocket->m_bInitialWriteNotification = false;
	}

	pSocket->m_StateAtomic.f_FetchOr(NMib::NNetwork::ENetTCPState_Read | NMib::NNetwork::ENetTCPState_Write | NMib::NNetwork::ENetTCPState_Connected);
	fg_RequestReadiness(_pSocket, true, true);
}

void NSys::NNetwork::fg_SetAbortOnClose(void *_pSocket)
{
	CWindowsSocket *pSocket = (CWindowsSocket *)_pSocket;
	if (pSocket->m_Socket == INVALID_SOCKET || pSocket->m_AddressType == ENetAddressType_Unix)
		return;

	linger Linger{1, 0};
	setsockopt(pSocket->m_Socket, SOL_SOCKET, SO_LINGER, (char const *)&Linger, sizeof(Linger));
}

// Fixed buffers disable Windows autotuning; apply only explicit windows and preserve send-buffer overrides.
void NSys::NNetwork::fg_SetSendWindow(void *_pSocket, umint _nBytes, bool _bConfigured)
{
	CWindowsSocket *pSocket = (CWindowsSocket *)_pSocket;
	if (pSocket->m_Socket == INVALID_SOCKET || !_nBytes)
		return;

	pSocket->m_nSendWindowBytes = _nBytes;
	if (pSocket->m_pOwningLoop && pSocket->m_pIoRegistration)
		pSocket->m_pOwningLoop->f_SetSendWindow(pSocket->m_pIoRegistration, _nBytes);

	if (!_bConfigured || pSocket->m_AddressType == ENetAddressType_Unix)
		return;

	int BufferSize = (int)fg_Min(_nBytes, umint(TCLimitsInt<int>::mc_Max));
	if
	(
		(pSocket->m_nSendBufferBytesToApply == umint(-1) && setsockopt(pSocket->m_Socket, SOL_SOCKET, SO_SNDBUF, (char const *)&BufferSize, sizeof(BufferSize)) != 0)
		|| setsockopt(pSocket->m_Socket, SOL_SOCKET, SO_RCVBUF, (char const *)&BufferSize, sizeof(BufferSize)) != 0
	)
	{
		uint32 Error = WSAGetLastError();
		DMibErrorNet((CStr::CFormat("Could not size the socket buffers to the send window, windows returned: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());
	}
}

#include "Malterlib_Core_Platform_Windows_TcpInfo.h"

bool NSys::NNetwork::fg_QueryPathDeliveryRate(void *_pSocket, umint &o_nBytes, bool &o_bAppLimited)
{
	CWindowsSocket *pSocket = (CWindowsSocket *)_pSocket;
	if (pSocket->m_Socket == INVALID_SOCKET || pSocket->m_AddressType == ENetAddressType_Unix)
		return false;

	return fg_Windows_QueryPathDeliveryRate(pSocket->m_Socket, pSocket->m_PathLastBytesOut, pSocket->m_PathLastStamp, o_nBytes, o_bAppLimited);
}

bool NSys::NNetwork::fg_IsSendWindowFull(void *_pSocket, umint _nUnreleasedBytes, umint _nStartBytes)
{
	CWindowsSocket *pSocket = (CWindowsSocket *)_pSocket;
	if (!pSocket->m_pOwningLoop || !pSocket->m_pIoRegistration)
		return false;

	return pSocket->m_pOwningLoop->f_IsSendWindowFull(pSocket->m_pIoRegistration, _nUnreleasedBytes, _nStartBytes);
}

umint NSys::NNetwork::fg_SubmitSendVectored(void *_pSocket, NSys::CIoSpan const *_pSpans, umint _nSpans, NSys::FIoCompletion &&_fOnComplete, NSys::FIoBufferReleased &&_fOnBufferReleased)
{
	CWindowsSocket *pSocket = (CWindowsSocket *)_pSocket;
	if (!pSocket->m_pOwningLoop || !pSocket->m_pIoRegistration)
		return 0;

	// Defer SO_SNDBUF=0 until all sends are overlapped; unbuffered nonblocking sends can stall a readiness handshake.
	if (!pSocket->m_bSendBufferDecided)
	{
		pSocket->m_bSendBufferDecided = true;

		umint nSendBufferBytes = pSocket->m_nSendBufferBytesToApply;
		if (nSendBufferBytes != umint(-1))
		{
			// Release semantics were published at registration; retaining an unexpected buffer would violate them.
			int BufferSize = (int)fg_Min(nSendBufferBytes, umint(TCLimitsInt<int>::mc_Max));
			if (setsockopt(pSocket->m_Socket, SOL_SOCKET, SO_SNDBUF, (char const *)&BufferSize, sizeof(BufferSize)) != 0)
			{
				uint32 Error = WSAGetLastError();
				DMibErrorNet((CStr::CFormat("Could not apply the send buffer policy, windows returned: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());
			}
		}
	}

	return pSocket->m_pOwningLoop->f_SubmitSendVectored(pSocket->m_pIoRegistration, _pSpans, _nSpans, fg_Move(_fOnComplete), fg_Move(_fOnBufferReleased));
}

// Open the Unix socket reparse point itself; the caller closes the returned handle.
static HANDLE fsg_OpenUnixListenFile(NStr::CStr const &_Path, DWORD _Access)
{
	CWStr WindowsPath = NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_Path);
	return CreateFileW
		(
			WindowsPath
			, _Access
			, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE
			, nullptr
			, OPEN_EXISTING
			, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT
			, nullptr
		)
	;
}

// Empty identity means the platform cannot identify this file.
static NFile::CUniqueFileIdentifier fsg_GetUnixListenFileIdentity(HANDLE _pFile)
{
	NFile::CUniqueFileIdentifier Identity;
	if (!NMib::NPlatform::fg_GetUniqueFileIdentifier(_pFile, Identity))
		Identity = {};

	return Identity;
}

// Another listener may remove the path while we inspect or delete it. If the path is already gone, cleanup has succeeded.
static void fsg_DeleteStaleUnixListenFile(NStr::CStr const &_Path)
{
	try
	{
		if (!NFile::CFile::fs_FileExists(_Path))
			return;

		// On Windows, fs_DeleteFile can remove an empty directory. The file API reports reparse points as links and can also
		// supply the link flag through attribute emulation. The attribute check and deletion look up the path separately,
		// so the check cannot protect a directory that appears between those calls.
		NFile::EFileAttrib Attributes = NFile::CFile::fs_GetAttributesOnLink(_Path);
		if ((Attributes & NFile::EFileAttrib_Directory) && !(Attributes & NFile::EFileAttrib_Link))
			DMibErrorFile(NStr::CStr::CFormat("Cannot listen on Unix socket '{}' because the path names a directory") << _Path);

		NFile::CFile::fs_DeleteFile(_Path);
	}
	catch (NFile::CExceptionFile const &)
	{
		if (NFile::CFile::fs_FileExists(_Path))
			throw;
	}
}

TCUniquePointer<CWindowsSocket::CUnixListenState> CWindowsSocketContext::fp_PrepareUnixListen(CWindowsAddress &o_Address)
{
	if (o_Address.f_GetType() == ENetAddressType_Unix)
	{
		CUnixAddress const &UnixAddress = o_Address.f_GetUnix();

		NStr::CStr UnixFilePath = UnixAddress.f_GetPath();
		fsg_DeleteStaleUnixListenFile(UnixFilePath);
		auto Directory = NFile::CFile::fs_GetPath(UnixFilePath);
		if (!NFile::CFile::fs_FileExists(Directory))
			NFile::CFile::fs_CreateDirectory(Directory);

		if (!fg_UnixSocketsSupported())
		{
			TCUniquePointer<CWindowsSocket::CUnixListenState> pListenState = fg_Construct();

			pListenState->m_Address = UnixAddress;
			pListenState->m_UnixFileName = UnixFilePath;
			pListenState->m_UnixFile.f_Open(pListenState->m_UnixFileName, EFileOpen_Write | EFileOpen_NoLocalCache | EFileOpen_ShareRead);

			CNetAddressTCPv4 ListenAddress{{127, 0, 0, 1}, 0};

			NNetwork::CNetAddress NetAddress{ListenAddress};

			o_Address = *((CWindowsAddress *)NetAddress.f_AccessRaw());

			return pListenState;
		}
	}

	return {};
}

auto CWindowsSocketContext::f_Listen
	(
		CWindowsAddress const &_Address
		, NMib::NFunction::TCFunctionMovable<void (::NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange
		, NNetwork::ENetFlag _Flags
	)
	-> CWindowsSocket *
{
	f_CheckFailed();
	fsg_CheckNotVSock(_Address);

	CWindowsAddress Address = _Address;
	auto pUnixListen = fp_PrepareUnixListen(Address);

	ENetAddressType AddressType = Address.f_GetType();

	if (AddressType != ENetAddressType_TCPv4 && AddressType != ENetAddressType_TCPv6 && AddressType != ENetAddressType_Unix)
		DMibErrorNet("Invalid address type for listening");

	// The emulated listen above turned the address into TCP; a native one binds its staged path, see fg_GetStagedUnixSocketPath
	CWindowsAddress BindAddress = AddressType == ENetAddressType_Unix ? CWindowsAddress(Address.f_GetUnix().f_GetStaged()) : Address;
	if (AddressType == ENetAddressType_Unix)
		fsg_DeleteStaleUnixListenFile(BindAddress.f_GetUnix().f_GetPath());

	int Family = (AddressType == ENetAddressType_TCPv4) ? AF_INET : AF_INET6;
	if (AddressType == ENetAddressType_Unix)
		Family = AF_UNIX;

	SOCKET Socket = socket(Family, SOCK_STREAM, 0);

	if (Socket == INVALID_SOCKET)
		DMibErrorNet("Could not create a socket for listening");

	auto Cleanup = g_OnScopeExit / [&]
		{
			closesocket(Socket);
		}
	;

	if (_Flags & NNetwork::ENetFlag_ReusePort)
	{
		int bReuse = 1;
		setsockopt(Socket, SOL_SOCKET, SO_REUSEADDR, (char const *)&bReuse, sizeof(bReuse));
	}

	int Result = bind(Socket, (sockaddr const *)BindAddress.f_Get(), BindAddress.f_GetSockAddrLen());

	if (Result != 0)
	{
		uint32 Error = WSAGetLastError();
		DMibErrorNet((CStr::CFormat("Could not bind socket, windows returned: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());
	}

	auto CleanupStaged = g_OnScopeExit / [&]
		{
			if (AddressType == ENetAddressType_Unix)
				DeleteFileW(NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(BindAddress.f_GetUnix().f_GetPath()));
		}
	;

	// An emulated listen gives the permissions to its port file
	if (AddressType == ENetAddressType_Unix)
		fg_ApplyUnixSocketPermissions(BindAddress.f_GetUnix());
	else if (_Address.f_GetType() == ENetAddressType_Unix)
		fg_ApplyUnixSocketPermissions(_Address.f_GetUnix());

	// Capture identity immediately after bind to minimize the window for confusing a successor's file with this one.
	NFile::CUniqueFileIdentifier UnixListenFileIdentity;
	if (AddressType == ENetAddressType_Unix && !pUnixListen)
	{
		HANDLE pFile = fsg_OpenUnixListenFile(BindAddress.f_GetUnix().f_GetPath(), FILE_READ_ATTRIBUTES);
		if (pFile != INVALID_HANDLE_VALUE)
		{
			UnixListenFileIdentity = fsg_GetUnixListenFileIdentity(pFile);
			CloseHandle(pFile);
		}
	}

	// Accepted sockets inherit the fast path from the listener; only loopback peers that opted
	// in themselves take it
	if (AddressType != ENetAddressType_Unix)
		fg_EnableLoopbackFastPath(mp_pIo, Socket);

	fg_SetNonBlocking(Socket, "listen");

	Result = listen(Socket, SOMAXCONN);

	if (Result != 0)
	{
		uint32 Error = WSAGetLastError();
		DMibErrorNet((CStr::CFormat("Could not listen on socket, windows returned: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());
	}

	if (AddressType == ENetAddressType_Unix)
	{
		CStr StagedPath = BindAddress.f_GetUnix().f_GetPath();
		CStr Path = Address.f_GetUnix().f_GetPath();
		CWStr WindowsStagedPath = NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(StagedPath);
		CWStr WindowsPath = NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(Path);
		if (!MoveFileExW(WindowsStagedPath, WindowsPath, MOVEFILE_REPLACE_EXISTING))
			DMibErrorNet("Could not rename unix socket '{}' to '{}', windows returned: {}"_f << StagedPath << Path << NMib::NPlatform::fg_Win32_GetLastErrorStr(GetLastError()));
	}

	CleanupStaged.f_Clear();
	Cleanup.f_Clear();

	auto *pSocket = fp_CreateSocket(Socket, EWindowsSocketMode_Listen, EWindowsSocketEvent_Read, fg_Move(_fOnStateChange));
	pSocket->m_AddressType = AddressType;
	pSocket->m_pUnixListen = fg_Move(pUnixListen);

	if (AddressType == ENetAddressType_Unix && !pSocket->m_pUnixListen)
	{
		pSocket->m_UnixListenPath = Address.f_GetUnix().f_GetPath();
		pSocket->m_UnixListenFileIdentity = UnixListenFileIdentity;
	}

	if (pSocket->m_pUnixListen)
	{
		uint16 ListenPort = f_GetListenPort(pSocket);
		auto &UnixListen = *pSocket->m_pUnixListen;
		UnixListen.m_UnixFile << ListenPort;
	}

	return pSocket;
}

auto CWindowsSocketContext::f_ListenDatagram
	(
		CWindowsAddress const &_Address
		, NMib::NFunction::TCFunctionMovable<void (::NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange
		, NNetwork::ENetFlag _Flags
	)
	-> CWindowsSocket *
{
	f_CheckFailed();
	fsg_CheckNotVSock(_Address);

	CWindowsAddress Address = _Address;
	auto pUnixListen = fp_PrepareUnixListen(Address);

	ENetAddressType AddressType = Address.f_GetType();

	if (AddressType != ENetAddressType_TCPv4 && AddressType != ENetAddressType_TCPv6 && AddressType != ENetAddressType_Unix)
		DMibErrorNet("Invalid address type for listening");

	int Family = (AddressType == ENetAddressType_TCPv4) ? AF_INET : AF_INET6;
	if (AddressType == ENetAddressType_Unix)
		Family = AF_UNIX;

	SOCKET Socket = socket(Family, SOCK_DGRAM, 0);

	if (Socket == INVALID_SOCKET)
		DMibErrorNet("Could not create a socket for listening");

	auto Cleanup = g_OnScopeExit / [&]
		{
			closesocket(Socket);
		}
	;

	if (_Flags & NNetwork::ENetFlag_ReusePort)
	{
		int bReuse = 1;
		setsockopt(Socket, SOL_SOCKET, SO_REUSEADDR, (char const *)&bReuse, sizeof(bReuse));
	}

	int Result = bind(Socket, (sockaddr const *)Address.f_Get(), Address.f_GetSockAddrLen());

	if (Result != 0)
	{
		uint32 Error = WSAGetLastError();
		DMibErrorNet((CStr::CFormat("Could not bind socket, windows returned: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());
	}

	if (_Address.f_GetType() == ENetAddressType_Unix)
		fg_ApplyUnixSocketPermissions(_Address.f_GetUnix());

	fg_SetNonBlocking(Socket, "listen datagram");

	Cleanup.f_Clear();

	auto *pSocket = fp_CreateSocket(Socket, EWindowsSocketMode_Datagram, EWindowsSocketEvent(EWindowsSocketEvent_Read | EWindowsSocketEvent_Write), fg_Move(_fOnStateChange));
	pSocket->m_AddressType = AddressType;
	pSocket->m_BindAddressSize = Address.f_GetSockAddrLen();
	pSocket->m_pUnixListen = fg_Move(pUnixListen);

	if (pSocket->m_pUnixListen)
	{
		uint16 ListenPort = f_GetListenPort(pSocket);
		auto &UnixListen = *pSocket->m_pUnixListen;
		UnixListen.m_UnixFile << ListenPort;
	}

	return pSocket;
}

CWindowsSocket *CWindowsSocketContext::f_Accept(CWindowsSocket *_pSocket, NMib::NFunction::TCFunctionMovable<void (::NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange)
{
	f_CheckFailed();

	SOCKET Socket = accept(_pSocket->m_Socket, nullptr, 0);
	if (Socket == INVALID_SOCKET)
	{
		int LastError = WSAGetLastError();
		if (LastError == WSAEWOULDBLOCK)
		{
			fg_RequestSocketReadiness(_pSocket, NSys::EIoLoopEvent::mc_Read);
			return nullptr;
		}

		DMibErrorNet((CStr::CFormat("Could not accept socket, windows returned: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(LastError)).f_GetStr());
	}

	auto Cleanup = g_OnScopeExit / [&]
		{
			closesocket(Socket);
		}
	;

	if (_pSocket->m_AddressType != ENetAddressType_Unix)
	{
		BOOL NoDelay = true;
		if (setsockopt(Socket, IPPROTO_TCP, TCP_NODELAY, (char *)&NoDelay, sizeof(NoDelay)))
		{
			uint32 Error = WSAGetLastError();
			DMibErrorNet((CStr::CFormat("Could not accept socket (TCP_NODELAY), windows returned: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());
		}

		if (fg_IsLoopbackPeer(Socket))
			fg_SizeLoopbackTcpBuffers(Socket);
	}

	// Explicit rather than trusting inheritance from the listener
	fg_SetNonBlocking(Socket, "accept");

	Cleanup.f_Clear();

	auto *pSocket = fp_CreateSocket(Socket, EWindowsSocketMode_Connect, EWindowsSocketEvent(EWindowsSocketEvent_Read | EWindowsSocketEvent_Write), fg_Move(_fOnStateChange));
	pSocket->m_AddressType = _pSocket->m_AddressType;
	pSocket->m_bInheritable = _pSocket->m_bInheritable;
	pSocket->m_PeerUnixFilePath = _pSocket->m_UnixListenPath;

	return pSocket;
}

bool CWindowsSocketContext::f_Shutdown(CWindowsSocket *_pSocket)
{
	int Ret = shutdown(_pSocket->m_Socket, SD_SEND);

	if (Ret == SOCKET_ERROR)
	{
		int Error = WSAGetLastError();
		if (Error != WSAEWOULDBLOCK && Error != WSAENOTCONN)
			DMibErrorNet((CStr::CFormat("Could not shutdown socket, windows returned: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());
	}
	else
	{
		bool bRemoteCloseSignalled;
		{
			DMibLock(_pSocket->m_Lock);
			_pSocket->m_bShutdownCalled = true;
			bRemoteCloseSignalled = _pSocket->m_bRemoteCloseSignalled;
		}

		// AFD emits no event when local shutdown completes a prior peer half-close. Re-request held close state under the dispatch lock
		// so exactly one path reports full closure.
		if (bRemoteCloseSignalled)
			fg_RequestSocketReadiness(_pSocket, NSys::EIoLoopEvent::mc_ReadClosed);
	}

	return true;
}

#if DMibConfig_IoDebug_Enable
static void fsg_DumpTcpInfoAtClose(CWindowsSocket *_pSocket)
{
	if
	(
		!_pSocket->m_pIo->f_StatsEnabled()
		|| _pSocket->m_AddressType == ENetAddressType_Unix
		|| _pSocket->m_Mode == EWindowsSocketMode_Datagram
		|| _pSocket->m_Mode == EWindowsSocketMode_Listen
	)
	{
		return;
	}

	DWORD Version = 0;
	CWindowsTcpInfoV0 Info;
	DWORD nBytes = 0;
	if (WSAIoctl(_pSocket->m_Socket, SIO_TCP_INFO, &Version, sizeof(Version), &Info, sizeof(Info), &nBytes, nullptr, nullptr) != 0)
		return;

	if (Info.m_BytesOut < 1024 * 1024)
		return;

	NSys::fg_ConsoleErrorOutput
		(
			NStr::fg_Format<NStr::CStrNonTracked>
			(
				"[tcp info] out={} in={} rttUs={} minRttUs={} cwnd={} sndWnd={} inFlight={} mss={} retransBytes={} fastRetrans={} timeouts={} dupAcks={} reorderedBytes={} timeMs={}\n"
				, Info.m_BytesOut
				, Info.m_BytesIn
				, Info.m_RttUs
				, Info.m_MinRttUs
				, Info.m_Cwnd
				, Info.m_SndWnd
				, Info.m_BytesInFlight
				, Info.m_Mss
				, Info.m_BytesRetrans
				, Info.m_FastRetrans
				, Info.m_TimeoutEpisodes
				, Info.m_DupAcksIn
				, Info.m_BytesReordered
				, Info.m_ConnectionTimeMs
			)
		)
	;
}
#endif

// Remove the listener path when close starts, before asynchronous socket destruction.
// Compare and delete through one handle so path replacement cannot delete a successor's file.
// If bind-time identity was unavailable, removal is unconditional; emulated port files belong to their listen state.
void CWindowsSocketContext::fp_RemoveUnixListenFile(CWindowsSocket *_pSocket)
{
	_pSocket->m_pUnixListen.f_Clear();

	if (_pSocket->m_UnixListenPath.f_IsEmpty())
		return;

	HANDLE pFile = fsg_OpenUnixListenFile(_pSocket->m_UnixListenPath, DELETE | FILE_READ_ATTRIBUTES);
	_pSocket->m_UnixListenPath.f_Clear();
	if (pFile == INVALID_HANDLE_VALUE)
		return;

	// POSIX delete removes the name while the handle is open; native Unix-socket Windows versions support it.
	bool bOwn = _pSocket->m_UnixListenFileIdentity == NFile::CUniqueFileIdentifier{} || fsg_GetUnixListenFileIdentity(pFile) == _pSocket->m_UnixListenFileIdentity;
	if (bOwn)
		NMib::NPlatform::fg_SetPosixDeleteDisposition(pFile);

	CloseHandle(pFile);
}

// Run only after no loop reference remains; closes the handle and frees the socket.
void CWindowsSocketContext::fp_DestroySocket(CWindowsSocket *_pSocket)
{
	if (_pSocket->m_Socket != INVALID_SOCKET)
	{
		DMibLock(_pSocket->m_Lock);
#if DMibConfig_IoDebug_Enable
		fsg_DumpTcpInfoAtClose(_pSocket);
#endif
		closesocket(_pSocket->m_Socket);
		_pSocket->m_Socket = INVALID_SOCKET;
	}

	_pSocket->m_pUnixListen.f_Clear();

	fg_DeleteObject(NMemory::CDefaultAllocator(), _pSocket);
}

bool CWindowsSocketContext::f_Close(CWindowsSocket *_pSocket)
{
	// Only shared-poller sockets may close synchronously. Cross-waits between pool-hosted loops can deadlock; use asynchronous close.
	auto *pOwningLoop = _pSocket->m_pOwningLoop;
	if (pOwningLoop && _pSocket->m_pIoRegistration && pOwningLoop->m_bCreatedAsLoop && _pSocket->m_Socket != INVALID_SOCKET)
		DMibErrorNet("Synchronous close on a pool-hosted loop; use the asynchronous form");

	fp_RemoveUnixListenFile(_pSocket);
	if (_pSocket->m_Socket != INVALID_SOCKET)
	{
		if (pOwningLoop && _pSocket->m_pIoRegistration)
		{
			pOwningLoop->f_Deregister(_pSocket->m_pIoRegistration);
			_pSocket->m_pIoRegistration = nullptr;
		}

		DMibLock(_pSocket->m_Lock);
		_pSocket->m_fOnStateChange.f_Clear();
	}

	fp_DestroySocket(_pSocket);

	return true;
}

// Consumes the socket. Registered sockets complete on their loop after removal and handle close; unregistered sockets complete inline.
void CWindowsSocketContext::f_CloseAsync(CWindowsSocket *_pSocket, NMib::NFunction::TCFunctionMovable<void ()> &&_fOnClosed)
{
	auto *pOwningLoop = _pSocket->m_pOwningLoop;

	if (pOwningLoop && _pSocket->m_pIoRegistration && _pSocket->m_Socket != INVALID_SOCKET)
	{
		// Defer descriptor destruction through the loop to avoid pool-thread cross-wait deadlocks.
		// The continuation marks handle closure; unlink the listener path now so it can be rebound immediately.
		{
			DMibLock(_pSocket->m_Lock);
			_pSocket->m_fOnStateChange.f_Clear();
		}

		fp_RemoveUnixListenFile(_pSocket);

		pOwningLoop->f_DeregisterAsync
			(
				_pSocket->m_pIoRegistration
				, [this, _pSocket, fOnClosed = fg_Move(_fOnClosed)]() mutable
				{
					fp_DestroySocket(_pSocket);
					if (fOnClosed)
						fOnClosed();
				}
			)
		;

		return;
	}

	{
		DMibLock(_pSocket->m_Lock);
		_pSocket->m_fOnStateChange.f_Clear();
	}

	fp_RemoveUnixListenFile(_pSocket);
	fp_DestroySocket(_pSocket);
	if (_fOnClosed)
		_fOnClosed();
}

umint CWindowsSocketContext::f_Receive(CWindowsSocket *_pSocket, void *_pData, umint _DataLen, bool &o_bEndOfStream)
{
	int Ret = recv(_pSocket->m_Socket, (char *)_pData, (int)fg_Min(_DataLen, umint(INT_MAX)), 0);

	o_bEndOfStream = Ret == 0 && _DataLen != 0;

#if DMibConfig_IoDebug_Enable
	if (auto *pStats = fg_SocketIoStats())
	{
		pStats->m_nRecvCalls.f_FetchAdd(1, NAtomic::gc_MemoryOrder_Relaxed);
		if (Ret > 0)
		{
			pStats->m_nRecvBytes.f_FetchAdd((umint)Ret, NAtomic::gc_MemoryOrder_Relaxed);
			pStats->m_RecvSizeBuckets[fg_GetHighestBitSet((umint)Ret)].f_FetchAdd(1, NAtomic::gc_MemoryOrder_Relaxed);
			if ((umint)Ret < _DataLen)
				pStats->m_nRecvShort.f_FetchAdd(1, NAtomic::gc_MemoryOrder_Relaxed);
		}
		else if (Ret == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK)
			pStats->m_nRecvWouldBlock.f_FetchAdd(1, NAtomic::gc_MemoryOrder_Relaxed);
		else if (o_bEndOfStream)
			pStats->m_nRecvEndOfStream.f_FetchAdd(1, NAtomic::gc_MemoryOrder_Relaxed);
	}
#endif

	if (Ret == SOCKET_ERROR)
	{
		int Error = WSAGetLastError();
		if (Error != WSAEWOULDBLOCK)
			DMibErrorNet((CStr::CFormat("Could not revc from socket, windows returned: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());

		fg_RequestSocketReadiness(_pSocket, NSys::EIoLoopEvent::mc_Read);
		return 0;
	}

	if (Ret > 0 && (umint)Ret < _DataLen)
		fg_RequestSocketReadiness(_pSocket, NSys::EIoLoopEvent::mc_Read);

	return Ret;
}

umint CWindowsSocketContext::f_Send(CWindowsSocket *_pSocket, void const *_pData, umint _DataLen)
{
	int Ret = send(_pSocket->m_Socket, (char const *)_pData, (int)fg_Min(_DataLen, umint(INT_MAX)), 0);

#if DMibConfig_IoDebug_Enable
	fg_SocketIoStatsCountSend(_DataLen, Ret > 0 ? (umint)Ret : 0, Ret == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK);
#endif

	if (Ret == SOCKET_ERROR)
	{
		int Error = WSAGetLastError();
		if (Error != WSAEWOULDBLOCK)
			DMibErrorNet((CStr::CFormat("Could not sendfrom socket, windows returned: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());

		Ret = 0;
	}

	if ((umint)Ret < _DataLen)
		fg_RequestSocketReadiness(_pSocket, NSys::EIoLoopEvent::mc_Write);

	return Ret;
}

umint CWindowsSocketContext::f_SendVectored(CWindowsSocket *_pSocket, NMib::NSys::CIoSpan const *_pSpans, umint _nSpans)
{
	WSABUF Buffers[NMib::NSys::gc_IoLoopMaxSubmitSpans];
	umint nBuffers = 0;
	umint nSubmittedBytes = 0;
	for (umint iSpan = 0; iSpan < _nSpans && nBuffers < NMib::NSys::gc_IoLoopMaxSubmitSpans; ++iSpan)
	{
		if (!_pSpans[iSpan].m_nBytes)
			continue;

		// A clamped 32-bit WSABUF must end the gather or later spans would overtake its unsent suffix.
		umint nSpanBytes = _pSpans[iSpan].m_nBytes;
		bool bClamped = nSpanBytes > umint(TCLimitsInt<ULONG>::mc_Max);
		if (bClamped)
			nSpanBytes = umint(TCLimitsInt<ULONG>::mc_Max);

		Buffers[nBuffers].buf = (CHAR *)_pSpans[iSpan].m_pData;
		Buffers[nBuffers].len = (ULONG)nSpanBytes;
		nSubmittedBytes += nSpanBytes;
		++nBuffers;

		if (bClamped)
			break;
	}

	if (!nBuffers)
		return 0;

	DWORD nBytesSent = 0;
	int Ret = WSASend(_pSocket->m_Socket, Buffers, (DWORD)nBuffers, &nBytesSent, 0, nullptr, nullptr);

#if DMibConfig_IoDebug_Enable
	fg_SocketIoStatsCountSend(nSubmittedBytes, Ret == SOCKET_ERROR ? 0 : (umint)nBytesSent, Ret == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK);
#endif

	if (Ret == SOCKET_ERROR)
	{
		int Error = WSAGetLastError();
		if (Error != WSAEWOULDBLOCK)
			DMibErrorNet((CStr::CFormat("Could not send on socket, windows returned: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());

		nBytesSent = 0;
	}

	// Would-block and a short send both prove the buffer filled; measured against what was
	// actually handed over, since spans past the buffer cap were never submitted
	if ((umint)nBytesSent < nSubmittedBytes)
		fg_RequestSocketReadiness(_pSocket, NSys::EIoLoopEvent::mc_Write);

	return nBytesSent;
}

// The ioctl ships in afunix.h in recent Windows SDKs; define it for older SDK headers
#ifndef SIO_AF_UNIX_GETPEERPID
#	define SIO_AF_UNIX_GETPEERPID _WSAIOR(IOC_VENDOR, 256) // NOLINT(malterlib-macro-naming)
#endif

bool CWindowsSocketContext::f_GetProcessIdentity(CWindowsSocket *_pSocket, NMib::NSys::NNetwork::CProcessIdentity &o_LocalIdentity, NMib::NSys::NNetwork::CProcessIdentity &o_PeerIdentity)
{
	o_LocalIdentity = {};
	o_PeerIdentity = {};

	sockaddr_storage PeerAddr;
	int nAddrBytes = sizeof(PeerAddr);

	if (getpeername(_pSocket->m_Socket, (struct sockaddr *)&PeerAddr, &nAddrBytes) != 0)
		return false;

	if (PeerAddr.ss_family != AF_UNIX)
		return false;

	// Some supported kernels return a PID with zero bytes returned; validate the ioctl result and nonzero PID only.
	ULONG PeerPid = 0;
	DWORD nBytesReturned = 0;
	if (WSAIoctl(_pSocket->m_Socket, SIO_AF_UNIX_GETPEERPID, nullptr, 0, &PeerPid, sizeof(PeerPid), &nBytesReturned, nullptr, nullptr) != 0)
		return false;

	if (!PeerPid)
		return false;

	o_LocalIdentity.m_ProcessID = GetCurrentProcessId();
	o_PeerIdentity.m_ProcessID = PeerPid;

	return true;
}

umint CWindowsSocketContext::f_SendDatagram(CWindowsSocket *_pSocket, CWindowsAddress const &_Address, void const *_pData, umint _DataLen)
{
	int Ret = sendto(_pSocket->m_Socket, (char const *)_pData, (int)fg_Min(_DataLen, umint(INT_MAX)), 0, (sockaddr const *)_Address.f_Get(), _Address.f_GetSockAddrLen());

	if (Ret == SOCKET_ERROR)
	{
		int Error = WSAGetLastError();
		if (Error != WSAEWOULDBLOCK)
			DMibErrorNet((CStr::CFormat("Could not sendfrom socket, windows returned: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());

		// Would-block only: a datagram result says nothing about queue occupancy short of it
		fg_RequestSocketReadiness(_pSocket, NSys::EIoLoopEvent::mc_Write);
		return 0;
	}

	return Ret;
}

umint CWindowsSocketContext::f_ReceiveDatagram(CWindowsSocket *_pSocket, CWindowsAddress &_Address, void *_pData, umint _DataLen)
{
	socklen_t Len = (socklen_t)_pSocket->m_BindAddressSize;
	int Ret = recvfrom(_pSocket->m_Socket, (char *)_pData, (int)fg_Min(_DataLen, umint(INT_MAX)), 0, (sockaddr *)_Address.f_GetForWrite(_pSocket->m_AddressType, Len), &Len);

	if (Ret == SOCKET_ERROR)
	{
		int Error = WSAGetLastError();
		if (Error != WSAEWOULDBLOCK)
			DMibErrorNet((CStr::CFormat("Could not receive a datagram on Windows ({})") << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());

		// Would-block only: a short datagram read is a truncated datagram, not an empty queue
		fg_RequestSocketReadiness(_pSocket, NSys::EIoLoopEvent::mc_Read);
		return 0;
	}

	return Ret;
}

// *************************************************************************************************************************
// WindowsSocketContext Socket Properties & State Methods
// *************************************************************************************************************************

void CWindowsSocketContext::f_SetOnStateChange(CWindowsSocket *_pSocket, NMib::NFunction::TCFunctionMovable<void (::NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange)
{
	DMibLock(_pSocket->m_Lock);
	_pSocket->m_fOnStateChange = fg_Move(_fOnStateChange);
}

NMib::NNetwork::ENetTCPState CWindowsSocketContext::f_GetState(CWindowsSocket *_pSocket)
{
	return (NMib::NNetwork::ENetTCPState)_pSocket->m_StateAtomic.f_Exchange(0);
}

NStr::CStr CWindowsSocketContext::f_GetCloseReason(CWindowsSocket *_pSocket)
{
	int CloseError = 0;
	bool bGracefulClose = false;

	{
		DMibLock(_pSocket->m_Lock);
		CloseError = _pSocket->m_CloseError;
		bGracefulClose = _pSocket->m_bShutdownCalled && _pSocket->m_bNonErrorClose;
	}

	if (CloseError == 0)
	{
		if (bGracefulClose)
			return gc_Str<"Connection gracefully disconnected">.m_Str;
		else
			return gc_Str<"End of file encountered">.m_Str;
	}

	if (CloseError == -1)
		return gc_Str<"Connection closed with an unknown error">.m_Str;

	return NStr::CStr(NMib::NPlatform::fg_Win32_GetLastErrorStr((uint32)CloseError));
}

CWindowsSocket *CWindowsSocketContext::f_InheritHandle2(void *_pOSSocket, NMib::NFunction::TCFunctionMovable<void (::NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange)
{
	DMibRequire(!!_pOSSocket);
	f_CheckFailed();

	SOCKET Socket = (SOCKET)_pOSSocket;

	// Inherited handles may retain window/event selection; clearing it also establishes nonblocking mode.
	if (WSAEventSelect(Socket, nullptr, 0) != 0)
	{
		uint32 Error = WSAGetLastError();
		DMibErrorNet("Could not clear the event selection of an inherited socket handle, windows returned: {}"_f << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error));
	}
	fg_SetNonBlocking(Socket, "inherit");

	// Adopt before registration; reject an incompatible permanent binding rather than send completions to an unserviced port.
	NSys::ICIoLoop *pThreadLoop = NSys::fg_GetThreadIoLoop();
	NSys::ICIoLoop *pOwningLoop = pThreadLoop ? pThreadLoop : NSys::fg_GetSharedIoLoop();
	int AdoptError = 0;
	if (pOwningLoop && !pOwningLoop->f_AdoptHandle((NSys::CIoLoopHandle)Socket, AdoptError))
	{
		closesocket(Socket);
		DMibErrorNet
			(
				"Cannot inherit a socket handle bound to a completion port this system will not replace; the previous owner must create it inheritable. Windows returned: {}"_f
				<< NMib::NPlatform::fg_Win32_GetLastErrorStr(AdoptError)
			)
		;
	}

	auto *pSocket = fp_CreateSocket(Socket, EWindowsSocketMode_Connect, EWindowsSocketEvent(EWindowsSocketEvent_Read | EWindowsSocketEvent_Write), fg_Move(_fOnStateChange), true);

	// Inherited sockets lack address metadata; query the family before applying TCP-only buffer policy.
	if (pSocket)
		pSocket->m_AddressType = fsg_AddressTypeOfSocket(Socket);

	return pSocket;
}

struct CWindowsSocket_OldVersion
{
	struct CLock
	{
		umint m_nLocked;
		umint m_ThreadID;
		aint m_nRecurse;
		void *m_pEvent;
	};

	CLock m_Lock;
	void *m_pSocket;
	void *m_pLink0;
	void *m_pLink1;

	void *m_pReportTo;

	TCAtomic<uint32> m_State;
};

// Version 0x101 ABI: the handle offset and high-bit give-up flag must match cross-module callers.
struct CWindowsSocket_V101
{
	uint32 m_Magic;
	uint32 m_Version;
	void *m_pSocket;
	TCAtomic<uint32> m_StateAtomic;
};

void *CWindowsSocketContext::f_GiveUpForInherit(CWindowsSocket *_pSocket)
{
	DMibRequire(!!_pSocket);

	if (_pSocket->m_Magic == 0x4EA11E49)
	{
		if (_pSocket->m_Version == 0x101)
		{
			auto *pOld = (CWindowsSocket_V101 *)_pSocket;
			pOld->m_StateAtomic |= DMibBit(31);
			return pOld->m_pSocket;
		}

		if (_pSocket->m_Version != 0x102)
			DMibErrorNet(fg_Format("Unsupported socket version: {nfh}", _pSocket->m_Version));
	}
	else
	{
		CWindowsSocket_OldVersion *pSocket = (CWindowsSocket_OldVersion *)_pSocket;
		auto *pSocketHandle = pSocket->m_pSocket;
		pSocket->m_State |= DMibBit(31);
		return pSocketHandle;
	}

	// Stop callbacks before removal; extract the handle only after no loop reference remains.
	{
		DMibLock(_pSocket->m_Lock);
		_pSocket->m_fOnStateChange.f_Clear();
	}

	auto *pOwningLoop = _pSocket->m_pOwningLoop;
	if (pOwningLoop && _pSocket->m_pIoRegistration)
	{
		// Pool-hosted loops require asynchronous handoff to avoid cross-thread deregistration deadlocks.
		if (pOwningLoop->m_bCreatedAsLoop)
			DMibErrorNet("Synchronous inherit handoff on a pool-hosted loop; use the asynchronous form");

		pOwningLoop->f_Deregister(_pSocket->m_pIoRegistration);
		_pSocket->m_pIoRegistration = nullptr;
	}

	SOCKET Socket = INVALID_SOCKET;
	{
		DMibLock(_pSocket->m_Lock);
		Socket = _pSocket->m_Socket;
		_pSocket->m_Socket = INVALID_SOCKET;
	}

	return (void *)Socket;
}

void CWindowsSocketContext::f_GiveUpForInheritAsync(CWindowsSocket *_pSocket, NMib::NFunction::TCFunctionMovable<void (void *_pSocketHandle)> &&_fOnHandle)
{
	// Consume the platform socket now; hand out its handle only after removal acknowledgement makes reuse safe.
	{
		DMibLock(_pSocket->m_Lock);
		_pSocket->m_fOnStateChange.f_Clear();
	}

	auto *pOwningLoop = _pSocket->m_pOwningLoop;
	if (pOwningLoop && _pSocket->m_pIoRegistration)
	{
		auto *pRegistration = _pSocket->m_pIoRegistration;
		_pSocket->m_pIoRegistration = nullptr;

		pOwningLoop->f_DeregisterAsync
			(
				pRegistration
				, [this, _pSocket, fOnHandle = fg_Move(_fOnHandle)]() mutable
				{
					SOCKET Socket = INVALID_SOCKET;
					{
						DMibLock(_pSocket->m_Lock);
						Socket = _pSocket->m_Socket;
						_pSocket->m_Socket = INVALID_SOCKET;
					}

					fp_DestroySocket(_pSocket);
					fOnHandle((void *)Socket);
				}
			)
		;

		return;
	}

	// Never registered: no loop to defer to, so the handle is produced on the calling thread

	SOCKET Socket = INVALID_SOCKET;
	{
		DMibLock(_pSocket->m_Lock);
		Socket = _pSocket->m_Socket;
		_pSocket->m_Socket = INVALID_SOCKET;
	}

	fp_DestroySocket(_pSocket);
	_fOnHandle((void *)Socket);
}

void CWindowsSocketContext::f_CloseSocketHandle(void *_pSocketHandle)
{
	closesocket((SOCKET)_pSocketHandle);
}

void *CWindowsSocketContext::f_GetOSSocket(CWindowsSocket *_pSocket)
{
	DMibRequire(!!_pSocket);
	return (void *)_pSocket->m_Socket;
}

CWindowsAddress *CWindowsSocketContext::f_GetPeerAddress(CWindowsSocket *_pSocket)
{
	sockaddr_storage PeerAddr;

	socklen_t nAddrBytes = sizeof(PeerAddr);

	int Ret = getpeername(_pSocket->m_Socket, (struct sockaddr *)&PeerAddr, &nAddrBytes);

	if (Ret != 0)
	{
		uint32 Error = WSAGetLastError();
		DMibErrorNet((CStr::CFormat("Could not get peer address, windows returned: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());
	}

	if (PeerAddr.ss_family == AF_INET)
	{
		NStorage::TCUniquePointer<CWindowsAddress> pAddress = fg_Construct(*(sockaddr_in const *)&PeerAddr);
		return pAddress.f_Detach();
	}
	else if (PeerAddr.ss_family == AF_INET6)
	{
		NStorage::TCUniquePointer<CWindowsAddress> pAddress = fg_Construct(*(sockaddr_in6 const *)&PeerAddr);
		return pAddress.f_Detach();
	}
	else if (PeerAddr.ss_family == AF_UNIX)
	{
		auto UnixAddress = *(sockaddr_un const *)&PeerAddr;
		if (nAddrBytes <= sizeof(UnixAddress.sun_family))
			UnixAddress.sun_path[0] = 0;

		// See the POSIX implementation
		if (!_pSocket->m_PeerUnixFilePath.f_IsEmpty() && (_pSocket->m_bPeerIsUnixListener || UnixAddress.sun_path[0] == 0))
			NMib::NStr::fg_StrCopy(UnixAddress.sun_path, _pSocket->m_PeerUnixFilePath, CUnixAddress::mc_MaxAddressLength + 1);

		CUnixAddress Address;
		Address.m_UnixAddress = UnixAddress;
		NStorage::TCUniquePointer<CWindowsAddress> pAddress = fg_Construct(Address);
		return pAddress.f_Detach();
	}
	else
		return nullptr;
}

uint32 CWindowsSocketContext::f_GetListenPort(CWindowsSocket *_pSocket)
{
	sockaddr_storage PeerAddr;

	socklen_t nAddrBytes = sizeof(PeerAddr);

	int Ret = getsockname(_pSocket->m_Socket, (struct sockaddr *)&PeerAddr, &nAddrBytes);

	if (Ret != 0)
	{
		uint32 Error = WSAGetLastError();
		DMibErrorNet((CStr::CFormat("Could not get socket address, windows returned: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());
	}

	if (PeerAddr.ss_family == AF_INET)
	{
		auto &Addr = *(sockaddr_in const *)&PeerAddr;
		return ntohs(Addr.sin_port);
	}
	else if (PeerAddr.ss_family == AF_INET6)
	{
		auto &Addr = *(sockaddr_in6 const *)&PeerAddr;
		return ntohs(Addr.sin6_port);
	}
	else
		return 0;
}

umint NSys::NNetwork::fg_GetMaxUnixSocketNameLength()
{
	return CUnixAddress::mc_MaxAddressLength;
}

bool NSys::NNetwork::fg_HasNativeUnixSockets()
{
	return fg_UnixSocketsSupported();
}

#include "Malterlib_Core_PlatformImp_Net.imp.h"
