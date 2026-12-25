// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once

namespace NMib::NSys
{
	inline_always umint fg_Mem_VirtualGranularityAlloc(bool _bLargePages)
	{
		return NPrivate::g_PageSize;
	}

	inline_always umint fg_Mem_VirtualGranularityCommit(bool _bLargePages)
	{
		return NPrivate::g_PageSize;
	}

	inline_always umint fg_Mem_VirtualGranularityProtect(bool _bLargePages)
	{
		return NPrivate::g_PageSize;
	}

	inline_always fp32 fg_Mem_VirtualOverhead(void const *_pMem)
	{
		return 0.0f;
	}

	constexpr inline_always bool fg_Mem_VirtualCanCommit()
	{
		return true;
	}

	inline_always bool fg_Mem_VirtualCanProtect()
	{
		return true;
	}

#if defined(__aarch64__) || (defined(DPlatformFamily_Linux) && (defined(__i386__) || defined(__x86_64__)))
	DMibCastsAwayConst inline_always umint fg_GetThreadPointer()
	{
#	if defined(DPlatformFamily_macOS)
		return (umint)__builtin_thread_pointer() & ~umint(0x7);
#	else
		return (umint)__builtin_thread_pointer();
#	endif
	}
#endif

	DMibCastsAwayConst inline_always umint fg_GetThreadSelf()
	{
#ifdef DMibSafeThreadLocals
		return fg_GetThreadSelf_Safe();
#elif defined(DPlatformFamily_macOS)
#	if DPlatformVersion >= 1070
#		if defined(__i386__)
		umint __attribute__((address_space(256))) *pAddress = 0;
		DMibCastsAwayConst umint const Return = *pAddress;
#		elif defined(__x86_64__)
		umint __attribute__((address_space(256))) *pAddress = 0;
		DMibCastsAwayConst umint const Return = *pAddress;
#		elif defined(__aarch64__)
		DMibCastsAwayConst umint const Return = fg_GetThreadPointer() - sizeof(void *) * 28;
#		else
#			error "Not Implemented"
#		endif

		DMibFastCheck(Return == (umint)fg_GetThreadSelf_Safe());
		return Return;

#	elif DPlatformVersion >= 1050
#		if defined(__i386__)
		umint __attribute__((address_space(256))) *pAddress = (umint __attribute__((address_space(256))) *)g_ThreadSelfOffset;
		DMibCastsAwayConst umint const Return = *pAddress;
#		elif defined(__x86_64__)
		umint __attribute__((address_space(256))) *pAddress = (umint __attribute__((address_space(256))) *)g_ThreadSelfOffset;
		DMibCastsAwayConst umint const Return = *pAddress;
#		elif defined(__ppc__) || defined(__ppc64__)
		DMibCastsAwayConst umint const Return = fg_GetThreadSelf_Safe();
#		else
#			error "Not Implemented"
#		endif

		DMibFastCheck(Return == fg_GetThreadSelf_Safe());
		return Return;
#	else
#		warning "Should be implemented"
		return fg_GetThreadSelf_Safe();
#	endif
#elif defined(DPlatformFamily_Linux)
#	ifdef DMibAssumeGlibc
#		if defined(__i386__)
		umint __attribute__((address_space(256))) *pAddress = (umint __attribute__((address_space(256))) *)0x8;
		DMibCastsAwayConst umint const Return = *pAddress;
#		elif defined(__x86_64__)
		umint __attribute__((address_space(257))) *pAddress = (umint __attribute__((address_space(257))) *)0x10;
		DMibCastsAwayConst umint const Return = *pAddress;
#		elif defined(__aarch64__)
		DMibCastsAwayConst umint const Return = fg_GetThreadPointer() - g_ThreadSelfOffset;
#		else
#			error "Not Implemented"
#		endif

		DMibFastCheck(Return == fg_GetThreadSelf_Safe());
		return Return;
#	else
		return fg_GetThreadSelf_Safe();
#	endif
#elif defined(DPlatformFamily_Emscripten)
		return fg_GetThreadSelf_Safe();
#else
#	warning "Should be implemented"
		return fg_GetThreadSelf_Safe();
#endif
	}

#if defined(DPlatformFamily_Linux) && defined(DMibConfig_LinuxOptimizeGlibcThreadLocals) && !defined(DMibStaticThreadLocals)
}

namespace NMib::NSys::NPrivate
{
	DMibCastsAwayConst inline_always umint fg_GetThreadLocal_Glibc(umint _iVariable)
	{
		DMibFastCheck(_iVariable > 0);

		auto pLevel2Pointers = reinterpret_cast<uint8 **>(reinterpret_cast<uint8 *>(fg_GetThreadPointer()) + g_GlibcThreadLocalOffsetThreadPointer);
		uint8 *pLevel2 = pLevel2Pointers[_iVariable >> gc_nGlibcThreadLocalLevel2Shift];
		if (!pLevel2) [[unlikely]]
			return 0;

		umint *pKeyData = reinterpret_cast<umint *>(pLevel2) + (_iVariable & (gc_nGlibcThreadLocalsPerLevel2 - 1)) * gc_nGlibcThreadLocalWordsPerKey;
		umint Data = pKeyData[gc_iGlibcThreadLocalData];
		if (!Data)
			return 0;

		if (pKeyData[gc_iGlibcThreadLocalSequence] != g_pGlibcThreadKeys[_iVariable * gc_nGlibcThreadLocalWordsPerKey]) [[unlikely]]
		{
			pKeyData[gc_iGlibcThreadLocalData] = 0;
			return 0;
		}

		return Data;
	}

	DMibCastsAwayConst inline_always umint fg_GetThreadLocalAlwaysSet_Glibc(umint _iVariable)
	{
		DMibFastCheck(_iVariable > 0);

		auto pLevel2Pointers = reinterpret_cast<uint8 **>(reinterpret_cast<uint8 *>(fg_GetThreadPointer()) + g_GlibcThreadLocalOffsetThreadPointer);
		uint8 *pLevel2 = pLevel2Pointers[_iVariable >> gc_nGlibcThreadLocalLevel2Shift];
		DMibFastCheck(pLevel2);

		umint *pKeyData = reinterpret_cast<umint *>(pLevel2) + (_iVariable & (gc_nGlibcThreadLocalsPerLevel2 - 1)) * gc_nGlibcThreadLocalWordsPerKey;
		umint Data = pKeyData[gc_iGlibcThreadLocalData];
		DMibFastCheck(!Data || pKeyData[gc_iGlibcThreadLocalSequence] == g_pGlibcThreadKeys[_iVariable * gc_nGlibcThreadLocalWordsPerKey]);

		return Data;
	}

	DMibCastsAwayConst inline_always umint fg_GetThreadLocalFast_Glibc(umint _iVariable)
	{
		DMibFastCheck(_iVariable > 0 && _iVariable < gc_nGlibcThreadLocalsPerLevel2);

		auto pLevel2Pointers = reinterpret_cast<uint8 **>(reinterpret_cast<uint8 *>(fg_GetThreadPointer()) + g_GlibcThreadLocalOffsetThreadPointer);
		uint8 *pLevel2 = pLevel2Pointers[0];
		DMibFastCheck(pLevel2);

		umint *pKeyData = reinterpret_cast<umint *>(pLevel2) + _iVariable * gc_nGlibcThreadLocalWordsPerKey;
		umint Data = pKeyData[gc_iGlibcThreadLocalData];
		if (!Data)
			return 0;

		if (pKeyData[gc_iGlibcThreadLocalSequence] != g_pGlibcThreadKeys[_iVariable * gc_nGlibcThreadLocalWordsPerKey]) [[unlikely]]
		{
			pKeyData[gc_iGlibcThreadLocalData] = 0;
			return 0;
		}

		return Data;
	}

	DMibCastsAwayConst inline_always umint fg_GetThreadLocalAlwaysSetFast_Glibc(umint _iVariable)
	{
		DMibFastCheck(_iVariable > 0 && _iVariable < gc_nGlibcThreadLocalsPerLevel2);

		auto pLevel2Pointers = reinterpret_cast<uint8 **>(reinterpret_cast<uint8 *>(fg_GetThreadPointer()) + g_GlibcThreadLocalOffsetThreadPointer);
		uint8 *pLevel2 = pLevel2Pointers[0];
		DMibFastCheck(pLevel2);

		umint *pKeyData = reinterpret_cast<umint *>(pLevel2) + _iVariable * gc_nGlibcThreadLocalWordsPerKey;
		umint Data = pKeyData[gc_iGlibcThreadLocalData];
		DMibFastCheck(!Data || pKeyData[gc_iGlibcThreadLocalSequence] == g_pGlibcThreadKeys[_iVariable * gc_nGlibcThreadLocalWordsPerKey]);
		return Data;
	}
}

namespace NMib::NSys
{
#endif

	DMibCastsAwayConst inline_always umint fg_GetThreadLocal(umint _iVariable)
	{
#ifdef DMibSafeThreadLocals
		return fg_GetThreadLocal_Safe(_iVariable);
#elif defined(DPlatformFamily_macOS)
#	if DPlatformVersion >= 1070
#		if defined(__i386__)
		umint __attribute__((address_space(256))) *pAddress = (umint __attribute__((address_space(256))) *)(_iVariable * 4);
		DMibCastsAwayConst umint const Return = *pAddress;
#		elif defined(__x86_64__)
		umint __attribute__((address_space(256))) *pAddress = (umint __attribute__((address_space(256))) *)(_iVariable * 8);
		DMibCastsAwayConst umint const Return = *pAddress;
#		elif defined(__aarch64__)
		void **pThreadLocals = (void **)fg_GetThreadPointer();
		DMibCastsAwayConst umint const Return = (umint)pThreadLocals[_iVariable];
#		else
#			error "Not Implemented"
#		endif
		DMibFastCheck(Return == fg_GetThreadLocal_Safe(_iVariable));
		return Return;
#	elif DPlatformVersion >= 1050
#		if defined(__i386__)
		umint __attribute__((address_space(256))) *pAddress = (umint __attribute__((address_space(256))) *)(_iVariable * 4 + g_ThreadLocalOffset);
		DMibCastsAwayConst umint const Return = *pAddress;
#		elif defined(__x86_64__)
		umint __attribute__((address_space(256))) *pAddress = (umint __attribute__((address_space(256))) *)(_iVariable * 8 + g_ThreadLocalOffset);
		DMibCastsAwayConst umint const Return = *pAddress;
#		elif defined(__ppc__) || defined(__ppc64__)
		DMibCastsAwayConst umint const Return = fg_GetThreadLocal_Safe(_iVariable);
#		else
#			error "Not Implemented"
#		endif
		DMibFastCheck(Return == fg_GetThreadLocal_Safe(_iVariable));
		return Return;
#	else
#		warning "Should be implemented"
		return fg_GetThreadLocal_Safe(_iVariable);
#	endif
#elif defined(DPlatformFamily_Linux)
#	ifdef DMibStaticThreadLocals
#		if defined(__i386__)
		umint __attribute__((address_space(256))) *pAddress = (umint __attribute__((address_space(256))) *)(_iVariable);
		DMibCastsAwayConst umint const Return = *pAddress;
#		elif defined(__x86_64__)
		umint __attribute__((address_space(257))) *pAddress = (umint __attribute__((address_space(257))) *)(_iVariable);
		DMibCastsAwayConst umint const Return = *pAddress;
#		elif defined(__aarch64__)
		DMibCastsAwayConst umint const Return = *((umint *)(fg_GetThreadPointer() + _iVariable));
#		else
#			error "Not Implemented"
#		endif
		return Return;
#	elif defined(DMibConfig_LinuxOptimizeGlibcThreadLocals)
		DMibCastsAwayConst umint const Return = NPrivate::fg_GetThreadLocal_Glibc(_iVariable);
		DMibFastCheck(Return == fg_GetThreadLocal_Safe(_iVariable));
		return Return;
#	else
		return fg_GetThreadLocal_Safe(_iVariable);
#	endif
#elif defined(DPlatformFamily_Emscripten)
		return fg_GetThreadLocal_Safe(_iVariable);
#else
#	warning "Should be implemented"
		return fg_GetThreadLocal_Safe(_iVariable);
#endif
	}

	// NOLINTBEGIN(malterlib-thread-local-storage): the thread-local storage primitive, an axiom no list proves: what it returns is the calling thread's slot, which only the platform's storage tells
	inline_always void *fg_Thread_GetLocal(umint _iStorage)
	{
		return (void *)fg_GetThreadLocal(_iStorage);
	}

	inline_always void *fg_Thread_GetLocalAlwaysSet(umint _iStorage)
	{
#if defined(DPlatformFamily_Linux) && defined(DMibConfig_LinuxOptimizeGlibcThreadLocals) && !defined(DMibStaticThreadLocals) && !defined(DMibSafeThreadLocals)
		return (void *)NPrivate::fg_GetThreadLocalAlwaysSet_Glibc(_iStorage);
#else
		return (void *)fg_GetThreadLocal(_iStorage);
#endif
	}

#if !defined(DPlatformFamily_Linux) || !defined(DMibConfig_LinuxOptimizeGlibcThreadLocals) || defined(DMibStaticThreadLocals)
	inline_always umint fg_Thread_AllocLocalFast()
	{
		return fg_Thread_AllocLocal();
	}
#endif

	inline_always void fg_Thread_FreeLocalFast(umint _iStorage)
	{
		return fg_Thread_FreeLocal(_iStorage);
	}

	inline_always void fg_Thread_SetLocalFast(umint _iStorage, void *_pData)
	{
		return fg_Thread_SetLocal(_iStorage, _pData);
	}

	inline_always void fg_Thread_SetLocalFast(umint _ThreadID, umint _iStorage, void *_pData)
	{
		return fg_Thread_SetLocal(_ThreadID, _iStorage, _pData);
	}

	inline_always void *fg_Thread_GetLocalFast(umint _iVariable)
	{
#if defined(DPlatformFamily_Linux)
#	ifdef DMibStaticThreadLocals
#		if defined(__i386__)
		umint __attribute__((address_space(256))) *pAddress = (umint __attribute__((address_space(256))) *)(_iVariable);
		DMibCastsAwayConst umint const Return = *pAddress;
#		elif defined(__x86_64__)
		umint __attribute__((address_space(257))) *pAddress = (umint __attribute__((address_space(257))) *)(_iVariable);
		DMibCastsAwayConst umint const Return = *pAddress;
#		elif defined(__aarch64__)
		DMibCastsAwayConst umint const Return = *((umint *)(fg_GetThreadPointer() + _iVariable));
#		else
#			error "Not Implemented"
#		endif
		return (void *)Return;
#	elif defined(DMibConfig_LinuxOptimizeGlibcThreadLocals)
		DMibCastsAwayConst umint const Return = NPrivate::fg_GetThreadLocalFast_Glibc(_iVariable);
		return (void *)Return;
#	else
		return (void *)fg_GetThreadLocal(_iVariable);
#	endif
#else
		return (void *)fg_GetThreadLocal(_iVariable);
#endif
	}

	inline_always void *fg_Thread_GetLocalAlwaysSetFast(umint _iStorage)
	{
#if defined(DPlatformFamily_Linux) && defined(DMibConfig_LinuxOptimizeGlibcThreadLocals) && !defined(DMibStaticThreadLocals)
		return (void *)NPrivate::fg_GetThreadLocalAlwaysSetFast_Glibc(_iStorage);
#else
		return fg_Thread_GetLocalAlwaysSet(_iStorage);
#endif
	}
	// NOLINTEND(malterlib-thread-local-storage)

	inline_always void *fg_Thread_GetCurrent()
	{
		return (void *)fg_GetThreadSelf();
	}

	inline_always umint fg_Thread_GetCurrentUID()
	{
		return fg_GetThreadSelf();
	}
}
