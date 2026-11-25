// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include <Mib/Core/Core>
#include <Mib/Core/PlatformSpecific/PosixErrNo>
#include <Mib/Core/PlatformSpecific/PosixFork>

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <net/route.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <fcntl.h>
#include <stddef.h>
#include <unistd.h>

namespace
{
	NMib::NNetwork::CNetAddressIPv4 fg_ToAddress(sockaddr const *_pAddress)
	{
		uint8 const *pBytes = (uint8 const *)&((sockaddr_in const *)_pAddress)->sin_addr.s_addr;
		return NMib::NNetwork::CNetAddressIPv4(pBytes[0], pBytes[1], pBytes[2], pBytes[3]);
	}
}

// Each IPv4 address gets a separate entry. If getifaddrs omits the mask, use /32 so only the address itself matches.
NMib::NContainer::TCVector<NMib::NNetwork::CNetInterfaceAddressIPv4> NMib::NSys::NNetwork::fg_GetInterfaceAddressesIPv4()
{
	ifaddrs *pAddresses = nullptr;
	if (getifaddrs(&pAddresses) != 0)
		DMibErrorNet(NMib::NPlatform::fg_FormatErrno("getifaddrs while listing IPv4 interface addresses", errno));

	auto FreeAddresses = g_OnScopeExit / [pAddresses]
		{
			freeifaddrs(pAddresses);
		}
	;

	NContainer::TCVector<NMib::NNetwork::CNetInterfaceAddressIPv4> Addresses;
	for (ifaddrs *pAddress = pAddresses; pAddress; pAddress = pAddress->ifa_next)
	{
		if (!pAddress->ifa_addr || pAddress->ifa_addr->sa_family != AF_INET)
			continue;

		auto &Address = Addresses.f_Insert();
		Address.m_InterfaceName = pAddress->ifa_name;
		Address.m_Address = fg_ToAddress(pAddress->ifa_addr);
		if (pAddress->ifa_netmask)
			Address.m_Mask = fg_ToAddress(pAddress->ifa_netmask);
		else
			Address.m_Mask = NMib::NNetwork::CNetAddressIPv4(255, 255, 255, 255);

		// On broadcast interfaces, ifa_dstaddr can name the broadcast address.
		if ((pAddress->ifa_flags & IFF_POINTOPOINT) && pAddress->ifa_dstaddr && pAddress->ifa_dstaddr->sa_family == AF_INET)
		{
			Address.m_PeerAddress = fg_ToAddress(pAddress->ifa_dstaddr);
			Address.m_bPointToPoint = true;
		}
	}

	return Addresses;
}

// The caller owns the non-blocking routing socket and can use fg_IsInterfaceAddressChange to recognize IPv4 address changes.
// Refresh the address list periodically even without a notification. A full socket can drop messages, and a change that leaves
// the network route in place may produce no message. Failure to open or configure the socket raises CExceptionNet.
void *NMib::NSys::NNetwork::fg_OpenInterfaceAddressChangesIPv4()
{
	int File;
	{
		// Hold the fork lock across socket and fcntl so a process launched under the same lock cannot inherit the descriptor across exec.
		DMibLock(NMib::NPlatform::fg_ForkLock());

		File = socket(PF_ROUTE, SOCK_RAW, AF_INET);
		if (File == -1)
			DMibErrorNet(NMib::NPlatform::fg_FormatErrno("socket while opening the IPv4 routing socket for address notifications", errno));

		if (fcntl(File, F_SETFD, FD_CLOEXEC) == -1)
		{
			int Error = errno;
			close(File);
			DMibErrorNet(NMib::NPlatform::fg_FormatErrno("fcntl while setting close-on-exec on the routing socket", Error));
		}
	}

	int Flags = fcntl(File, F_GETFL);
	if (Flags == -1 || fcntl(File, F_SETFL, Flags | O_NONBLOCK) == -1)
	{
		int Error = errno;
		close(File);
		DMibErrorNet(NMib::NPlatform::fg_FormatErrno("fcntl while making the routing socket non-blocking", Error));
	}

	return (void *)umint(File);
}

// Pass a routing message from fg_OpenInterfaceAddressChangesIPv4. This check reads only the message type.
bool NMib::NSys::NNetwork::fg_IsInterfaceAddressChange(void const *_pMessage, umint _nBytes)
{
	if (_nBytes <= offsetof(rt_msghdr, rtm_type))
		return false;

	uint8 Type = ((uint8 const *)_pMessage)[offsetof(rt_msghdr, rtm_type)];
	return Type == RTM_NEWADDR || Type == RTM_DELADDR;
}
