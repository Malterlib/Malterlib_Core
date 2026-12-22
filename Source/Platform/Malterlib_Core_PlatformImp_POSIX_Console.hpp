// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

using namespace NMib;

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <dlfcn.h>
#include <sys/types.h>
#include <time.h>
#include <sys/resource.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/mman.h>
#include <signal.h>
#include <pwd.h>
#include <grp.h>
#include <uuid/uuid.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <utmpx.h>

#ifdef DPlatformFamily_macOS
#	include <sys/sysctl.h>
#elif defined(DPlatformFamily_Linux)
#	include <paths.h>
#	include <sys/sysmacros.h>
#endif

#include <sys/param.h>

#include "Malterlib_Core_PlatformImp_POSIX.h"

// *************************************************************************************************************************
// POSIX Console & DebugOut Implementation
// *************************************************************************************************************************

void NSys::fg_ConsoleErrorOutputFlush()
{
	fsync(2);
}

void NSys::fg_ConsoleOutputFlush()
{
	fsync(1);
}

void NSys::fg_ConsoleOutputRaw(NMib::NStr::CStrNonTracked const &_Str)
{
	fg_ConsoleOutput(_Str);
}

void fg_WriteStringToPipe(int _Handle, ch8 const *_pStr, umint _Len)
{
	if (!_Len)
		return;
	while (_Len)
	{
		auto Written = write(_Handle, _pStr, _Len);
		if (Written < 0)
		{
			int ErrNo = errno;
			if (ErrNo == EAGAIN || ErrNo == EWOULDBLOCK)
			{
				pollfd ToPoll[1] = {0};
				int nPoll = 0;
				ToPoll[nPoll].fd = _Handle;
				ToPoll[nPoll].events = POLLWRNORM | POLLOUT;
				ToPoll[nPoll].revents = 0;
				++nPoll;

				int PollReturn = poll(ToPoll, nPoll, -1);
				if (PollReturn == -1)
					break;
				continue;
			}
			break;
		}
		else
		{
			_Len -= Written;
			_pStr += Written;
		}
	}
}

bool NSys::fg_ConsoleInputIsTerminal()
{
	return isatty(0) != 0;
}

namespace
{
#ifndef DPlatformFamily_Linux
	constinit NThread::CLowLevelLockAggregate g_LoginRecordsLock = {DAggregateInit};
#endif

	// The controlling terminal can still identify the login when all three standard streams are redirected.
	bool fg_GetControllingTerminalDevice(dev_t &o_Device)
	{
#if defined(DPlatformFamily_macOS)
		int Mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, getpid()};
		kinfo_proc Info{};
		size_t Size = sizeof(Info);

		if (sysctl(Mib, 4, &Info, &Size, nullptr, 0) != 0 || Size == 0 || Info.kp_eproc.e_tdev == NODEV)
			return false;

		o_Device = Info.kp_eproc.e_tdev;

		return true;
#elif defined(DPlatformFamily_Linux)
		int TerminalFile = open("/dev/tty", O_RDONLY | O_NOCTTY | O_CLOEXEC | O_NONBLOCK);
		if (TerminalFile < 0)
			return false;

		unsigned int EncodedDevice = 0;
		bool bSuccess = ioctl(TerminalFile, TIOCGDEV, &EncodedDevice) == 0;
		close(TerminalFile);

		if (!bSuccess)
			return false;

		// TIOCGDEV splits the minor number across bits 0 through 7 and 20 through 31.
		o_Device = makedev((EncodedDevice >> 8) & 0xfff, (EncodedDevice & 0xff) | ((EncodedDevice >> 12) & 0xfff00));

		return true;
#else
		return false;
#endif
	}

	bool fg_ParseDigits(ch8 const * &o_pParse)
	{
		ch8 const *pStart = o_pParse;
		while (*o_pParse >= '0' && *o_pParse <= '9')
			++o_pParse;

		return o_pParse != pStart;
	}

	// The utmpx host field can name a local display, terminal or multiplexer pane in place of a remote host.
	bool fg_IsLocalDisplay(NStr::CStrNonTracked const &_Host)
	{
		// XQuartz records a socket path. A tmux pane identifies the server and pane but says nothing about attached clients.
		if (_Host.f_IsEmpty() || _Host.f_StartsWith("/") || _Host.f_StartsWith("tmux("))
			return true;

		// X11 local transports can include a host name. Some terminals also omit the display number.
		if (_Host == "unix" || _Host.f_StartsWith("unix/") || _Host.f_StartsWith("local/"))
			return true;

		if (_Host.f_StartsWith("unix:/"))
			return true;

		// Both GDM and detached GNU Screen sessions can record "local".
		if (_Host == "local")
			return true;

		// GDM can record a virtual console name. If /dev/tty2 is a character device, a remote host named "tty2"
		// also counts as local, even on a different terminal.
		if (_Host.f_StartsWith("tty"))
		{
			ch8 const *pParse = _Host.f_GetStr() + 3;
			if (fg_ParseDigits(pParse) && !*pParse)
			{
				NStr::CStrNonTracked DevicePath = "/dev/";
				DevicePath += _Host;

				struct stat DeviceStat;
				if (stat(DevicePath.f_GetStr(), &DeviceStat) == 0 && S_ISCHR(DeviceStat.st_mode))
					return true;
			}
		}

		// A single leading colon introduces a local display or terminal. Keep IPv6 addresses such as "::1" remote.
		if (_Host.f_StartsWith(":"))
			return _Host.f_GetLen() > 1 && !_Host.f_StartsWith("::");

		auto fMatchesNumbered = [&](ch8 const *_pPrefix, bool _bAllowScreenNumber)
			{
				if (!_Host.f_StartsWith(_pPrefix))
					return false;

				ch8 const *pParse = _Host.f_GetStr() + NStr::fg_StrLen(_pPrefix);
				if (!fg_ParseDigits(pParse))
					return false;

				if (_bAllowScreenNumber && *pParse == '.')
				{
					++pParse;
					if (!fg_ParseDigits(pParse))
						return false;
				}

				return !*pParse;
			}
		;

		return fMatchesNumbered("wayland-", false) || fMatchesNumbered("unix:", true);
	}

	// GNU Screen can rewrite the host field on reattach. Use the host or terminal recorded before ":S.<window>".
	// Screen 5 can preserve nested window suffixes.
	// Screen 4 can shorten a host to its first label, so "local.example" can be indistinguishable from "local".
	// For "::1" it can leave just ":" before the suffix, which must still count as remote.
	bool fg_IsLocalDisplayHost(NStr::CStrNonTracked const &_Host)
	{
		constexpr ch8 const c_ScreenWindowSeparator[] = ":S.";
		aint iScreenWindow = _Host.f_FindReverse(c_ScreenWindowSeparator);
		if (iScreenWindow < 0)
			return fg_IsLocalDisplay(_Host);

		ch8 const *pParse = _Host.f_GetStr() + iScreenWindow + sizeof(c_ScreenWindowSeparator) - 1;
		if (!fg_ParseDigits(pParse) || *pParse)
			return fg_IsLocalDisplay(_Host);

		NStr::CStrNonTracked OpenedFrom = _Host.f_Left(iScreenWindow);

		return fg_IsLocalDisplayHost(OpenedFrom);
	}

	enum class ELoginRecordMatch
	{
		mc_OtherTerminal
		, mc_Local
		, mc_Remote
	};

	ELoginRecordMatch fg_MatchLoginRecord(utmpx const &_Entry, dev_t _TerminalDevice)
	{
		if (_Entry.ut_type != USER_PROCESS)
			return ELoginRecordMatch::mc_OtherTerminal;

		// ut_line can be absolute or relative to /dev. Match the device so aliases refer to the same terminal.
		NStr::CStrNonTracked LinePath;
		if (_Entry.ut_line[0] != '/')
			LinePath = "/dev/";
		LinePath.f_AddStr(_Entry.ut_line, NStr::fg_StrLen(_Entry.ut_line, sizeof(_Entry.ut_line)));

		struct stat LineStat;
		if (stat(LinePath.f_GetStr(), &LineStat) != 0 || !S_ISCHR(LineStat.st_mode) || LineStat.st_rdev != _TerminalDevice)
			return ELoginRecordMatch::mc_OtherTerminal;

		NStr::CStrNonTracked Host;
		Host.f_AddStr(_Entry.ut_host, NStr::fg_StrLen(_Entry.ut_host, sizeof(_Entry.ut_host)));

		if (fg_IsLocalDisplayHost(Host))
			return ELoginRecordMatch::mc_Local;

		return ELoginRecordMatch::mc_Remote;
	}

#ifdef DPlatformFamily_Linux
	// Retry interrupted reads (EINTR). EOF or any other read error ends the scan. Only complete records are used.
	bool fg_ReadLoginRecord(int _File, off_t _Offset, utmpx &o_Entry)
	{
		umint nRead = 0;
		while (nRead < sizeof(o_Entry))
		{
			ssize_t Result = pread(_File, reinterpret_cast<uint8 *>(&o_Entry) + nRead, sizeof(o_Entry) - nRead, _Offset + off_t(nRead));
			if (Result < 0 && errno == EINTR)
				continue;

			if (Result <= 0)
				return false;

			nRead += umint(Result);
		}

		return true;
	}

	// Read utmp directly because glibc's utmpx reader shares a scan position and uses a process-wide SIGALRM for locking.
	// The shared open file description lock is advisory. It conflicts with write locks but allows unlocked writes.
	// A process lock could be released by another thread closing the file. Kernels before Linux 3.15 lack OFD locks, so the scan is skipped.
	bool fg_ReadLoginRecords(NContainer::TCVector<utmpx> &o_Records)
	{
		timespec Start = {};
		bool bClockValid = clock_gettime(CLOCK_MONOTONIC, &Start) == 0;

		auto fSecondsLeft = [&]() -> fp64
			{
				timespec Now = {};
				if (!bClockValid || clock_gettime(CLOCK_MONOTONIC, &Now) != 0)
					return fp64(0.0);

				return fp64(1.0) - (fp64(Now.tv_sec - Start.tv_sec) + fp64(Now.tv_nsec - Start.tv_nsec) / fp64(1'000'000'000.0));
			}
		;

		// O_NONBLOCK keeps a FIFO at the utmp path from blocking the open before we can check the file type.
		int File = open(_PATH_UTMP, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
		if (File < 0)
			return false;

		auto CloseFile = g_OnScopeExit / [&]
			{
				close(File);
			}
		;

		struct stat FileStat;
		if (fstat(File, &FileStat) != 0 || !S_ISREG(FileStat.st_mode))
			return false;

		// With 64-bit file offsets, Malterlib's fcntl64 wrapper expects a flock64 argument.
		struct flock64 Lock = {};
		Lock.l_type = F_RDLCK;
		Lock.l_whence = SEEK_SET;

		// Check the one-second deadline only after a failed attempt. A retry can still succeed after the deadline.
		while (fcntl(File, F_OFD_SETLK, &Lock) != 0)
		{
			int Error = errno;
			if (Error != EAGAIN && Error != EACCES && Error != EINTR)
				return false;

			fp64 SecondsLeft = fSecondsLeft();
			if (SecondsLeft <= fp64(0.0))
				return false;

			NSys::fg_Thread_Sleep(fp32(fg_Min(SecondsLeft, fp64(0.01))));
		}

		// A child forked during the scan can keep the open file description alive after close.
		auto Unlock = g_OnScopeExit / [&]
			{
				Lock.l_type = F_UNLCK;
				fcntl(File, F_OFD_SETLK, &Lock);
			}
		;

		utmpx Entry;
		for (off_t Offset = 0; fg_ReadLoginRecord(File, Offset, Entry); Offset += sizeof(Entry))
		{
			if (Entry.ut_type == USER_PROCESS)
				o_Records.f_Insert(Entry);
		}

		return true;
	}
#endif
}

// Return true if the first login record for the controlling terminal has a host field we do not recognize as local.
// Return false if the terminal or record is unavailable. The record can survive sudo clearing the SSH environment,
// but a multiplexer can hide a remote login or change the record when a client attaches.
// On macOS this rewinds and ends the process-wide scan of the selected utmpx database. The lock serializes calls
// here only. Other utmpx users can still advance the scan or overwrite the shared record buffer.
bool NSys::fg_ConsoleTerminalLoginIsRemote()
{
	dev_t TerminalDevice;
	if (!fg_GetControllingTerminalDevice(TerminalDevice))
		return false;

#ifdef DPlatformFamily_Linux
	// Release the utmp lock before looking up terminal devices on disk.
	NContainer::TCVector<utmpx> Records;
	if (!fg_ReadLoginRecords(Records))
		return false;

	for (utmpx const &Entry : Records)
	{
		ELoginRecordMatch Match = fg_MatchLoginRecord(Entry, TerminalDevice);
		if (Match != ELoginRecordMatch::mc_OtherTerminal)
			return Match == ELoginRecordMatch::mc_Remote;
	}
#else
	DMibLock(g_LoginRecordsLock);

	setutxent();
	auto CloseLoginRecords = g_OnScopeExit / []
		{
			endutxent();
		}
	;

	while (utmpx const *pEntry = getutxent())
	{
		// Copy the shared buffer before making any more utmpx calls.
		utmpx Entry = *pEntry;

		ELoginRecordMatch Match = fg_MatchLoginRecord(Entry, TerminalDevice);
		if (Match != ELoginRecordMatch::mc_OtherTerminal)
			return Match == ELoginRecordMatch::mc_Remote;
	}
#endif

	return false;
}

void NSys::fg_ConsoleOutput(ch8 const *_pStr, umint _Len)
{
	fg_WriteStringToPipe(1, _pStr, _Len);
}

void NSys::fg_ConsoleOutput(NMib::NStr::CStrSpan const &_Str)
{
	fg_WriteStringToPipe(1, _Str.f_GetStr(), _Str.f_GetLen());
}

void NSys::fg_ConsoleOutput(NMib::NStr::CStrNonTracked const &_Str)
{
	fg_WriteStringToPipe(1, _Str.f_GetStr(), _Str.f_GetLen());
}

void NSys::fg_ConsoleOutput(NMib::NStr::CStrIO const &_Str)
{
	fg_WriteStringToPipe(1, _Str.f_GetStr(), _Str.f_GetLen());
}

void NSys::fg_ConsoleOutputBinary(NMib::NContainer::CIOByteVector const &_Buffer)
{
	fg_WriteStringToPipe(1, (ch8 const *)_Buffer.f_GetArray(), _Buffer.f_GetLen());
}

void NSys::fg_ConsoleErrorOutputBinary(NMib::NContainer::CIOByteVector const &_Buffer)
{
	fg_WriteStringToPipe(2, (ch8 const *)_Buffer.f_GetArray(), _Buffer.f_GetLen());
}

NSys::CConsoleProperties NSys::fg_GetConsoleProperties()
{
	NSys::CConsoleProperties Return;
	winsize WindowSize;

	if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &WindowSize))
		return Return;

	Return.m_Width = WindowSize.ws_col;
	Return.m_Height = WindowSize.ws_row;

	// Detached or not-yet-sized pseudo terminals can report zero cell dimensions
	if (Return.m_Width && Return.m_Height)
	{
		Return.m_GlyphWidth = uint32(WindowSize.ws_xpixel) / Return.m_Width;
		Return.m_GlyphHeight = uint32(WindowSize.ws_ypixel) / Return.m_Height;
	}

	return Return;
}

void NSys::fg_ConsoleErrorOutput(NMib::NStr::CStrSpan const &_Str)
{
	fg_WriteStringToPipe(2, _Str.f_GetStr(), _Str.f_GetLen());
}

void NSys::fg_ConsoleErrorOutput(NMib::NStr::CStrIO const &_Str)
{
	fg_WriteStringToPipe(2, _Str.f_GetStr(), _Str.f_GetLen());
}

void NSys::fg_ConsoleErrorOutput(NMib::NStr::CStrNonTracked const &_Str)
{
	fg_WriteStringToPipe(2, _Str.f_GetStr(), _Str.f_GetLen());
}

void NSys::fg_DebugOutput(ch8 const *_pToOutput)
{
	if (g_bCreatedSystem && g_bCreatingSystemDone && fg_GetSys_POSIX()->f_GetMalterlibDisableStdErrLog())
		return;

	fg_WriteStringToPipe(2, _pToOutput, fg_StrLen(_pToOutput));
}

void NSys::fg_DebugOutput(ch16 const *_pToOutput)
{
	if (g_bCreatedSystem && g_bCreatingSystemDone && fg_GetSys_POSIX()->f_GetMalterlibDisableStdErrLog())
		return;

	CStrNonTracked Output = CWStrNonTracked(_pToOutput);
	fg_WriteStringToPipe(2, Output.f_GetStr(), Output.f_GetLen());
}

void NSys::fg_DebugOutput(ch32 const *_pToOutput)
{
	if (g_bCreatedSystem && g_bCreatingSystemDone && fg_GetSys_POSIX()->f_GetMalterlibDisableStdErrLog())
		return;

	CStrNonTracked Output = CUStrNonTracked(_pToOutput);
	fg_WriteStringToPipe(2, Output.f_GetStr(), Output.f_GetLen());
}

void NSys::fg_DebugOutput(NMib::NStr::CStrNonTracked const &_Output)
{
	if (g_bCreatedSystem && g_bCreatingSystemDone && fg_GetSys_POSIX()->f_GetMalterlibDisableStdErrLog())
		return;

	fg_WriteStringToPipe(2, _Output.f_GetStr(), _Output.f_GetLen());
}

void NSys::fg_DebugOutput(NMib::NStr::CWStrNonTracked const &_Output)
{
	if (g_bCreatedSystem && g_bCreatingSystemDone && fg_GetSys_POSIX()->f_GetMalterlibDisableStdErrLog())
		return;

	CStrNonTracked Output = _Output;
	fg_WriteStringToPipe(2, Output.f_GetStr(), Output.f_GetLen());
}

void NSys::fg_DebugOutput(NMib::NStr::CUStrNonTracked const &_Output)
{
	if (g_bCreatedSystem && g_bCreatingSystemDone && fg_GetSys_POSIX()->f_GetMalterlibDisableStdErrLog())
		return;

	CStrNonTracked Output = _Output;
	fg_WriteStringToPipe(2, Output.f_GetStr(), Output.f_GetLen());
}

