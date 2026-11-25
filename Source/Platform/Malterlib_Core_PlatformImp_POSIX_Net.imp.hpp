// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once

#if defined(DPlatformFamily_Linux)
namespace
{
	// Returns false without pidfs: older pidfds share an anonymous inode and cannot identify a process.
	bool fg_GetPidFSIdentity(int _PidFD, uint64 &o_Device, uint64 &o_Inode)
	{
		struct statfs FileSystemInfo;
		if (fstatfs(_PidFD, &FileSystemInfo) != 0)
			return false;

		if (FileSystemInfo.f_type != PID_FS_MAGIC)
			return false;

		struct stat PidStat;
		if (fstat(_PidFD, &PidStat) != 0)
			return false;

		o_Device = uint64(PidStat.st_dev);
		o_Inode = uint64(PidStat.st_ino);

		return true;
	}

	// Read through the pinned pidfd to avoid PID reuse. Requires /proc for this PID namespace.
	// Pid <= 0 means reaped or invisible; multiple NSpid entries mean a descendant namespace.
	bool fg_GetPeerSameNamespacePid(int _PidFD, pid_t &o_PeerPID)
	{
		char Path[64];
		snprintf(Path, sizeof(Path), "/proc/self/fdinfo/%d", _PidFD);

		int InfoFileDescriptor = open(Path, O_RDONLY | O_CLOEXEC);
		if (InfoFileDescriptor < 0)
			return false;

		auto CleanupInfoFileDescriptor = g_OnScopeExit / [&]
			{
				close(InfoFileDescriptor);
			}
		;

		char Buffer[4096];
		auto nBytes = read(InfoFileDescriptor, Buffer, sizeof(Buffer) - 1);
		if (nBytes <= 0)
			return false;

		Buffer[nBytes] = 0;

		char const *pPid = strstr(Buffer, "\nPid:");
		if (!pPid)
			return false;

		long PeerPID = strtol(pPid + 5, nullptr, 10);
		if (PeerPID <= 0)
			return false;

		// An absent NSpid line means the kernel is built without pid namespaces, so same-namespace
		// holds trivially
		if (char const *pNSPid = strstr(Buffer, "\nNSpid:"))
		{
			char *pEnd = nullptr;
			long FirstNSPid = strtol(pNSPid + 7, &pEnd, 10);
			if (FirstNSPid != PeerPID)
				return false;

			while (pEnd && (*pEnd == ' ' || *pEnd == '\t'))
				++pEnd;
			if (pEnd && *pEnd >= '0' && *pEnd <= '9')
				return false;
		}

		o_PeerPID = pid_t(PeerPID);

		return true;
	}
}
#endif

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

int CPOSIXSocket::CAVLCompare_CPOSIXSocket::operator () (CPOSIXSocket const &_Sock) const
{
	return _Sock.m_FD;
}

CPOSIXSocket::CPOSIXSocket(int _FD, EPOSIXSocketMode _Mode, EPOSIXSocketEvent _Events, NMib::NFunction::TCFunctionMovable<void (NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange)
	: m_FD(_FD)
	, m_Mode(_Mode)
	, m_RegisteredEvents(_Events)
	, m_bInitialWriteNotification(true)
	, m_StateAtomic(NMib::NNetwork::ENetTCPState_Write)
	, m_CloseError(0)
	, m_fOnStateChange(fg_Move(_fOnStateChange))
{
}

CPOSIXSocket::~CPOSIXSocket()
{
	// DMibSafeCheck(m_FD == -1, "FD not closed upon socket destruction");
}

CPOSIXSocketContext::CPOSIXSocketContext()
{
	mp_pIo = &NSys::fg_IoSubSystem();
	signal(SIGPIPE, SIG_IGN);
}

CPOSIXAddress *CPOSIXSocketContext::f_CreateAddress(NMib::NNetwork::ENetAddressType _Type, void const *_pData, umint _nDataBytes)
{
	switch (_Type)
	{
	case NMib::NNetwork::ENetAddressType_TCPv4:
		{
			if (_nDataBytes != sizeof(NMib::NNetwork::CNetAddressTCPv4))
				return nullptr;

			sockaddr_in NativeAddr;
			fp_ToNative(*(NMib::NNetwork::CNetAddressTCPv4 *)_pData, NativeAddr);

			return fg_ConstructObject<CPOSIXAddress>(NMemory::CDefaultAllocator(), NativeAddr);
		}
		break;
	case NMib::NNetwork::ENetAddressType_TCPv6:
		{
			if (_nDataBytes != sizeof(NMib::NNetwork::CNetAddressTCPv6))
				return nullptr;

			sockaddr_in6 NativeAddr;
			fp_ToNative(*(NMib::NNetwork::CNetAddressTCPv6 *)_pData, NativeAddr);

			return fg_ConstructObject<CPOSIXAddress>(NMemory::CDefaultAllocator(), NativeAddr);
		}
		break;
	case NMib::NNetwork::ENetAddressType_VSock:
		{
			if (_nDataBytes != sizeof(NMib::NNetwork::CNetAddressVSock))
				return nullptr;

			return fg_ConstructObject<CPOSIXAddress>(NMemory::CDefaultAllocator(), CVSockAddress(*(NMib::NNetwork::CNetAddressVSock const *)_pData));
		}
		break;
	case NMib::NNetwork::ENetAddressType_Unix:
	default:
		{
			NMib::NStorage::TCUniquePointer<CPOSIXAddress> pAddress = fg_Construct();

			if (mp_ImpSpecific.f_CreateAddress(*pAddress, _Type, _pData, _nDataBytes))
				return pAddress.f_Detach();
			else
				return nullptr;
		}
	}
}

CPOSIXAddress *CPOSIXSocketContext::f_DuplicateAddress(CPOSIXAddress const &_Address)
{
	NMib::NStorage::TCUniquePointer<CPOSIXAddress> pNewAddress = fg_Construct(_Address);
	return pNewAddress.f_Detach();
}

NMib::NNetwork::ENetAddressType CPOSIXSocketContext::f_GetAddressType(CPOSIXAddress const &_Address)
{
	return _Address.f_GetType();
}

bool CPOSIXSocketContext::f_GetAddressRaw(CPOSIXAddress const &_Address, NMib::NNetwork::ENetAddressType _ExpectedType, void *o_pRawData, umint _nDataBytes)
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
			return mp_ImpSpecific.f_GetAddressRaw(_Address, _ExpectedType, o_pRawData, _nDataBytes);
		}
	}
}

CPOSIXAddress *CPOSIXSocketContext::f_SetAddressRaw(CPOSIXAddress *_pAddress, ::NMib::NNetwork::ENetAddressType _Type, void const *_pRawData, umint _nDataBytes)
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
			return mp_ImpSpecific.f_SetAddressRaw(_pAddress, _Type, _pRawData, _nDataBytes);
		}
	}
}

CPOSIXAddress *CPOSIXSocketContext::f_ResolveAddress(NMib::NStr::CStr const &_Address, ENetAddressType _PreferType)
{
	return f_ResolveAddress(_Address, _PreferType, true);
}

template <typename tf_CStr>
tf_CStr fg_FormatGAI(typename tf_CStr::CFormat &&_Desc, int _Err)
{
	auto pError = gai_strerror(_Err);

	tf_CStr Ret;

	Ret = "The OS returned an error from ";
	Ret += _Desc;

	if (!pError)
		Ret += typename tf_CStr::CFormat(": Unknown error ({})") << _Err;
	else
		Ret += typename tf_CStr::CFormat(": {} ({})") << pError << _Err;
	return Ret;
}

CPOSIXAddress *CPOSIXSocketContext::f_ResolveAddress(NMib::NStr::CStr const &_Address, ENetAddressType _PreferType, bool _bThrowOnError)
{
	auto Addresses = f_ResolveAddresses(_Address, _PreferType, _bThrowOnError);
	auto Cleanup = g_OnScopeExit / [&Addresses]
		{
			for (auto pResolvedAddress : Addresses)
				NStorage::TCUniquePointer<CPOSIXAddress> pAddress = fg_Explicit(static_cast<CPOSIXAddress *>(pResolvedAddress));
		}
	;

	if (Addresses.f_IsEmpty())
		return nullptr;

	return static_cast<CPOSIXAddress *>(fg_Exchange(Addresses[0], nullptr));
}

auto CPOSIXSocketContext::f_AsyncResolveAddress_Open
	(
		NMib::NStr::CStr const &_Address
		, ::NMib::NNetwork::ENetAddressType _PreferType
		, NMib::NFunction::TCFunctionMutable<void ()> &&_fOnFinish
	)
	-> void *
{
	return mp_Resolver.f_Open(_Address, _PreferType, fg_Move(_fOnFinish));
}

bool CPOSIXSocketContext::f_AsyncResolveAddress_GetResult(void *_pResolver, CPOSIXAddress * &o_pAddress, NMib::NStr::CStr &_Error)
{
	return mp_Resolver.f_GetResult(_pResolver, (NMib::NSys::NNetwork::CAddress &)o_pAddress, _Error);
}

void CPOSIXSocketContext::f_AsyncResolveAddress_Close(void *_pResolver)
{
	mp_Resolver.f_Close(_pResolver);
}

int CPOSIXSocketContext::f_CompareAddresses(CPOSIXAddress const &_First, CPOSIXAddress const &_Second)
{
	return _First.f_Compare(_Second);
}

void CPOSIXSocketContext::f_FreeAddress(CPOSIXAddress *_pAddress) // It is OK to free a nullptr address.
{
	if (!_pAddress)
		return;

	fg_DeleteObject(NMemory::CDefaultAllocator(), _pAddress);
}

NMib::NStr::CStr CPOSIXSocketContext::f_GetAddressString(CPOSIXAddress const &_Address, ENetAddressStringFlag _Flags)
{
	using namespace NMib::NStr;

	CStr AddressStr;

	switch (_Address.f_GetType())
	{
	case NMib::NNetwork::ENetAddressType_TCPv4:
		{
			auto &Address = _Address.f_GetTCPv4();

			if (_Flags & ENetAddressStringFlag_IncludeType)
				AddressStr += "TCPv4:";

			AddressStr
				+= "{}.{}.{}.{}"_f
				<< ((ntohl(Address.sin_addr.s_addr) >> 24) & 0xFF)
				<< ((ntohl(Address.sin_addr.s_addr) >> 16) & 0xFF)
				<< ((ntohl(Address.sin_addr.s_addr) >> 8) & 0xFF)
				<< ((ntohl(Address.sin_addr.s_addr) >> 0) & 0xFF)
			;

			if (_Flags & ENetAddressStringFlag_IncludePort)
				AddressStr += ":{}"_f << ntohs(Address.sin_port);
		}
		break;

	case NMib::NNetwork::ENetAddressType_TCPv6:
		{
			auto &Address = _Address.f_GetTCPv6();
			if (_Flags & ENetAddressStringFlag_IncludeType)
				AddressStr += "TCPv6:";

			AddressStr
				+= "[{nfh,sj4,sf0}:{nfh,sj4,sf0}:{nfh,sj4,sf0}:{nfh,sj4,sf0}:{nfh,sj4,sf0}:{nfh,sj4,sf0}:{nfh,sj4,sf0}:{nfh,sj4,sf0}]"_f
				<< ntohs(Address.sin6_addr.s6_addr16[0])
				<< ntohs(Address.sin6_addr.s6_addr16[1])
				<< ntohs(Address.sin6_addr.s6_addr16[2])
				<< ntohs(Address.sin6_addr.s6_addr16[3])
				<< ntohs(Address.sin6_addr.s6_addr16[4])
				<< ntohs(Address.sin6_addr.s6_addr16[5])
				<< ntohs(Address.sin6_addr.s6_addr16[6])
				<< ntohs(Address.sin6_addr.s6_addr16[7])
			;

			if (_Flags & ENetAddressStringFlag_IncludePort)
				AddressStr += ":{}"_f << ntohs(Address.sin6_port);
		}
		break;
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
					AddressStr += fg_Format("UNIX({nfo,sj3,sf0}):", UnixPermissions);
				else
					AddressStr += "UNIX:";
			}

			AddressStr += Address.f_GetPath();
		}
		break;
	case NMib::NNetwork::ENetAddressType_VSock: AddressStr = _Address.f_GetVSock().f_GetString(_Flags); break;
	/*
	case gc_NetAddressType_Kernel:
		{
			auto &Address = _Address.f_GetKernel();
			if (_Flags & ENetAddressStringFlag_IncludeType)
				AddressStr += "Kernel:";

			AddressStr += "{}.{}.{}.{}"_f << (Address.sin_addr.s_addr & 0xFF);
		}*/
	default: AddressStr = "Unknown or invalid address"; break;
	}

	return AddressStr;
}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated"

void CPOSIXSocketContext::fp_ToNative(NMib::NNetwork::CNetAddressTCPv4 const &_InAddr, sockaddr_in &_OutAddr) const
{
	fg_MemClear(_OutAddr);
#ifdef DPlatformFamily_macOS
	_OutAddr.sin_len = sizeof(_OutAddr);
#endif
	_OutAddr.sin_family = AF_INET;

	_OutAddr.sin_addr.s_addr = _InAddr.m_IP[3] << 24 | _InAddr.m_IP[2] << 16 | _InAddr.m_IP[1] << 8 | _InAddr.m_IP[0];

	_OutAddr.sin_port = htons(_InAddr.m_Port);
}

void CPOSIXSocketContext::fp_ToNative(NMib::NNetwork::CNetAddressTCPv6 const &_InAddr, sockaddr_in6 &_OutAddr) const
{
	fg_MemClear(_OutAddr);
#ifdef DPlatformFamily_macOS
	_OutAddr.sin6_len = sizeof(_OutAddr);
#endif
	_OutAddr.sin6_family = AF_INET6;

	fg_MemCopy(&_OutAddr.sin6_addr.s6_addr, &_InAddr.m_IP, sizeof(uint8) * 16);

	_OutAddr.sin6_port = htons(_InAddr.m_Port);
}

void CPOSIXSocketContext::fp_FromNative(sockaddr_in const &_InAddr, NMib::NNetwork::CNetAddressTCPv4 &_OutAddr) const
{
	uint32 IP = _InAddr.sin_addr.s_addr;
	_OutAddr.m_IP[0] = 0xFF & (IP);
	_OutAddr.m_IP[1] = 0xFF & (IP >> 8);
	_OutAddr.m_IP[2] = 0xFF & (IP >> 16);
	_OutAddr.m_IP[3] = 0xFF & (IP >> 24);
	_OutAddr.m_Port = ntohs(_InAddr.sin_port);
}

void CPOSIXSocketContext::fp_FromNative(sockaddr_in6 const &_InAddr, NMib::NNetwork::CNetAddressTCPv6 &_OutAddr) const
{
	fg_MemCopy(&_OutAddr.m_IP, &_InAddr.sin6_addr.s6_addr, sizeof(uint8) * 16);
	_OutAddr.m_Port = ntohs(_InAddr.sin6_port);
}

#pragma clang diagnostic pop

bool CPOSIXSocketContext::fp_GetSocketCreateParams(NMib::NNetwork::ENetAddressType _AddressType, CPOSIXImpSpecificSocketContext::CSocketCreateParams &o_Params)
{
	if (!mp_ImpSpecific.f_GetSocketCreateParams(_AddressType, o_Params))
	{
		if (_AddressType == ENetAddressType_Unix)
		{
			o_Params.m_Domain = PF_UNIX;
			o_Params.m_Type = SOCK_STREAM;
			o_Params.m_Protocol = 0;
		}
		else if (_AddressType == ENetAddressType_VSock)
		{
			o_Params.m_Domain = AF_VSOCK;
			o_Params.m_Type = SOCK_STREAM;
			o_Params.m_Protocol = 0;
		}
		else
		{
			if (_AddressType != ENetAddressType_TCPv4 && _AddressType != ENetAddressType_TCPv6)
				return false;
			o_Params.m_Domain = (_AddressType == ENetAddressType_TCPv4) ? PF_INET : PF_INET6;
			o_Params.m_Type = SOCK_STREAM;
			o_Params.m_Protocol = 0;
		}
	}
	return true;
}

int fg_GetUnixSocketFlags()
{
	int OpenFlags = 0;
#if defined(DPlatformFamily_Linux)
	OpenFlags |= SOCK_CLOEXEC;
#endif
	return OpenFlags;
}

void fg_SetUnixSocketOptions(int _File)
{
#if defined(DPlatformFamily_Linux)
	// SOCK_CLOEXEC is passed at socket creation via fg_GetUnixSocketFlags
	return;
#endif
	// Set CloseOnExec so that child processes do not get our open files.
	int DescriptorFlags = fcntl(_File, F_GETFD);
	if (DescriptorFlags != -1)
	{
		DescriptorFlags |= FD_CLOEXEC;

		if (fcntl(_File, F_SETFD, DescriptorFlags) == -1)
		{
			// We let this go deliberately. Nothing overly bad can happen.
		}
	}
	else
	{
		// We let this go deliberately. Nothing overly bad can happen.
	}
}

auto CPOSIXSocketContext::fp_Connect
	(
		CPOSIXAddress const &_Address
		, NMib::NFunction::TCFunctionMovable<void (NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange
		, CPOSIXAddress const *_pBindAddress
	)
	-> CPOSIXSocket *
{
	umint Retries = 32;
	int FileDescriptor;
	bool bConnected;
	while (Retries)
	{
		bConnected = false;
		ENetAddressType AddressType = _Address.f_GetType();

		CPOSIXImpSpecificSocketContext::CSocketCreateParams SocketCreateParams;
		if (!fp_GetSocketCreateParams(AddressType, SocketCreateParams))
			DMibErrorNet("Unsupported address type");

		{
			auto SocketFlags = fg_GetUnixSocketFlags();
			if (!SocketFlags)
				NMib::NPlatform::fg_ForkLock().f_Lock();
			auto CleanupLock = g_OnScopeExit / [SocketFlags]
				{
					if (!SocketFlags)
						NMib::NPlatform::fg_ForkLock().f_Unlock();
				}
			;

			FileDescriptor = socket(SocketCreateParams.m_Domain, SocketCreateParams.m_Type | SocketFlags, SocketCreateParams.m_Protocol);

			if (FileDescriptor == -1)
			{
				int Error = errno;
				DMibErrorNet(NMib::NPlatform::fg_FormatErrno("socket (connect)", Error));
			}

			fg_SetUnixSocketOptions(FileDescriptor);
		}
		auto Cleanup = g_OnScopeExit / [&]
			{
				close(FileDescriptor);
			}
		;

		if (AddressType == ENetAddressType_TCPv4 || AddressType == ENetAddressType_TCPv6)
		{
			int bNoDelay = 1;

			if (setsockopt(FileDescriptor, IPPROTO_TCP, TCP_NODELAY, &bNoDelay, sizeof(bNoDelay)) != 0)
			{
				int Error = errno;
				DMibErrorNet(NMib::NPlatform::fg_FormatErrno("setsockopt (connect)", Error));
			}
		}

		// On macOS, connecting a virtio socket binds it and refuses a socket that is already bound, so virtio clients take no bind address.
		if (_pBindAddress)
		{
			int bReuse = 1;
			setsockopt(FileDescriptor, SOL_SOCKET, SO_REUSEADDR, &bReuse, sizeof(bReuse));

			int Result = bind(FileDescriptor, (sockaddr const *)_pBindAddress->f_Get(), _pBindAddress->f_GetSockAddrLen());
			if (Result != 0)
			{
				int Error = errno;
				DMibErrorNet(NMib::NPlatform::fg_FormatErrno("bind (connect)", Error));
			}
		}

		int Flags;
		if ((Flags = fcntl(FileDescriptor, F_GETFL)) == -1 || fcntl(FileDescriptor, F_SETFL, Flags | O_NONBLOCK) == -1)
		{
			int Error = errno;
			DMibErrorNet(NMib::NPlatform::fg_FormatErrno("fcntl (connect set async non blocking)", Error));
		}

		int Result = connect(FileDescriptor, (sockaddr const *)_Address.f_Get(), _Address.f_GetSockAddrLen());

		uint16 BindPort = 0;
		if (_pBindAddress)
		{
			CNetAddress BindAddress((void *)_pBindAddress);
			BindPort = BindAddress.f_GetPort();
			BindAddress.f_Detach();
		}

		if (Result != 0)
		{
			int Error = errno;

			if (Error == EINPROGRESS)
				bConnected = false;
			else if (Error == EADDRNOTAVAIL && _pBindAddress && BindPort == 0 && --Retries)
				continue;
			else
			{
				ENetAddressType AddressType = _Address.f_GetType();
				if (AddressType == ENetAddressType_Unix)
				{
					auto &Unix = _Address.f_GetUnix();
					DMibErrorNet(NMib::NPlatform::fg_FormatErrno(fg_Format("connect ({}, connect)", Unix.f_GetPath()), Error));
				}
				else if (AddressType == ENetAddressType_VSock)
				{
					CStr AddressString = _Address.f_GetVSock().f_GetString(ENetAddressStringFlag_IncludeType | ENetAddressStringFlag_IncludePort);
					DMibErrorNet(NMib::NPlatform::fg_FormatErrno(fg_Format("connect ({}, connect)", AddressString), Error));
				}
				else
					DMibErrorNet(NMib::NPlatform::fg_FormatErrno("connect (connect)", Error));
			}
		}
		else
			bConnected = true;

		Cleanup.f_Clear();

		break;
	}

	auto *pSocket = fp_CreateSocket
		(
			FileDescriptor
			, bConnected ? EPOSIXSocketMode_Connect : EPOSIXSocketMode_Connecting
			, EPOSIXSocketEvent_Read | EPOSIXSocketEvent_Write
			, fg_Move(_fOnStateChange)
		)
	;

	ENetAddressType AddressType = _Address.f_GetType();
	pSocket->m_AddressType = AddressType;

	if (AddressType == ENetAddressType_Unix)
	{
		auto &Unix = _Address.f_GetUnix();
		pSocket->m_PeerUnixFilePath = Unix.f_GetPath();
		pSocket->m_bPeerIsUnixListener = true;
	}

	return pSocket;
}

void CPOSIXSocketContext::fp_PrepareUnixListen(CPOSIXAddress const &_Address)
{
	if (_Address.f_GetType() == ENetAddressType_Unix)
	{
		CUnixAddress const &UnixAddress = _Address.f_GetUnix();

		// ENOENT is success: concurrent teardown can remove the stale socket before unlink.
		NStr::CStr UnixFilePath = UnixAddress.f_GetPath();
		NStr::CStr PosixPath = fg_ConvertToPOSIXPath(UnixFilePath);
		if (unlink(PosixPath.f_GetStr()) != 0 && errno != ENOENT)
			DMibErrorNet(NMib::NPlatform::fg_FormatErrno(NStr::CStr::CFormat("unlink('{}') when removing stale unix socket") << UnixFilePath, errno));
		auto Directory = NFile::CFile::fs_GetPath(UnixFilePath);
		if (!NFile::CFile::fs_FileExists(Directory))
		{
			// If user want other permissions it needs to make sure that the directory is created beforehand
			NFile::CFile::fs_CreateDirectory(Directory);
			NFile::CFile::fs_SetAttributes(Directory, NFile::EFileAttrib_UnixAttributesValid | NFile::EFileAttrib_UserExecute | NFile::EFileAttrib_UserRead | NFile::EFileAttrib_UserWrite);
		}
	}
}

void CPOSIXSocketContext::fp_SetUnixListenAddress(CPOSIXSocket *_pSocket, CPOSIXAddress const &_Address)
{
	ENetAddressType AddressType = _Address.f_GetType();
	if (AddressType == ENetAddressType_Unix)
	{
		auto &Unix = _Address.f_GetUnix();
		_pSocket->m_UnixFilePath = Unix.f_GetPath();

		struct stat FileStat;
		if (stat(fg_ConvertToPOSIXPath(_pSocket->m_UnixFilePath).f_GetStr(), &FileStat) == 0)
		{
			_pSocket->m_UnixFileDevice = FileStat.st_dev;
			_pSocket->m_UnixFileInode = FileStat.st_ino;
		}
	}
	_pSocket->m_AddressType = AddressType;
}

auto CPOSIXSocketContext::f_AsyncConnect
	(
		CPOSIXAddress const &_Address
		, NMib::NFunction::TCFunctionMovable<void (NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange
		, CPOSIXAddress const *_pBindAddress
	)
	-> CPOSIXSocket *
{
	return fp_Connect(_Address, fg_Move(_fOnStateChange), _pBindAddress);
}

static NSys::EIoLoopEvent fg_IoLoopMaskFromSocketEvents(EPOSIXSocketEvent _Events)
{
	return ((_Events & EPOSIXSocketEvent_Read) ? NSys::EIoLoopEvent::mc_Read : NSys::EIoLoopEvent::mc_None)
		| ((_Events & EPOSIXSocketEvent_Write) ? NSys::EIoLoopEvent::mc_Write : NSys::EIoLoopEvent::mc_None)
	;
}

// Decode on the driving thread to preserve ordering with the rest of the dispatch pass.
static void fg_DispatchSocketIoEvent(void *_pToken, NSys::EIoLoopEvent _Events, int _Error)
{
	CPOSIXSocket *pSocket = (CPOSIXSocket *)_pToken;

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

	if (fg_IsSet(_Events, NSys::EIoLoopEvent::mc_Error))
	{
		if (_Error)
			pSocket->m_CloseError = _Error;
		else
		{
			// The backend has no error value for this event; the socket error answers, with -1
			// standing in when even that is empty so the close still reads as an error close
			int Error = 0;
			socklen_t ErrorLen = sizeof(Error);
			if (getsockopt(pSocket->m_FD, SOL_SOCKET, SO_ERROR, (void *)&Error, &ErrorLen) == 0)
			{
				pSocket->m_CloseError = Error;
				if (!pSocket->m_CloseError)
					pSocket->m_CloseError = -1;
			}
			else
				pSocket->m_CloseError = errno;
		}

		AddedState |= ENetTCPState_Closed;
		fAddState();

		return;
	}

	if (fg_IsSet(_Events, NSys::EIoLoopEvent::mc_WriteClosed))
	{
		int ErrorCode = 0;
		socklen_t ErrorCodeSize = sizeof(ErrorCode);
		int GetRet = getsockopt(pSocket->m_FD, SOL_SOCKET, SO_ERROR, &ErrorCode, &ErrorCodeSize);

		if (GetRet)
			pSocket->m_CloseError = errno;
		else if (ErrorCode)
			pSocket->m_CloseError = ErrorCode;
		else
			pSocket->m_bNonErrorClose = true;

		AddedState |= ENetTCPState_Closed;
		fAddState();

		return;
	}

	if (fg_IsSet(_Events, NSys::EIoLoopEvent::mc_Hup))
	{
		pSocket->m_bNonErrorClose = true;
		AddedState |= ENetTCPState_Closed;
		fAddState();

		return;
	}

	if (fg_IsSet(_Events, NSys::EIoLoopEvent::mc_ReadClosed))
	{
		if (!pSocket->m_bRemoteCloseSignalled)
		{
			pSocket->m_bRemoteCloseSignalled = true;
			AddedState |= ENetTCPState_RemoteClosed | ENetTCPState_Read;
		}
	}

	if (fg_IsSet(_Events, NSys::EIoLoopEvent::mc_Read))
	{
		if (pSocket->m_Mode == EPOSIXSocketMode_Connect || pSocket->m_Mode == EPOSIXSocketMode_Datagram)
			AddedState |= ENetTCPState_Read;
		else if (pSocket->m_Mode == EPOSIXSocketMode_Listen)
			AddedState |= ENetTCPState_Connection;
	}

	if (fg_IsSet(_Events, NSys::EIoLoopEvent::mc_Write))
	{
		if (pSocket->m_Mode == EPOSIXSocketMode_Connect || pSocket->m_Mode == EPOSIXSocketMode_Datagram)
			AddedState |= ENetTCPState_Write;
		else if (pSocket->m_Mode == EPOSIXSocketMode_Connecting)
		{
#if defined(DPlatformFamily_macOS)
			// kqueue reports no separate error event for a failed connect: writability arrives
			// either way and the socket error is what distinguishes success from failure
			int ErrorCode = 0;
			socklen_t ErrorCodeSize = sizeof(ErrorCode);
			int GetRet = getsockopt(pSocket->m_FD, SOL_SOCKET, SO_ERROR, &ErrorCode, &ErrorCodeSize);

			if (GetRet || ErrorCode)
			{
				pSocket->m_CloseError = GetRet ? errno : ErrorCode;
				AddedState |= ENetTCPState_Closed;
			}
			else
			{
				pSocket->m_Mode = EPOSIXSocketMode_Connect;
				AddedState |= ENetTCPState_Connected;
			}
#else
			// A failed connect surfaces as an error event on this backend, so writability alone
			// means the connect completed
			AddedState |= ENetTCPState_Connected;
			pSocket->m_Mode = EPOSIXSocketMode_Connect;
#endif
		}
	}

	fAddState();
}

void CPOSIXSocketContext::f_StartSocket(CPOSIXSocket *_pSocket)
{
	if (umint nBufferBytes = mp_pIo->f_SocketBufferBytesOverride(); nBufferBytes && _pSocket->m_FD != -1)
	{
		int BufferSize = (int)fg_Min(nBufferBytes, umint(TCLimitsInt<int>::mc_Max));
		setsockopt(_pSocket->m_FD, SOL_SOCKET, SO_SNDBUF, &BufferSize, sizeof(BufferSize));
		setsockopt(_pSocket->m_FD, SOL_SOCKET, SO_RCVBUF, &BufferSize, sizeof(BufferSize));
	}

	if (_pSocket->m_pIoRegistration)
		DMibErrorNet("POSIX socket already registered");

	NSys::EIoLoopEvent EventMask = fg_IoLoopMaskFromSocketEvents(_pSocket->m_RegisteredEvents);
	if (EventMask == NSys::EIoLoopEvent::mc_None)
		DMibErrorNet("Failed to register POSIX socket.");

	NSys::ICIoLoop *pThreadLoop = NSys::fg_GetThreadIoLoop();
	_pSocket->m_pOwningLoop = pThreadLoop ? pThreadLoop : NSys::fg_GetSharedIoLoop();
	if (!_pSocket->m_pOwningLoop)
		DMibErrorNet("No I/O loop is available to register the POSIX socket");

	_pSocket->m_pIoRegistration = _pSocket->m_pOwningLoop->f_Register(_pSocket->m_FD, _pSocket, EventMask, &fg_DispatchSocketIoEvent, fg_IsSet(EventMask, NSys::EIoLoopEvent::mc_Read) != 0);

	if (_pSocket->m_nSendWindowBytes)
		_pSocket->m_pOwningLoop->f_SetSendWindow(_pSocket->m_pIoRegistration, _pSocket->m_nSendWindowBytes);
}

// Arm after would-block or a short stream transfer; EOF must not rearm. Datagram short transfers do not prove queue exhaustion.
static void fg_RequestSocketReadiness(CPOSIXSocket *_pSocket, NSys::EIoLoopEvent _EventMask)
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
	CPOSIXSocket *pSocket = (CPOSIXSocket *)_pSocket;

	NSys::EIoLoopEvent EventMask = (_bRead ? NSys::EIoLoopEvent::mc_Read : NSys::EIoLoopEvent::mc_None) | (_bWrite ? NSys::EIoLoopEvent::mc_Write : NSys::EIoLoopEvent::mc_None);
	if (EventMask != NSys::EIoLoopEvent::mc_None)
		fg_RequestSocketReadiness(pSocket, EventMask);
}

NSys::ICIoLoop *NSys::NNetwork::fg_GetOwningIoLoop(void *_pSocket)
{
	CPOSIXSocket *pSocket = (CPOSIXSocket *)_pSocket;

	// Only caller-created loops are restorable bindings; nullptr selects the shared poller.
	NSys::ICIoLoop *pOwningLoop = pSocket->m_pOwningLoop;
	if (!pOwningLoop || !pOwningLoop->m_bCreatedAsLoop)
		return nullptr;

	return pOwningLoop;
}

namespace
{
	bool fg_CompletionLocalForced(CPOSIXSocket *_pSocket)
	{
		return _pSocket->m_pIo->f_CompletionLocalForced();
	}

	// Do not cache an unconnected socket's provisional local classification; probe again after connect.
	bool fg_CompletionPeerIsRemote(CPOSIXSocket *_pSocket)
	{
		if (_pSocket->m_CompletionPeerClass)
			return _pSocket->m_CompletionPeerClass == 2;

		sockaddr_storage Peer;
		socklen_t nPeer = sizeof(Peer);
		NMib::NMemory::fg_MemClear(&Peer, sizeof(Peer));

		if (getpeername(_pSocket->m_FD, (sockaddr *)&Peer, &nPeer) != 0)
			return false;

		bool bRemote = false;
		if (Peer.ss_family == AF_INET)
		{
			auto const &Address = *(sockaddr_in const *)&Peer;

			// Network byte order, so the first octet is the first byte in memory
			bRemote = ((uint8 const *)&Address.sin_addr.s_addr)[0] != 127;
		}
		else if (Peer.ss_family == AF_INET6)
		{
			auto const &Address = *(sockaddr_in6 const *)&Peer;
			if (IN6_IS_ADDR_LOOPBACK(&Address.sin6_addr))
				bRemote = false;
			else if (IN6_IS_ADDR_V4MAPPED(&Address.sin6_addr))
			{
				// A v4 mapped address carries the v4 rules with it
				bRemote = Address.sin6_addr.s6_addr[12] != 127;
			}
			else
				bRemote = true;
		}

		_pSocket->m_CompletionPeerClass = bRemote ? 2 : 1;

		return bRemote;
	}
}

bool NSys::NNetwork::fg_HasNativeUnixSockets()
{
	return true;
}

bool NSys::NNetwork::fg_SupportsCompletionIo(void *_pSocket)
{
	CPOSIXSocket *pSocket = (CPOSIXSocket *)_pSocket;

	if (pSocket->m_Mode != EPOSIXSocketMode_Connect && pSocket->m_Mode != EPOSIXSocketMode_Connecting)
		return false;

	if (!pSocket->m_pOwningLoop || !pSocket->m_pOwningLoop->f_SupportsCompletionIo())
		return false;

	return fg_CompletionLocalForced(pSocket) || fg_CompletionPeerIsRemote(pSocket);
}

// Owner-ordered submissions precede removal; the loop cancels them and sweeps pending work before freeing registration.
// A submit-side state check cannot replace this ordering.
bool NSys::NNetwork::fg_SupportsReceiveStream(void *_pSocket)
{
	CPOSIXSocket *pSocket = (CPOSIXSocket *)_pSocket;

	if (pSocket->m_Mode != EPOSIXSocketMode_Connect && pSocket->m_Mode != EPOSIXSocketMode_Connecting)
		return false;

	if (!pSocket->m_pOwningLoop || !pSocket->m_pOwningLoop->f_SupportsReceiveStream())
		return false;

	return fg_CompletionLocalForced(pSocket) || fg_CompletionPeerIsRemote(pSocket);
}

bool NSys::NNetwork::fg_SendReleaseIsPrompt(void *_pSocket)
{
	CPOSIXSocket *pSocket = (CPOSIXSocket *)_pSocket;
	if (!pSocket->m_pOwningLoop || !pSocket->m_pIoRegistration)
		return true;

	return pSocket->m_pOwningLoop->f_SendReleaseIsPrompt(pSocket->m_pIoRegistration);
}

bool NSys::NNetwork::fg_StartReceiveStream(void *_pSocket, umint _nBufferBytes, NStorage::TCSharedPointer<NSys::CIoStreamBackpressure> &&_pBackpressure, NSys::FIoStreamSink &&_fSink)
{
	CPOSIXSocket *pSocket = (CPOSIXSocket *)_pSocket;
	if (!pSocket->m_pOwningLoop || !pSocket->m_pIoRegistration)
		return false;

	return pSocket->m_pOwningLoop->f_StartReceiveStream(pSocket->m_pIoRegistration, _nBufferBytes, fg_Move(_pBackpressure), fg_Move(_fSink));
}

void NSys::NNetwork::fg_ResumeReceiveStream(void *_pSocket)
{
	CPOSIXSocket *pSocket = (CPOSIXSocket *)_pSocket;
	if (!pSocket->m_pOwningLoop || !pSocket->m_pIoRegistration)
		return;

	pSocket->m_pOwningLoop->f_ResumeReceiveStream(pSocket->m_pIoRegistration);
}

// POSIX descriptors have no permanent loop binding, so inheritance needs no special registration mode.
void NSys::NNetwork::fg_SetInheritable(void *_pSocket)
{
}

// Transport upgrades retain the existing registration and kernel connection.
void NSys::NNetwork::fg_ReownSocket(void *_pSocket, NMib::NFunction::TCFunctionMovable<void (::NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange)
{
	CPOSIXSocket *pSocket = (CPOSIXSocket *)_pSocket;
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
	CPOSIXSocket *pSocket = (CPOSIXSocket *)_pSocket;
	if (pSocket->m_FD == -1 || pSocket->m_AddressType == ENetAddressType_Unix)
		return;

	linger Linger{1, 0};
	setsockopt(pSocket->m_FD, SOL_SOCKET, SO_LINGER, &Linger, sizeof(Linger));
}

// Leave Linux TCP buffers autotuned; explicit sizes can impose lower caps.
// macOS Unix sockets lack autotuning and use the window; TCP uses only an explicitly configured size.
void NSys::NNetwork::fg_SetSendWindow(void *_pSocket, umint _nBytes, bool _bConfigured)
{
#if defined(DPlatformFamily_macOS)
	CPOSIXSocket *pSocket = (CPOSIXSocket *)_pSocket;
	if (pSocket->m_FD == -1 || !_nBytes)
		return;
	if (!_bConfigured && pSocket->m_AddressType != ENetAddressType_Unix)
		return;

	// Virtio sockets reject larger socket buffers with ENOBUFS, so they keep the buffers of the virtio transport.
	if (pSocket->m_AddressType == ENetAddressType_VSock)
		return;

	if (!pSocket->m_pIo->f_SendWindowBuffersEnabled())
		return;

	umint nBytes = fg_Min(_nBytes, static_cast<CIoSubSystem_MacOS &>(*pSocket->m_pIo).m_nMaxSocketReserveBytes, umint(TCLimitsInt<int>::mc_Max));
	if (nBytes < _nBytes && _bConfigured)
	{
		static NAtomic::TCAtomic<bool> s_bLogged = false;
		if (!s_bLogged.f_Exchange(true))
		{
			DMibLogWithCategory
				(
					Mib/Core/Net
					, Warning
					, "The send window of {} KiB exceeds what kern.ipc.maxsockbuf lets a socket reserve; the socket buffers are {} KiB. Raise the sysctl for a wider window"
					, _nBytes / 1024
					, nBytes / 1024
				)
			;
		}
	}

	int BufferSize = int(nBytes);
	if (setsockopt(pSocket->m_FD, SOL_SOCKET, SO_SNDBUF, &BufferSize, sizeof(BufferSize)) != 0 || setsockopt(pSocket->m_FD, SOL_SOCKET, SO_RCVBUF, &BufferSize, sizeof(BufferSize)) != 0)
	{
		int Error = errno;

		// A Unix peer can close before accept completes; EINVAL then means buffer sizing is moot.
		if (Error == EINVAL && pSocket->m_AddressType == ENetAddressType_Unix)
			return;

		DMibErrorNet(NMib::NPlatform::fg_FormatErrno("setsockopt (send window)", Error));
	}
#elif defined(DPlatformFamily_Linux)
	// TCP_NOTSENT_LOWAT bounds unsent bytes so backpressure fills the caller's pipeline,
	// while TCP bounds unacknowledged bytes and autotunes its buffers.
	CPOSIXSocket *pSocket = (CPOSIXSocket *)_pSocket;
	if (pSocket->m_FD == -1 || !_nBytes || pSocket->m_AddressType == ENetAddressType_Unix || pSocket->m_AddressType == ENetAddressType_VSock)
		return;

	pSocket->m_nSendWindowBytes = _nBytes;
	if (pSocket->m_pOwningLoop && pSocket->m_pIoRegistration)
		pSocket->m_pOwningLoop->f_SetSendWindow(pSocket->m_pIoRegistration, _nBytes);

	int LowWater = int(fg_Clamp(_nBytes / 4, umint(64 * 1024), umint(256 * 1024)));
	if (setsockopt(pSocket->m_FD, IPPROTO_TCP, TCP_NOTSENT_LOWAT, &LowWater, sizeof(LowWater)) != 0)
	{
		int Error = errno;

		// Unsupported window tuning must leave the connection usable with kernel defaults.
		if (Error == ENOPROTOOPT || Error == EOPNOTSUPP)
			return;

		DMibErrorNet(NMib::NPlatform::fg_FormatErrno("setsockopt (TCP_NOTSENT_LOWAT)", Error));
	}
#else
#	error "Implement this"
#endif
}

bool NSys::NNetwork::fg_QueryPathDeliveryRate(void *_pSocket, umint &o_nBytes, bool &o_bAppLimited)
{
#if defined(DPlatformFamily_Linux)
	CPOSIXSocket *pSocket = (CPOSIXSocket *)_pSocket;
	if (pSocket->m_FD == -1 || pSocket->m_AddressType == ENetAddressType_Unix || pSocket->m_AddressType == ENetAddressType_VSock)
		return false;

	return fg_Linux_QueryPathDeliveryRate(pSocket->m_FD, o_nBytes, o_bAppLimited);
#else
	return false;
#endif
}

bool NSys::NNetwork::fg_IsSendWindowFull(void *_pSocket, umint _nUnreleasedBytes, umint _nStartBytes)
{
	CPOSIXSocket *pSocket = (CPOSIXSocket *)_pSocket;
	if (!pSocket->m_pOwningLoop || !pSocket->m_pIoRegistration)
		return false;

	return pSocket->m_pOwningLoop->f_IsSendWindowFull(pSocket->m_pIoRegistration, _nUnreleasedBytes, _nStartBytes);
}

umint NSys::NNetwork::fg_SubmitSendVectored(void *_pSocket, NSys::CIoSpan const *_pSpans, umint _nSpans, NSys::FIoCompletion &&_fOnComplete, NSys::FIoBufferReleased &&_fOnBufferReleased)
{
	CPOSIXSocket *pSocket = (CPOSIXSocket *)_pSocket;
	if (!pSocket->m_pOwningLoop || !pSocket->m_pIoRegistration)
		return 0;

	return pSocket->m_pOwningLoop->f_SubmitSendVectored(pSocket->m_pIoRegistration, _pSpans, _nSpans, fg_Move(_fOnComplete), fg_Move(_fOnBufferReleased));
}

auto CPOSIXSocketContext::f_Listen
	(
		CPOSIXAddress const &_Address
		, NMib::NFunction::TCFunctionMovable<void (NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange
		, NMib::NNetwork::ENetFlag _Flags
	)
	-> CPOSIXSocket *
{
	ENetAddressType AddressType = _Address.f_GetType();

	CPOSIXImpSpecificSocketContext::CSocketCreateParams SocketCreateParams;
	if (!fp_GetSocketCreateParams(AddressType, SocketCreateParams))
		DMibErrorNet("Unsupported address type");

	// Listeners of one path that start at the same time replace each other's files, as preparing a path removes what is there:
	// listening on a path that another listener is starting on is not supported
	CPOSIXAddress BindAddress = AddressType == ENetAddressType_Unix ? CPOSIXAddress(_Address.f_GetUnix().f_GetStaged()) : _Address;
	fp_PrepareUnixListen(BindAddress);

	int FileDescriptor;
	{
		auto SocketFlags = fg_GetUnixSocketFlags();
		if (!SocketFlags)
			NMib::NPlatform::fg_ForkLock().f_Lock();
		auto CleanupLock = g_OnScopeExit / [SocketFlags]
			{
				if (!SocketFlags)
					NMib::NPlatform::fg_ForkLock().f_Unlock();
			}
		;

		FileDescriptor = socket(SocketCreateParams.m_Domain, SocketCreateParams.m_Type | SocketFlags, SocketCreateParams.m_Protocol);

		if (FileDescriptor == -1)
		{
			int Error = errno;
			DMibErrorNet(NMib::NPlatform::fg_FormatErrno("socket (listen)", Error));
		}

		fg_SetUnixSocketOptions(FileDescriptor);
	}

	auto Cleanup = g_OnScopeExit / [&]
		{
			close(FileDescriptor);
		}
	;

	{
		int Flags;
		if ((Flags = fcntl(FileDescriptor, F_GETFL)) == -1 || fcntl(FileDescriptor, F_SETFL, Flags | O_NONBLOCK) == -1)
		{
			int Error = errno;
			DMibErrorNet(NMib::NPlatform::fg_FormatErrno("fcntl (listen set non blocking)", Error));
		}
	}

	if (AddressType == ENetAddressType_TCPv6)
	{
		// Only IPV6
		int bV6Only = 1;
		setsockopt(FileDescriptor, IPPROTO_IPV6, IPV6_V6ONLY, &bV6Only, sizeof(bV6Only));
	}

	{
		int bReuse = 1;
		setsockopt(FileDescriptor, SOL_SOCKET, SO_REUSEADDR, &bReuse, sizeof(bReuse));
	}

#ifdef DPlatformFamily_macOS
	if (_Flags & NNetwork::ENetFlag_ReusePort)
	{
		int bReuse = 1;
		setsockopt(FileDescriptor, SOL_SOCKET, SO_REUSEPORT, &bReuse, sizeof(bReuse));
	}
#endif

	int Result = bind(FileDescriptor, (sockaddr const *)BindAddress.f_Get(), BindAddress.f_GetSockAddrLen());

	if (Result != 0)
	{
		int Error = errno;
		DMibErrorNet(NMib::NPlatform::fg_FormatErrno("bind (listen)", Error));
	}

	// The staged file is renamed and removed by the spelling that bind resolved: expanding the path would remove '..' after a
	// symbolic link without resolving the link
	auto CleanupStaged = g_OnScopeExit / [&]
		{
			if (AddressType == ENetAddressType_Unix)
				unlink(BindAddress.f_GetUnix().f_GetPath());
		}
	;

	if (AddressType == ENetAddressType_Unix)
	{
		auto &UnixAddress = BindAddress.f_GetUnix();
		// A process allowed to replace the bound socket entry can substitute a symbolic link before the mode is set. Avoid
		// following a link in the final component of the expanded path. If Linux needs the procfs fallback, the listen fails without procfs.
		if (UnixAddress.m_Permissions)
			NMib::NFile::CFile::fs_SetAttributesOnLink(UnixAddress.f_GetPath(), UnixAddress.m_Permissions | NFile::EFileAttrib_UnixAttributesValid);
	}

	Result = listen(FileDescriptor, SOMAXCONN);

	if (Result != 0)
	{
		int Error = errno;
		DMibErrorNet(NMib::NPlatform::fg_FormatErrno("listen (listen)", Error));
	}

	if (AddressType == ENetAddressType_Unix)
	{
		NStr::CStr StagedPath = BindAddress.f_GetUnix().f_GetPath();
		NStr::CStr Path = _Address.f_GetUnix().f_GetPath();
		if (rename(StagedPath.f_GetStr(), Path.f_GetStr()) != 0)
		{
			int Error = errno;
			DMibErrorNet(NMib::NPlatform::fg_FormatErrno(NStr::CStr::CFormat("rename('{}', '{}') (listen)") << StagedPath << Path, Error));
		}
	}

	CleanupStaged.f_Clear();
	Cleanup.f_Clear();

	auto pSocket = fp_CreateSocket(FileDescriptor, EPOSIXSocketMode_Listen, EPOSIXSocketEvent_Read, fg_Move(_fOnStateChange));
	fp_SetUnixListenAddress(pSocket, _Address);
	return pSocket;
}

auto CPOSIXSocketContext::f_ListenDatagram
	(
		CPOSIXAddress const &_Address
		, NMib::NFunction::TCFunctionMovable<void (NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange
		, NMib::NNetwork::ENetFlag _Flags
	)
	-> CPOSIXSocket *
{
	ENetAddressType AddressType = _Address.f_GetType();

	CPOSIXImpSpecificSocketContext::CSocketCreateParams SocketCreateParams;
	if (!fp_GetSocketCreateParams(AddressType, SocketCreateParams))
		DMibErrorNet("Unsupported address type");

	if (AddressType == ENetAddressType_VSock)
		DMibErrorNet("Virtio sockets only support streams");

	if (AddressType == ENetAddressType_TCPv4 || AddressType == ENetAddressType_TCPv6 || AddressType == ENetAddressType_Unix)
		SocketCreateParams.m_Type = SOCK_DGRAM;

	fp_PrepareUnixListen(_Address);

	int FileDescriptor;
	{
		auto SocketFlags = fg_GetUnixSocketFlags();
		if (!SocketFlags)
			NMib::NPlatform::fg_ForkLock().f_Lock();
		auto CleanupLock = g_OnScopeExit / [SocketFlags]
			{
				if (!SocketFlags)
					NMib::NPlatform::fg_ForkLock().f_Unlock();
			}
		;

		FileDescriptor = socket(SocketCreateParams.m_Domain, SocketCreateParams.m_Type | SocketFlags, SocketCreateParams.m_Protocol);

		if (FileDescriptor == -1)
		{
			int Error = errno;
			DMibErrorNet(NMib::NPlatform::fg_FormatErrno("socket (listen)", Error));
		}

		fg_SetUnixSocketOptions(FileDescriptor);
	}

	auto Cleanup = g_OnScopeExit / [&]
		{
			close(FileDescriptor);
		}
	;

	{
		int Flags;
		if ((Flags = fcntl(FileDescriptor, F_GETFL)) == -1 || fcntl(FileDescriptor, F_SETFL, Flags | O_NONBLOCK) == -1)
		{
			int Error = errno;
			DMibErrorNet(NMib::NPlatform::fg_FormatErrno("fcntl (listen set non blocking)", Error));
		}
	}
	{
		int bReuse = 1;
		setsockopt(FileDescriptor, SOL_SOCKET, SO_REUSEADDR, &bReuse, sizeof(bReuse));
	}

#ifdef DPlatformFamily_macOS
	if (_Flags & NNetwork::ENetFlag_ReusePort)
	{
		int bReuse = 1;
		setsockopt(FileDescriptor, SOL_SOCKET, SO_REUSEPORT, &bReuse, sizeof(bReuse));
	}
#endif

	int Result = bind(FileDescriptor, (sockaddr const *)_Address.f_Get(), _Address.f_GetSockAddrLen());

	if (Result != 0)
	{
		int Error = errno;
		DMibErrorNet(NMib::NPlatform::fg_FormatErrno("bind (listen)", Error));
	}

	// If setting the Unix socket mode fails, preserve that error even if unlinking the bound path also fails. Two listeners on one path are
	// a caller error, since preparing the second listen already removes the socket of the first.
	auto CleanupBound = g_OnScopeExit / [&]
		{
			if (AddressType == ENetAddressType_Unix)
				unlink(_Address.f_GetUnix().f_GetPath());
		}
	;

	if (AddressType == ENetAddressType_Unix)
	{
		auto &UnixAddress = _Address.f_GetUnix();
		// A process allowed to replace the bound socket entry can substitute a symbolic link before the mode is set. Avoid
		// following a link in the final component of the expanded path. If Linux needs the procfs fallback, the listen fails without procfs.
		if (UnixAddress.m_Permissions)
			NMib::NFile::CFile::fs_SetAttributesOnLink(UnixAddress.f_GetPath(), UnixAddress.m_Permissions | NFile::EFileAttrib_UnixAttributesValid);
	}

	CleanupBound.f_Clear();
	Cleanup.f_Clear();

	auto pSocket = fp_CreateSocket(FileDescriptor, EPOSIXSocketMode_Datagram, EPOSIXSocketEvent_Read | EPOSIXSocketEvent_Write, fg_Move(_fOnStateChange));

	fp_SetUnixListenAddress(pSocket, _Address);

	pSocket->m_AddressType = AddressType;
	pSocket->m_BindAddressSize = _Address.f_GetSockAddrLen();

	return pSocket;
}

CPOSIXSocket *CPOSIXSocketContext::f_Accept(CPOSIXSocket *_pSocket, NMib::NFunction::TCFunctionMovable<void (NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange)
{
	int ResultFD;
#ifdef DPlatformFamily_Linux
	if (NLocal::g_fAccept4)
	{
		ResultFD = NLocal::g_fAccept4(_pSocket->m_FD, NULL, NULL, SOCK_CLOEXEC);

		if (ResultFD == -1)
		{
			int Error = errno;
			if (Error == EAGAIN || Error == EWOULDBLOCK)
			{
				fg_RequestSocketReadiness(_pSocket, NSys::EIoLoopEvent::mc_Read);
				return nullptr;
			}

			DMibErrorNet(NMib::NPlatform::fg_FormatErrno("accept", Error));
		}
	}
	else
#endif
	{
		DMibLock(NMib::NPlatform::fg_ForkLock());

		ResultFD = accept(_pSocket->m_FD, NULL, NULL);

		if (ResultFD == -1)
		{
			int Error = errno;
			if (Error == EAGAIN || Error == EWOULDBLOCK)
			{
				fg_RequestSocketReadiness(_pSocket, NSys::EIoLoopEvent::mc_Read);
				return nullptr;
			}

			DMibErrorNet(NMib::NPlatform::fg_FormatErrno("accept", Error));
		}

		fg_SetUnixSocketOptions(ResultFD);
	}

	auto Cleanup = g_OnScopeExit / [&]
		{
			close(ResultFD);
		}
	;

	if (_pSocket->m_AddressType == ENetAddressType_TCPv4 || _pSocket->m_AddressType == ENetAddressType_TCPv6)
	{
		int bNoDelay = 1;

		if (setsockopt(ResultFD, IPPROTO_TCP, TCP_NODELAY, &bNoDelay, sizeof(bNoDelay)) != 0)
		{
			int Error = errno;
			DMibErrorNet(NMib::NPlatform::fg_FormatErrno("setsockopt (accept)", Error));
		}
	}

	{
		int Flags;
		if ((Flags = fcntl(ResultFD, F_GETFL)) == -1 || fcntl(ResultFD, F_SETFL, Flags | O_NONBLOCK) == -1)
		{
			int Error = errno;
			DMibErrorNet(NMib::NPlatform::fg_FormatErrno("fcntl (accept set non blocking)", Error));
		}
	}

	Cleanup.f_Clear();

	auto *pSocket = fp_CreateSocket(ResultFD, EPOSIXSocketMode_Connect, EPOSIXSocketEvent_Read | EPOSIXSocketEvent_Write, fg_Move(_fOnStateChange));
	pSocket->m_AddressType = _pSocket->m_AddressType;

	// The kernel names a unix listener by its staged path, which it bound before it renamed it
	if (!_pSocket->m_UnixFilePath.f_IsEmpty())
		pSocket->m_PeerUnixFilePath = _pSocket->m_UnixFilePath;
	else
	{
		sockaddr_storage SocketName;
		socklen_t nAddrBytes = sizeof(SocketName);
		int Ret = getsockname(_pSocket->m_FD, (struct sockaddr *)&SocketName, &nAddrBytes);
		if (Ret == 0 && SocketName.ss_family == AF_UNIX)
		{
			auto &Unix = *((sockaddr_un *)&SocketName);
			pSocket->m_PeerUnixFilePath = (ch8 const *)Unix.sun_path;
		}
	}

	return pSocket;
}

void CPOSIXSocketContext::f_SetOnStateChange(CPOSIXSocket *_pSocket, NMib::NFunction::TCFunctionMovable<void (NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange)
{
	{
		DMibLock(_pSocket->m_Lock);
		_pSocket->m_fOnStateChange = fg_Move(_fOnStateChange);
	}
}

// Unlink at close initiation so the name can be rebound before asynchronous destruction.
// Compare bind-time identity before unlinking to avoid removing a successor's socket file.
void CPOSIXSocketContext::fp_UnlinkUnixListenFile(CPOSIXSocket *_pSocket)
{
	if (_pSocket->m_UnixFilePath.f_IsEmpty())
		return;

	NStr::CStr PosixPath = fg_ConvertToPOSIXPath(_pSocket->m_UnixFilePath);
	struct stat FileStat;
	if (!_pSocket->m_UnixFileInode || (stat(PosixPath.f_GetStr(), &FileStat) == 0 && FileStat.st_dev == _pSocket->m_UnixFileDevice && FileStat.st_ino == _pSocket->m_UnixFileInode))
		unlink(PosixPath.f_GetStr());

	_pSocket->m_UnixFilePath.f_Clear();
}

// Run only after no loop reference remains; closes the descriptor and frees the socket.
void CPOSIXSocketContext::fp_DestroySocket(CPOSIXSocket *_pSocket)
{
	if (_pSocket->m_FD != -1)
	{
		DMibLock(_pSocket->m_Lock);
		close(_pSocket->m_FD);
	}

	fp_UnlinkUnixListenFile(_pSocket);

#if defined(DPlatformFamily_Linux)
	if (_pSocket->m_LocalPidFD != -1)
		close(_pSocket->m_LocalPidFD);
	if (_pSocket->m_PeerPidFD != -1)
		close(_pSocket->m_PeerPidFD);
#endif

	fg_DeleteObject(NMemory::CDefaultAllocator(), _pSocket);
}

// Synchronous close requires an unregistered or shared-poller socket; pool-hosted loops must use asynchronous close.
bool CPOSIXSocketContext::f_Close(CPOSIXSocket *_pSocket)
{
	// Only shared-poller sockets may close synchronously; cross-waits between pool-hosted loops can deadlock.
	auto *pOwningLoop = _pSocket->m_pOwningLoop;
	if (pOwningLoop && _pSocket->m_pIoRegistration && pOwningLoop->m_bCreatedAsLoop && _pSocket->m_FD != -1)
		DMibErrorNet("Synchronous close on a pool-hosted loop; use the asynchronous form");

	if (_pSocket->m_FD != -1)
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

// Consumes the socket. Registered sockets complete on their loop after descriptor close; unregistered sockets complete inline.
void CPOSIXSocketContext::f_CloseAsync(CPOSIXSocket *_pSocket, NMib::NFunction::TCFunctionMovable<void ()> &&_fOnClosed)
{
	auto *pOwningLoop = _pSocket->m_pOwningLoop;

	if (pOwningLoop && _pSocket->m_pIoRegistration && _pSocket->m_FD != -1)
	{
		// Defer descriptor destruction through the loop to avoid pool-thread cross-wait deadlocks.
		// The continuation marks descriptor closure; unlink the listener path now so it can be rebound immediately.
		{
			DMibLock(_pSocket->m_Lock);
			_pSocket->m_fOnStateChange.f_Clear();
		}

		fp_UnlinkUnixListenFile(_pSocket);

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

	fp_DestroySocket(_pSocket);
	if (_fOnClosed)
		_fOnClosed();
}

void CPOSIXSocketContext::f_Shutdown(CPOSIXSocket *_pSocket)
{
	int Result = shutdown(_pSocket->m_FD, SHUT_WR);

	if (Result == -1)
	{
		if (errno != EAGAIN && errno != ENOTCONN)
			DMibErrorNet(NMib::NPlatform::fg_FormatErrno("shutdown", errno));
	}
	else
	{
		DMibLock(_pSocket->m_Lock);
		_pSocket->m_bShutdownCalled = true;
	}
}

NMib::NNetwork::ENetTCPState CPOSIXSocketContext::f_GetState(CPOSIXSocket *_pSocket)
{
	return (NMib::NNetwork::ENetTCPState)_pSocket->m_StateAtomic.f_Exchange(0);
}

umint CPOSIXSocketContext::f_Receive(CPOSIXSocket *_pSocket, void *_pData, umint _DataLen, bool &o_bEndOfStream)
{
	int Result = recv(_pSocket->m_FD, _pData, _DataLen, 0);

	o_bEndOfStream = Result == 0 && _DataLen != 0;

#if DMibConfig_IoDebug_Enable
	if (auto *pStats = fg_SocketIoStats())
	{
		pStats->m_nRecvCalls.f_FetchAdd(1, NAtomic::gc_MemoryOrder_Relaxed);
		if (Result > 0)
		{
			pStats->m_nRecvBytes.f_FetchAdd((umint)Result, NAtomic::gc_MemoryOrder_Relaxed);
			pStats->m_RecvSizeBuckets[fg_GetHighestBitSet((umint)Result)].f_FetchAdd(1, NAtomic::gc_MemoryOrder_Relaxed);
			if ((umint)Result < _DataLen)
				pStats->m_nRecvShort.f_FetchAdd(1, NAtomic::gc_MemoryOrder_Relaxed);
		}
		else if (Result == -1 && errno == EAGAIN)
			pStats->m_nRecvWouldBlock.f_FetchAdd(1, NAtomic::gc_MemoryOrder_Relaxed);
		else if (o_bEndOfStream)
			pStats->m_nRecvEndOfStream.f_FetchAdd(1, NAtomic::gc_MemoryOrder_Relaxed);
	}
#endif

	if (Result == -1)
	{
		if (errno == EAGAIN)
		{
			fg_RequestSocketReadiness(_pSocket, NSys::EIoLoopEvent::mc_Read);
			Result = 0;
		}
		else
			DMibErrorNet(NMib::NPlatform::fg_FormatErrno("recv (receive from socket)", errno));
	}
	else if (Result > 0 && (umint)Result < _DataLen)
		fg_RequestSocketReadiness(_pSocket, NSys::EIoLoopEvent::mc_Read);

	return Result;
}

umint CPOSIXSocketContext::f_Send(CPOSIXSocket *_pSocket, void const *_pData, umint _DataLen)
{
	int Flags = 0;
#ifdef DPlatformFamily_Linux
	Flags |= MSG_NOSIGNAL;
#endif
	int Result = send(_pSocket->m_FD, _pData, _DataLen, Flags);

#if DMibConfig_IoDebug_Enable
	fg_SocketIoStatsCountSend(_DataLen, Result > 0 ? (umint)Result : 0, Result == -1 && errno == EAGAIN);
#endif

	if (Result == -1)
	{
		if (errno == EAGAIN)
			Result = 0;
		else
			DMibErrorNet(NMib::NPlatform::fg_FormatErrno("send (send to socket)", errno));
	}

	if ((umint)Result < _DataLen)
		fg_RequestSocketReadiness(_pSocket, NSys::EIoLoopEvent::mc_Write);

	return Result;
}

umint CPOSIXSocketContext::f_SendVectored(CPOSIXSocket *_pSocket, NMib::NSys::CIoSpan const *_pSpans, umint _nSpans)
{
	iovec IoVectors[NSys::gc_IoLoopMaxSubmitSpans];
	umint nVectors = 0;
	umint nSubmittedBytes = 0;
	for (umint iSpan = 0; iSpan < _nSpans && nVectors < NSys::gc_IoLoopMaxSubmitSpans; ++iSpan)
	{
		if (!_pSpans[iSpan].m_nBytes)
			continue;

		IoVectors[nVectors].iov_base = (void *)_pSpans[iSpan].m_pData;
		IoVectors[nVectors].iov_len = _pSpans[iSpan].m_nBytes;
		nSubmittedBytes += _pSpans[iSpan].m_nBytes;
		++nVectors;
	}

	if (!nVectors)
		return 0;

	msghdr Header = {};
	Header.msg_iov = IoVectors;
	Header.msg_iovlen = (decltype(Header.msg_iovlen))nVectors;

	int Flags = 0;
#ifdef DPlatformFamily_Linux
	Flags |= MSG_NOSIGNAL;
#endif
	auto Result = sendmsg(_pSocket->m_FD, &Header, Flags);

#if DMibConfig_IoDebug_Enable
	fg_SocketIoStatsCountSend(nSubmittedBytes, Result > 0 ? (umint)Result : 0, Result == -1 && errno == EAGAIN);
#endif

	if (Result == -1)
	{
		if (errno == EAGAIN)
			Result = 0;
		else
			DMibErrorNet(NMib::NPlatform::fg_FormatErrno("sendmsg (send to socket)", errno));
	}

	// EAGAIN and a short send both prove the buffer filled; measured against what was actually
	// handed to sendmsg, since spans past the vector cap were never submitted
	if ((umint)Result < nSubmittedBytes)
		fg_RequestSocketReadiness(_pSocket, NSys::EIoLoopEvent::mc_Write);

	return Result;
}

umint CPOSIXSocketContext::f_SendDatagram(CPOSIXSocket *_pSocket, CPOSIXAddress const &_Address, void const *_pData, umint _DataLen)
{
	int Flags = 0;
#ifdef DPlatformFamily_Linux
	Flags |= MSG_NOSIGNAL;
#endif
	int Result = sendto(_pSocket->m_FD, _pData, _DataLen, Flags, (sockaddr const *)_Address.f_Get(), _Address.f_GetSockAddrLen());

	if (Result == -1)
	{
		if (errno == EAGAIN)
		{
			// EAGAIN only: a datagram result says nothing about queue occupancy short of it
			fg_RequestSocketReadiness(_pSocket, NSys::EIoLoopEvent::mc_Write);
			Result = 0;
		}
		else
			DMibErrorNet(NMib::NPlatform::fg_FormatErrno("send (send to socket)", errno));
	}

	return Result;
}

// _Address must be a constructed address of any type, as on master for every socket type. A default-constructed CNetAddress has no storage, so
// passing one is a caller error.
umint CPOSIXSocketContext::f_ReceiveDatagram(CPOSIXSocket *_pSocket, CPOSIXAddress &_Address, void *_pData, umint _DataLen)
{
	int Result;
	if (_pSocket->m_AddressType == ENetAddressType_Unix)
	{
		// The address must hold a complete CUnixAddress, which is larger than sockaddr_un. The kernel writes no path for an unnamed sender,
		// such as the peer of a socket pair, and does not terminate a path that fills sun_path. A Unix address holds at most
		// CUnixAddress::mc_MaxAddressLength characters, as for binding and connecting, so a sender path that fills sun_path is truncated.
		// On macOS, sun_len stays as the kernel reports it, as for peer addresses. It equals a parsed address only for senders that bind with
		// sizeof(sockaddr_un), as Malterlib does. Linux abstract addresses aren't supported, as for binding and connecting.
		CUnixAddress SenderAddress{};
		socklen_t Len = sizeof(SenderAddress.m_UnixAddress) - 1;
		Result = recvfrom(_pSocket->m_FD, _pData, _DataLen, 0, (sockaddr *)&SenderAddress.m_UnixAddress, &Len);
		if (Result != -1)
		{
			SenderAddress.m_UnixAddress.sun_family = AF_UNIX;
			_Address.f_Set(SenderAddress);
		}
	}
	else
	{
		socklen_t Len = _pSocket->m_BindAddressSize;
		Result = recvfrom(_pSocket->m_FD, _pData, _DataLen, 0, (sockaddr *)_Address.f_GetForWrite(_pSocket->m_AddressType, Len), &Len);
	}

	if (Result == -1)
	{
		if (errno == EAGAIN)
		{
			// EAGAIN only: a short datagram read is a truncated datagram, not an empty queue
			fg_RequestSocketReadiness(_pSocket, NSys::EIoLoopEvent::mc_Read);
			Result = 0;
		}
		else
			DMibErrorNet(NMib::NPlatform::fg_FormatErrno("recvfrom (receive from socket)", errno));
	}

	return Result;
}

// Sends to the peer of a connected datagram socket. Returns false on EAGAIN or ENOBUFS and throws CExceptionNet on other send errors.
// Only EAGAIN requests write readiness. On macOS, send can return ENOBUFS when a Unix datagram peer's receive buffer is full even though
// the socket remains writable.
bool CPOSIXSocketContext::f_SendDatagram(CPOSIXSocket *_pSocket, void const *_pData, umint _DataLen)
{
	int Flags = 0;
#ifdef DPlatformFamily_Linux
	Flags |= MSG_NOSIGNAL;
#endif
	ssize_t Result = send(_pSocket->m_FD, _pData, _DataLen, Flags);

	if (Result == -1)
	{
		int Error = errno;
		if (Error == EAGAIN)
		{
			fg_RequestSocketReadiness(_pSocket, NSys::EIoLoopEvent::mc_Write);
			return false;
		}

		if (Error != ENOBUFS)
			DMibErrorNet(NMib::NPlatform::fg_FormatErrno("send (send datagram to socket)", Error));

		return false;
	}

	return true;
}

// The socket must preserve message boundaries. This overload accepts a bound, unconnected datagram socket.
// Each call consumes at most one datagram and omits the sender address. On macOS, a call with _DataLen equal to zero can set m_bReceived
// even when the queue is empty.
// By default, if the datagram exceeds _DataLen, the receive discards the excess bytes and sets m_bTruncated.
// On macOS, SO_DONTTRUNC keeps those bytes queued and leaves m_bTruncated false.
// An empty datagram sets m_bReceived with m_nBytes equal to zero.
NMib::NNetwork::CDatagramReceiveResult CPOSIXSocketContext::f_ReceiveDatagram(CPOSIXSocket *_pSocket, void *_pData, umint _DataLen)
{
	iovec IoVector;
	IoVector.iov_base = _pData;
	IoVector.iov_len = _DataLen;

	msghdr Header = {};
	Header.msg_iov = &IoVector;
	Header.msg_iovlen = 1;

	NMib::NNetwork::CDatagramReceiveResult Result;

	ssize_t nReceived = recvmsg(_pSocket->m_FD, &Header, 0);
	if (nReceived == -1)
	{
		int Error = errno;
		if (Error != EAGAIN)
			DMibErrorNet(NMib::NPlatform::fg_FormatErrno("recvmsg (receive datagram from socket)", Error));

		fg_RequestSocketReadiness(_pSocket, NSys::EIoLoopEvent::mc_Read);
		return Result;
	}

	Result.m_nBytes = umint(nReceived);
	Result.m_bReceived = true;
	Result.m_bTruncated = (Header.msg_flags & MSG_TRUNC) != 0;

	return Result;
}

NMib::NStr::CStr CPOSIXSocketContext::f_GetCloseReason(CPOSIXSocket *_pSocket)
{
	int CloseReason = 0;
	bool bGracefulClose = false;

	{
		DMibLock(_pSocket->m_Lock);
		CloseReason = _pSocket->m_CloseError;
		bGracefulClose = _pSocket->m_bShutdownCalled && _pSocket->m_bNonErrorClose;
	}

	if (CloseReason == 0)
	{
		if (bGracefulClose)
			return "Connection gracefully disconnected";
		else
			return "End of file encountered";
	}

	return NMib::NPlatform::fg_FormatErrno("", CloseReason);
}

static ENetAddressType fg_AddressTypeOfDescriptor(int _FD)
{
	sockaddr_storage Address;
	socklen_t nAddress = sizeof(Address);
	NMib::NMemory::fg_MemClear(&Address, sizeof(Address));

	if (getsockname(_FD, (sockaddr *)&Address, &nAddress) != 0)
		return ENetAddressType_None;

	if (Address.ss_family == AF_UNIX)
		return ENetAddressType_Unix;
	if (Address.ss_family == AF_INET)
		return ENetAddressType_TCPv4;
	if (Address.ss_family == AF_INET6)
		return ENetAddressType_TCPv6;
	if (Address.ss_family == AF_VSOCK)
		return ENetAddressType_VSock;

	return ENetAddressType_None;
}

CPOSIXSocket *CPOSIXSocketContext::f_InheritHandle2(void *_pOSSocket, NMib::NFunction::TCFunctionMovable<void (NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange)
{
	return fp_InheritHandle(_pOSSocket, EPOSIXSocketMode_Connect, fg_Move(_fOnStateChange));
}

// This function takes ownership of a descriptor for a connectionless socket that preserves datagram boundaries, such as one end of a datagram
// socket pair. A SOCK_SEQPACKET socket reports its peer's close as an empty datagram, so it isn't supported.
// The state callback uses the same read and write events as a datagram listener.
// A pending socket error closes the socket, so the socket must not get asynchronous errors, as a connected UDP socket does when its peer refuses.
// The caller creates the descriptor close-on-exec, since setting the flag here would be too late for a fork on another thread.
CPOSIXSocket *CPOSIXSocketContext::f_InheritDatagramHandle(void *_pOSSocket, NMib::NFunction::TCFunctionMovable<void (NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange)
{
	return fp_InheritHandle(_pOSSocket, EPOSIXSocketMode_Datagram, fg_Move(_fOnStateChange));
}

auto CPOSIXSocketContext::fp_InheritHandle(void *_pOSSocket, EPOSIXSocketMode _Mode, NMib::NFunction::TCFunctionMovable<void (NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange)
	-> CPOSIXSocket *
{
	int FileDescriptor = int(aint(_pOSSocket));

	// Reads and writes must stay non-blocking even when another API supplies a blocking descriptor. Ownership transfers on entry, so close
	// the descriptor if making it non-blocking fails. Descriptors that share the open file description share O_NONBLOCK, so the caller
	// must not keep using a duplicate of the descriptor.
	{
		int Flags;
		if ((Flags = fcntl(FileDescriptor, F_GETFL)) == -1 || fcntl(FileDescriptor, F_SETFL, Flags | O_NONBLOCK) == -1)
		{
			int Error = errno;
			close(FileDescriptor);
			DMibErrorNet(NMib::NPlatform::fg_FormatErrno("fcntl (inherit set non blocking)", Error));
		}
	}

	auto *pSocket = fp_CreateSocket(FileDescriptor, _Mode, EPOSIXSocketEvent_Read | EPOSIXSocketEvent_Write, fg_Move(_fOnStateChange), true);

	// Query the inherited descriptor's family before applying TCP-only options.
	if (pSocket)
	{
		pSocket->m_AddressType = fg_AddressTypeOfDescriptor(FileDescriptor);

		// A receive that requests the sender address needs a buffer sized for the socket's address family, even if the socket has no bind address.
		if (_Mode == EPOSIXSocketMode_Datagram)
		{
			CPOSIXAddress Address;
			Address.f_GetForWrite(pSocket->m_AddressType, 0);
			pSocket->m_BindAddressSize = Address.f_GetSockAddrLen();
		}
	}

	return pSocket;
}

void *CPOSIXSocketContext::f_GiveUpForInherit(CPOSIXSocket *_pSocket)
{
	// Stop callbacks before removal; extract the descriptor only after no loop reference remains.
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

	int FileDescriptor = -1;
	{
		DMibLock(_pSocket->m_Lock);
		FileDescriptor = _pSocket->m_FD;
		_pSocket->m_FD = -1;
	}

	return (void *)(umint)FileDescriptor;
}

void CPOSIXSocketContext::f_GiveUpForInheritAsync(CPOSIXSocket *_pSocket, NMib::NFunction::TCFunctionMovable<void (void *_pSocketHandle)> &&_fOnHandle)
{
	// Consume the platform socket now; hand out the descriptor only after removal acknowledgement makes reuse safe.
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
					int FileDescriptor = -1;
					{
						DMibLock(_pSocket->m_Lock);
						FileDescriptor = _pSocket->m_FD;
						_pSocket->m_FD = -1;
					}

					fp_DestroySocket(_pSocket);
					fOnHandle((void *)(umint)FileDescriptor);
				}
			)
		;

		return;
	}

	// Never registered: no loop to defer to, so the descriptor is produced on the calling thread

	int FileDescriptor = -1;
	{
		DMibLock(_pSocket->m_Lock);
		FileDescriptor = _pSocket->m_FD;
		_pSocket->m_FD = -1;
	}

	fp_DestroySocket(_pSocket);
	_fOnHandle((void *)(umint)FileDescriptor);
}

void *CPOSIXSocketContext::f_GetOSSocket(CPOSIXSocket *_pSocket)
{
	return (void *)(umint)_pSocket->m_FD;
}

CPOSIXAddress *CPOSIXSocketContext::f_GetPeerAddress(CPOSIXSocket *_pSocket)
{
	sockaddr_storage PeerAddr;

	socklen_t nAddrBytes = sizeof(PeerAddr);

	int Ret = getpeername(_pSocket->m_FD, (struct sockaddr *)&PeerAddr, &nAddrBytes);

	if (Ret != 0)
	{
		int Error = errno;
		DMibErrorNet(NMib::NPlatform::fg_FormatErrno("getpeername (get peer address)", Error));
	}

	if (PeerAddr.ss_family == AF_INET)
	{
		NStorage::TCUniquePointer<CPOSIXAddress> pAddress = fg_Construct(*(sockaddr_in const *)&PeerAddr);
		return pAddress.f_Detach();
	}
	else if (PeerAddr.ss_family == AF_INET6)
	{
		NStorage::TCUniquePointer<CPOSIXAddress> pAddress = fg_Construct(*(sockaddr_in6 const *)&PeerAddr);
		return pAddress.f_Detach();
	}
	else if (PeerAddr.ss_family == AF_UNIX)
	{
		auto UnixAddress = *(sockaddr_un const *)&PeerAddr;
		if (nAddrBytes <= sizeof(UnixAddress.sun_family))
			UnixAddress.sun_path[0] = 0;
		// The path connected to names the listener, whatever spelling it bound; the listener's path names a client without a name
		// of its own. An inherited socket only has its descriptor, so it reports the listener's staged path
		if (!_pSocket->m_PeerUnixFilePath.f_IsEmpty() && (_pSocket->m_bPeerIsUnixListener || UnixAddress.sun_path[0] == 0))
		{
			CUnixAddress Address;
			Address.m_UnixAddress.sun_family = AF_UNIX;
#if !defined(DPlatformFamily_Linux)
			Address.m_UnixAddress.sun_len = sizeof(Address.m_UnixAddress);
#endif
			fg_StrCopy(Address.m_UnixAddress.sun_path, _pSocket->m_PeerUnixFilePath, CUnixAddress::mc_MaxAddressLength + 1);

			NStorage::TCUniquePointer<CPOSIXAddress> pAddress = fg_Construct(Address);
			return pAddress.f_Detach();
		}

		CUnixAddress Address;
		Address.m_UnixAddress = UnixAddress;
		NStorage::TCUniquePointer<CPOSIXAddress> pAddress = fg_Construct(Address);
		return pAddress.f_Detach();
	}
	else if (PeerAddr.ss_family == AF_VSOCK)
		return CPOSIXAddress::fs_FromNative(&PeerAddr, nAddrBytes).f_Detach();
	else
		return nullptr;
}

bool CPOSIXSocketContext::f_GetProcessIdentity(CPOSIXSocket *_pSocket, NMib::NSys::NNetwork::CProcessIdentity &o_LocalIdentity, NMib::NSys::NNetwork::CProcessIdentity &o_PeerIdentity)
{
	o_LocalIdentity = {};
	o_PeerIdentity = {};

	sockaddr_storage PeerAddr;
	socklen_t nAddrBytes = sizeof(PeerAddr);

	if (getpeername(_pSocket->m_FD, (struct sockaddr *)&PeerAddr, &nAddrBytes) != 0)
		return false;

	if (PeerAddr.ss_family != AF_UNIX)
		return false;

	pid_t LocalPID = getpid();
	pid_t PeerPID = 0;

#if defined(DPlatformFamily_Linux)
	// SO_PEERCRED identifies the process that called listen/connect. A transferred listener therefore cannot
	// authenticate as its accepting process; such topologies require TLS.
	struct ucred Credentials;
	socklen_t nCredentialBytes = sizeof(Credentials);

	if (getsockopt(_pSocket->m_FD, SOL_SOCKET, SO_PEERCRED, &Credentials, &nCredentialBytes) != 0)
		return false;

	if (nCredentialBytes != sizeof(Credentials))
		return false;

	PeerPID = Credentials.pid;
#else
	pid_t PeerPIDValue = 0;
	socklen_t nPeerPIDBytes = sizeof(PeerPIDValue);

	if (getsockopt(_pSocket->m_FD, SOL_LOCAL, LOCAL_PEERPID, &PeerPIDValue, &nPeerPIDBytes) != 0)
		return false;

	if (nPeerPIDBytes != sizeof(PeerPIDValue))
		return false;

	PeerPID = PeerPIDValue;
#endif

	if (LocalPID <= 0)
		return false;

#if defined(DPlatformFamily_Linux)
	// pidfs identifies the pinned process across namespaces and PID reuse. Older pidfds require a same-namespace PID.
	// Without SO_PEERPIDFD, numeric identity retains a namespace ambiguity; failure after capability detection must not downgrade.
	int PeerPidFD = -1;
	socklen_t nPeerPidFDBytes = sizeof(PeerPidFD);
	if (getsockopt(_pSocket->m_FD, SOL_SOCKET, SO_PEERPIDFD, &PeerPidFD, &nPeerPidFDBytes) != 0)
	{
		if (errno != ENOPROTOOPT)
			return false;

		if (PeerPID <= 0)
			return false;
	}
	else
	{
		if (PeerPidFD < 0)
			return false;

		// Keep both pidfds until close: 32-bit kernels can recycle pidfs inodes after their last reference closes.
		if (_pSocket->m_PeerPidFD != -1)
			close(_pSocket->m_PeerPidFD);
		_pSocket->m_PeerPidFD = PeerPidFD;

		uint64 PeerDevice = 0;
		uint64 PeerInode = 0;
		if (fg_GetPidFSIdentity(PeerPidFD, PeerDevice, PeerInode))
		{
			int LocalPidFD = int(syscall(SYS_pidfd_open, LocalPID, 0));
			if (LocalPidFD < 0)
				return false;

			if (_pSocket->m_LocalPidFD != -1)
				close(_pSocket->m_LocalPidFD);
			_pSocket->m_LocalPidFD = LocalPidFD;

			uint64 LocalDevice = 0;
			uint64 LocalInode = 0;
			if (!fg_GetPidFSIdentity(LocalPidFD, LocalDevice, LocalInode))
				return false;

			o_LocalIdentity.m_PidFSDevice = LocalDevice;
			o_LocalIdentity.m_PidFSInode = LocalInode;
			o_PeerIdentity.m_PidFSDevice = PeerDevice;
			o_PeerIdentity.m_PidFSInode = PeerInode;
		}
		else
		{
			pid_t SameNamespacePeerPID = 0;
			if (!fg_GetPeerSameNamespacePid(PeerPidFD, SameNamespacePeerPID))
				return false;

			PeerPID = SameNamespacePeerPID;
		}
	}
#else
	if (PeerPID <= 0)
		return false;
#endif

	o_LocalIdentity.m_ProcessID = uint64(LocalPID);
	o_PeerIdentity.m_ProcessID = PeerPID > 0 ? uint64(PeerPID) : 0;

	return true;
}

uint32 CPOSIXSocketContext::f_GetListenPort(CPOSIXSocket *_pSocket)
{
	sockaddr_storage PeerAddr;

	socklen_t nAddrBytes = sizeof(PeerAddr);

	int Ret = getsockname(_pSocket->m_FD, (struct sockaddr *)&PeerAddr, &nAddrBytes);

	if (Ret != 0)
	{
		int Error = errno;
		DMibErrorNet(NMib::NPlatform::fg_FormatErrno("Could not get socket address", Error));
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
	else if (PeerAddr.ss_family == AF_VSOCK)
		return ((sockaddr_vm const *)&PeerAddr)->svm_port;
	else
		return 0;
}

auto CPOSIXSocketContext::fp_CreateSocket
	(
		int _FD
		, EPOSIXSocketMode _Mode
		, EPOSIXSocketEvent _Events
		, NMib::NFunction::TCFunctionMovable<void (NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange
		, bool _bFromInherit
	)
	-> CPOSIXSocket *
{
#ifdef DPlatformFamily_macOS
	{
		// Disable sigpipe from being sent to program. We handle this in exceptions
		int NoSigPipe = 1;
		setsockopt(_FD, SOL_SOCKET, SO_NOSIGPIPE, (void *)&NoSigPipe, sizeof(int));
	}
#endif

	NMib::NStorage::TCUniquePointer<CPOSIXSocket> pNewSocket = fg_Construct(_FD, _Mode, _Events, fg_Move(_fOnStateChange));
	pNewSocket->m_pIo = mp_pIo;

	if (_bFromInherit)
		pNewSocket->m_bInitialWriteNotification = false;

	NMib::NNetwork::ENetTCPState StateAdded = NMib::NNetwork::ENetTCPState_Read | NMib::NNetwork::ENetTCPState_Write; // Kickstart

	if (_Mode == EPOSIXSocketMode_Connect)
		StateAdded |= NMib::NNetwork::ENetTCPState_Connected;
	else if (_Mode == EPOSIXSocketMode_Connecting)
		pNewSocket->m_bInitialWriteNotification = false;

	pNewSocket->m_StateAtomic.f_FetchOr(StateAdded);

	return pNewSocket.f_Detach();
}
