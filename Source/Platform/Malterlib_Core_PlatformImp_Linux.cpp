// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#define _LIBCPP_ENABLE_CXX17_REMOVED_UNEXPECTED_FUNCTIONS // NOLINT(malterlib-macro-naming)

#include <Mib/Core/Core>

#include <Mib/Core/DynamicLibrary>
#include <Mib/Desktop/DBus>
#include <Mib/Desktop/DesktopFile>
#include <Mib/Cryptography/UUID>
#include <Mib/String/AnsiConversion>

#include "Malterlib_Core_PlatformImp_Linux.h"
#include "Malterlib_Core_PlatformImp_Linux_FileNotification.h"
#include "Malterlib_Core_PlatformImp_Linux_SecurePassword.h"

#define DMibAllowCodeStandardViolations 1

#include <Mib/Concurrency/ThreadSafeQueue>
#include <Mib/Core/PlatformSpecific/PosixUser>

#include <malloc.h>
#include <unwind.h>
#include <linux/futex.h>
#include <unistd.h>
#include <sys/types.h>
#include <spawn.h>
#include <glob.h>
#include <sys/syscall.h>
#include <cstdlib>
#include <exception>
#include <utility>

using namespace NMib;
using namespace NMib::NStr;
using namespace NMib::NTime;
using namespace NMib::NMemory;
using namespace NMib::NContainer;

namespace NLocal
{
	int (*g_fPipe2)(int _PipeDescriptors[2], int _Flags) __THROW __wur = nullptr;
	int (*g_fAccept4)(int _FileDescriptor, __SOCKADDR_ARG _pAddress, socklen_t * __restrict _pAddressLength, int _Flags) = nullptr;
	int (*g_fInotifyInit1)(int _Flags) __THROW = nullptr;
	int (*g_fInotifyInit)(void) __THROW = nullptr;
	int (*g_fInotifyAddWatch)(int _FileDescriptor, char const *_pName, uint32_t _Mask) __THROW = nullptr;
	int (*g_fInotifyRmWatch)(int _FileDescriptor, int _WatchDescriptor) __THROW = nullptr;
	int (*g_fPThreadSetnameNP)(pthread_t _TargetThread, __const char *_pName) = nullptr;
#if defined(DMibConfig_LinuxPThreadMonitoring) && !defined(DMibDynamicLibrary)
	int (*g_fPThreadCreate)(pthread_t * __restrict _pThread, pthread_attr_t const * __restrict _pAttributes, void *(*_fStart)(void *_pArgument), void * __restrict _pArgument) = nullptr;
#endif
	void *(*g_fMemcpy)(void * __restrict _pDestination, __const void * __restrict _pSource, __SIZE_TYPE__ _nBytes) = &memmove;
	int (*g_fUtimensat)(int _DirectoryFileDescriptor, char const *_pPath, struct timespec const _Times[2], int _Flags) = nullptr;
	int (*g_fFutimens)(int _FileDescriptor, struct timespec const _Times[2]) = nullptr;

	int (*g_fPosixSpawnFileActionsAddchdirNP)(posix_spawn_file_actions_t * __restrict _pFileActions, char const * __restrict _pPath) = nullptr;

	void *(*g_fRealVersionedMemcpyNew)(void * __restrict _pDestination, __const void * __restrict _pSource, __SIZE_TYPE__ _nBytes) = nullptr;

	pfp64 (*g_fRealVersionedExpNew)(pfp64 _Value) = nullptr;
	pfp64 (*g_fRealVersionedExp2New)(pfp64 _Value) = nullptr;
	pfp64 (*g_fRealVersionedLogNew)(pfp64 _Value) = nullptr;
	pfp64 (*g_fRealVersionedLog2New)(pfp64 _Value) = nullptr;
	pfp64 (*g_fRealVersionedPowNew)(pfp64 _Value, pfp64 _Power) = nullptr;

	pfp32 (*g_fRealVersionedExpfNew)(pfp32 _Value) = nullptr;
	pfp32 (*g_fRealVersionedExp2fNew)(pfp32 _Value) = nullptr;
	pfp32 (*g_fRealVersionedLogfNew)(pfp32 _Value) = nullptr;
	pfp32 (*g_fRealVersionedLog2fNew)(pfp32 _Value) = nullptr;
	pfp32 (*g_fRealVersionedPowfNew)(pfp32 _Value, pfp32 _Power) = nullptr;

	unsigned long (*g_fRealGetauxval)(unsigned long _Type) = nullptr;

	int (*g_fRealVersionedSchedCpucount)(size_t _SetSize, cpu_set_t const *_pSet) = nullptr;

	int (*g_fRealVersionedClockGetres)(clockid_t _ClockID, struct timespec *o_pResolution) __THROW = nullptr;
	int (*g_fRealVersionedClockGettime)(clockid_t _ClockID, struct timespec *o_pTime) __THROW = nullptr;

	int (*g_fRealVersionedPosixSpawn)
		(
			pid_t *o_pPID
			, char const *_pPath
			, posix_spawn_file_actions_t const *_pFileActions
			, posix_spawnattr_t const *_pAttributes
			, char * const _Arguments[]
			, char * const _Environment[]
		)
	;

	int (*g_fRealVersionedPosixSpawnp)
		(
			pid_t *o_pPID
			, char const *_pPath
			, posix_spawn_file_actions_t const *_pFileActions
			, posix_spawnattr_t const *_pAttributes
			, char * const _Arguments[]
			, char * const _Environment[]
		)
	;

	int (*g_fRealVersionedGlob64)(__const char * __restrict _pPattern, int _Flags, int (*_fError)(__const char *_pPath, int _Error), glob64_t * __restrict o_pGlob) __THROW = nullptr;

	int (*g_fRealPThreadMutexattrSetrobust)(pthread_mutexattr_t *_pAttributes, int _Robustness) __THROW = nullptr;
	int (*g_fRealPThreadMutexConsistent)(pthread_mutex_t *_pMutex) __THROW = nullptr;
	int (*g_fRealFcntl64)(int _FileDescriptor, int _Command, ...) = nullptr;

	int (*g_fRealIsoc99Vsscanf)(char const * __restrict _pString, char const * __restrict _pFormat, va_list _VaList) = nullptr;

	namespace
	{
		bool g_bSymbolsGotten = false;
	}

	void fg_GetSymbols()
	{
		if (g_bSymbolsGotten)
			return;

		g_bSymbolsGotten = true;

		(void * &)g_fPipe2 = dlsym(RTLD_DEFAULT, "pipe2");
		(void * &)g_fAccept4 = dlsym(RTLD_DEFAULT, "accept4");
		(void * &)g_fInotifyInit1 = dlsym(RTLD_DEFAULT, "inotify_init1");
		(void * &)g_fInotifyInit = dlsym(RTLD_DEFAULT, "inotify_init");
		(void * &)g_fInotifyAddWatch = dlsym(RTLD_DEFAULT, "inotify_add_watch");
		(void * &)g_fInotifyRmWatch = dlsym(RTLD_DEFAULT, "inotify_rm_watch");
		(void * &)g_fPThreadSetnameNP = dlsym(RTLD_DEFAULT, "pthread_setname_np");
#if defined(DMibConfig_LinuxPThreadMonitoring) && !defined(DMibDynamicLibrary)
#	if defined(DMibSanitizerEnabled_Address) || defined(DMibSanitizerEnabled_Thread)
		(void * &)g_fPThreadCreate = dlsym(RTLD_DEFAULT, "__interceptor_pthread_create");
#	endif
		if (!g_fPThreadCreate)
			(void * &)g_fPThreadCreate = dlsym(RTLD_NEXT, "pthread_create");
#endif
		(void * &)g_fMemcpy = dlsym(RTLD_NEXT, "memcpy");
		(void * &)g_fUtimensat = dlsym(RTLD_DEFAULT, "utimensat");
		(void * &)g_fFutimens = dlsym(RTLD_DEFAULT, "futimens");

		(void * &)g_fRealVersionedExpNew = dlvsym(RTLD_DEFAULT, "exp", "GLIBC_2.29");
		if (!g_fRealVersionedExpNew)
			(void * &)g_fRealVersionedExpNew = dlsym(RTLD_DEFAULT, "exp");

		(void * &)g_fRealVersionedExp2New = dlvsym(RTLD_DEFAULT, "exp2", "GLIBC_2.29");
		if (!g_fRealVersionedExp2New)
			(void * &)g_fRealVersionedExp2New = dlsym(RTLD_DEFAULT, "exp2");

		(void * &)g_fRealVersionedLogNew = dlvsym(RTLD_DEFAULT, "log", "GLIBC_2.29");
		if (!g_fRealVersionedLogNew)
			(void * &)g_fRealVersionedLogNew = dlsym(RTLD_DEFAULT, "log");

		(void * &)g_fRealVersionedLog2New = dlvsym(RTLD_DEFAULT, "log2", "GLIBC_2.29");
		if (!g_fRealVersionedLog2New)
			(void * &)g_fRealVersionedLog2New = dlsym(RTLD_DEFAULT, "log2");

		(void * &)g_fRealVersionedPowNew = dlvsym(RTLD_DEFAULT, "pow", "GLIBC_2.29");
		if (!g_fRealVersionedPowNew)
			(void * &)g_fRealVersionedPowNew = dlsym(RTLD_DEFAULT, "pow");

		(void * &)g_fRealVersionedExpfNew = dlvsym(RTLD_DEFAULT, "expf", "GLIBC_2.27");
		if (!g_fRealVersionedExpfNew)
			(void * &)g_fRealVersionedExpfNew = dlsym(RTLD_DEFAULT, "expf");

		(void * &)g_fRealVersionedExp2fNew = dlvsym(RTLD_DEFAULT, "exp2f", "GLIBC_2.27");
		if (!g_fRealVersionedExp2fNew)
			(void * &)g_fRealVersionedExp2fNew = dlsym(RTLD_DEFAULT, "exp2f");

		(void * &)g_fRealVersionedLogfNew = dlvsym(RTLD_DEFAULT, "logf", "GLIBC_2.27");
		if (!g_fRealVersionedLogfNew)
			(void * &)g_fRealVersionedLogfNew = dlsym(RTLD_DEFAULT, "logf");

		(void * &)g_fRealVersionedLog2fNew = dlvsym(RTLD_DEFAULT, "log2f", "GLIBC_2.27");
		if (!g_fRealVersionedLog2fNew)
			(void * &)g_fRealVersionedLog2fNew = dlsym(RTLD_DEFAULT, "log2f");

		(void * &)g_fRealVersionedPowfNew = dlvsym(RTLD_DEFAULT, "powf", "GLIBC_2.27");
		if (!g_fRealVersionedPowfNew)
			(void * &)g_fRealVersionedPowfNew = dlsym(RTLD_DEFAULT, "powf");

		(void * &)g_fRealGetauxval = dlvsym(RTLD_DEFAULT, "getauxval", "GLIBC_2.16");
		if (!g_fRealGetauxval)
			(void * &)g_fRealGetauxval = dlsym(RTLD_DEFAULT, "getauxval");

		(void * &)g_fRealVersionedSchedCpucount = dlvsym(RTLD_DEFAULT, "__sched_cpucount", "GLIBC_2.6");
		if (!g_fRealVersionedSchedCpucount)
			(void * &)g_fRealVersionedSchedCpucount = dlsym(RTLD_DEFAULT, "__sched_cpucount");

		(void * &)g_fRealVersionedMemcpyNew = dlvsym(RTLD_DEFAULT, "memcpy", "GLIBC_2.14");
		if (!g_fRealVersionedMemcpyNew)
			(void * &)g_fRealVersionedMemcpyNew = dlsym(RTLD_DEFAULT, "memcpy");

		(void * &)g_fRealVersionedClockGetres = dlvsym(RTLD_DEFAULT, "clock_getres", "GLIBC_2.17");
		if (!g_fRealVersionedClockGetres)
			(void * &)g_fRealVersionedClockGetres = dlsym(RTLD_DEFAULT, "clock_getres");

		(void * &)g_fRealVersionedClockGettime = dlvsym(RTLD_DEFAULT, "clock_gettime", "GLIBC_2.17");
		if (!g_fRealVersionedClockGettime)
			(void * &)g_fRealVersionedClockGettime = dlsym(RTLD_DEFAULT, "clock_gettime");

		(void * &)g_fRealVersionedPosixSpawn = dlvsym(RTLD_DEFAULT, "posix_spawn", "GLIBC_2.15");
		if (!g_fRealVersionedPosixSpawn)
			(void * &)g_fRealVersionedPosixSpawn = dlsym(RTLD_DEFAULT, "posix_spawn");

		(void * &)g_fRealVersionedPosixSpawnp = dlvsym(RTLD_DEFAULT, "posix_spawnp", "GLIBC_2.15");
		if (!g_fRealVersionedPosixSpawnp)
			(void * &)g_fRealVersionedPosixSpawnp = dlsym(RTLD_DEFAULT, "posix_spawnp");

		(void * &)g_fPosixSpawnFileActionsAddchdirNP = dlsym(RTLD_DEFAULT, "posix_spawn_file_actions_addchdir_np");

		(void * &)g_fRealVersionedGlob64 = dlvsym(RTLD_DEFAULT, "glob64", "GLIBC_2.27");
		if (!g_fRealVersionedGlob64)
			(void * &)g_fRealVersionedGlob64 = dlsym(RTLD_DEFAULT, "glob64");

		(void * &)g_fRealPThreadMutexattrSetrobust = dlsym(RTLD_DEFAULT, "pthread_mutexattr_setrobust");
		if (!g_fRealPThreadMutexattrSetrobust)
			(void * &)g_fRealPThreadMutexattrSetrobust = dlsym(RTLD_DEFAULT, "pthread_mutexattr_setrobust_np");

		(void * &)g_fRealPThreadMutexConsistent = dlsym(RTLD_DEFAULT, "pthread_mutex_consistent");
		if (!g_fRealPThreadMutexConsistent)
			(void * &)g_fRealPThreadMutexConsistent = dlsym(RTLD_DEFAULT, "pthread_mutex_consistent_np");

		(void * &)g_fRealFcntl64 = dlsym(RTLD_DEFAULT, "fcntl64");
		if (!g_fRealFcntl64)
			(void * &)g_fRealFcntl64 = dlsym(RTLD_DEFAULT, "fcntl64");

		(void * &)g_fRealIsoc99Vsscanf = dlsym(RTLD_DEFAULT, "__isoc99_vsscanf");
		if (!g_fRealIsoc99Vsscanf)
			(void * &)g_fRealIsoc99Vsscanf = dlsym(RTLD_DEFAULT, "__isoc99_vsscanf");
	}
}

bool g_bIsSharedLibrary = false;

extern "C"
{
#ifdef DMibDynamicLibrary
	// Every DLL owns its destruction state and may be loaded after threads exist.
	__attribute__((visibility("hidden"))) __thread bool __attribute__((tls_model("local-dynamic"))) g_MalterlibThreadLocalsDestroyed = false;
#else
	// The executable's fixed TLS offset is the hot-path representation.
	__attribute__((visibility("hidden"))) __thread bool __attribute__((tls_model("local-exec"))) g_MalterlibThreadLocalsDestroyed = false;
#endif
}

namespace
{
	constinit NAtomic::TCAtomic<bool> g_bThreadLocalContextDestroyed{false};
}

inline_always_lto bool NSys::fg_Thread_GetLocalsDestroyed(umint _iPerThread)
{
	// Once the context is destroyed a thread gets no locals: one started later is created without a notification
	return g_MalterlibThreadLocalsDestroyed || g_bThreadLocalContextDestroyed.f_Load(NAtomic::gc_MemoryOrder_Relaxed);
}

inline_always_lto void NSys::fg_Thread_SetLocalsDestroyed(bool _bDestroyed)
{
	g_MalterlibThreadLocalsDestroyed = _bDestroyed;
}

umint g_MainModuleBase = 0;

void fg_ForkPrepare();
void fg_ForkParentOrChild();
int fg_GetUnixOpenFlags();
void fg_SetUnixHandleOptions(int _File);
void fg_MalterlibMallocOverride_CanStartThreads();
static inline_small struct CSystemLinux *fg_GetLocalSys();

#include "Malterlib_Core_Platform_POSIX_ErrNo.h"

// *************************************************************************************************************************
// POSIX Implementation
// *************************************************************************************************************************

#define DMibPLinuxKernel
#define DMibConfig_FutexImplemented

#include "Malterlib_Core_PlatformImp_POSIX_PThread.hpp"
#include "Malterlib_Core_PlatformImp_Linux_PThread.hpp"
#include "Malterlib_Core_PlatformImp_Linux_ThreadPriority.hpp"
#include "Malterlib_Core_PlatformImp_POSIX.imp.h"
#include "Malterlib_Core_PlatformImp_POSIX_File.hpp"
#include "Malterlib_Core_PlatformImp_POSIX_Console.hpp"
#include "Malterlib_Core_PlatformImp_POSIX_Environment.hpp"
#include "Malterlib_Core_PlatformImp_POSIX_Module.hpp"
#include "Malterlib_Core_PlatformImp_POSIX_User.hpp"
#include "Malterlib_Core_PlatformImp_POSIX_VirtualMemory.hpp"
#include "Malterlib_Core_PlatformImp_POSIX_Net.imp.h"

// *************************************************************************************************************************
// Linux Implementation
// *************************************************************************************************************************

#include <sys/mman.h>
#include <sys/socket.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/ioctl.h>
#include <sys/param.h>
#include <sys/mount.h>
#include <sys/xattr.h>
#include <linux/sysctl.h>
#include <sys/epoll.h>

#include <execinfo.h>
#include <dlfcn.h>
#include <sys/time.h>

#include <string.h>
#include <dlfcn.h>
#include <cxxabi.h>

#include <uuid/uuid.h>	// For UUID gen

void calling_convention_c fg_Malterlib_MakeActive()
{
}

CStr fg_EscapeString(CStr const &_In)
{
	return _In.f_Replace("\"", "\\\"");
}

[[noreturn]] void NMib::fg_NoReturn()
{
	std::unreachable();
}

namespace NMib
{
	namespace NSys
	{
		extern ch8 const *g_pLinuxProgramIdentifier;
	}
}

namespace
{
	bool g_bCanStackTrace = false;
}

NMib::NSys::EDesktopEnvironment fg_DeduceDesktopEnvironment()
{
	using namespace NMib::NSys;

	NMib::NStr::CStr CurDesktop = fg_GetSys()->f_GetEnvironmentVariable("XDG_CURRENT_DESKTOP");
	if (!CurDesktop.f_IsEmpty())
	{
		if (CurDesktop == "Unity")
			return EDesktopEnvironment_Unity;
		else if (CurDesktop == "GNOME")
			return EDesktopEnvironment_GNOME;
		else if (CurDesktop == "LXDE")
			return EDesktopEnvironment_LXDE;
	}

	NMib::NStr::CStr DesktopSession = fg_GetSys()->f_GetEnvironmentVariable("DESKTOP_SESSION");
	if (!DesktopSession.f_IsEmpty())
	{
		if (DesktopSession == "gnome")
			return EDesktopEnvironment_GNOME;
		else if (DesktopSession == "kde4")
			return EDesktopEnvironment_KDE4;
		else if (DesktopSession == "kde")
		{
			if (!fg_GetSys()->f_GetEnvironmentVariable("KDE_SESSION_VERSION").f_IsEmpty())
				return EDesktopEnvironment_KDE4;

			return EDesktopEnvironment_KDE3;
		}
		else if (DesktopSession == "xcfe" || DesktopSession == "xubuntu")
			return EDesktopEnvironment_XCFE;
	}

	if (!fg_GetSys()->f_GetEnvironmentVariable("GNOME_DESKTOP_SESSION_ID").f_IsEmpty())
		return EDesktopEnvironment_GNOME;
	else if (!fg_GetSys()->f_GetEnvironmentVariable("KDE_FULL_SESSION").f_IsEmpty())
	{
		if (!fg_GetSys()->f_GetEnvironmentVariable("KDE_SESSION_VERSION").f_IsEmpty())
			return EDesktopEnvironment_KDE4;

		return EDesktopEnvironment_KDE3;
	}

	return EDesktopEnvironment_Linux;
}

using uuid_string_t = char[256]; // NOLINT(malterlib-type-naming): the name on macOS, which shares this code

struct CUUIDLibrary final : public NMib::CDynamicLibraryUtility
{
	constexpr CUUIDLibrary();

	decltype(&::uuid_generate) m_fUUIDGenerate = nullptr;
	decltype(&::uuid_unparse) m_fUUIDUnparse = nullptr;

protected:
	void fp_ClearSymbols() override;
	void fp_FetchSymbols() override;
};

constexpr CUUIDLibrary::CUUIDLibrary()
	: NMib::CDynamicLibraryUtility(gc_Str<"libuuid.so.1">, EDLFlag_NoThrow)
{
}

void CUUIDLibrary::fp_ClearSymbols()
{
	m_fUUIDGenerate = nullptr;
	m_fUUIDUnparse = nullptr;
}

void CUUIDLibrary::fp_FetchSymbols()
{
	fp_Fetch(m_fUUIDGenerate, "uuid_generate");
	fp_Fetch(m_fUUIDUnparse, "uuid_unparse");
}

constinit TCAggregateSimple<CUUIDLibrary> g_UUIDLibrary = {DAggregateInit};

static void fg_LoadLibraries()
{
	g_UUIDLibrary.f_Construct();
	(*g_UUIDLibrary).f_Reload();
}

void CSystemLinux::fs_ForkPrepare()
{
	auto &Sys = *fg_GetLocalSys();
	if (!pthread_getspecific(Sys.m_ThreadDestructionHook))
	{
#if defined(DMibConfig_LinuxPThreadMonitoring) && !defined(DMibDynamicLibrary)
		fg_ThreadNotificationsForkPrepare();
#endif

		pthread_setspecific(Sys.m_ThreadDestructionHook, (void *)(umint)getpid());
		Sys.m_Posix.f_GetMalterlibDisableStdErrLog(); // getenv fails on forked process, to workaround this here

		Sys.m_Posix.m_ForkLock.f_Lock();
		Sys.m_Posix.m_ForkLock.f_PrepareFork();
		Sys.f_PrepareFork();
		fg_Linux_ThreadSpawn_ForkPrepare(); // Thread creation takes this lock while holding the fork lock
#ifdef DUseGlibcDummyThreadLocalLevel2
		fg_Glibc_DummyThreadLocals_ForkPrepare();
#endif
	}
}

void CSystemLinux::fs_ForkParentOrChild()
{
	auto &Sys = *fg_GetLocalSys();
	void *pCurrent = pthread_getspecific(Sys.m_ThreadDestructionHook);
	if (pCurrent)
	{
#ifdef DMibSanitizerEnabled_Thread
		if (pCurrent == (void *)(umint)getpid())
			__tsan_forked_parent();
		else
			__tsan_forked_child();
#endif
		pthread_setspecific(Sys.m_ThreadDestructionHook, nullptr);
		if (pCurrent != (void *)(umint)getpid())
		{
#if !defined(DMibDynamicLibrary) || (defined(DMibDynamicLibrary) && !defined(DMibAssumeMalterlibHost))
			g_MalterlibCurrentTID = syscall(SYS_gettid);
#endif
			Sys.m_bForkedChild = true;
			g_bCanStackTrace = false;
		}
		if (pCurrent == (void *)(umint)getpid())
		{
			Sys.f_ForkedParent(); // Parent
			Sys.m_Posix.m_ForkLock.f_ForkedParent();
			Sys.m_Posix.m_ForkLock.f_Unlock();
#if defined(DMibConfig_LinuxPThreadMonitoring) && !defined(DMibDynamicLibrary)
			fg_ThreadNotificationsForkParent();
#endif
			fg_Linux_ThreadSpawn_ForkParent();
#ifdef DUseGlibcDummyThreadLocalLevel2
			fg_Glibc_DummyThreadLocals_ForkParent();
#endif
		}
		else
		{
			Sys.f_ForkedChild(); // Child
			Sys.m_Posix.m_ForkLock.f_ForkedChild();
			Sys.m_Posix.m_ForkLock.f_Unlock();
#if defined(DMibConfig_LinuxPThreadMonitoring) && !defined(DMibDynamicLibrary)
			fg_ThreadNotificationsForkChild();
#endif
			fg_Linux_ThreadSpawn_ForkChild();
#ifdef DUseGlibcDummyThreadLocalLevel2
			fg_Glibc_DummyThreadLocals_ForkChild();
#endif
		}
	}
}

void CSystemLinux::fs_ForkParent()
{
	auto &Sys = *fg_GetLocalSys();
	if (pthread_getspecific(Sys.m_ThreadDestructionHook))
	{
#ifdef DMibSanitizerEnabled_Thread
		__tsan_forked_parent();
#endif
		pthread_setspecific(Sys.m_ThreadDestructionHook, 0);
		Sys.f_ForkedParent();
		Sys.m_Posix.m_ForkLock.f_ForkedParent();
		Sys.m_Posix.m_ForkLock.f_Unlock();
#if defined(DMibConfig_LinuxPThreadMonitoring) && !defined(DMibDynamicLibrary)
		fg_ThreadNotificationsForkParent();
#endif
		fg_Linux_ThreadSpawn_ForkParent();
#ifdef DUseGlibcDummyThreadLocalLevel2
		fg_Glibc_DummyThreadLocals_ForkParent();
#endif
	}
}

void CSystemLinux::fs_ForkChild()
{
	auto &Sys = *fg_GetLocalSys();
	if (pthread_getspecific(Sys.m_ThreadDestructionHook))
	{
#if !defined(DMibDynamicLibrary) || (defined(DMibDynamicLibrary) && !defined(DMibAssumeMalterlibHost))
		g_MalterlibCurrentTID = syscall(SYS_gettid);
#endif

#ifdef DMibSanitizerEnabled_Thread
		__tsan_forked_child();
#endif
		pthread_setspecific(Sys.m_ThreadDestructionHook, 0);
		Sys.m_bForkedChild = true;
		g_bCanStartThreads = false;
		g_bCanStackTrace = false;
		Sys.f_ForkedChild();
		Sys.m_Posix.m_ForkLock.f_ForkedChild();
		Sys.m_Posix.m_ForkLock.f_Unlock();
#if defined(DMibConfig_LinuxPThreadMonitoring) && !defined(DMibDynamicLibrary)
		fg_ThreadNotificationsForkChild();
#endif
		fg_Linux_ThreadSpawn_ForkChild();
#ifdef DUseGlibcDummyThreadLocalLevel2
		fg_Glibc_DummyThreadLocals_ForkChild();
#endif
		g_bCanStartThreads = true;
		Sys.f_MemoryManager_CanStartThreads();
		fg_MalterlibMallocOverride_CanStartThreads();
	}
}

CSystemLinux::CSystemLinux()
	: CSystem(g_bIsSharedLibrary)
	, m_SocketContext{DAggregateInit}
	, m_PasswordManagerCreated(0)
{
	fg_MemClear(m_SocketContext);

	auto Error = pthread_key_create(&m_ThreadDestructionHook, fs_ThreadDestructionHook);
	if (Error)
		DMibError(NMib::NPlatform::fg_FormatErrno("pthread_key_create", Error));

	m_DesktopEnvironment = fg_DeduceDesktopEnvironment();

	fp_InitComplete();
}

NMib::NSys::CLinuxPasswordManager *CSystemLinux::f_GetPasswordManager()
{
	if (m_PasswordManagerCreated.f_Load() != 2)
	{
		umint Expected = 0;
		if (m_PasswordManagerCreated.f_CompareExchangeStrong(Expected, 1))
		{
			m_pPasswordManager = NMib::NSys::fg_CreateLinuxPasswordManager(m_pDBus.f_Get());
			m_PasswordManagerCreated.f_Exchange(2);
		}
		else
		{
			while (m_PasswordManagerCreated.f_Load() != 2)
				NSys::fg_Thread_SmallestSleep();
		}
	}

	return m_pPasswordManager.f_Get();
}

void CSystemLinux::f_InitModule()
{
	CSystem::f_InitModule();

	m_pDBus = fg_Construct();
}

void CSystemLinux::f_DestroyThreadSpecific()
{
	CSystem::f_PreDestructThreadSpecific();

	m_Posix.f_DestroyThreadSpecific();

	if (m_FileChangeNotificationContext.f_IsConstructed())
		m_FileChangeNotificationContext.f_Destruct();

	CSystem::f_DestructThreadSpecific();

	// Subsystem teardown may still deregister; keep the loop alive until those removals can drain.
	if (m_SharedIoLoop.f_IsConstructed())
		m_SharedIoLoop.f_Destruct();
}

void CSystemLinux::f_Destruct()
{
	m_Posix.f_Destruct();

	if (m_SocketContext.f_IsConstructed())
		m_SocketContext.f_Destruct();

	(*g_UUIDLibrary).f_Unload();
	g_UUIDLibrary.f_Destruct();

	m_pPasswordManager = nullptr;
	m_pDBus = nullptr;

	CSystem::f_Destruct();

	pthread_key_delete(m_ThreadDestructionHook);
}

void CSystemLinux::fs_ThreadDestructionHook(void *_pThreadID)
{
	fg_GetSys()->f_ThreadLocalFreeThread();
}

void CSystemLinux::f_RegisterDestructionHookForThread()
{
	pthread_setspecific(m_ThreadDestructionHook, (void *)NSys::fg_Thread_GetCurrentUID());
}

void CSystemLinux::f_LoadLibraries()
{
}

static inline_small CSystemLinux *fg_GetLocalSys()
{
	return (CSystemLinux *)fg_GetSys();
}

CSystem_POSIX *fg_GetSys_POSIX()
{
	return &fg_GetLocalSys()->m_Posix;
}

void NSys::fg_System_GenerateUUID(NCryptography::CUniversallyUniqueIdentifier &_UUID)
{
	static_assert(sizeof(uuid_t) == sizeof(_UUID));
	auto &Library = *g_UUIDLibrary;
	if (Library.f_OK())
	{
		Library.m_fUUIDGenerate((unsigned char *)&_UUID);
#if DMibEnableSafeCheck > 0
		uuid_string_t RetStr;
		Library.m_fUUIDUnparse((unsigned char *)&_UUID, RetStr);
#endif
		_UUID.m_TimeLow = fg_ByteSwapBE(_UUID.m_TimeLow);
		_UUID.m_TimeMid = fg_ByteSwapBE(_UUID.m_TimeMid);
		_UUID.m_TimeHiAndVersion = fg_ByteSwapBE(_UUID.m_TimeHiAndVersion);
#if DMibEnableSafeCheck > 0
		DMibFastCheck(_UUID.f_GetAsStaticString(NCryptography::EUniversallyUniqueIdentifierFormat_Bare).f_CmpNoCase(RetStr) == 0);
#endif
	}
	else
		_UUID = NCryptography::CUniversallyUniqueIdentifier(NCryptography::EUniversallyUniqueIdentifierGenerate_Random);
}

NStr::CStr NSys::fg_System_GenerateUUID()
{
	auto &Library = *g_UUIDLibrary;
	if (Library.f_OK())
	{
		uuid_t Ret;
		Library.m_fUUIDGenerate(Ret);
		uuid_string_t RetStr;
		Library.m_fUUIDUnparse(Ret, RetStr);

		// {7EE072A7-458D-491f-ACCF-447AD4BE8DBF}
		return CStr(CStr::CFormat("{{{}}") << RetStr);
	}
	else
		return NCryptography::fg_GetRandomUuidString(NCryptography::EUniversallyUniqueIdentifierFormat_Registry);
}

struct CCodePageCache
{
	CCodePageCache();

	TCMap<ch32, ch8, CSort_Default, CAllocator_NonTrackedHeap> m_Cache;
};

CCodePageCache::CCodePageCache()
{
	for (int iCode = 0; iCode < 256; ++iCode)
	{
		ch32 Char = NMib::NTraits::TCUnsigned<ch32>
			(
				NMib::NTraits::TCUnsigned<ch16>(NMib::NStr::TCCharEncodingConverter<NMib::NStr::ECharacterEncoding_Windows_1252>::ms_Table[iCode].m_UnicodeChar)
			)
		;
		if (Char != 0xFFFF)
			m_Cache[Char] = iCode;
	}
}

constinit NMib::NStorage::TCAggregate<CCodePageCache> g_CodePageCache = {DAggregateInit};

void NMib::NStr::NPlatform::fg_SystemEncodeAnsiStr(NMib::NStr::CStr const &_In, NMib::NStr::CAnsiStr &_Out, ch8 _ErrorChar)
{
	CStr Utf8 = _In;

	auto &Cache = *g_CodePageCache;

	_Out.f_Clear();
	auto iChar = Utf8.f_GetUnicodeIterator();
	while (iChar)
	{
		ch8 *pChar = Cache.m_Cache.f_FindEqual(*iChar);
		if (pChar)
			_Out.f_AddChar(*pChar);
		else
			_Out.f_AddChar(_ErrorChar);

		++iChar;
	}
}

void NMib::NStr::NPlatform::fg_SystemEncodeAnsiStr(NMib::NStr::CStrNonTracked const &_In, NMib::NStr::CAnsiStrNonTracked &_Out, ch8 _ErrorChar)
{
	CStrNonTracked Utf8 = _In;

	auto &Cache = *g_CodePageCache;

	_Out.f_Clear();
	auto iChar = Utf8.f_GetUnicodeIterator();
	while (iChar)
	{
		ch8 *pChar = Cache.m_Cache.f_FindEqual(*iChar);
		if (pChar)
			_Out.f_AddChar(*pChar);
		else
			_Out.f_AddChar(_ErrorChar);

		++iChar;
	}
}

void NMib::NStr::NPlatform::fg_SystemDecodeAnsiStr(NMib::NStr::CAnsiStr const &_In, NMib::NStr::CStr &_Out)
{
	_Out = NMib::NStr::fg_DecodeCharacterEncoding<NMib::NStr::ECharacterEncoding_Windows_1252>(_In);
}

void NMib::NStr::NPlatform::fg_SystemDecodeAnsiStr(ch8 const *_pIn, NMib::NStr::CStr &_Out)
{
	_Out = NMib::NStr::fg_DecodeCharacterEncoding<NMib::NStr::ECharacterEncoding_Windows_1252>(_pIn);
}

void NMib::NStr::NPlatform::fg_SystemDecodeAnsiStr(NMib::NStr::CAnsiStrNonTracked const &_In, NMib::NStr::CStrNonTracked &_Out)
{
	NMib::NStr::CStrNonTracked::CChar const *pIn = _In.f_GetStr();
	_Out = NMib::NStr::fg_DecodeCharacterEncodingNonTracked<NMib::NStr::ECharacterEncoding_Windows_1252>(pIn);
}

void NMib::NStr::NPlatform::fg_SystemDecodeAnsiStr(ch8 const *_pIn, NMib::NStr::CStrNonTracked &_Out)
{
	_Out = NMib::NStr::fg_DecodeCharacterEncodingNonTracked<NMib::NStr::ECharacterEncoding_Windows_1252>(_pIn);
}

void NMib::NStr::NPlatform::fg_SystemEncodeCodePageStr(NMib::NStr::CStrNonTracked const &_In, NMib::NStr::CAnsiStrNonTracked &_Out, uint32 _CodePage, ch8 _ErrorChar)
{
	if (_CodePage != 1252)
		DMibError(NMib::NStr::CStrNonTracked::CFormat("Codepage {} not supported") << _CodePage);
	fg_SystemEncodeAnsiStr(_In, _Out, _ErrorChar);
}

void NMib::NStr::NPlatform::fg_SystemDecodeCodePageStr(NMib::NStr::CAnsiStrNonTracked const &_In, NMib::NStr::CStrNonTracked &_Out, uint32 _CodePage)
{
	if (_CodePage != 1252)
		DMibError(NMib::NStr::CStrNonTracked::CFormat("Codepage {} not supported") << _CodePage);
	fg_SystemDecodeAnsiStr(_In, _Out);
}

void NMib::NStr::NPlatform::fg_SystemDecodeCodePageStr(ch8 const *_pIn, NMib::NStr::CStrNonTracked &_Out, uint32 _CodePage)
{
	if (_CodePage != 1252)
		DMibError(NMib::NStr::CStrNonTracked::CFormat("Codepage {} not supported") << _CodePage);
	fg_SystemDecodeAnsiStr(_pIn, _Out);
}

void NMib::NStr::NPlatform::fg_SystemEncodeCodePageStr(NMib::NStr::CStr const &_In, NMib::NStr::CAnsiStr &_Out, uint32 _CodePage, ch8 _ErrorChar)
{
	if (_CodePage != 1252)
		DMibError(NMib::NStr::CStrNonTracked::CFormat("Codepage {} not supported") << _CodePage);
	fg_SystemEncodeAnsiStr(_In, _Out, _ErrorChar);
}

void NMib::NStr::NPlatform::fg_SystemDecodeCodePageStr(NMib::NStr::CAnsiStr const &_In, NMib::NStr::CStr &_Out, uint32 _CodePage)
{
	if (_CodePage != 1252)
		DMibError(NMib::NStr::CStrNonTracked::CFormat("Codepage {} not supported") << _CodePage);
	fg_SystemDecodeAnsiStr(_In, _Out);
}

void NMib::NStr::NPlatform::fg_SystemDecodeCodePageStr(ch8 const *_pIn, NMib::NStr::CStr &_Out, uint32 _CodePage)
{
	if (_CodePage != 1252)
		DMibError(NMib::NStr::CStrNonTracked::CFormat("Codepage {} not supported") << _CodePage);
	fg_SystemDecodeAnsiStr(_pIn, _Out);
}

NContainer::TCMap<NMib::NStr::CStr, NMib::NStr::CStr> NMib::NSys::fg_Process_GetEnvironmentVariables_NonProtected()
{
	NContainer::TCMap<NMib::NStr::CStr, NMib::NStr::CStr> Vars;

	CStr Key;

	for (char **pEnvironment = environ; *pEnvironment; ++pEnvironment)
	{
		CStr VarStr(*pEnvironment);
		Key = NMib::NStr::fg_GetStrSep(VarStr, "=");

		Vars[Key] = VarStr;
	}

	return fg_Move(Vars);
}

inline_never bool NSys::fg_Compiler_AlwaysFalse()
{
	return false;
}

assure_used inline_never bool NSys::fg_Compiler_MakeActive(void const *_pReference)
{
	return true;
}

void NSys::fg_Thread_Suspend(void *_pThread)
{
	DMibError("Thread supension not available on linux");
}

void NSys::fg_Thread_Resume(void *_pThread)
{
	DMibError("Thread supension not available on linux");
}

extern "C" _Unwind_Reason_Code _Unwind_Backtrace(_Unwind_Trace_Fn _fTrace, void *_pContext);
extern "C" uintptr_t _Unwind_GetIP(struct _Unwind_Context *_pContext);

inline_never umint NSys::fg_System_GetStackTrace(CMibCodeAddress *_pStack, umint _nMaxDepth)
{
	if (_nMaxDepth == 0)
		return 0;

	if (!g_bCanStackTrace) // backtrace uses malloc in pthread_once, and _Unwind_Backtrace can deadlock on __GI___dl_iterate_phdr lock
		return 0;

#if DArchitecture_arm64
	// This seems to be faster
	return (umint)backtrace((void **)_pStack, (int)_nMaxDepth);
#else
	struct CContext
	{
		CMibCodeAddress *m_pStack;
		umint m_nMaxDepth;
		umint m_nAdded = 0;
	};

	CContext Context;
	Context.m_pStack = _pStack;
	Context.m_nMaxDepth = _nMaxDepth;

	_Unwind_Backtrace
		(
			[](_Unwind_Context *_pUnwindContext, void *_pContext) -> _Unwind_Reason_Code
			{
				CContext &Context = *((CContext *)_pContext);
				Context.m_pStack[Context.m_nAdded] = (CMibCodeAddressType *)_Unwind_GetIP(_pUnwindContext);
				++Context.m_nAdded;
				if (Context.m_nAdded == Context.m_nMaxDepth)
					return _URC_END_OF_STACK;
				return _URC_NO_REASON;
			}
			, &Context
		)
	;

	if (Context.m_nAdded > 0 && _pStack[Context.m_nAdded - 1] == nullptr)
		--Context.m_nAdded;

	return Context.m_nAdded;
#endif
}

#if DArchitecture_arm64 || DMibConfig_FramePointers
namespace
{
	bool fg_GetStackBounds(NSys::CStackBounds &o_Bounds)
	{
		if (!fg_SystemThreadLocalWasCreated())
			return false;

		NSys::CStackBounds &Bounds = fg_SystemThreadLocal().m_StackBounds;
		if (Bounds.m_State == NSys::EStackBoundsState::mc_Unknown)
		{
			Bounds.m_State = NSys::EStackBoundsState::mc_Querying; // The query allocates memory, which can capture a stack

			pthread_attr_t Attributes;
			if (pthread_getattr_np(pthread_self(), &Attributes) == 0)
			{
				void *pStart = nullptr;
				size_t Size = 0;
				bool bHasStack = pthread_attr_getstack(&Attributes, &pStart, &Size) == 0;
				pthread_attr_destroy(&Attributes);

				if (bHasStack)
				{
					Bounds.m_Start = (umint)pStart;
					Bounds.m_End = Bounds.m_Start + Size;
				}
			}

			Bounds.m_State = Bounds.m_End ? NSys::EStackBoundsState::mc_Known : NSys::EStackBoundsState::mc_Unavailable;
		}

		o_Bounds = Bounds;

		return Bounds.m_State == NSys::EStackBoundsState::mc_Known;
	}
}
#endif

// For diagnostics that capture stacks all the time. Follows the frame pointers, which takes a small part of the time the unwinder needs, but
// misses the callers of code that was compiled without them, such as system libraries. Returns at most 256 frames.
// Crash reports need fg_System_GetStackTrace.
__attribute__((no_sanitize("address", "thread"))) inline_never umint NSys::fg_System_GetStackTraceFast(CMibCodeAddress *_pStack, umint _nMaxDepth)
{
	if (_nMaxDepth == 0 || !g_bCanStackTrace) // The query for the bounds of the stack uses malloc
		return 0;

	constexpr umint c_nMaxFrames = 256;
	umint nMaxFrames = fg_Min(_nMaxDepth, c_nMaxFrames);

#if DArchitecture_arm64 || DMibConfig_FramePointers
	struct CFrame
	{
		CFrame const *m_pCaller;
		void *m_pReturnAddress;
	};

	CFrame const *pFrame = (CFrame const *)__builtin_frame_address(0);

	NSys::CStackBounds Bounds;
	auto fIsOnStack = [&Bounds](CFrame const *_pFrame)
		{
			umint Address = (umint)_pFrame;
			return Address >= Bounds.m_Start && Address < Bounds.m_End && Bounds.m_End - Address >= sizeof(CFrame) && Address % alignof(CFrame) == 0;
		}
	;

	// Signal handlers can run on a stack of their own.
	if (fg_GetStackBounds(Bounds) && fIsOnStack(pFrame))
	{
		umint nAdded = 0;
		_pStack[nAdded++] = (CMibCodeAddress)&NSys::fg_System_GetStackTraceFast; // As the unwinder, which starts with the function that captures

		while (nAdded < nMaxFrames)
		{
			void *pReturnAddress = pFrame->m_pReturnAddress;
#	if DArchitecture_arm64
			register void * pSigned __asm__("x30") = pReturnAddress;
			__asm__("hint #7" : "+r"(pSigned)); // xpaclri removes the signature of pointer authentication
			pReturnAddress = pSigned;
#	endif
			if (!pReturnAddress)
				break;

			_pStack[nAdded++] = (CMibCodeAddress)pReturnAddress;

			CFrame const *pCaller = pFrame->m_pCaller;
			if (pCaller <= pFrame || !fIsOnStack(pCaller))
				break;

			pFrame = pCaller;
		}

		return nAdded;
	}
#endif

	// Without the frame of fg_System_GetStackTrace, so that the callers have the same indices with both ways.
	CMibCodeAddress Stack[c_nMaxFrames + 1];
	umint nStack = fg_System_GetStackTrace(Stack, nMaxFrames + 1);
	for (umint iFrame = 1; iFrame < nStack; ++iFrame)
		_pStack[iFrame - 1] = Stack[iFrame];

	return nStack ? nStack - 1 : 0;
}

inline_never CMibCodeAddress NSys::fg_System_GetStackTrace(aint _iDepth)
{
	if (_iDepth > 255)
		return 0;
	CMibCodeAddress StackTraces[256];
	StackTraces[_iDepth] = 0;

	umint nReturned = fg_System_GetStackTrace(StackTraces, _iDepth - 1);
	if (nReturned <= _iDepth + 1)
		return StackTraces[_iDepth];
	return nullptr;
}

constinit NMib::NThread::CLowLevelLockAggregate g_CrashReporterLock = {DAggregateInit};
NMib::NStr::CStrNonTracked g_CrashReporterString;

void NSys::fg_System_ReportContractViolation(NMib::NStr::CStrNonTracked const &_Message)
{
	DMibLock(g_CrashReporterLock);
	if (g_CrashReporterString)
	{
		g_CrashReporterString += "\n\n";
		g_CrashReporterString += _Message;
	}
	else
		g_CrashReporterString = _Message;
}

NMib::NStr::CStrNonTracked NSys::fg_System_GetContractViolationMessage()
{
	DMibLock(g_CrashReporterLock);
	return g_CrashReporterString;
}

void NSys::fg_Thread_SetNumaAffinity(void *_pThread, ENumaNode _NumaNode)
{
	// TODO: Implement
}

umint NSys::fg_Mem_GetNumNumaNodes()
{
	// TODO: Implement
	return 0;
}

void NSys::fg_Mem_GetNumaNodes(ENumaNode *_pNodes, umint _nNodes)
{
	// TODO: Implement
}

void *NSys::fg_InterProcess_MemAlloc(ch8 const *_pName, umint _Size, void * &_pMemory)
{
	// TODO: Implement
	DMibError("Not implemented");
	return nullptr;
}

void NSys::fg_InterProcess_MemFree(void *_pHandle, void *_pMemory)
{
	// TODO: Implement
}

void NSys::fg_Thread_SmallestSleep()
{
	fg_Thread_Sleep(0.001);
}

#include <stdio.h>

namespace
{
	template <typename tf_CStr>
	TCVector<tf_CStr> fg_GetCommandLineParams()
	{
		TCVector<tf_CStr> Return;

		tf_CStr CmdlinePath = typename tf_CStr::CFormat("/proc/{}/cmdline") << (umint)getpid();
		auto FileData = fg_ReadProcFS<tf_CStr>(CmdlinePath);

		auto pParse = FileData.f_GetArray();
		auto pParseEnd = pParse + FileData.f_GetLen() - 1;

		while (pParse < pParseEnd)
		{
			auto *pStart = pParse;
			while (*pParse && pParse < pParseEnd)
				++pParse;
			Return.f_Insert(tf_CStr(pStart, pParse - pStart));
			if (pParse < pParseEnd)
				++pParse;
		}

		return Return;
	}
}

void NSys::fg_Security_GenerateHighEntropyData(uint8 *_pData, umint _nBytes)
{
	// Use the syscall before libc's lazily resolved entry points are available.
	// Kernels before Linux 3.17 return ENOSYS.
	while (_nBytes)
	{
		auto nBytes = syscall(SYS_getrandom, _pData, _nBytes, 0);
		if (nBytes < 0)
		{
			int Error = errno;
			if (Error == EINTR)
				continue;
			if (Error != ENOSYS)
				DMibPDebugBreak;
			break;
		}
		_pData += nBytes;
		_nBytes -= nBytes;

		if (_nBytes == 0)
			return;
	}

	if (NMib::NPlatform::fg_ReadProcFS("/dev/urandom", _pData, _nBytes) != _nBytes)
		DMibPDebugBreak;
}

NMib::NStr::CStr NSys::fg_Process_GetCommandLine()
{
	NMib::NStr::CStr Return;

	TCVector<CStr> Parameters = fg_GetCommandLineParams<CStr>();

	auto iParam = Parameters.f_GetIterator();
	for (; iParam; ++iParam)
	{
		if (!iParam->f_StartsWith("--OutputPID"))
			fg_AddStrSepEscaped(Return, *iParam, ' ');
	}

	return Return;
}

static constexpr char const *gc_SysVendorLookup[] =
	{
		"VMware"
		, "VMware"
		, "Parallels"
		, "Parallels"
		, "innotek"
		, "VirtualBox"
		, "Microsoft"
		, "VirtualPC"
		, nullptr
	}
;

static constexpr char const *gc_BiosVendorLookup[] =
	{
		"Xen"
		, "Xen"
		, "innotek"
		, "VirtualBox"
		, nullptr
	}
;

static constexpr char const *gc_ProductNameLookup[] =
	{
		"KVM"
		, "kvm"
		, "Bochs"
		, "kvm"
		, "VMware"
		, "VMware"
		, nullptr
	}
;

bool NSys::fg_HW_GetVirtualMachineInfo(CVirtualMachineInfo &_Info)
{
	_Info.m_bDetected = false;
	_Info.m_pName = nullptr;

	CProcessorInfo ProcInfo;
	fg_HW_GetProcessorInfo(ProcInfo);

	if ((ProcInfo.m_Features & EProcessorFeature_HyperVisor))
		_Info.m_bDetected = true;

	try
	{
		if (NMib::NFile::CFile::fs_FileExists(CStrNonTracked("/sys/class/dmi/id/sys_vendor")))
		{
			auto SysVendorData = fg_ReadProcFS<CStrNonTracked>("/sys/class/dmi/id/sys_vendor");

			char const * const *pVendorLookup = gc_SysVendorLookup;

			while (*pVendorLookup)
			{
				umint NameLen = fg_StrLen(*pVendorLookup);
				if (SysVendorData.f_GetLen() >= NameLen && fg_MemCmp((uint8 const *)SysVendorData.f_GetArray(), (uint8 const *)*pVendorLookup, NameLen) == 0)
				{
					_Info.m_bDetected = true;
					++pVendorLookup;
					_Info.m_pName = *pVendorLookup;
					++pVendorLookup;
					break;
				}
				pVendorLookup += 2;
			}
		}
	}
	catch (NMib::NFile::CExceptionFile const &)
	{
	}

	if (_Info.m_pName)
		return true;

	try
	{
		if (NMib::NFile::CFile::fs_FileExists(CStrNonTracked("/sys/devices/virtual/dmi/id/bios_vendor")))
		{
			auto BiosVendorData = fg_ReadProcFS<CStrNonTracked>("/sys/devices/virtual/dmi/id/bios_vendor");

			char const * const *pVendorLookup = gc_BiosVendorLookup;

			while (*pVendorLookup)
			{
				umint NameLen = fg_StrLen(*pVendorLookup);
				if (BiosVendorData.f_GetLen() >= NameLen && fg_MemCmp((uint8 const *)BiosVendorData.f_GetArray(), (uint8 const *)*pVendorLookup, NameLen) == 0)
				{
					_Info.m_bDetected = true;
					++pVendorLookup;
					_Info.m_pName = *pVendorLookup;
					++pVendorLookup;
					break;
				}
				pVendorLookup += 2;
			}
		}
	}
	catch (NMib::NFile::CExceptionFile const &)
	{
	}

	if (_Info.m_pName)
		return true;

	try
	{
		if (NMib::NFile::CFile::fs_FileExists(CStrNonTracked("/sys/devices/virtual/dmi/id/product_name")))
		{
			auto ProductNameData = fg_ReadProcFS<CStrNonTracked>("/sys/devices/virtual/dmi/id/product_name");

			char const * const *pProductLookup = gc_ProductNameLookup;

			while (*pProductLookup)
			{
				umint NameLen = fg_StrLen(*pProductLookup);
				if (ProductNameData.f_GetLen() >= NameLen && fg_MemCmp((uint8 const *)ProductNameData.f_GetArray(), (uint8 const *)*pProductLookup, NameLen) == 0)
				{
					_Info.m_bDetected = true;
					++pProductLookup;
					_Info.m_pName = *pProductLookup;
					++pProductLookup;
					break;
				}
				pProductLookup += 2;
			}
		}
	}
	catch (NMib::NFile::CExceptionFile const &)
	{
	}

	if (_Info.m_bDetected && !_Info.m_pName)
		_Info.m_pName = "unknown";

	return _Info.m_bDetected;
}

void NSys::fg_Process_GetCommandLineArgs(NContainer::TCVector<NMib::NStr::CStr> &_List)
{
	_List.f_Clear();

	TCVector<CStr> Parameters = fg_GetCommandLineParams<CStr>();

	auto iParam = Parameters.f_GetIterator();
	for (; iParam; ++iParam)
	{
		if (!iParam->f_StartsWith("--OutputPID"))
			_List.f_Insert(*iParam);
	}
}

NMib::NStr::CStr NSys::fg_CommandLineParameters()
{
	NMib::NStr::CStr Return;

	TCVector<CStr> Parameters = fg_GetCommandLineParams<CStr>();

	auto iParam = Parameters.f_GetIterator();
	if (iParam)
		++iParam; // The first param should not be retured for this variant
	for (; iParam; ++iParam)
	{
		if (!iParam->f_StartsWith("--OutputPID"))
			fg_AddStrSepEscaped(Return, *iParam, ' ');
	}

	return Return;
}

void NSys::fg_Message(ch8 const *_pMessageType, ch8 const *_pToOutput)
{
	DMibTraceRaw(_pToOutput);
}

void NSys::fg_Message(ch16 const *_pMessageType, ch16 const *_pToOutput)
{
}

void fg_DestroySystemAtExit()
{
	NSys::fg_DestroySystem();
}

namespace NMib
{
	umint align_cacheline g_SystemMemory[sizeof(CSystemLinux) / sizeof(umint)];
	umint g_bCreatingSystemDone = false;
	umint g_bCanUseSystemMalloc = false;
	constinit NAtomic::TCAtomic<umint> g_bCanStartThreads{0};
}

void fg_ForkPrepare()
{
	CSystemLinux::fs_ForkPrepare();
}

void fg_ForkParentOrChild()
{
	CSystemLinux::fs_ForkParentOrChild();
}

namespace NMib
{
	namespace NSys
	{
		// This allows
		void __attribute__((weak)) fg_InitBreakpad()
		{
		}

		void __attribute__((weak)) fg_DestroyBreakpad()
		{
		}
	}
} // Namespace NMib

#include <link.h>

using namespace NFunction;
namespace
{
	int fg_DlIterate(struct dl_phdr_info *_pInfo, size_t _Size, void *_pData)
	{
		TCFunction<int (struct dl_phdr_info *_pInfo, size_t _Size)> *pCallback = fg_AutoStaticCast(_pData);
		return (*pCallback)(_pInfo, _Size);
	}
}

namespace NMib
{
	namespace NSys
	{
		int g_OperatingSystemMajor = -1;
		int g_OperatingSystemMinor = 0;
		int g_OperatingSystemFix = 0;
		EOperatingSystemArch g_OperatingSystemArch = EOperatingSystemArch_Unknown;

		void fg_CreateSystemVersion();
	}
}

#include <sys/utsname.h>

bool NSys::fg_System_GetOperatingSystemVersion(int &o_Major, int &o_Minor, int &o_Fix, EOperatingSystemArch &o_Arch, bool _bForceUpdate)
{
	if (g_OperatingSystemMajor >= 0)
	{
		o_Major = g_OperatingSystemMajor;
		o_Minor = g_OperatingSystemMinor;
		o_Fix = g_OperatingSystemFix;
		o_Arch = g_OperatingSystemArch;
		return g_OperatingSystemMajor != 0;
	}

	g_OperatingSystemMajor = 0;

	utsname NameInfo;
	if (uname(&NameInfo))
		return false;

	(CStr::CParse("{}.{}.{}") >> g_OperatingSystemMajor >> g_OperatingSystemMinor >> g_OperatingSystemFix).f_Parse(NameInfo.release);

	CStrPtr Machine;
	Machine.f_SetConstPtr(NameInfo.machine, fg_StrLen(NameInfo.machine));

	if (Machine == "i386" || Machine == "i486" || Machine == "i586" || Machine == "i686")
		g_OperatingSystemArch = EOperatingSystemArch_X86;
	else if (Machine == "x86_64")
		g_OperatingSystemArch = EOperatingSystemArch_X64;
	else if (Machine == "aarch64")
		g_OperatingSystemArch = EOperatingSystemArch_Arm64;
	else
	{
		DMibFastCheck(false);
		g_OperatingSystemArch = EOperatingSystemArch_Unknown;
	}

	o_Major = g_OperatingSystemMajor;
	o_Minor = g_OperatingSystemMinor;
	o_Fix = g_OperatingSystemFix;
	o_Arch = g_OperatingSystemArch;

	return true;
}

#if defined(DArchitecture_arm64)
namespace NMib::NSys
{
	umint g_ThreadSelfOffset = 0;
}
#endif

void NSys::fg_CreateSystemVersion()
{
	if (CSystem::ms_PlatformVersion != 0)
		return;

#if defined(DMibConfig_LinuxOptimizeGlibcThreadLocals) && !defined(DMibStaticThreadLocals)
	fg_Glibc_InitializeThreadLocalLayout();
#endif

#if defined(DArchitecture_arm64)
	{
		umint ThreadLocal;
		asm volatile("mrs %0, TPIDR_EL0" : "=r" (ThreadLocal));
		g_ThreadSelfOffset = ThreadLocal - pthread_self();
	}
#endif

	if (g_OperatingSystemMajor < 0)
	{
		int Dummy;
		EOperatingSystemArch Arch;

		if (!fg_System_GetOperatingSystemVersion(Dummy, Dummy, Dummy, Arch))
			DMibPDebugBreak; // Not supported
	}

	CSystem::ms_PlatformVersion = g_OperatingSystemMajor * 1'000'000 + g_OperatingSystemMinor * 1'000 + g_OperatingSystemFix;

	if (CSystem::ms_PlatformVersion < 2'006'028)
	{
		// The synchronization primitives issue FUTEX_*_PRIVATE, FUTEX_WAIT_BITSET
		// and FUTEX_LOCK_PI syscalls unconditionally (kernel 2.6.28+). On older
		// kernels those fail with ENOSYS/EINVAL, wakes are silently lost and
		// waiters hang, so fail loudly up front instead. This can run from
		// .preinit_array with malloc overridden before the memory manager is
		// initialized, so only raw syscalls and a trap are safe here — abort()
		// flushes stdio on older glibc, which touches libc state and locks
		static constexpr char c_KernelTooOld[] = "Malterlib requires Linux kernel 2.6.28 or later\n";
		[[maybe_unused]] auto Written = write(2, c_KernelTooOld, sizeof(c_KernelTooOld) - 1);
		__builtin_trap();
	}
}

namespace NMib
{
	namespace NSys
	{
		namespace NPrivate
		{
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
			void fg_InitBaseModuleAddress()
			{
				bool bFirst = true;

				struct dl_phdr_info FirstHeader;
				fg_MemClear(FirstHeader);

				TCFunction<int (struct dl_phdr_info *_pInfo, size_t _Size)> fIterate = [&](struct dl_phdr_info *_pInfo, size_t _Size) -> int
					{
						// We rely on the first image being the main executable
						if (bFirst)
						{
							bFirst = false;
							FirstHeader = *_pInfo;
						}
						return 0;
					}
				;

				dl_iterate_phdr(fg_DlIterate, &fIterate);

				if (bFirst)
					DMibPDebugBreak;

				Dl_info Info;
				dladdr((void *)&fg_CreateSystem, &Info);

				g_MainModuleBase = (umint)((uint8 const *)FirstHeader.dlpi_phdr - FirstHeader.dlpi_phdr->p_offset);
			}
#pragma clang diagnostic pop
		}
	}
}

extern "C"
{
	void *nontracked_malloc(size_t _Size) __THROW __wur
	{
		DMibFastCheck(g_bCanUseSystemMalloc);
#if DMibConfig_MalterlibMemoryManager_Debug
		return NMib::NMemory::CAllocator_NonTrackedHeap::f_AllocDebug(_Size, DMibPFile, DMibPLine, EHeapDebugFlag_Ignore);
#else
		return NMib::NMemory::CAllocator_NonTrackedHeap::f_Alloc(_Size);
#endif
	}

	void *nontracked_calloc(size_t _nItems, size_t _Size) __THROW __wur
	{
		DMibFastCheck(g_bCanUseSystemMalloc);
		umint Size = _nItems * _Size;
#if DMibConfig_MalterlibMemoryManager_Debug
		auto pMem = NMib::NMemory::CAllocator_NonTrackedHeap::f_AllocDebug(Size, DMibPFile, DMibPLine, EHeapDebugFlag_Ignore);
#else
		auto pMem = NMib::NMemory::CAllocator_NonTrackedHeap::f_Alloc(Size);
#endif
		fg_MemClear(pMem, Size);
		return pMem;
	}

	void *nontracked_realloc(void *_pMemory, size_t _Size) __THROW
	{
		DMibFastCheck(g_bCanUseSystemMalloc);
#if DMibConfig_MalterlibMemoryManager_Debug
		return NMib::NMemory::CAllocator_NonTrackedHeap::f_ResizeDebug(_pMemory, _Size, 0, DMibPFile, DMibPLine, EHeapDebugFlag_Ignore);
#else
		return NMib::NMemory::CAllocator_NonTrackedHeap::f_Resize(_pMemory, _Size, 0, EAllocationFlag_SizeNotNeeded);
#endif
	}

	void nontracked_free(void *_pMemory) __THROW
	{
		DMibFastCheck(g_bCanUseSystemMalloc);
		return NMib::NMemory::CAllocator_NonTrackedHeap::f_FreeNoSize(_pMemory);
	}

	void nontracked_cfree(void *_pMemory) __THROW
	{
		DMibFastCheck(g_bCanUseSystemMalloc);
		return NMib::NMemory::CAllocator_NonTrackedHeap::f_FreeNoSize(_pMemory);
	}

	void *nontracked_memalign(size_t _Alignment, size_t _Size) __THROW __wur
	{
		DMibFastCheck(g_bCanUseSystemMalloc);
#if DMibConfig_MalterlibMemoryManager_Debug
		return NMib::NMemory::CAllocator_NonTrackedHeap::f_AllocAlignedDebug(_Size, _Alignment, DMibPFile, DMibPLine, EHeapDebugFlag_Ignore);
#else
		return NMib::NMemory::CAllocator_NonTrackedHeap::f_AllocAligned(_Size, _Alignment);
#endif
	}

	int nontracked_posix_memalign(void **_pOutput, size_t _Alignment, size_t _Size)
	{
		*_pOutput = nontracked_memalign(_Alignment, _Size);
		return 0;
	}

	void *nontracked_aligned_alloc(size_t _Alignment, size_t _Size)
	{
		return nontracked_memalign(_Alignment, _Size);
	}

	void *nontracked_valloc(size_t _Size) __THROW __wur
	{
		DMibFastCheck(g_bCanUseSystemMalloc);
#if DMibConfig_MalterlibMemoryManager_Debug
		return NMib::NMemory::CAllocator_NonTrackedHeap::f_AllocAlignedDebug(_Size, NMib::NSys::NPrivate::g_PageSize, DMibPFile, DMibPLine, EHeapDebugFlag_Ignore);
#else
		return NMib::NMemory::CAllocator_NonTrackedHeap::f_AllocAligned(_Size, NMib::NSys::NPrivate::g_PageSize);
#endif
	}

	void *nontracked_pvalloc(size_t _Size) __THROW __wur
	{
		DMibFastCheck(g_bCanUseSystemMalloc);
#if DMibConfig_MalterlibMemoryManager_Debug
		return NMib::NMemory::CAllocator_NonTrackedHeap::f_AllocAlignedDebug(_Size, NMib::NSys::NPrivate::g_PageSize, DMibPFile, DMibPLine, EHeapDebugFlag_Ignore);
#else
		return NMib::NMemory::CAllocator_NonTrackedHeap::f_AllocAligned(_Size, NMib::NSys::NPrivate::g_PageSize);
#endif
	}

	size_t nontracked_malloc_usable_size(void *_pMemory) __THROW
	{
		if (!_pMemory)
			return 0;

		DMibFastCheck(g_bCanUseSystemMalloc);
		return NMib::NMemory::CAllocator_NonTrackedHeap::f_Size(_pMemory);
	}
}

void NSys::fg_Process_AllowInvalidExit(bool _bAllow)
{
}

extern "C" void fg_InitMalterlib();

#ifdef DMibSanitizerEnabled_Thread
void fg_Malterlib_MakeActive_TSan();
#endif

namespace NMib
{
	umint g_bCreatedSystem = false;
}

void fg_ReportCurrentException()
{
	if (!__cxxabiv1::__cxa_current_primary_exception())
		return;

	try
	{
		throw;
	}
	catch (NException::CExceptionBase const &_Exception)
	{
		CStrNonTracked ExceptionInfo;
		ExceptionInfo += CStrNonTracked::CFormat(DMibPFileLineFormat " Uncaught exception of type: {}\n") << _Exception.f_GetFile() << _Exception.f_GetLine() << _Exception.f_GetClass();
		ExceptionInfo += CStrNonTracked::CFormat("\t{}\n") << _Exception.f_GetErrorStrNonTracked();
		NMib::NSys::fg_System_ReportContractViolation(ExceptionInfo);
		NSys::fg_ConsoleErrorOutput(ExceptionInfo);
	}
	catch (std::exception const &_Exception)
	{
		CStrNonTracked ExceptionInfo;
		ExceptionInfo += "Uncaught exception of type inherited from: std::exception\n";
		ExceptionInfo += CStrNonTracked::CFormat("	Error: {}\n") << _Exception.what();
		NMib::NSys::fg_System_ReportContractViolation(ExceptionInfo);
		NSys::fg_ConsoleErrorOutput(ExceptionInfo);
	}
	catch (...)
	{
		CStrNonTracked ExceptionInfo;
		ExceptionInfo += "Uncaught exception of type: Unknown\n";
		NMib::NSys::fg_System_ReportContractViolation(ExceptionInfo);
		NSys::fg_ConsoleErrorOutput(ExceptionInfo);
	}
}

static std::unexpected_handler gs_fDefaultUnexpectedHandler = nullptr;
void fg_UnexpectedExceptionHandler()
{
	fg_ReportCurrentException();
	if (gs_fDefaultUnexpectedHandler)
		gs_fDefaultUnexpectedHandler();
	else
		abort();
}

static std::terminate_handler gs_fDefaultTerminateHandler = nullptr;

void fg_TerminateHandler()
{
	fg_ReportCurrentException();
	if (gs_fDefaultTerminateHandler)
		gs_fDefaultTerminateHandler();
	else
		abort();
}

#if defined(DMibSanitizerEnabled_Address) && !defined(DMibPSizedDestructors)
module_export assure_used extern "C" int __asan_on_delete(void *_pMemory, size_t _Size)
{
	return NMib::NMemory::CCaptureDefaultDelete::fs_ReportDelete(_pMemory, _Size);
}
#endif

namespace NMib::NSys
{
#ifdef DMibInitInPreInitArray
	void fg_CreateSystem_Early(char **_pEnvironment)
	{
		__environ = _pEnvironment;
		environ = _pEnvironment;
		NSys::fg_CreateSystem();
	}
#endif
}

namespace NMib::NSys::NPrivate
{
	constinit umint g_PageSize = 0;
}

void NSys::fg_CreateSystem()
{
	if (g_bCreatedSystem)
		return;

#ifdef DUseGlibcDummyThreadLocalLevel2
	CGlibcDummyThreadLocalLevel2 DummyThreadLocalLevel2;
#endif

	NPrivate::g_PageSize = sysconf(_SC_PAGE_SIZE);

	fg_CreateSystemVersion();

#ifdef DUseGlibcDummyThreadLocalLevel2
	fg_Glibc_InstallDummyThreadLocalLevel2(DummyThreadLocalLevel2);
#endif

#ifdef DMibConfig_OverrideSystemMalloc
	g_bMemoryManagerNeededAfterDestroy = true;
#endif
	g_bCreatedSystem = true;

	NMib::NSys::NPrivate::g_PageSize = getpagesize();

	// Cannot use malloc here

#ifdef DMibDynamicLibrary
	g_bIsSharedLibrary = true;
#else
	g_bIsSharedLibrary = false;
#endif

	if (!g_bIsSharedLibrary)
		signal(SIGPIPE, SIG_IGN);

	g_VirtualMap.f_Construct();

	if (g_OperatingSystemMajor < 0)
	{
		int Dummy;
		EOperatingSystemArch Arch;

		if (!fg_System_GetOperatingSystemVersion(Dummy, Dummy, Dummy, Arch))
			DMibPDebugBreak; // Not supported
	}

	g_bCreatingSystemDone = true;

	auto pSystemMemory = (void *)NMib::g_SystemMemory;
	auto pSystem = new(pSystemMemory) CSystemLinux();
	static_assert(alignof(CSystemLinux) <= umint(DMibPMemoryCacheLineSize), "Aligment error");

	NSys::fg_Compiler_MakeActive(&pSystemMemory);
	NSys::fg_Compiler_MakeActive(&pSystem);
	DMibFastCheck((void *)pSystem == pSystemMemory);

	gs_fDefaultTerminateHandler = std::set_terminate(&fg_TerminateHandler);
	gs_fDefaultUnexpectedHandler = std::set_unexpected(&fg_UnexpectedExceptionHandler);

#ifndef DMibPAutomaticSystemCreation
	NMib::g_pSys = pSystem;
#endif

	g_bCanUseSystemMalloc = true;

#ifdef DUseGlibcDummyThreadLocalLevel2
	fg_Glibc_ReplaceDummyThreadLocalLevel2(DummyThreadLocalLevel2);
#endif

	g_bCanStackTrace = true;

	// Can use malloc from here on

	NPrivate::fg_InitBaseModuleAddress();
	NLocal::fg_GetSymbols(); // This uses malloc so needs to be run after memory manager is initialized
	NPrivate::fg_SetupLimits();
	fg_Linux_InitThreadPriorityLimits();
	fg_Linux_InitThreadSpawn();

	if (!g_bIsSharedLibrary) // Only use pthread_atfork in non-dylibs as atfork handlers cannot be unregistered before dlclose
		pthread_atfork(&CSystemLinux::fs_ForkPrepare, &CSystemLinux::fs_ForkParent, &CSystemLinux::fs_ForkChild);

	//atexit(&fg_DestroySystemAtExit);

	fg_LoadLibraries();

	setlinebuf(stdout); // Default to line buffered output
	setlinebuf(stderr); // Default to line buffered output

	{
		TCVector<CStr> Parameters = fg_GetCommandLineParams<CStr>();

		auto iParam = Parameters.f_GetIterator();
		for (; iParam; ++iParam)
		{
			if (iParam->f_StartsWith("--OutputPID"))
			{
				CStr Error;
				if (iParam->f_StartsWith("--OutputPID "))
				{
					CStr PipeNames = iParam->f_Extract(fg_StrLen("--OutputPID "));
					CStr StdErrPipeName = NMib::NFile::CFile::fs_GetPath(PipeNames) + "/NamePipeStdErr_" + NMib::NFile::CFile::fs_GetFile(PipeNames);
					CStr StdInPipeName = NMib::NFile::CFile::fs_GetPath(PipeNames) + "/NamePipeStdIn_" + NMib::NFile::CFile::fs_GetFile(PipeNames);

					// Std in pipe has to be opened first, otherwise it might hang
					if (!StdErrPipeName.f_IsEmpty())
					{
						int Pipe = open(StdErrPipeName.f_GetStr(), fg_GetUnixOpenFlags() | O_WRONLY, S_IWUSR);

						if (Pipe == -1)
							Error = NMib::NPlatform::fg_FormatErrno("open (named stderr pipe)", errno);
						else
						{
							fg_SetUnixHandleOptions(Pipe);

							if (dup2(Pipe, 2) == -1)
								Error = NMib::NPlatform::fg_FormatErrno("dup2 (named stderr pipe)", errno);
						}
					}

					DMibConOutRaw((CFStr256::CFormat("bdda0079-b6eb-41ac-88d0-01b50e8be939 {nfh} {}\n") << (umint)getpid() << Error.f_ReplaceChar('\n', '\r')).f_GetStr());

					if (!StdInPipeName.f_IsEmpty())
					{
						int Pipe = open(StdInPipeName.f_GetStr(), fg_GetUnixOpenFlags() | O_RDONLY, S_IRUSR);

						if (Pipe == -1)
							Error = NMib::NPlatform::fg_FormatErrno("open (named stdin pipe)", errno);
						else
						{
							fg_SetUnixHandleOptions(Pipe);

							if (dup2(Pipe, 0) == -1)
								Error = NMib::NPlatform::fg_FormatErrno("dup2 (named stdin pipe)", errno);
						}
					}
				}
				else
					DMibConOutRaw((CFStr256::CFormat("bdda0079-b6eb-41ac-88d0-01b50e8be939 {nfh} {}\n") << (umint)getpid() << Error.f_ReplaceChar('\n', '\r')).f_GetStr());

				break;
			}
		}
	}

	pSystem->f_LoadLibraries();

	pSystem->f_Init();

	pSystem->f_InitModule();
	fg_InitBreakpad();

#ifdef DMibConfig_LinuxPThreadMonitoring
	umint ThisUID = NSys::fg_Thread_GetCurrentUID();
	pSystem->f_ThreadLocalCreateThread(ThisUID, 0);

	fg_InitializePThreadNotifications();
	fg_InitMalterlibAllEnumOtherThreads();
#endif

	pSystem->f_InitModuleThreaded();

#ifdef DMibSanitizerEnabled_Thread
	fg_Malterlib_MakeActive_TSan();
#endif
}

constinit NMib::NAtomic::TCAtomic<bool> g_bSysDeleted{false};

#ifndef DMibConfig_LinuxPThreadMonitoring
void NSys::fg_Thread_DestroyLocalContext(void (*_fDestroy)())
{
	_fDestroy();
	g_bThreadLocalContextDestroyed.f_Store(true, NAtomic::gc_MemoryOrder_Relaxed);
}
#endif

void NSys::fg_DestroySystem()
{
	if (g_bCreatedSystem && !g_bSysDeleted)
	{
		auto pSys = fg_GetLocalSys();

		pSys->f_DestroyThreadSpecific();
		// Host threads can still exit while this module destroys its remaining thread locals.

		{
#if defined(DMibConfig_LinuxPThreadMonitoring) && defined(DMibDynamicLibrary)
			DMibLock(g_ThreadCreationNotificationLock);
#elif defined(DMibConfig_LinuxPThreadMonitoring)
			DMibLock(g_ThreadNotificationLock);
#endif
			// Finish any in-flight creation callback before subsystem teardown clears its TLS.
			g_bSysDeleted = true;
		}

		pSys->f_ExitModule();

		// We need to flush these before the buffer memory is deleted
		fflush(stdout);
		fflush(stderr);

		fg_DestroyBreakpad();

		pSys->f_Destruct();
		if (pSys->m_bForkedChild)
			return;
		pSys->~CSystemLinux();

		g_VirtualMap.f_Destruct();
		g_VirtualMapLock.f_Destruct();
	}
}

bool NSys::fg_System_BeingDebugged()
{
	CStrNonTracked StatusPath = CStrNonTracked::CFormat("/proc/{}/status") << (umint)getpid();
	auto FileData = fg_ReadProcFS<CStrNonTracked>(StatusPath);

	auto pParse = FileData.f_GetArray();

	while (*pParse)
	{
		auto *pStart = pParse;
		fg_ParseToEndOfLine(pParse);
		if (fg_StrStartsWith(pStart, "TracerPid:"))
		{
			pStart += fg_StrLen("TracerPid:");
			if (pStart < pParse)
			{
				fg_ParseWhiteSpace(pStart);
				if (fg_CharIsNumber(*pStart))
				{
					CFStr256 Str(pStart, pParse - pStart);

					uint32 PID = Str.f_ToInt(uint32(0));

					if (PID)
						return true;
				}
			}
		}
		fg_ParseEndOfLine(pParse);
	}

	return false;
}

namespace
{
	CStr fg_GetProgramUserName()
	{
		NMib::NStr::CStr FileName = NMib::NFile::CFile::fs_GetFileNoExt(NSys::NFile::fg_GetProgramPath());
		aint iFind = FileName.f_FindReverse("_x");
		if (iFind >= 0)
			FileName = FileName.f_Left(iFind);

		return "." + FileName;
	}

	CStrNonTracked fg_GetProgramUserNameNonTracked()
	{
		NMib::NStr::CStrNonTracked FileName = NMib::NFile::CFile::fs_GetFileNoExt(NSys::NFile::fg_GetProgramPathNonTracked());
		aint iFind = FileName.f_FindReverse("_x");
		if (iFind >= 0)
			FileName = FileName.f_Left(iFind);

		return "." + FileName;
	}
}

#include <pwd.h>

NMib::NStr::CStr NSys::NFile::fg_GetUserHomeDirectory()
{
	NMib::NStr::CStr HomeDir = fg_GetSys()->f_GetEnvironmentVariable("HOME");

	if (!HomeDir.f_IsEmpty())
		return HomeDir;

	NMib::NPlatform::CGetPwUidState State;
	auto *pPasswd = fg_Helper_GetPwUid(getuid(), State);
	if (pPasswd && pPasswd->pw_dir && pPasswd->pw_dir[0])
		return CStr(pPasswd->pw_dir);

	return fg_GetProgramDirectory();
}

NMib::NStr::CStr NSys::NFile::fg_GetLogDirectory()
{
	return fg_GetUserLocalProgramDirectory();
}

NMib::NStr::CStrNonTracked NSys::NFile::fg_GetLogDirectoryNonTracked()
{
	return fg_GetUserLocalProgramDirectoryNonTracked();
}

NMib::NStr::CStrNonTracked NSys::NFile::fg_GetUserHomeDirectoryNonTracked()
{
	NMib::NStr::CStrNonTracked HomeDir = fg_Process_GetEnvironmentVariable_NonProtected(CStrNonTracked("HOME"));

	if (!HomeDir.f_IsEmpty())
		return HomeDir;

	NMib::NPlatform::CGetPwUidState State;
	auto *pPasswd = fg_Helper_GetPwUid(getuid(), State);
	if (pPasswd && pPasswd->pw_dir && pPasswd->pw_dir[0])
		return CStrNonTracked(pPasswd->pw_dir);

	return fg_GetProgramDirectoryNonTracked();
}

NMib::NStr::CStr NSys::NFile::fg_GetUserLocalProgramDirectory()
{
	NMib::NStr::CStr FileName = fg_GetProgramUserName();

	return NMib::NFile::CFile::fs_AppendPath(fg_GetUserHomeDirectory(), FileName);
}

NMib::NStr::CStr NSys::NFile::fg_GetUserLocalProgramCacheDirectory()
{
	NMib::NStr::CStr FileName = fg_GetProgramUserName();

	return NMib::NFile::CFile::fs_AppendPath(fg_GetUserHomeDirectory(), FileName);
}

NMib::NStr::CStrNonTracked NSys::NFile::fg_GetUserLocalProgramDirectoryNonTracked()
{
	NMib::NStr::CStrNonTracked FileName = fg_GetProgramUserNameNonTracked();

	return NMib::NFile::CFile::fs_AppendPath(fg_GetUserHomeDirectoryNonTracked(), FileName);
}

NMib::NStr::CStrNonTracked NSys::NFile::fg_GetUserLocalProgramCacheDirectoryNonTracked()
{
	NMib::NStr::CStrNonTracked FileName = fg_GetProgramUserNameNonTracked();

	return NMib::NFile::CFile::fs_AppendPath(fg_GetUserHomeDirectoryNonTracked(), FileName);
}

NStr::CStr NSys::NFile::fg_GetUserProgramDirectory()
{
	return NSys::NFile::fg_GetUserLocalProgramDirectory();
}

NStr::CStrNonTracked NSys::NFile::fg_GetUserProgramDirectoryNonTracked()
{
	return NSys::NFile::fg_GetUserLocalProgramDirectoryNonTracked();
}

NStr::CStr NSys::NFile::fg_GetTemporaryDirectory()
{
	NMib::NStr::CStr TmpDir = fg_GetSys()->f_GetEnvironmentVariable("TMPDIR");
	if (TmpDir.f_IsEmpty())
		TmpDir = fg_GetSys()->f_GetEnvironmentVariable("TMP");
	if (TmpDir.f_IsEmpty())
		TmpDir = fg_GetSys()->f_GetEnvironmentVariable("TEMP");
	if (TmpDir.f_IsEmpty())
		TmpDir = fg_GetSys()->f_GetEnvironmentVariable("TEMPDIR");
	if (!TmpDir.f_IsEmpty())
		return NMib::NFile::CFile::fs_AppendPath(TmpDir, fg_GetProgramUserName());
	return "/tmp";
}

NStr::CStrNonTracked NSys::NFile::fg_GetTemporaryDirectoryNonTracked()
{
	NMib::NStr::CStrNonTracked TmpDir = fg_Process_GetEnvironmentVariable_NonProtected(CStrNonTracked("TMPDIR"));
	if (TmpDir.f_IsEmpty())
		TmpDir = fg_Process_GetEnvironmentVariable_NonProtected(CStrNonTracked("TMP"));
	if (TmpDir.f_IsEmpty())
		TmpDir = fg_Process_GetEnvironmentVariable_NonProtected(CStrNonTracked("TEMP"));
	if (TmpDir.f_IsEmpty())
		TmpDir = fg_Process_GetEnvironmentVariable_NonProtected(CStrNonTracked("TEMPDIR"));
	if (!TmpDir.f_IsEmpty())
		return NMib::NFile::CFile::fs_AppendPath(TmpDir, fg_GetProgramUserNameNonTracked());
	return "/tmp";
}

NStr::CStr NSys::NFile::fg_GetRawTemporaryDirectory()
{
	NMib::NStr::CStr TmpDir = fg_GetSys()->f_GetEnvironmentVariable("TMPDIR");
	if (TmpDir.f_IsEmpty())
		TmpDir = fg_GetSys()->f_GetEnvironmentVariable("TMP");
	if (TmpDir.f_IsEmpty())
		TmpDir = fg_GetSys()->f_GetEnvironmentVariable("TEMP");
	if (TmpDir.f_IsEmpty())
		TmpDir = fg_GetSys()->f_GetEnvironmentVariable("TEMPDIR");
	if (!TmpDir.f_IsEmpty())
	{
		umint Len = TmpDir.f_GetLen();
		if (TmpDir[Len - 1] == '/')
			return TmpDir.f_Left(Len - 1);
		return TmpDir;
	}
	return "/tmp";
}

NStr::CStrNonTracked NSys::NFile::fg_GetRawTemporaryDirectoryNonTracked()
{
	NMib::NStr::CStrNonTracked TmpDir = fg_Process_GetEnvironmentVariable_NonProtected(CStrNonTracked("TMPDIR"));
	if (TmpDir.f_IsEmpty())
		TmpDir = fg_Process_GetEnvironmentVariable_NonProtected(CStrNonTracked("TMP"));
	if (TmpDir.f_IsEmpty())
		TmpDir = fg_Process_GetEnvironmentVariable_NonProtected(CStrNonTracked("TEMP"));
	if (TmpDir.f_IsEmpty())
		TmpDir = fg_Process_GetEnvironmentVariable_NonProtected(CStrNonTracked("TEMPDIR"));
	if (!TmpDir.f_IsEmpty())
	{
		umint Len = TmpDir.f_GetLen();
		if (TmpDir[Len - 1] == '/')
			return TmpDir.f_Left(Len - 1);
		return TmpDir;
	}
	return "/tmp";
}

namespace NMib
{
	namespace NSys
	{
		namespace NFile
		{
			template <typename tf_CStr>
			tf_CStr fg_GetProgramDirectoryGeneral()
			{
				tf_CStr ExePath = typename tf_CStr::CFormat("/proc/{}/exe") << (umint)getpid();
				tf_CStr FullPath = fg_ResolveSymbolicLink<tf_CStr>(ExePath);
				return NMib::NFile::CFile::fs_GetPath(FullPath);
			}

			template <typename tf_CStr>
			tf_CStr fg_GetProgramPathGeneral()
			{
				tf_CStr ExePath = typename tf_CStr::CFormat("/proc/{}/exe") << (umint)getpid();
				tf_CStr FullPath = fg_ResolveSymbolicLink<tf_CStr>(ExePath);
				return FullPath.f_RemoveSuffix(" (deleted)");
			}
		}
	}
}

CStr NSys::NFile::fg_GetProgramDirectory()
{
	return fg_GetProgramDirectoryGeneral<CStr>();
}

CStrNonTracked NSys::NFile::fg_GetProgramDirectoryNonTracked()
{
	return fg_GetProgramDirectoryGeneral<CStrNonTracked>();
}

CStr NSys::NFile::fg_GetProgramPath()
{
	return fg_GetProgramPathGeneral<CStr>();
}

CStrNonTracked NSys::NFile::fg_GetProgramPathNonTracked()
{
	return fg_GetProgramPathGeneral<CStrNonTracked>();
}

CStr NSys::NFile::fg_GetProgramPathForExecutableContents()
{
	return CStr::CFormat("/proc/{}/exe") << (umint)getpid();
}

NMib::NStr::CStr NSys::NFile::fg_GetModulePath(void *_pCode)
{
	Dl_info ModuleInfo;
	if (dladdr(_pCode, &ModuleInfo) != 0)
	{
		if ((umint)ModuleInfo.dli_fbase == g_MainModuleBase)
			return fg_GetProgramPath();
		return ModuleInfo.dli_fname;
	}
	else
		return NMib::NStr::CStr();
}

NMib::NStr::CStrNonTracked NSys::NFile::fg_GetModulePathNonTracked(void *_pCode)
{
	Dl_info ModuleInfo;
	if (dladdr(_pCode, &ModuleInfo) != 0)
	{
		if ((umint)ModuleInfo.dli_fbase == g_MainModuleBase)
			return fg_GetProgramPathNonTracked();
		return ModuleInfo.dli_fname;
	}
	else
		return NMib::NStr::CStrNonTracked();
}

#ifndef FICLONE
#	define FICLONE _IOW(0x94, 9, int) // NOLINT(malterlib-macro-naming)
#endif
#ifndef FS_IOC_GETFLAGS
#	define FS_IOC_GETFLAGS _IOR('f', 1, long) // NOLINT(malterlib-macro-naming)
#endif
#ifndef FS_IOC_SETFLAGS
#	define FS_IOC_SETFLAGS _IOW('f', 2, long) // NOLINT(malterlib-macro-naming)
#endif

// Returns zero on a same-filesystem reflink, errno on failure.
// Fresh metadata preserves creation defaults; otherwise restore source ownership, mode, attributes and timestamps.
static int fsg_CloneFile(NMib::NStr::CStr const &_FileFrom, NMib::NStr::CStr const &_FileTo, bool _bFreshMetadata)
{
	// Use nonblocking open so a FIFO cannot hang before the regular-file check.
	int SourceFile = open(_FileFrom, fg_GetUnixOpenFlags() | O_RDONLY | O_NONBLOCK);
	if (SourceFile < 0)
		return errno;

	auto CloseSource = g_OnScopeExit / [&]
		{
			close(SourceFile);
		}
	;

	struct stat SourceStat;
	if (fstat(SourceFile, &SourceStat) != 0)
		return errno;

	if (!S_ISREG(SourceStat.st_mode))
		return EINVAL;

	// Respect the same advisory locks as the CFile fallback.
	if (flock(SourceFile, LOCK_SH | LOCK_NB) != 0)
		return errno;

	// Create duplicates restrictively until ownership is set; source set-ID bits on a caller-owned inode could escalate privileges.
	int DestFile = open(_FileTo, fg_GetUnixOpenFlags() | O_WRONLY | O_CREAT | O_EXCL, _bFreshMetadata ? 0666 : 0600);
	if (DestFile < 0)
		return errno;

	auto CloseDest = g_OnScopeExit / [&]
		{
			close(DestFile);
		}
	;

	if (flock(DestFile, LOCK_SH | LOCK_NB) != 0)
	{
		int Error = errno;
		unlink(_FileTo);
		return Error;
	}

	if (ioctl(DestFile, FICLONE, SourceFile) != 0)
	{
		int Error = errno;
		unlink(_FileTo);
		return Error;
	}

	if (!_bFreshMetadata)
	{
		auto fFail = [&]() -> int
			{
				int Error = errno;
				unlink(_FileTo);
				return Error;
			}
		;

		// Set ownership before restoring set-ID bits; chown also clears them. EPERM leaves caller ownership,
		// where restored set-ID bits confer no privilege the caller lacks.
		if (fchown(DestFile, SourceStat.st_uid, SourceStat.st_gid) != 0 && errno != EPERM)
			return fFail();

		NContainer::TCVector<char> SourceNames;
		ssize_t SourceNamesLen = flistxattr(SourceFile, nullptr, 0);
		if (SourceNamesLen < 0)
			return fFail();

		if (SourceNamesLen > 0)
		{
			SourceNames.f_SetLen((umint)SourceNamesLen + 1);
			SourceNamesLen = flistxattr(SourceFile, SourceNames.f_GetArray(), (size_t)SourceNamesLen);
			if (SourceNamesLen < 0)
				return fFail();

			NContainer::TCVector<char> Value;
			umint iName = 0;
			while (iName < (umint)SourceNamesLen)
			{
				char const *pName = SourceNames.f_GetArray() + iName;

				ssize_t ValueLen = fgetxattr(SourceFile, pName, nullptr, 0);
				if (ValueLen < 0)
				{
					if (errno == ENODATA)
					{
						iName += strlen(pName) + 1;
						continue;
					}
					return fFail();
				}

				Value.f_SetLen((umint)ValueLen);
				if (ValueLen > 0)
				{
					ValueLen = fgetxattr(SourceFile, pName, Value.f_GetArray(), (size_t)ValueLen);
					if (ValueLen < 0)
						return fFail();
				}

				if (fsetxattr(DestFile, pName, Value.f_GetArray(), (size_t)ValueLen, 0) != 0)
					return fFail();

				iName += strlen(pName) + 1;
			}
		}

		// Remove destination-only attributes, including inherited ACLs that could grant access beyond the source policy.
		{
			ssize_t DestNamesLen = flistxattr(DestFile, nullptr, 0);
			if (DestNamesLen < 0)
				return fFail();

			if (DestNamesLen > 0)
			{
				NContainer::TCVector<char> DestNames;
				DestNames.f_SetLen((umint)DestNamesLen + 1);
				DestNamesLen = flistxattr(DestFile, DestNames.f_GetArray(), (size_t)DestNamesLen);
				if (DestNamesLen < 0)
					return fFail();

				umint iDestName = 0;
				while (iDestName < (umint)DestNamesLen)
				{
					char const *pDestName = DestNames.f_GetArray() + iDestName;

					bool bOnSource = false;
					umint iSourceName = 0;
					while (iSourceName < (umint)SourceNamesLen)
					{
						char const *pSourceName = SourceNames.f_GetArray() + iSourceName;
						if (strcmp(pDestName, pSourceName) == 0)
						{
							bOnSource = true;
							break;
						}
						iSourceName += strlen(pSourceName) + 1;
					}

					if (!bOnSource && fremovexattr(DestFile, pDestName) != 0 && errno != ENODATA)
						return fFail();

					iDestName += strlen(pDestName) + 1;
				}
			}
		}

		// Prune inherited ACLs before chmod can enable their named-user entries through the ACL mask.
		if (fchmod(DestFile, SourceStat.st_mode & 07777) != 0)
			return fFail();

		struct timespec Times[2] = {SourceStat.st_atim, SourceStat.st_mtim};
		if (futimens(DestFile, Times) != 0)
			return fFail();

		// Copy inode flags last so immutable flags cannot block metadata writes. Unsupported or privileged flags are best effort.
		{
			long SourceFlags = 0;
			if (ioctl(SourceFile, FS_IOC_GETFLAGS, &SourceFlags) == 0)
			{
				long DestFlags = 0;
				if (ioctl(DestFile, FS_IOC_GETFLAGS, &DestFlags) == 0 && DestFlags != SourceFlags)
				{
					if (ioctl(DestFile, FS_IOC_SETFLAGS, &SourceFlags) != 0 && errno != EPERM && errno != EOPNOTSUPP && errno != ENOTTY)
						return fFail();
				}
			}
		}
	}

	return 0;
}

// Copies file data inside the kernel; on same-filesystem XFS/Btrfs this can itself perform a reflink copy.
// Returns false when unsupported so the caller can fall back to a userspace copy.
static bool fsg_TryCopyFileRange(NMib::NStr::CStr const &_FileFrom, NMib::NStr::CStr const &_FileTo)
{
#ifdef __NR_copy_file_range
	int SourceFile = open(_FileFrom, fg_GetUnixOpenFlags() | O_RDONLY);
	if (SourceFile < 0)
		return false;

	auto CloseSource = g_OnScopeExit / [&]
		{
			close(SourceFile);
		}
	;

	struct stat SourceStat;
	if (fstat(SourceFile, &SourceStat) != 0)
		return false;

	if (!S_ISREG(SourceStat.st_mode))
		return false;

	// Zero-sized procfs/sysfs files may yield data; use the read-based fallback.
	if (SourceStat.st_size == 0)
		return false;

	// Shared advisory lock, same as a CFile read open with sharing — see fsg_CloneFile
	if (flock(SourceFile, LOCK_SH | LOCK_NB) != 0)
		return false;

	// Only remove files created here on failure. lstat treats dangling symlinks as existing so cleanup preserves them.
	struct stat DestEntryStat;
	bool bDestExisted = lstat(_FileTo, &DestEntryStat) == 0;

	// Use default permissions to avoid exposing source special bits during copying.
	// Do not truncate until copy_file_range succeeds; an unsupported fast path must preserve the destination for fallback.
	int DestFile = open(_FileTo, fg_GetUnixOpenFlags() | O_WRONLY | O_CREAT, 0644);
	if (DestFile < 0)
		return false;

	auto CloseDest = g_OnScopeExit / [&]
		{
			close(DestFile);
		}
	;

	auto fFail = [&]() -> bool
		{
			if (!bDestExisted)
				unlink(_FileTo);
			return false;
		}
	;

	// Respect existing destination locks just as the write fallback does.
	if (flock(DestFile, LOCK_SH | LOCK_NB) != 0)
		return fFail();

	// Use syscall directly to avoid depending on the glibc 2.27+ copy_file_range symbol
	off_t Remaining = SourceStat.st_size;
	while (Remaining > 0)
	{
		ssize_t nCopied = syscall(__NR_copy_file_range, SourceFile, nullptr, DestFile, nullptr, (size_t)Remaining, 0u);
		if (nCopied <= 0)
			return fFail();
		Remaining -= nCopied;
	}

	if (ftruncate(DestFile, SourceStat.st_size) != 0)
		return fFail();

	// Match CFile's fixed 0644 write-open policy before the caller applies read-only and executable attributes.
	if (fchmod(DestFile, 0644) != 0)
		return fFail();

	// Network file systems can report a failed write when the file is closed
	CloseDest.f_Clear();
	if (close(DestFile) != 0)
		return fFail();

	return true;
#else
	return false;
#endif
}

void NSys::NFile::fg_Duplicate(NMib::NStr::CStr const &_FileFrom, NMib::NStr::CStr const &_FileTo)
{
	if (int Error = fsg_CloneFile(_FileFrom, _FileTo, false))
		DMibErrorFile(NMib::NPlatform::fg_FormatErrno(CStr::CFormat("clone('{}', '{}')") << _FileFrom << _FileTo, Error));
}

bool NSys::NFile::fg_TryDuplicate(NMib::NStr::CStr const &_FileFrom, NMib::NStr::CStr const &_FileTo)
{
	return fsg_CloneFile(_FileFrom, _FileTo, false) == 0;
}

bool NSys::NFile::fg_TryCloneData(NMib::NStr::CStr const &_FileFrom, NMib::NStr::CStr const &_FileTo)
{
	return fsg_CloneFile(_FileFrom, _FileTo, true) == 0;
}

void NSys::NFile::fg_Copy(NMib::NStr::CStr const &_FileFrom, NMib::NStr::CStr const &_FileTo)
{
	if (!fsg_TryCopyFileRange(_FileFrom, _FileTo))
		NMib::NFile::CFile::fs_CopyFileRaw(_FileFrom, _FileTo);

	// Copy the attributes
	{
		NMib::NFile::EFileAttrib Attribs = NMib::NFile::CFile::fs_GetAttributes(_FileFrom);
		NMib::NFile::CFile::fs_SetAttributes(_FileTo, Attribs);
	}
}

void NSys::NFile::fg_Rename(NMib::NStr::CStr const &_FileFrom, NMib::NStr::CStr const &_FileTo)
{
	if (rename(_FileFrom, _FileTo))
	{
		auto ErrNo = errno;
		if (ErrNo == EXDEV)
		{
			// Trying to rename between volumes, retry with copy/delete only if file
			auto Attribs = NMib::NFile::CFile::fs_GetAttributes(_FileFrom);
			if (!(Attribs & NMib::NFile::EFileAttrib_Directory) && !(Attribs & NMib::NFile::EFileAttrib_Link))
			{
				NMib::NFile::CFile::fs_CopyFile(_FileFrom, _FileTo);
				NMib::NFile::CFile::fs_DeleteFile(_FileFrom);
				return;
			}
		}
		DMibErrorFile(NMib::NPlatform::fg_FormatErrno(CStr::CFormat("rename('{}', '{}')") << _FileFrom << _FileTo, ErrNo));
	}
}

void NSys::NFile::fg_AtomicReplace(NMib::NStr::CStr const &_FileFrom, NMib::NStr::CStr const &_FileTo)
{
	return fg_Rename(_FileFrom, _FileTo);
}

void NSys::NFile::fg_Copy(NMib::NStr::CStr const &_FileFrom, NMib::NStr::CStr const &_FileTo, NMib::NFile::CFileProgress &_Progress)
{
	if (!fsg_TryCopyFileRange(_FileFrom, _FileTo))
		NMib::NFile::CFile::fs_CopyFileRaw(_FileFrom, _FileTo);

	// Copy the attributes
	{
		NMib::NFile::EFileAttrib Attribs = NMib::NFile::CFile::fs_GetAttributes(_FileFrom);
		NMib::NFile::CFile::fs_SetAttributes(_FileTo, Attribs);
	}
}

void NSys::NFile::fg_Rename(NMib::NStr::CStr const &_FileFrom, NMib::NStr::CStr const &_FileTo, NMib::NFile::CFileProgress &_Progress)
{
	return fg_Rename(_FileFrom, _FileTo);
}

void *NSys::NFile::fg_ChangeNotification_Open(CStr const &_FileName, NMib::NFile::EFileChange _OpenFlags, NMib::NThread::CSemaphoreAggregate *_pReportTo)
{
	return fg_GetLocalSys()->m_FileChangeNotificationContext->f_Open(_FileName, _OpenFlags, _pReportTo);
}

void NSys::NFile::fg_ChangeNotification_Close(void *_pNotification)
{
	fg_GetLocalSys()->m_FileChangeNotificationContext->f_Close(_pNotification);
}

bool NSys::NFile::fg_ChangeNotification_Changed(void *_pNotification)
{
	return fg_GetLocalSys()->m_FileChangeNotificationContext->f_Changed(_pNotification);
}

bool NSys::NFile::fg_ChangeNotification_GetNotification(void *_pNotification, NMib::NStr::CStr &_Path, NMib::NFile::EFileChangeNotification &_Notification, NMib::NStr::CStr &_PathFrom)
{
	return fg_GetLocalSys()->m_FileChangeNotificationContext->f_GetNotification(_pNotification, _Path, _Notification, _PathFrom);
}

bool NSys::NFile::fg_ChangeNotification_Supported()
{
	return NLocal::g_fInotifyInit && NLocal::g_fInotifyRmWatch && NLocal::g_fInotifyAddWatch;
}

// *************************************************************************************************************************
// Net Implementation
// *************************************************************************************************************************

#include "Malterlib_Core_PlatformImp_Linux_Net.imp.h"

// Constructs the shared poller on first use; returns null if the platform cannot provide an I/O loop.
NMib::NSys::ICIoLoop *NMib::NSys::fg_GetSharedIoLoop()
{
	return fg_GetLocalSys()->m_SharedIoLoop->f_GetLoop();
}

NSys::NNetwork::CAddress NSys::NNetwork::fg_CreateAddress(::NMib::NNetwork::ENetAddressType _Type, void const *_pData, umint _nDataBytes)
{
	return (NSys::NNetwork::CAddress)fg_GetLocalSys()->m_SocketContext->f_CreateAddress(_Type, _pData, _nDataBytes);
}

NSys::NNetwork::CAddress NSys::NNetwork::fg_CreateAddressFromNative(void const *_pAddress, umint _Size)
{
	return CPOSIXAddress::fs_FromNative(_pAddress, _Size).f_Detach();
}

NSys::NNetwork::CAddress NSys::NNetwork::fg_DuplicateAddress(NSys::NNetwork::CAddress _pAddress)
{
	DMibSafeCheck(_pAddress != nullptr, "Address is null!");
	return (NSys::NNetwork::CAddress)fg_GetLocalSys()->m_SocketContext->f_DuplicateAddress(*(CPOSIXAddress *)_pAddress);
}

::NMib::NNetwork::ENetAddressType NSys::NNetwork::fg_GetAddressType(NSys::NNetwork::CAddress _pAddress)
{
	DMibSafeCheck(_pAddress != nullptr, "Address is null!");
	return fg_GetLocalSys()->m_SocketContext->f_GetAddressType(*(CPOSIXAddress *)_pAddress);
}

uint32 NSys::NNetwork::fg_GetAddressScopeID(NSys::NNetwork::CAddress _pAddress)
{
	DMibSafeCheck(_pAddress != nullptr, "Address is null!");
	return static_cast<CPOSIXAddress const *>(_pAddress)->f_GetScopeID();
}

bool NSys::NNetwork::fg_GetAddressRaw(NSys::NNetwork::CAddress _pAddress, ::NMib::NNetwork::ENetAddressType _ExpectedType, void *o_pRawData, umint _nDataBytes)
{
	DMibSafeCheck(_pAddress != nullptr, "Address is null!");
	return fg_GetLocalSys()->m_SocketContext->f_GetAddressRaw(*(CPOSIXAddress *)_pAddress, _ExpectedType, o_pRawData, _nDataBytes);
}

NSys::NNetwork::CAddress NSys::NNetwork::fg_SetAddressRaw(NSys::NNetwork::CAddress _pAddress, ::NMib::NNetwork::ENetAddressType _Type, void const *_pRawData, umint _nDataBytes)
{
	DMibSafeCheck(_pAddress != nullptr, "Address is null!");
	return (NSys::NNetwork::CAddress)fg_GetLocalSys()->m_SocketContext->f_SetAddressRaw((CPOSIXAddress *)_pAddress, _Type, _pRawData, _nDataBytes);
}

// Returns an address owned by the caller, or null with a hostname/port for DNS. May block on local configuration.
// m_PreferType supplies the family preference; an endpoint prefix overrides it.
NSys::NNetwork::CAddress NSys::NNetwork::fg_PrepareResolveAddress(NStr::CStr const &_Address, CResolveAddressParameters &o_Parameters)
{
	return fg_GetLocalSys()->m_SocketContext->f_PrepareResolveAddress(_Address, o_Parameters);
}

NSys::NNetwork::CAddress NSys::NNetwork::fg_ResolveAddress(NMib::NStr::CStr const &_Address, ::NMib::NNetwork::ENetAddressType _PreferType)
{
	return fg_GetLocalSys()->m_SocketContext->f_ResolveAddress(_Address, _PreferType);
}

// The caller releases each returned address with fg_FreeAddress.
auto NSys::NNetwork::fg_ResolveAddresses(NStr::CStr const &_Address, NMib::NNetwork::ENetAddressType _PreferType) -> NContainer::TCVector<CAddress>
{
	return fg_GetLocalSys()->m_SocketContext->f_ResolveAddresses(_Address, _PreferType);
}

// The caller releases each returned address with fg_FreeAddress.
auto NSys::NNetwork::fg_ResolveHost(NStr::CStr const &_Host, NMib::NNetwork::ENetAddressType _PreferType) -> NContainer::TCVector<CAddress>
{
	return fg_GetLocalSys()->m_SocketContext->f_ResolveHost(_Host, _PreferType);
}

umint NSys::NNetwork::fg_GetMaxUnixSocketNameLength()
{
	return CUnixAddress::mc_MaxAddressLength;
}

void *NSys::NNetwork::fg_AsyncResolveAddress_Open(NMib::NStr::CStr const &_Address, ::NMib::NNetwork::ENetAddressType _PreferType, NMib::NFunction::TCFunctionMutable<void ()> &&_fOnFinish)
{
	return fg_GetLocalSys()->m_SocketContext->f_AsyncResolveAddress_Open(_Address, _PreferType, fg_Move(_fOnFinish));
}

bool NSys::NNetwork::fg_AsyncResolveAddress_GetResult(void *_pResolver, NSys::NNetwork::CAddress &o_pAddress, NMib::NStr::CStr &_Error)
{
	return fg_GetLocalSys()->m_SocketContext->f_AsyncResolveAddress_GetResult(_pResolver, (CPOSIXAddress * &)o_pAddress, _Error);
}

void NSys::NNetwork::fg_AsyncResolveAddress_Close(void *_pResolver)
{
	fg_GetLocalSys()->m_SocketContext->f_AsyncResolveAddress_Close(_pResolver);
}

void NSys::NNetwork::fg_AsyncResolveAddress_CloseAsync(void *_pResolver, NMib::NFunction::TCFunctionMovable<void ()> &&_fOnClosed)
{
	fg_GetLocalSys()->m_SocketContext->f_AsyncResolveAddress_CloseAsync(_pResolver, fg_Move(_fOnClosed));
}

int NSys::NNetwork::fg_CompareAddresses(NSys::NNetwork::CAddress _pFirst, NSys::NNetwork::CAddress _pSecond)
{
	DMibSafeCheck(_pFirst != nullptr, "Address is null!");
	DMibSafeCheck(_pSecond != nullptr, "Address is null!");
	return fg_GetLocalSys()->m_SocketContext->f_CompareAddresses(*(CPOSIXAddress *)_pFirst, *(CPOSIXAddress *)_pSecond);
}

void NSys::NNetwork::fg_FreeAddress(NSys::NNetwork::CAddress _pAddress) // It is OK to free a nullptr address
{
	return fg_GetLocalSys()->m_SocketContext->f_FreeAddress((CPOSIXAddress *)_pAddress);
}

NMib::NStr::CStr NSys::NNetwork::fg_GetAddressString(NSys::NNetwork::CAddress _pAddress, ENetAddressStringFlag _Flags)
{
	DMibSafeCheck(_pAddress != nullptr, "Address is null!");
	return fg_GetLocalSys()->m_SocketContext->f_GetAddressString(*(CPOSIXAddress *)_pAddress, _Flags);
}

// Connection Operations
auto NSys::NNetwork::fg_AsyncConnect
	(
		NSys::NNetwork::CAddress _pAddress
		, NMib::NFunction::TCFunctionMovable<void (::NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange
		, NSys::NNetwork::CAddress _pBindAddress
	)
	-> void *
{
	DMibSafeCheck(_pAddress != nullptr, "Address is null!");
	return fg_GetLocalSys()->m_SocketContext->f_AsyncConnect(*(CPOSIXAddress *)_pAddress, fg_Move(_fOnStateChange), (CPOSIXAddress *)_pBindAddress);
}

void NSys::NNetwork::fg_StartSocket(void *_pSocket)
{
	return fg_GetLocalSys()->m_SocketContext->f_StartSocket((CPOSIXSocket *)_pSocket);
}

auto NSys::NNetwork::fg_Listen
	(
		NSys::NNetwork::CAddress _pAddress
		, NMib::NFunction::TCFunctionMovable<void (::NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange
		, NMib::NNetwork::ENetFlag _Flags
	)
	-> void *
{
	DMibSafeCheck(_pAddress != nullptr, "Address is null!");
	return fg_GetLocalSys()->m_SocketContext->f_Listen(*(CPOSIXAddress *)_pAddress, fg_Move(_fOnStateChange), _Flags);
}

auto NSys::NNetwork::fg_ListenDatagram
	(
		NSys::NNetwork::CAddress _pAddress
		, NMib::NFunction::TCFunctionMovable<void (::NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange
		, NMib::NNetwork::ENetFlag _Flags
	)
	-> void *
{
	DMibSafeCheck(_pAddress != nullptr, "Address is null!");
	return fg_GetLocalSys()->m_SocketContext->f_ListenDatagram(*(CPOSIXAddress *)_pAddress, fg_Move(_fOnStateChange), _Flags);
}

void *NSys::NNetwork::fg_Accept(void *_pSocket, NMib::NFunction::TCFunctionMovable<void (::NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange)
{
	return fg_GetLocalSys()->m_SocketContext->f_Accept((CPOSIXSocket *)_pSocket, fg_Move(_fOnStateChange));
}

void NSys::NNetwork::fg_Close(void *_pSocket) // Closes the socket and connectio
{
	fg_GetLocalSys()->m_SocketContext->f_Close((CPOSIXSocket *)_pSocket);
}

void NSys::NNetwork::fg_Shutdown(void *_pSocket)
{
	fg_GetLocalSys()->m_SocketContext->f_Shutdown((CPOSIXSocket *)_pSocket);
}

umint NSys::NNetwork::fg_Receive(void *_pSocket, void *_pData, umint _DataLen, bool &o_bEndOfStream)
{
	return fg_GetLocalSys()->m_SocketContext->f_Receive((CPOSIXSocket *)_pSocket, _pData, _DataLen, o_bEndOfStream);
}

umint NSys::NNetwork::fg_Send(void *_pSocket, void const *_pData, umint _DataLen) // Returns bytes sen
{
	return fg_GetLocalSys()->m_SocketContext->f_Send((CPOSIXSocket *)_pSocket, _pData, _DataLen);
}

umint NSys::NNetwork::fg_SendVectored(void *_pSocket, NSys::CIoSpan const *_pSpans, umint _nSpans)
{
	return fg_GetLocalSys()->m_SocketContext->f_SendVectored((CPOSIXSocket *)_pSocket, _pSpans, _nSpans);
}

umint NSys::NNetwork::fg_SendDatagram(void *_pSocket, NSys::NNetwork::CAddress _pAddress, void const *_pData, umint _DataLen) // Returns bytes sen
{
	return fg_GetLocalSys()->m_SocketContext->f_SendDatagram((CPOSIXSocket *)_pSocket, *((CPOSIXAddress *)_pAddress), _pData, _DataLen);
}

umint NSys::NNetwork::fg_ReceiveDatagram(void *_pSocket, NSys::NNetwork::CAddress _pAddress, void *_pData, umint _DataLen) // Returns bytes sen
{
	return fg_GetLocalSys()->m_SocketContext->f_ReceiveDatagram((CPOSIXSocket *)_pSocket, *((CPOSIXAddress *)_pAddress), _pData, _DataLen);
}

bool NSys::NNetwork::fg_SendDatagram(void *_pSocket, void const *_pData, umint _DataLen)
{
	return fg_GetLocalSys()->m_SocketContext->f_SendDatagram((CPOSIXSocket *)_pSocket, _pData, _DataLen);
}

NMib::NNetwork::CDatagramReceiveResult NSys::NNetwork::fg_ReceiveDatagram(void *_pSocket, void *_pData, umint _DataLen)
{
	return fg_GetLocalSys()->m_SocketContext->f_ReceiveDatagram((CPOSIXSocket *)_pSocket, _pData, _DataLen);
}

// Socket Properties & State

void NSys::NNetwork::fg_SetOnStateChange(void *_pSocket, NMib::NFunction::TCFunctionMovable<void (::NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange)
{
	fg_GetLocalSys()->m_SocketContext->f_SetOnStateChange((CPOSIXSocket *)_pSocket, fg_Move(_fOnStateChange));
}

NMib::NNetwork::ENetTCPState NSys::NNetwork::fg_GetState(void *_pSocket) // Get the state of data availabl
{
	return fg_GetLocalSys()->m_SocketContext->f_GetState((CPOSIXSocket *)_pSocket);
}

NMib::NStr::CStr NSys::NNetwork::fg_GetCloseReason(void *_pSocket)
{
	return fg_GetLocalSys()->m_SocketContext->f_GetCloseReason((CPOSIXSocket *)_pSocket);
}

void *NSys::NNetwork::fg_InheritHandle2(void *_pSocket, NMib::NFunction::TCFunctionMovable<void (::NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange)
{
	return fg_GetLocalSys()->m_SocketContext->f_InheritHandle2((CPOSIXSocket *)_pSocket, fg_Move(_fOnStateChange));
}

void *NSys::NNetwork::fg_InheritDatagramHandle(void *_pSocket, NMib::NFunction::TCFunctionMovable<void (::NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange)
{
	return fg_GetLocalSys()->m_SocketContext->f_InheritDatagramHandle((CPOSIXSocket *)_pSocket, fg_Move(_fOnStateChange));
}

NContainer::TCVector<NMib::NNetwork::CNetInterfaceAddressIPv4> NSys::NNetwork::fg_GetInterfaceAddressesIPv4()
{
	DMibErrorNet("Listing IPv4 interface addresses is not supported on Linux");
}

void *NSys::NNetwork::fg_OpenInterfaceAddressChangesIPv4()
{
	DMibErrorNet("Watching IPv4 interface address changes is not supported on Linux");
}

bool NSys::NNetwork::fg_IsInterfaceAddressChange(void const *_pMessage, umint _nBytes)
{
	return false;
}

void *NSys::NNetwork::fg_GiveUpForInherit(void *_pSocket)
{
	return fg_GetLocalSys()->m_SocketContext->f_GiveUpForInherit((CPOSIXSocket *)_pSocket);
}

void NSys::NNetwork::fg_GiveUpForInheritAsync(void *_pSocket, NMib::NFunction::TCFunctionMovable<void (void *_pSocketHandle)> &&_fOnHandle)
{
	fg_GetLocalSys()->m_SocketContext->f_GiveUpForInheritAsync((CPOSIXSocket *)_pSocket, fg_Move(_fOnHandle));
}

void NSys::NNetwork::fg_CloseAsync(void *_pSocket, NMib::NFunction::TCFunctionMovable<void ()> &&_fOnClosed)
{
	fg_GetLocalSys()->m_SocketContext->f_CloseAsync((CPOSIXSocket *)_pSocket, fg_Move(_fOnClosed));
}

void NSys::NNetwork::fg_CloseSocketHandle(void *_pSocketHandle)
{
	close((int)(umint)_pSocketHandle);
}

void *NSys::NNetwork::fg_GetOSSocket(void *_pSocket)
{
	return fg_GetLocalSys()->m_SocketContext->f_GetOSSocket((CPOSIXSocket *)_pSocket);
}

NSys::NNetwork::CAddress NSys::NNetwork::fg_GetPeerAddress(void *_pSocket)
{
	return (NSys::NNetwork::CAddress)fg_GetLocalSys()->m_SocketContext->f_GetPeerAddress((CPOSIXSocket *)_pSocket);
}

bool NSys::NNetwork::fg_GetProcessIdentity(void *_pSocket, CProcessIdentity &o_LocalIdentity, CProcessIdentity &o_PeerIdentity)
{
	return fg_GetLocalSys()->m_SocketContext->f_GetProcessIdentity((CPOSIXSocket *)_pSocket, o_LocalIdentity, o_PeerIdentity);
}

bool NSys::NNetwork::fg_HasUnixSocketPeerProcessIdentity()
{
	return true;
}

uint32 NSys::NNetwork::fg_GetListenPort(void *_pSocket)
{
	return fg_GetLocalSys()->m_SocketContext->f_GetListenPort((CPOSIXSocket *)_pSocket);
}

void NSys::NFile::fg_FileEnumOtherHandles(NMib::NStr::CStr const &_FileName, NContainer::TCVector<NMib::NFile::CFileHandle> &_HandleInfo)
{
	[[maybe_unused]] int volatile Line = DMibPLine;
	DMibPDebugBreak; // Not implemented
}

void NSys::NFile::fg_FileEnumOtherHandles(void *_pFile, NContainer::TCVector<NMib::NFile::CFileHandle> &_HandleInfo)
{
	[[maybe_unused]] int volatile Line = DMibPLine;
	DMibPDebugBreak; // Not implemented
}

void NSys::fg_Thread_Yield()
{
	sched_yield();
}

pid_t fg_Malterlib_Thread_GetTID_Local();

namespace NMib::NThread
{
	// CLowLevelLockAggregate keeps per-platform implementations on purpose:
	// Linux uses a priority-inheritance futex (FUTEX_LOCK_PI), macOS os_unfair_lock
	// donates priority, Windows WaitOnAddress has neither. A generic futex
	// implementation would lose the priority handling.
	static_assert(sizeof(int) == sizeof(CLowLevelLockAggregate::m_Lock));

	namespace
	{
		constexpr uint32 gc_FutexThreadMask = uint32(FUTEX_TID_MASK);
	}

	static uint32 fsg_CallFutex(NAtomic::TCAtomic<CLowLevelLockAggregateLockType> &_Value, int _Operation)
	{
		return syscall(SYS_futex, (int *)&_Value, _Operation, 0, nullptr, nullptr, 0);
	}

	void CLowLevelLockAggregate::f_ForkedChildUnlocked()
	{
		m_Lock = 0;

#if DMibEnableSafeCheck > 0
		++m_nForked;
		m_ThreadID = 0;
		m_AlternateThreadID = 0;
#endif
	}

	void CLowLevelLockAggregate::f_ForkedChildLocked()
	{
		m_Lock = fg_Malterlib_Thread_GetTID_Local();

#if DMibEnableSafeCheck > 0
		++m_nForked;
		m_ThreadID = NSys::fg_Thread_GetCurrentUID();
		m_AlternateThreadID = NSys::fg_Thread_GetCurrentUIDAlternate();
#endif
	}

	void CLowLevelLockAggregate::f_Construct()
	{
		DMibSanitizerAnnotate_MutexCreate(this, __tsan_mutex_not_static);
		m_Lock = 0;
	}

	void CLowLevelLockAggregate::f_Destruct()
	{
		DMibSanitizerAnnotate_MutexDestroy(this, 0);
	}

	namespace
	{
		[[noreturn]] inline_never void fg_AbortFutex(int _Error)
		{
			[[maybe_unused]] int volatile Line = DMibPLine;
			[[maybe_unused]] int volatile Error = _Error;
			DMibPDebugBreak;
			std::abort();
		}
	}

	bool CLowLevelLockAggregate::f_TryLock()
	{
		DMibSanitizerAnnotate_MutexPreLock(this, __tsan_mutex_write_reentrant | __tsan_mutex_try_lock);

		uint32 ThreadID = fg_Malterlib_Thread_GetTID_Local();

		uint32 OldValue = 0;
		if (!m_Lock.f_CompareExchangeStrong(OldValue, ThreadID, NAtomic::gc_MemoryOrder_Acquire, NAtomic::gc_MemoryOrder_Relaxed))
		{
			if ((OldValue & gc_FutexThreadMask) == ThreadID)
				fg_AbortFutex(-1); // Recursive lock not supported

			if (OldValue & FUTEX_OWNER_DIED)
				fg_AbortFutex(-2); // Killing threads in not supported

			DMibSanitizerAnnotate_MutexPostLock(this, __tsan_mutex_write_reentrant | __tsan_mutex_try_lock | __tsan_mutex_try_lock_failed, 1);
			return false;
		}

#if DMibEnableSafeCheck > 0
		m_ThreadID = NSys::fg_Thread_GetCurrentUID();
		m_AlternateThreadID = NSys::fg_Thread_GetCurrentUIDAlternate();
#endif
		DMibSanitizerAnnotate_MutexPostLock(this, __tsan_mutex_write_reentrant | __tsan_mutex_try_lock, 1);
		return true;
	}

	void CLowLevelLockAggregate::f_Lock()
	{
		DMibSanitizerAnnotate_MutexPreLock(this, 0);
		uint32 ThreadID = fg_Malterlib_Thread_GetTID_Local();

		while (true)
		{
			uint32 OldValue = 0;
			if (m_Lock.f_CompareExchangeWeak(OldValue, ThreadID, NAtomic::gc_MemoryOrder_Acquire, NAtomic::gc_MemoryOrder_Relaxed))
				break;

			if ((OldValue & gc_FutexThreadMask) == ThreadID)
				fg_AbortFutex(-1); // Recursive lock not supported

			if (OldValue & FUTEX_OWNER_DIED)
				fg_AbortFutex(-2); // Killing threads in not supported

			if (OldValue & gc_FutexThreadMask)
			{
				if (!fsg_CallFutex(m_Lock, FUTEX_LOCK_PI_PRIVATE))
					break;

				auto Error = errno;
				switch (Error)
				{
				case EAGAIN: break;
				default: fg_AbortFutex(Error); // Broken
				}
			}
		}

#if DMibEnableSafeCheck > 0
		m_ThreadID = NSys::fg_Thread_GetCurrentUID();
		m_AlternateThreadID = NSys::fg_Thread_GetCurrentUIDAlternate();
#endif
		DMibSanitizerAnnotate_MutexPostLock(this, 0, 1);
	}

	void CLowLevelLockAggregate::f_Unlock()
	{
		DMibSanitizerAnnotate_MutexPreUnlock(this, 0);
#if DMibEnableSafeCheck > 0
		m_ThreadID = 0;
		m_AlternateThreadID = 0;
#endif
		uint32 ThreadID = fg_Malterlib_Thread_GetTID_Local();

		uint32 OldValue = ThreadID;

		if (!m_Lock.f_CompareExchangeStrong(OldValue, 0, NAtomic::gc_MemoryOrder_Release, NAtomic::gc_MemoryOrder_Relaxed))
		{
			// Contended
			if (fsg_CallFutex(m_Lock, FUTEX_UNLOCK_PI_PRIVATE))
				fg_AbortFutex(errno);
		}

		DMibSanitizerAnnotate_MutexPostUnlock(this, 0);
	}

	bool CLowLevelLockAggregate::f_TryLockNoSanitize()
	{
		uint32 ThreadID = fg_Malterlib_Thread_GetTID_Local();

		uint32 OldValue = 0;
		if (!m_Lock.f_CompareExchangeStrong(OldValue, ThreadID, NAtomic::gc_MemoryOrder_Acquire, NAtomic::gc_MemoryOrder_Relaxed))
		{
			if ((OldValue & gc_FutexThreadMask) == ThreadID)
				fg_AbortFutex(-1); // Recursive lock not supported

			if (OldValue & FUTEX_OWNER_DIED)
				fg_AbortFutex(-2); // Killing threads in not supported

			return false;
		}
#ifdef DMibSanitizerEnabled_Thread
		__tsan_acquire(&m_Lock);
#endif
#if DMibEnableSafeCheck > 0
		m_ThreadID = NSys::fg_Thread_GetCurrentUID();
		m_AlternateThreadID = NSys::fg_Thread_GetCurrentUIDAlternate();
#endif
		return true;
	}

	void CLowLevelLockAggregate::f_LockNoSanitize()
	{
		uint32 ThreadID = fg_Malterlib_Thread_GetTID_Local();

		while (true)
		{
			uint32 OldValue = 0;
			if (m_Lock.f_CompareExchangeWeak(OldValue, ThreadID, NAtomic::gc_MemoryOrder_Acquire, NAtomic::gc_MemoryOrder_Relaxed))
				break;

			if ((OldValue & gc_FutexThreadMask) == ThreadID)
				fg_AbortFutex(-1); // Recursive lock not supported

			if (OldValue & FUTEX_OWNER_DIED)
				fg_AbortFutex(-2); // Killing threads in not supported

			if (OldValue & gc_FutexThreadMask)
			{
				if (!fsg_CallFutex(m_Lock, FUTEX_LOCK_PI_PRIVATE))
					break;

				auto Error = errno;
				switch (Error)
				{
				case EAGAIN: break;
				default: fg_AbortFutex(Error); // Broken
				}
			}
		}
#ifdef DMibSanitizerEnabled_Thread
		__tsan_acquire(&m_Lock);
#endif
#if DMibEnableSafeCheck > 0
		m_ThreadID = NSys::fg_Thread_GetCurrentUID();
		m_AlternateThreadID = NSys::fg_Thread_GetCurrentUIDAlternate();
#endif
	}

	void CLowLevelLockAggregate::f_UnlockNoSanitize()
	{
#if DMibEnableSafeCheck > 0
		m_ThreadID = 0;
		m_AlternateThreadID = 0;
#endif
#ifdef DMibSanitizerEnabled_Thread
		__tsan_release(&m_Lock);
#endif
		uint32 ThreadID = fg_Malterlib_Thread_GetTID_Local();

		uint32 OldValue = ThreadID;

		if (!m_Lock.f_CompareExchangeStrong(OldValue, 0, NAtomic::gc_MemoryOrder_Release, NAtomic::gc_MemoryOrder_Relaxed))
		{
			// Contended
			if (fsg_CallFutex(m_Lock, FUTEX_UNLOCK_PI_PRIVATE))
				fg_AbortFutex(errno);
		}
	}
}

namespace
{
	[[noreturn]] inline_never void fg_AbortFutexWord(int _Error)
	{
		[[maybe_unused]] int volatile Error = _Error;
		DMibPDebugBreak;
		std::abort();
	}
}

void NSys::fg_Futex_Wait(uint32 volatile *_pAddress, uint32 _Expected)
{
	long Result = syscall(SYS_futex, (uint32 *)_pAddress, FUTEX_WAIT_PRIVATE, _Expected, nullptr, nullptr, 0);
	if (Result == 0)
		return;

	int ErrNo = errno;
	if (ErrNo != EAGAIN && ErrNo != EINTR)
		fg_AbortFutexWord(ErrNo);
}

bool NSys::fg_Futex_WaitTimeout(uint32 volatile *_pAddress, uint32 _Expected, fp64 _Timeout)
{
	if (_Timeout <= 0.0)
		return true;

	if (_Timeout >= fp64(1000000000.0))
	{
		// Longer than ~31 years; avoid deadline overflow and wait untimed
		fg_Futex_Wait(_pAddress, _Expected);
		return false;
	}

	// Absolute CLOCK_MONOTONIC deadline so EINTR restarts keep the same deadline
	timespec Deadline;
	clock_gettime(CLOCK_MONOTONIC, &Deadline);

	fp64 nSec = _Timeout.f_Floor();
	Deadline.tv_sec += nSec.f_ToInt();
	Deadline.tv_nsec += ((_Timeout - nSec) * fp64(1000000000.0)).f_ToInt();
	if (Deadline.tv_nsec >= 1000000000)
	{
		++Deadline.tv_sec;
		Deadline.tv_nsec -= 1000000000;
	}

	while (true)
	{
		long Result = syscall(SYS_futex, (uint32 *)_pAddress, FUTEX_WAIT_BITSET_PRIVATE, _Expected, &Deadline, nullptr, FUTEX_BITSET_MATCH_ANY);
		if (Result == 0)
			return false;

		int ErrNo = errno;
		if (ErrNo == ETIMEDOUT)
			return true;

		if (ErrNo == EAGAIN)
			return false;

		if (ErrNo != EINTR)
			fg_AbortFutexWord(ErrNo);
	}
}

void NSys::fg_Futex_WakeOne(uint32 volatile *_pAddress)
{
	syscall(SYS_futex, (uint32 *)_pAddress, FUTEX_WAKE_PRIVATE, 1, nullptr, nullptr, 0);
}

void NSys::fg_Futex_WakeCount(uint32 volatile *_pAddress, uint32 _nToWake)
{
	int nToWake = (int)fg_Min((umint)_nToWake, (umint)TCLimitsInt<int>::mc_Max);
	syscall(SYS_futex, (uint32 *)_pAddress, FUTEX_WAKE_PRIVATE, nToWake, nullptr, nullptr, 0);
}

void NSys::fg_Futex_WakeAll(uint32 volatile *_pAddress)
{
	syscall(SYS_futex, (uint32 *)_pAddress, FUTEX_WAKE_PRIVATE, TCLimitsInt<int>::mc_Max, nullptr, nullptr, 0);
}

#include <locale.h>

uint16 NSys::fg_Langague_GetSystemLanguage(NMib::NStr::CStr &_Language)
{
	_Language = setlocale(LC_CTYPE, NULL);
	aint DotPos = _Language.f_Find(".");
	if (DotPos != -1)
		_Language = _Language.f_Left(DotPos);
	_Language = _Language.f_Replace("_", "-");
	return 0;
}

void *NSys::fg_GetExeData(char const *_pSegment, char const *_pSection, unsigned long long &_nDataBytes)
{
	DMibPDebugBreak;

	return nullptr;
}

umint NSys::fg_Thread_GetVirtualCores()
{
	return fg_Max(sysconf(_SC_NPROCESSORS_ONLN), 1);
}

umint NSys::fg_Thread_GetPhysicalCores()
{
	return fg_Max(sysconf(_SC_NPROCESSORS_ONLN), 1);
}

struct CCpuNameCache
{
	NAtomic::TCAtomic<int32> m_Finished;
	CStr m_Name;
};

constinit NStorage::TCAggregate<CCpuNameCache> g_CPUNameCache = {DAggregateInit};

NMib::NStr::CStr NSys::fg_System_GetCPUName()
{
	auto &Cache = *g_CPUNameCache;
	if (Cache.m_Finished.f_Load() == 2)
		return Cache.m_Name;

	int32 Expected = 0;
	if (Cache.m_Finished.f_CompareExchangeStrong(Expected, 1))
	{
		Cache.m_Name = "Unknown";

		auto FileData = fg_ReadProcFS<CStrNonTracked>("/proc/cpuinfo");
		auto pParse = FileData.f_GetArray();

		while (*pParse)
		{
			auto *pStart = pParse;
			fg_ParseToEndOfLine(pParse);
			if (fg_StrStartsWith(pStart, "model name"))
			{
				pStart += fg_StrLen("model name");
				if (pStart < pParse)
				{
					fg_ParseWhiteSpace(pStart);
					if (*pStart == ':')
						++pStart;
					fg_ParseWhiteSpace(pStart);
					CStr Str(pStart, pParse - pStart);
					Cache.m_Name = Str;
				}
				break;
			}
			fg_ParseEndOfLine(pParse);
		}
		Cache.m_Finished.f_Exchange(2);
	}
	else
	{
		while (Cache.m_Finished.f_Load() != 2)
			fg_Thread_SmallestSleep();
	}
	return Cache.m_Name;
}

namespace
{
	struct CCPUUsageMonitorImpl
	{
		CCPUUsageMonitorImpl();
		virtual ~CCPUUsageMonitorImpl();

		NMib::NSystem::CSystemCPUUsage f_GetUsage(bool &_bChanged);

	private:
		struct CLoadInfo
		{
			uint64 m_User;
			uint64 m_Nice;
			uint64 m_System;
			uint64 m_Idle;
		};

		CLoadInfo fp_GetLoadStats() const;

		CLoadInfo mp_LastLoadStats;

		NMib::NSystem::CSystemCPUUsage mp_LastRet;
	};

	CCPUUsageMonitorImpl::CCPUUsageMonitorImpl()
	{
		mp_LastLoadStats = fp_GetLoadStats();

		mp_LastRet.m_User = 0.0f;
		mp_LastRet.m_Kernel = 0.0f;
		mp_LastRet.m_Idle = 0.0f;
	}

	CCPUUsageMonitorImpl::~CCPUUsageMonitorImpl()
	{
	}

	NMib::NSystem::CSystemCPUUsage CCPUUsageMonitorImpl::f_GetUsage(bool &_bChanged)
	{
		CLoadInfo LoadStats = fp_GetLoadStats();

		uint64 IdleTime = LoadStats.m_Idle;
		uint64 UserTime = LoadStats.m_User + LoadStats.m_Nice;
		uint64 KernelTime = LoadStats.m_System;

		uint64 LastIdleTime = mp_LastLoadStats.m_Idle;
		uint64 LastUserTime = mp_LastLoadStats.m_User + mp_LastLoadStats.m_Nice;
		uint64 LastKernelTime = mp_LastLoadStats.m_System;

		uint64 DiffIdleTime = IdleTime - LastIdleTime;
		uint64 DiffUserTime = UserTime - LastUserTime;
		uint64 DiffKernelTime = KernelTime - LastKernelTime;

		uint64 TotalTime = DiffIdleTime + DiffUserTime + DiffKernelTime;

		if (TotalTime < 100)
		{
			_bChanged = false;
			return mp_LastRet; // Guarantee 1 % resolution
		}

		_bChanged = true;

		NMib::NSystem::CSystemCPUUsage Ret;
		Ret.m_Idle = fp64(DiffIdleTime) / fp64(TotalTime);
		Ret.m_User = fp64(DiffUserTime) / fp64(TotalTime);
		Ret.m_Kernel = fp64(DiffKernelTime) / fp64(TotalTime);

		mp_LastLoadStats = LoadStats;

		mp_LastRet = Ret;
		return Ret;
	}

	CCPUUsageMonitorImpl::CLoadInfo CCPUUsageMonitorImpl::fp_GetLoadStats() const
	{
		CLoadInfo Ret;
		fg_MemClear(Ret);

		auto FileData = fg_ReadProcFS<CStrNonTracked>("/proc/stat");
		auto pParse = FileData.f_GetArray();

		while (*pParse)
		{
			auto *pStart = pParse;
			fg_ParseToEndOfLine(pParse);
			if (fg_StrStartsWith(pStart, "cpu "))
			{
				pStart += fg_StrLen("cpu ");
				if (pStart < pParse)
				{
					fg_ParseWhiteSpace(pStart);
					(CStr::CParse("{} {} {} {}") >> Ret.m_User >> Ret.m_Nice >> Ret.m_System >> Ret.m_Idle).f_Parse(pStart);
				}
				break;
			}
			fg_ParseEndOfLine(pParse);
		}
		return Ret;
	}
}

namespace NMib
{
	namespace NSys
	{
		void *fg_System_CPUUsageMonitor_Open()
		{
			NStorage::TCUniquePointer<CCPUUsageMonitorImpl> pMonitor = fg_Construct();

			return pMonitor.f_Detach();
		}

		void fg_System_CPUUsageMonitor_Close(void *_pHandle)
		{
			NStorage::TCUniquePointer<CCPUUsageMonitorImpl> pMonitor = fg_Explicit((CCPUUsageMonitorImpl *)_pHandle);
		}

		NSystem::CSystemCPUUsage fg_System_CPUUsageMonitor_GetUsage(void *_pHandle, bool &_bChanged)
		{
			return ((CCPUUsageMonitorImpl *)_pHandle)->f_GetUsage(_bChanged);
		}
	}
}

void NSys::fg_Mem_EnableMemoryToucher(bool _bEnabled, fp64 _CPUUsage)
{
}

void NSys::fg_TerminateProcess(aint _ExitCode)
{
	// fflush(stdout);
	// fflush(stderr);
	// _exit(_ExitCode);
	raise(SIGKILL);
}

ch8 const *NSys::NFile::fg_GetDllExtension()
{
	return ".so";
}

bool NMib::NSys::fg_ConsoleOutputValid()
{
	return true;
}

bool NMib::NSys::fg_ConsoleInputValid()
{
	return true;
}

bool NMib::NSys::fg_ConsoleErrorOutputValid()
{
	return true;
}

namespace NMib
{
	namespace NSys
	{
		/*
		Basic interface for storing secure passwords on a per-user, per-application basis.
		*/
		// No system clipboard without a display server dependency
		bool fg_Clipboard_Supported()
		{
			return false;
		}

		bool fg_Clipboard_SetText(CStr const &_Text)
		{
			return false;
		}

		bool fg_Clipboard_GetText(CStr &o_Text)
		{
			return false;
		}

		bool fg_SecurePassword_IsLocked()
		{
			return fg_GetLocalSys()->f_GetPasswordManager()->f_SecurePassword_IsLocked();
		}

		ESecurePassword fg_SecurePassword_SetLocation(NMib::NStr::CStr const &_Location)
		{
			return fg_GetLocalSys()->f_GetPasswordManager()->f_SecurePassword_SetLocation(_Location);
		}

		ESecurePassword fg_SecurePassword_Store(CStr const &_Key, CStrSecure const &_Password)
		{
			return fg_GetLocalSys()->f_GetPasswordManager()->f_SecurePassword_Store(_Key, _Password);
		}

		ESecurePassword fg_SecurePassword_Remove(CStr const &_Key)
		{
			return fg_GetLocalSys()->f_GetPasswordManager()->f_SecurePassword_Remove(_Key);
		}

		ESecurePassword fg_SecurePassword_Get(CStr const &_Key, CStrSecure &o_Password)
		{
			return fg_GetLocalSys()->f_GetPasswordManager()->f_SecurePassword_Get(_Key, o_Password);
		}

		ESecurePassword fg_SecurePassword_Exists(CStr const &_Key)
		{
			return fg_GetLocalSys()->f_GetPasswordManager()->f_SecurePassword_Exists(_Key);
		}

		bool fg_SecurePassword_Supported()
		{
			return fg_GetLocalSys()->f_GetPasswordManager()->f_SecurePassword_Supported();
		}

		// Desktop environment
		EDesktopEnvironment fg_DesktopEnvironment_Get()
		{
			return fg_GetLocalSys()->m_DesktopEnvironment;
		}
	}
}

// Make sure we can target glibc 2.3
#if !defined(DMibSanitizerEnabled) && defined(DArchitecture_x64)
__asm__(".symver __real_versioned_memcpy,memcpy@GLIBC_2.2.5");

extern "C" void *__real_versioned_memcpy(void * __restrict _pDestination, __const void * __restrict _pSource, __SIZE_TYPE__ _nBytes);
extern "C" void *memcpy(void * __restrict _pDestination, __const void * __restrict _pSource, __SIZE_TYPE__ _nBytes) __attribute__((no_builtin))
{
	if (NLocal::g_fRealVersionedMemcpyNew)
		return NLocal::g_fRealVersionedMemcpyNew(_pDestination, _pSource, _nBytes);
	return __real_versioned_memcpy(_pDestination, _pSource, _nBytes);
}

#endif

#include "math.h"

extern "C" pfp64 exp(pfp64 _Value) __attribute__((no_builtin))
{
	return NLocal::g_fRealVersionedExpNew(_Value);
}

extern "C" pfp64 exp2(pfp64 _Value) __attribute__((no_builtin))
{
	return NLocal::g_fRealVersionedExp2New(_Value);
}

extern "C" pfp64 log(pfp64 _Value) __attribute__((no_builtin))
{
	return NLocal::g_fRealVersionedLogNew(_Value);
}

extern "C" pfp64 log2(pfp64 _Value) __attribute__((no_builtin))
{
	return NLocal::g_fRealVersionedLog2New(_Value);
}

extern "C" pfp64 pow(pfp64 _Value, pfp64 _Power) __attribute__((no_builtin))
{
	return NLocal::g_fRealVersionedPowNew(_Value, _Power);
}

extern "C" pfp32 expf(pfp32 _Value) __attribute__((no_builtin))
{
	return NLocal::g_fRealVersionedExpfNew(_Value);
}

extern "C" pfp32 exp2f(pfp32 _Value) __attribute__((no_builtin))
{
	return NLocal::g_fRealVersionedExp2fNew(_Value);
}

extern "C" pfp32 logf(pfp32 _Value) __attribute__((no_builtin))
{
	return NLocal::g_fRealVersionedLogfNew(_Value);
}

extern "C" pfp32 log2f(pfp32 _Value) __attribute__((no_builtin))
{
	return NLocal::g_fRealVersionedLog2fNew(_Value);
}

extern "C" pfp32 powf(pfp32 _Value, pfp32 _Power) __attribute__((no_builtin))
{
	return NLocal::g_fRealVersionedPowfNew(_Value, _Power);
}

extern "C" int clock_getres(clockid_t _ClockID, struct timespec *o_pResolution) __THROW __attribute__((no_builtin))
{
	return NLocal::g_fRealVersionedClockGetres(_ClockID, o_pResolution);
}

extern "C" int clock_gettime(clockid_t _ClockID, struct timespec *o_pTime) __THROW __attribute__((no_builtin))
{
	return NLocal::g_fRealVersionedClockGettime(_ClockID, o_pTime);
}

extern "C" int glob64(__const char * __restrict _pPattern, int _Flags, int (*_fError)(__const char *_pPath, int _Error), glob64_t * __restrict o_pGlob) __THROW
{
	return NLocal::g_fRealVersionedGlob64(_pPattern, _Flags, _fError, o_pGlob);
}

extern "C" int pthread_mutexattr_setrobust(pthread_mutexattr_t *_pAttributes, int _Robustness) __THROW
{
	return NLocal::g_fRealPThreadMutexattrSetrobust(_pAttributes, _Robustness);
}

extern "C" int pthread_mutex_consistent(pthread_mutex_t *_pMutex) __THROW
{
	return NLocal::g_fRealPThreadMutexConsistent(_pMutex);
}

extern "C" int __isoc99_vsscanf(char const * __restrict _pString, char const * __restrict _pFormat, va_list _VaList)
{
	va_list VaList;
	va_copy(VaList, _VaList);

	int Return;
	if (NLocal::g_fRealIsoc99Vsscanf)
		Return = NLocal::g_fRealIsoc99Vsscanf(_pString, _pFormat, VaList);
	else
		Return = sscanf(_pString, _pFormat, VaList);

	va_end(_VaList);

	return Return;
}

extern "C" int fcntl64(int _FileDescriptor, int _Command, ...)
{
	int Result;
	va_list VarArgs;
	va_start(VarArgs, _Command);

#ifdef SYS_fcntl64
	static constexpr int c_SysCallNumber = SYS_fcntl64;
#else
	static constexpr int c_SysCallNumber = SYS_fcntl;
#endif

	auto fHandleVoid = [&]
		{
			va_end(VarArgs);
			if (NLocal::g_fRealFcntl64)
				return NLocal::g_fRealFcntl64(_FileDescriptor, _Command);
			else
				return (int)syscall(c_SysCallNumber, _FileDescriptor, _Command);
		}
	;

	auto fHandleInt = [&]
		{
			if (NLocal::g_fRealFcntl64)
				Result = NLocal::g_fRealFcntl64(_FileDescriptor, _Command, va_arg(VarArgs, int));
			else
				Result = syscall(c_SysCallNumber, _FileDescriptor, _Command, va_arg(VarArgs, int));
			va_end(VarArgs);
			return Result;
		}
	;

	auto fHandleFlockPtr = [&]
		{
			if (NLocal::g_fRealFcntl64)
				Result = NLocal::g_fRealFcntl64(_FileDescriptor, _Command, va_arg(VarArgs, struct flock64 *));
			else
				Result = syscall(c_SysCallNumber, _FileDescriptor, _Command, va_arg(VarArgs, struct flock64 *));
			va_end(VarArgs);
			return Result;
		}
	;

	auto fHandleOwnerExPtr = [&]
		{
			if (NLocal::g_fRealFcntl64)
				Result = NLocal::g_fRealFcntl64(_FileDescriptor, _Command, va_arg(VarArgs, struct f_owner_ex *));
			else
				Result = syscall(c_SysCallNumber, _FileDescriptor, _Command, va_arg(VarArgs, struct f_owner_ex *));
			va_end(VarArgs);
			return Result;
		}
	;

	auto fHandleUint64Ptr = [&]
		{
			if (NLocal::g_fRealFcntl64)
				Result = NLocal::g_fRealFcntl64(_FileDescriptor, _Command, va_arg(VarArgs, uint64_t *));
			else
				Result = syscall(c_SysCallNumber, _FileDescriptor, _Command, va_arg(VarArgs, uint64_t *));
			va_end(VarArgs);
			return Result;
		}
	;

	switch (_Command)
	{
	//
	// File descriptor flags
	//
	case F_GETFD: return fHandleVoid();
	case F_SETFD: return fHandleInt();

	// File status flags
	//
	case F_GETFL: return fHandleVoid();
	case F_SETFL: return fHandleInt();

	// File byte range locking, not held across fork() or clone()
	//
	case F_SETLK: return fHandleFlockPtr();
	case F_SETLKW: return fHandleFlockPtr();
	case F_GETLK: return fHandleFlockPtr();

	// File byte range locking, held across fork()/clone() -- Not POSIX
	//
	case F_OFD_SETLK: return fHandleFlockPtr();
	case F_OFD_SETLKW: return fHandleFlockPtr();
	case F_OFD_GETLK: return fHandleFlockPtr();

	// Managing I/O availability signals
	//
	case F_GETOWN: return fHandleVoid();
	case F_SETOWN: return fHandleInt();
	case F_GETOWN_EX: return fHandleOwnerExPtr();
	case F_SETOWN_EX: return fHandleOwnerExPtr();
	case F_GETSIG: return fHandleVoid();
	case F_SETSIG: return fHandleInt();

	// Notified when process tries to open or truncate file (Linux 2.4+)
	//
	case F_SETLEASE: return fHandleInt();
	case F_GETLEASE: return fHandleVoid();

	// File and directory change notification
	//
	case F_NOTIFY: return fHandleInt();

	// Changing pipe capacity (Linux 2.6.35+)
	//
	case F_SETPIPE_SZ: return fHandleInt();
	case F_GETPIPE_SZ: return fHandleVoid();

	// File sealing (Linux 3.17+)
	//
	case F_ADD_SEALS: return fHandleInt();
	case F_GET_SEALS: return fHandleVoid();

	// File read/write hints (Linux 4.13+)
	//
	case F_GET_RW_HINT: return fHandleUint64Ptr();
	case F_SET_RW_HINT: return fHandleUint64Ptr();
	case F_GET_FILE_RW_HINT: return fHandleUint64Ptr();
	case F_SET_FILE_RW_HINT: return fHandleUint64Ptr();

	case F_DUPFD: return fHandleInt();
	case F_DUPFD_CLOEXEC: return fHandleInt();

	default: DMibPDebugBreak;
	}

	DMibPDebugBreak;
	return 1;
}

#ifdef DArchitecture_x64
__asm__(".symver __real_versioned___strtok_r_1c,__strtok_r_1c@GLIBC_2.2.5");

extern "C" char *__real_versioned___strtok_r_1c(char *_pString, char _Separator, char **_pRemaining);
extern "C" char *__strtok_r_1c(char *_pString, char _Separator, char **_pRemaining) __attribute__((no_builtin))
{
	return __real_versioned___strtok_r_1c(_pString, _Separator, _pRemaining);
}
#endif

#if !defined(DMibSanitizerEnabled_Address) && !defined(DMibSanitizerEnabled_Thread)
extern "C" unsigned long getauxval(unsigned long _Type)
{
#	ifdef DMibSanitizerEnabled
	if (!NLocal::g_bSymbolsGotten)
		NLocal::fg_GetSymbols();
#	endif

	if (NLocal::g_fRealGetauxval)
		return NLocal::g_fRealGetauxval(_Type);

	try
	{
		auto Data = NMib::NPlatform::fg_ReadProcFS("/proc/self/auxv");

		NStream::TCBinaryStreamMemoryPtr<> Stream;
		Stream.f_OpenRead((uint8 const *)Data.f_GetArray(), Data.f_GetLen());

		struct CAuxvEntry
		{
			uint32 m_Tag;
			uint32 m_Value;
		};

		while (!Stream.f_IsAtEndOfStream())
		{
			CAuxvEntry Entry;
			Stream.f_ConsumeBytes(&Entry, sizeof(Entry));

			if (Entry.m_Tag == _Type)
				return Entry.m_Value;
		}
	}
	catch (...)
	{
	}

	return 0;
}
#endif

extern "C" int __sched_cpucount(size_t _SetSize, cpu_set_t const *_pSet)
{
	if (NLocal::g_fRealVersionedSchedCpucount)
		return NLocal::g_fRealVersionedSchedCpucount(_SetSize, _pSet);

	int CpuCount = 0;
	auto const *pSetIterator = _pSet->__bits;
	auto const *pSetIteratorEnd = pSetIterator + _SetSize / sizeof(__cpu_mask);
	for (; pSetIterator < pSetIteratorEnd; ++pSetIterator)
	{
		auto Mask = *pSetIterator;

		if constexpr (sizeof(Mask) == sizeof(uint64))
		{
#ifdef DMibPNumBitsSet64
			CpuCount += DMibPNumBitsSet64(Mask);
			continue;
#endif
		}
		else if constexpr (sizeof(Mask) == sizeof(uint32))
		{
#ifdef DMibPNumBitsSet32
			CpuCount += DMibPNumBitsSet32(Mask);
			continue;
#endif
		}

		for (umint iBit = 0; iBit < sizeof(Mask) * 8; ++iBit)
		{
			if (Mask & (__cpu_mask(1) << iBit))
				++CpuCount;
		}
	}

	return CpuCount;
}

extern "C" int posix_spawn
	(
		pid_t *o_pPID
		, char const *_pPath
		, posix_spawn_file_actions_t const *_pFileActions
		, posix_spawnattr_t const *_pAttributes
		, char * const _Arguments[]
		, char * const _Environment[]
	)
{
	return NLocal::g_fRealVersionedPosixSpawn(o_pPID, _pPath, _pFileActions, _pAttributes, _Arguments, _Environment);
}

extern "C" int posix_spawnp
	(
		pid_t *o_pPID
		, char const *_pPath
		, posix_spawn_file_actions_t const *_pFileActions
		, posix_spawnattr_t const *_pAttributes
		, char * const _Arguments[]
		, char * const _Environment[]
	)
{
	return NLocal::g_fRealVersionedPosixSpawnp(o_pPID, _pPath, _pFileActions, _pAttributes, _Arguments, _Environment);
}

extern "C" int utimensat(int _DirectoryFileDescriptor, char const *_pPath, struct timespec const _Times[2], int _Flags)
{
	if (NLocal::g_fUtimensat)
		return NLocal::g_fUtimensat(_DirectoryFileDescriptor, _pPath, _Times, _Flags);

	timeval Vals[2];

	if (_Times[0].tv_nsec == UTIME_OMIT || _Times[1].tv_nsec == UTIME_OMIT)
	{
		struct stat Stats;
		if (auto Return = fstatat(_DirectoryFileDescriptor, _pPath, &Stats, _Flags))
			return Return;

		if (_Times[0].tv_nsec == UTIME_OMIT)
			TIMESPEC_TO_TIMEVAL(Vals + 0, &Stats.st_atim);
		if (_Times[1].tv_nsec == UTIME_OMIT)
			TIMESPEC_TO_TIMEVAL(Vals + 1, &Stats.st_mtim);
	}

	if (_Times[0].tv_nsec == UTIME_NOW || _Times[1].tv_nsec == UTIME_NOW)
	{
		struct timeval Now;
		if (auto Return = gettimeofday(&Now, NULL))
			return Return;

		if (_Times[0].tv_nsec == UTIME_NOW)
			Vals[0] = Now;
		if (_Times[1].tv_nsec == UTIME_NOW)
			Vals[1] = Now;
	}

	if (_Times[0].tv_nsec != UTIME_NOW && _Times[0].tv_nsec != UTIME_OMIT)
		TIMESPEC_TO_TIMEVAL(Vals + 0, _Times + 0);

	if (_Times[1].tv_nsec != UTIME_NOW && _Times[1].tv_nsec != UTIME_OMIT)
		TIMESPEC_TO_TIMEVAL(Vals + 1, _Times + 1);

	if (auto Result = futimesat(_DirectoryFileDescriptor, _pPath, Vals))
		return Result;

	return 0;
}

extern "C" int futimens(int _FileDescriptor, struct timespec const _Times[2])
{
	if (NLocal::g_fFutimens)
		return NLocal::g_fFutimens(_FileDescriptor, _Times);

	timeval Vals[2];

	if (_Times[0].tv_nsec == UTIME_OMIT || _Times[1].tv_nsec == UTIME_OMIT)
	{
		struct stat Stats;
		if (auto Return = fstat(_FileDescriptor, &Stats))
			return Return;

		if (_Times[0].tv_nsec == UTIME_OMIT)
			TIMESPEC_TO_TIMEVAL(Vals + 0, &Stats.st_atim);
		if (_Times[1].tv_nsec == UTIME_OMIT)
			TIMESPEC_TO_TIMEVAL(Vals + 1, &Stats.st_mtim);
	}

	if (_Times[0].tv_nsec == UTIME_NOW || _Times[1].tv_nsec == UTIME_NOW)
	{
		struct timeval Now;
		if (auto Return = gettimeofday(&Now, NULL))
			return Return;

		if (_Times[0].tv_nsec == UTIME_NOW)
			Vals[0] = Now;
		if (_Times[1].tv_nsec == UTIME_NOW)
			Vals[1] = Now;
	}

	if (_Times[0].tv_nsec != UTIME_NOW && _Times[0].tv_nsec != UTIME_OMIT)
		TIMESPEC_TO_TIMEVAL(Vals + 0, _Times + 0);

	if (_Times[1].tv_nsec != UTIME_NOW && _Times[1].tv_nsec != UTIME_OMIT)
		TIMESPEC_TO_TIMEVAL(Vals + 1, _Times + 1);

	if (auto Result = futimes(_FileDescriptor, Vals))
		return Result;

	return 0;
}

namespace NMib
{
	namespace NSys
	{
		void *g_pCrossModuleMemoryManagerInterface = nullptr;
	}
}

#ifndef DMibDynamicLibrary

// This needs to be named exactly like this to be compatible with old versions of library (when Malterlib was named Ids)
extern "C" module_export void *fg_IdsGetCrossModuleMemoryManagerInterface()
{
	// DMibTraceSafe("fg_IdsGetCrossModuleMemoryManagerInterface({}, {}) = {}\n", &fg_IdsGetCrossModuleMemoryManagerInterface, fg_GetSys()->f_IsDll(),
	// 	NMib::NSys::g_pCrossModuleMemoryManagerInterface);
	return NMib::NSys::g_pCrossModuleMemoryManagerInterface;
}

#endif

void *NSys::fg_Process_GetCrossModuleMemoryManagerInterface()
{
#ifdef DMibDynamicLibrary
	void *(*fMalterlibGetCrossModuleMemoryManagerInterface)();
	(void * &)fMalterlibGetCrossModuleMemoryManagerInterface = dlsym(RTLD_DEFAULT, "fg_IdsGetCrossModuleMemoryManagerInterface");

	auto pRet = g_pCrossModuleMemoryManagerInterface;

	if (fMalterlibGetCrossModuleMemoryManagerInterface)
		pRet = fMalterlibGetCrossModuleMemoryManagerInterface();

	// DMibTraceSafe("fg_Process_GetCrossModuleMemoryManagerInterface({}) = {}\n", fg_GetSys()->f_IsDll(), pRet);
	return pRet;
#else
	return fg_IdsGetCrossModuleMemoryManagerInterface();
#endif
}

void NSys::fg_Process_SetCrossModuleMemoryManagerInterface(void *_pInterface)
{
	DMibFastCheck(!fg_GetSys()->f_IsDll());

	g_pCrossModuleMemoryManagerInterface = _pInterface;

	DMibFastCheck(fg_Process_GetCrossModuleMemoryManagerInterface() == _pInterface);
}

#include <stdarg.h>

extern "C" int __isoc99_sscanf(char const *_pString, char const *_pFormat, ...)
{
	va_list VaList;
	int Result;
	va_start(VaList, _pFormat);
	Result = vsscanf(_pString, _pFormat, VaList);
	va_end(VaList);
	return Result;
}

#ifdef DMibSanitizerEnabled_Address

#	include <sanitizer/lsan_interface.h>

extern "C" int __attribute__((used)) __lsan_is_turned_off(void)
{
	return 1;
}

#endif
