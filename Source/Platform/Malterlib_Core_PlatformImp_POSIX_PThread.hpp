// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

using namespace NMib;

#include <pthread.h>
#include <errno.h>
#include <signal.h>
#include <stdlib.h>

#include <pthread.h>

#ifdef DPlatformFamily_macOS
#	include <sys/syscall.h>
#	include <unistd.h>
#endif
#ifdef DPlatformFamily_Linux
#	include <sys/syscall.h>
#	include <unistd.h>
#endif

#if defined(DMibPMachKernel)
#	include <mach/mach.h>
#	include <mach/mach_init.h>
#	include <mach/thread_policy.h>
#endif // DMibPMachKernel

#ifdef DPlatformFamily_macOS
#	include <Mib/Core/PlatformSpecific/MacOSQualityOfService>
#endif

#include "Malterlib_Core_PlatformImp_POSIX.h"

#if defined(DPlatformFamily_Linux) && defined(DMibAssumeGlibc)
// glibc exports these descriptors for libthread_db so debuggers do not need to hard-code the private struct pthread layout.
extern "C"
{
#	ifdef DMibConfig_LinuxOptimizeGlibcThreadLocals
	extern uint8 __pthread_keys[];
	extern uint32 const _thread_db___pthread_keys[3];
#	endif
	extern uint32 const _thread_db_pthread_specific[3];
	extern uint32 const _thread_db_pthread_key_data_data[3];
	extern uint32 const _thread_db_pthread_key_data_seq[3];
	extern uint32 const _thread_db_pthread_key_data_level2_data[3];
	extern uint32 const _thread_db_sizeof_pthread_key_data;
#	ifdef DMibConfig_LinuxOptimizeGlibcThreadLocals
	extern uint32 const _thread_db_pthread_key_struct_destr[3];
	extern uint32 const _thread_db_pthread_key_struct_seq[3];
	extern uint32 const _thread_db_sizeof_pthread_key_struct;
#	endif
}

namespace
{
#	ifdef DMibConfig_LinuxOptimizeGlibcThreadLocals
	constexpr umint gc_nGlibcThreadLocalLevel2Shift = 5;
	constexpr umint gc_nGlibcThreadLocalsPerLevel2 = umint(1) << gc_nGlibcThreadLocalLevel2Shift;
#	endif
#	if defined(DPlatformFamily_Linux) && defined(DMibConfig_LinuxOptimizeGlibcThreadLocals) && !defined(DMibStaticThreadLocals)
#		if !defined(DMibDynamicLibrary) && defined(DMibConfig_OverrideSystemMalloc)
#			define DUseGlibcDummyThreadLocalLevel2
#		endif
#	endif
#	ifdef DUseGlibcDummyThreadLocalLevel2
	constexpr umint gc_nGlibcThreadLocalWordsPerKey = 2;
	struct CGlibcDummyThreadLocalLevel2
	{
		DMibListLinkDS_Link(CGlibcDummyThreadLocalLevel2, m_Link);

		umint m_Data[gc_nGlibcThreadLocalsPerLevel2 * gc_nGlibcThreadLocalWordsPerKey] = {};
		uint8 **m_pLevel2Pointer = nullptr;
		bool m_bInstalled = false;
	};

	// glibc keeps the level-2 pointers of the threads that no longer exist in a forked child and hands them to the
	// threads that reuse their stacks, where an installed dummy would be freed as a heap block when the thread exits
	struct CGlibcInstalledDummyThreadLocals
	{
		NThread::CLowLevelLockAggregate m_Lock = {DAggregateInit};
		DMibListLinkDSA_List(CGlibcDummyThreadLocalLevel2, m_Link) m_Dummies = {DAggregateInit};
		bool m_bConstructed = false; // An aggregate list is not usable in its constant initialized state
	};

	constinit CGlibcInstalledDummyThreadLocals g_GlibcInstalledDummyThreadLocals;
#	endif

	enum EGlibcThreadDbDescriptor
	{
		EGlibcThreadDbDescriptor_SizeBits
		, EGlibcThreadDbDescriptor_NElements
		, EGlibcThreadDbDescriptor_Offset
	};

	void fg_Glibc_ValidateThreadLocalLayout()
	{
		bool bInvalid
			= _thread_db_pthread_specific[EGlibcThreadDbDescriptor_SizeBits] % (sizeof(umint) * 8) != 0
			|| _thread_db_pthread_key_data_data[EGlibcThreadDbDescriptor_SizeBits] != sizeof(umint) * 8
			|| _thread_db_pthread_key_data_seq[EGlibcThreadDbDescriptor_SizeBits] != sizeof(umint) * 8
			|| _thread_db_pthread_key_data_level2_data[EGlibcThreadDbDescriptor_SizeBits] != _thread_db_sizeof_pthread_key_data * 8
			|| !_thread_db_pthread_key_data_level2_data[EGlibcThreadDbDescriptor_NElements]
		;
#	ifdef DMibConfig_LinuxOptimizeGlibcThreadLocals
		bInvalid
			= bInvalid
			|| _thread_db___pthread_keys[EGlibcThreadDbDescriptor_SizeBits] != _thread_db_sizeof_pthread_key_struct * 8
			|| _thread_db___pthread_keys[EGlibcThreadDbDescriptor_NElements] <= gc_nGlibcThreadLocalsPerLevel2
			|| _thread_db_pthread_key_data_data[EGlibcThreadDbDescriptor_Offset] != sizeof(umint)
			|| _thread_db_pthread_key_data_seq[EGlibcThreadDbDescriptor_Offset] != 0
			|| _thread_db_pthread_key_data_level2_data[EGlibcThreadDbDescriptor_NElements] != gc_nGlibcThreadLocalsPerLevel2
			|| _thread_db_pthread_key_struct_destr[EGlibcThreadDbDescriptor_SizeBits] != sizeof(umint) * 8
			|| _thread_db_pthread_key_struct_destr[EGlibcThreadDbDescriptor_Offset] != sizeof(umint)
			|| _thread_db_pthread_key_struct_seq[EGlibcThreadDbDescriptor_SizeBits] != sizeof(umint) * 8
			|| _thread_db_pthread_key_struct_seq[EGlibcThreadDbDescriptor_Offset] != 0
			|| _thread_db_sizeof_pthread_key_data != sizeof(umint) * 2
			|| _thread_db_sizeof_pthread_key_struct != sizeof(umint) * 2
			||
			(
				_thread_db_pthread_specific[EGlibcThreadDbDescriptor_SizeBits] / 8 / sizeof(umint) * gc_nGlibcThreadLocalsPerLevel2
				< _thread_db___pthread_keys[EGlibcThreadDbDescriptor_NElements]
			)
		;
#	endif
		if (bInvalid)
		{
			NSys::fg_ConsoleErrorOutput(gc_Str<"Unsupported glibc thread local layout\n">.m_Str.f_Span());
			DMibPDebugBreak;
		}
	}

#	if defined(DMibConfig_LinuxOptimizeGlibcThreadLocals) && !defined(DMibStaticThreadLocals)
	void fg_Glibc_InitializeThreadLocalLayout()
	{
		fg_Glibc_ValidateThreadLocalLayout();
		NSys::g_GlibcThreadLocalOffsetThreadPointer = smint((umint)pthread_self()) + smint(_thread_db_pthread_specific[EGlibcThreadDbDescriptor_Offset]) - smint(NSys::fg_GetThreadPointer());
		NSys::g_pGlibcThreadKeys = reinterpret_cast<umint const *>(__pthread_keys);
	}
#	endif

#	ifdef DMibConfig_LinuxOptimizeGlibcThreadLocals
	uint8 *fg_Glibc_GetThreadKey(umint _iStorage)
	{
		return __pthread_keys + _iStorage * _thread_db_sizeof_pthread_key_struct;
	}

	NAtomic::TCAtomic<umint> *fg_Glibc_GetThreadKeySequence(umint _iStorage)
	{
		return reinterpret_cast<NAtomic::TCAtomic<umint> *>(fg_Glibc_GetThreadKey(_iStorage) + _thread_db_pthread_key_struct_seq[EGlibcThreadDbDescriptor_Offset]);
	}
#	endif

#	ifdef DUseGlibcDummyThreadLocalLevel2
	void fg_Glibc_InstallDummyThreadLocalLevel2(CGlibcDummyThreadLocalLevel2 &_Dummy)
	{
		if (_Dummy.m_bInstalled)
			return;

		fg_Glibc_ValidateThreadLocalLayout();
		DMibFastCheck(sizeof(_Dummy.m_Data) == gc_nGlibcThreadLocalsPerLevel2 * _thread_db_sizeof_pthread_key_data);

		auto pLevel2Pointers = reinterpret_cast<uint8 **>(reinterpret_cast<uint8 *>(pthread_self()) + _thread_db_pthread_specific[EGlibcThreadDbDescriptor_Offset]);
		if (pLevel2Pointers[1])
			return;

		auto &Installed = g_GlibcInstalledDummyThreadLocals;
		DMibLock(Installed.m_Lock);
		if (!Installed.m_bConstructed)
		{
			Installed.m_Dummies.f_Construct();
			Installed.m_bConstructed = true;
		}

		pLevel2Pointers[1] = reinterpret_cast<uint8 *>(_Dummy.m_Data);
		_Dummy.m_pLevel2Pointer = &pLevel2Pointers[1];
		_Dummy.m_bInstalled = true;
		Installed.m_Dummies.f_Insert(_Dummy);
	}

	void fg_Glibc_ReplaceDummyThreadLocalLevel2(CGlibcDummyThreadLocalLevel2 &_Dummy)
	{
		if (!_Dummy.m_bInstalled)
			return;

		void *pLevel2 = calloc(gc_nGlibcThreadLocalsPerLevel2, _thread_db_sizeof_pthread_key_data);
		if (!pLevel2)
			DMibErrorSystemImp(NMib::NPlatform::fg_FormatErrno("calloc (thread local block)", errno));

		fg_MemCopy(pLevel2, _Dummy.m_Data, sizeof(_Dummy.m_Data));

		auto pLevel2Pointers = reinterpret_cast<uint8 **>(reinterpret_cast<uint8 *>(pthread_self()) + _thread_db_pthread_specific[EGlibcThreadDbDescriptor_Offset]);
		DMibFastCheck(pLevel2Pointers[1] == reinterpret_cast<uint8 *>(_Dummy.m_Data));

		DMibLock(g_GlibcInstalledDummyThreadLocals.m_Lock);
		pLevel2Pointers[1] = reinterpret_cast<uint8 *>(pLevel2);
		_Dummy.m_bInstalled = false;
		_Dummy.m_Link.f_Unlink();
	}

	void fg_Glibc_DummyThreadLocals_ForkPrepare()
	{
		g_GlibcInstalledDummyThreadLocals.m_Lock.f_Lock();
	}

	void fg_Glibc_DummyThreadLocals_ForkParent()
	{
		g_GlibcInstalledDummyThreadLocals.m_Lock.f_Unlock();
	}

	void fg_Glibc_DummyThreadLocals_ForkChild()
	{
		auto &Installed = g_GlibcInstalledDummyThreadLocals;
		Installed.m_Lock.f_ForkedChildLocked();

		if (Installed.m_bConstructed)
		{
			auto pOwnLevel2Pointers = reinterpret_cast<uint8 **>(reinterpret_cast<uint8 *>(pthread_self()) + _thread_db_pthread_specific[EGlibcThreadDbDescriptor_Offset]);

			// The stacks of the other threads stay mapped in the child, as glibc caches them for reuse
			DMibListLinkDSA_List(CGlibcDummyThreadLocalLevel2, m_Link) OwnDummies = {DAggregateInit};
			OwnDummies.f_Construct();

			while (auto *pDummy = Installed.m_Dummies.f_Pop())
			{
				if (pDummy->m_pLevel2Pointer == &pOwnLevel2Pointers[1])
					OwnDummies.f_Insert(pDummy);
				else
					*pDummy->m_pLevel2Pointer = nullptr;
			}

			Installed.m_Dummies.f_Insert(OwnDummies);
		}

		Installed.m_Lock.f_Unlock();
	}
#	endif

#	if defined(DMibConfig_LinuxOptimizeGlibcThreadLocals) && !defined(DMibStaticThreadLocals)
	umint fg_Glibc_Thread_AllocLocal(bool _bFast, void(_fDestructor)(void *_pData))
	{
		fg_Glibc_ValidateThreadLocalLayout();

		// The first glibc level-2 block gives fast storage a fixed single-block lookup.
		// Normal allocation starts at the second block so it never consumes a fast key.
		umint iBegin = _bFast ? 1 : gc_nGlibcThreadLocalsPerLevel2;
		umint iEnd = _bFast ? gc_nGlibcThreadLocalsPerLevel2 : _thread_db___pthread_keys[EGlibcThreadDbDescriptor_NElements];

		for (umint iStorage = iBegin; iStorage < iEnd; ++iStorage)
		{
			auto pSequence = fg_Glibc_GetThreadKeySequence(iStorage);
			umint Sequence = pSequence->f_Load(NAtomic::gc_MemoryOrder_Acquire);
			if ((Sequence & 1) || Sequence >= Sequence + 2)
				continue;

			umint Expected = Sequence;
			if (!pSequence->f_CompareExchangeStrong(Expected, Sequence + 1, NAtomic::gc_MemoryOrder_AcquireRelease, NAtomic::gc_MemoryOrder_Acquire))
				continue;

			auto pDestructor = reinterpret_cast<void (**)(void *_pData)>(fg_Glibc_GetThreadKey(iStorage) + _thread_db_pthread_key_struct_destr[EGlibcThreadDbDescriptor_Offset]);
			*pDestructor = _fDestructor;

			return iStorage;
		}

		DMibErrorSystemImp(_bFast ? "Out of fast glibc thread local indices" : "Out of glibc thread local indices");
		return TCLimitsInt<umint>::mc_Max;
	}
#	endif

	uint8 *fg_Glibc_GetThreadLocalLevel2(umint _ThreadID, umint _iStorage, bool _bCreate)
	{
		fg_Glibc_ValidateThreadLocalLayout();

		umint nPerLevel2 = _thread_db_pthread_key_data_level2_data[EGlibcThreadDbDescriptor_NElements];
		umint nLevel2 = _thread_db_pthread_specific[EGlibcThreadDbDescriptor_SizeBits] / 8 / sizeof(umint);
		umint iLevel2 = _iStorage / nPerLevel2;
		if (iLevel2 >= nLevel2)
			DMibErrorSystemImp("glibc thread local index out of range");

		auto pLevel2Pointers = reinterpret_cast<NAtomic::TCAtomic<uint8 *> *>(fg_UncheckedAddress<uint8 *>(_ThreadID) + _thread_db_pthread_specific[EGlibcThreadDbDescriptor_Offset]);
		auto &pLevel2Slot = pLevel2Pointers[iLevel2];
		uint8 *pLevel2Address = pLevel2Slot.f_Load(NAtomic::gc_MemoryOrder_Acquire);
		if (pLevel2Address || !_bCreate)
			return pLevel2Address;

		if (!iLevel2)
			DMibErrorSystemImp("glibc first thread local block is not initialized");

		void *pNewLevel2 = calloc(nPerLevel2, _thread_db_sizeof_pthread_key_data);
		if (!pNewLevel2)
			DMibErrorSystemImp(NMib::NPlatform::fg_FormatErrno("calloc (thread local block)", errno));

		uint8 *pExpected = nullptr;
		if (pLevel2Slot.f_CompareExchangeStrong(pExpected, static_cast<uint8 *>(pNewLevel2), NAtomic::gc_MemoryOrder_AcquireRelease, NAtomic::gc_MemoryOrder_Acquire))
			return static_cast<uint8 *>(pNewLevel2);

		free(pNewLevel2);
		return pExpected;
	}

	NAtomic::TCAtomic<umint> *fg_Glibc_GetThreadLocalField(uint8 *_pLevel2, umint _iStorage, uint32 const (&_Descriptor)[3])
	{
		umint nPerLevel2 = _thread_db_pthread_key_data_level2_data[EGlibcThreadDbDescriptor_NElements];
		umint iData = _iStorage % nPerLevel2;
		return reinterpret_cast<NAtomic::TCAtomic<umint> *>(_pLevel2 + iData * _thread_db_sizeof_pthread_key_data + _Descriptor[EGlibcThreadDbDescriptor_Offset]);
	}

	umint fg_Glibc_GetThreadLocalSequence(umint _iStorage)
	{
#	ifdef DMibConfig_LinuxOptimizeGlibcThreadLocals
		umint Sequence = fg_Glibc_GetThreadKeySequence(_iStorage)->f_Load(NAtomic::gc_MemoryOrder_Acquire);
		if (!(Sequence & 1))
			DMibErrorSystemImp("glibc thread local index is not allocated");
		return Sequence;
#	else
		uint8 Probe = 0;
		void *pOldData = pthread_getspecific((pthread_key_t)_iStorage);
		if (auto ErrNo = pthread_setspecific((pthread_key_t)_iStorage, &Probe))
			DMibErrorSystemImp(NMib::NPlatform::fg_FormatErrno("pthread_setspecific (thread local sequence probe)", ErrNo));

		uint8 *pLevel2 = fg_Glibc_GetThreadLocalLevel2(NSys::fg_Thread_GetCurrentUID(), _iStorage, false);
		bool bValid = false;
		umint Sequence = 0;
		if (pLevel2)
		{
			Sequence = fg_Glibc_GetThreadLocalField(pLevel2, _iStorage, _thread_db_pthread_key_data_seq)->f_Load(NAtomic::gc_MemoryOrder_Acquire);
			bValid = fg_Glibc_GetThreadLocalField(pLevel2, _iStorage, _thread_db_pthread_key_data_data)->f_Load(NAtomic::gc_MemoryOrder_Acquire) == reinterpret_cast<umint>(&Probe);
		}

		if (auto ErrNo = pthread_setspecific((pthread_key_t)_iStorage, pOldData))
			DMibErrorSystemImp(NMib::NPlatform::fg_FormatErrno("pthread_setspecific (thread local sequence restore)", ErrNo));
		if (!bValid)
			DMibErrorSystemImp("Unsupported glibc thread local layout");

		return Sequence;
#	endif
	}

	void fg_Glibc_Thread_SetLocal(umint _ThreadID, umint _iStorage, void *_pData)
	{
		uint8 *pLevel2 = fg_Glibc_GetThreadLocalLevel2(_ThreadID, _iStorage, false);
		if (!pLevel2 && !_pData)
			return;

		umint Sequence = fg_Glibc_GetThreadLocalSequence(_iStorage);
		if (!pLevel2)
			pLevel2 = fg_Glibc_GetThreadLocalLevel2(_ThreadID, _iStorage, true);

		if (_pData)
		{
			auto pSpecificUsed = reinterpret_cast<NAtomic::TCAtomic<uint8> *>
				(
					fg_UncheckedAddress<uint8 *>(_ThreadID)
					+ _thread_db_pthread_specific[EGlibcThreadDbDescriptor_Offset]
					+ _thread_db_pthread_specific[EGlibcThreadDbDescriptor_SizeBits] / 8
				)
			;
			pSpecificUsed->f_Store(1, NAtomic::gc_MemoryOrder_Release);
		}

		fg_Glibc_GetThreadLocalField(pLevel2, _iStorage, _thread_db_pthread_key_data_seq)->f_Store(Sequence, NAtomic::gc_MemoryOrder_Release);
		fg_Glibc_GetThreadLocalField(pLevel2, _iStorage, _thread_db_pthread_key_data_data)->f_Exchange(reinterpret_cast<umint>(_pData));
	}

#	ifndef DMibStaticThreadLocals
	void *fg_Glibc_Thread_GetLocal(umint _ThreadID, umint _iStorage)
	{
		uint8 *pLevel2 = fg_Glibc_GetThreadLocalLevel2(_ThreadID, _iStorage, false);
		if (!pLevel2)
			return nullptr;

		auto pData = fg_Glibc_GetThreadLocalField(pLevel2, _iStorage, _thread_db_pthread_key_data_data);
		umint Data = pData->f_Load(NAtomic::gc_MemoryOrder_Acquire);
		if (!Data)
			return nullptr;

		umint Sequence = fg_Glibc_GetThreadLocalField(pLevel2, _iStorage, _thread_db_pthread_key_data_seq)->f_Load(NAtomic::gc_MemoryOrder_Acquire);
		if (Sequence != fg_Glibc_GetThreadLocalSequence(_iStorage))
		{
			pData->f_Exchange(0);
			return nullptr;
		}

		return reinterpret_cast<void *>(Data);
	}

#		ifdef DMibConfig_LinuxOptimizeGlibcThreadLocals
	void *fg_Glibc_Thread_GetLocalAlwaysSet(umint _ThreadID, umint _iStorage)
	{
		uint8 *pLevel2 = fg_Glibc_GetThreadLocalLevel2(_ThreadID, _iStorage, false);
		DMibFastCheck(pLevel2);

		auto pData = fg_Glibc_GetThreadLocalField(pLevel2, _iStorage, _thread_db_pthread_key_data_data);
		umint Data = pData->f_Load(NAtomic::gc_MemoryOrder_Acquire);
		DMibFastCheck
			(
				!Data
				|| fg_Glibc_GetThreadLocalField(pLevel2, _iStorage, _thread_db_pthread_key_data_seq)->f_Load(NAtomic::gc_MemoryOrder_Acquire) == fg_Glibc_GetThreadLocalSequence(_iStorage)
			)
		;
		return reinterpret_cast<void *>(Data);
	}

	uint8 *fg_Glibc_GetThreadLocalLevel2Fast(umint _ThreadID, umint _iStorage)
	{
		fg_Glibc_ValidateThreadLocalLayout();
		DMibFastCheck(_iStorage > 0 && _iStorage < gc_nGlibcThreadLocalsPerLevel2);

		auto pLevel2Pointers = reinterpret_cast<NAtomic::TCAtomic<uint8 *> *>(fg_UncheckedAddress<uint8 *>(_ThreadID) + _thread_db_pthread_specific[EGlibcThreadDbDescriptor_Offset]);
		uint8 *pLevel2Address = pLevel2Pointers[0].f_Load(NAtomic::gc_MemoryOrder_Acquire);
		DMibFastCheck(pLevel2Address);
		return pLevel2Address;
	}

	void *fg_Glibc_Thread_GetLocalFast(umint _ThreadID, umint _iStorage)
	{
		uint8 *pLevel2 = fg_Glibc_GetThreadLocalLevel2Fast(_ThreadID, _iStorage);
		auto pData = fg_Glibc_GetThreadLocalField(pLevel2, _iStorage, _thread_db_pthread_key_data_data);
		umint Data = pData->f_Load(NAtomic::gc_MemoryOrder_Acquire);
		if (!Data)
			return nullptr;

		umint Sequence = fg_Glibc_GetThreadLocalField(pLevel2, _iStorage, _thread_db_pthread_key_data_seq)->f_Load(NAtomic::gc_MemoryOrder_Acquire);
		if (Sequence != fg_Glibc_GetThreadLocalSequence(_iStorage))
		{
			pData->f_Exchange(0);
			return nullptr;
		}

		return reinterpret_cast<void *>(Data);
	}

	void *fg_Glibc_Thread_GetLocalAlwaysSetFast(umint _ThreadID, umint _iStorage)
	{
		uint8 *pLevel2 = fg_Glibc_GetThreadLocalLevel2Fast(_ThreadID, _iStorage);
		auto pData = fg_Glibc_GetThreadLocalField(pLevel2, _iStorage, _thread_db_pthread_key_data_data);
		umint Data = pData->f_Load(NAtomic::gc_MemoryOrder_Acquire);
		DMibFastCheck
			(
				!Data
				|| fg_Glibc_GetThreadLocalField(pLevel2, _iStorage, _thread_db_pthread_key_data_seq)->f_Load(NAtomic::gc_MemoryOrder_Acquire) == fg_Glibc_GetThreadLocalSequence(_iStorage)
			)
		;
		return reinterpret_cast<void *>(Data);
	}
#		endif
#	endif
}
#endif

#if defined(DPlatformFamily_Linux) && defined(DMibConfig_LinuxOptimizeGlibcThreadLocals) && !defined(DMibStaticThreadLocals)
smint NSys::g_GlibcThreadLocalOffsetThreadPointer = 0;
umint const *NSys::g_pGlibcThreadKeys = nullptr;
#endif

// *************************************************************************************************************************
// The following code makes some assumptions about the POSIX implementation it is running on.
// These static asserts check that everything is OK.
// *************************************************************************************************************************

static_assert(sizeof(pthread_key_t) <= sizeof(umint), "pthread_key_t must be the same size or smaller than a umint.");
static_assert(sizeof(pthread_t) <= sizeof(umint), "pthread_t must be the same size or smaller than a umint.");
static_assert(sizeof(pid_t) <= sizeof(umint), "pid_t must be the same size or smaller than a umint.");

// *************************************************************************************************************************
// POSIX Thread Implementation
// *************************************************************************************************************************

umint NSys::fg_Thread_AllocLocalWithDestructor(void(_fDestructor)(void *_pData))
{
#if defined(DPlatformFamily_Linux) && defined(DMibConfig_LinuxOptimizeGlibcThreadLocals) && !defined(DMibStaticThreadLocals)
#	ifdef DUseGlibcDummyThreadLocalLevel2
	// Lifecycle keys must work before a new thread's allocator can create its
	// second-level block
	return fg_Glibc_Thread_AllocLocal(true, _fDestructor);
#	else
	return fg_Glibc_Thread_AllocLocal(false, _fDestructor);
#	endif
#else
	pthread_key_t Key = 0;
	if (auto ErrNo = pthread_key_create(&Key, _fDestructor))
		DMibErrorSystemImp(NPlatform::fg_FormatErrno("pthread_key_create (thread local alloc with destructor)", ErrNo));
	else if (Key == 0)
	{
		// We don't support the key being 0, allocate the next key if this happens
		if (auto ErrNo = pthread_key_create(&Key, _fDestructor))
			DMibErrorSystemImp(NPlatform::fg_FormatErrno("pthread_key_create (thread local alloc with destructor)", ErrNo));
		DMibFastCheck(Key != 0);
	}

	if (auto ErrNo = pthread_setspecific(Key, nullptr))
		DMibErrorSystemImp(NPlatform::fg_FormatErrno("pthread_setspecific (thread local alloc with destructor)", ErrNo));
	return (umint)Key;
#endif
}

void NSys::fg_Thread_FreeLocalWithDestructor(umint _iStorage)
{
	pthread_key_t Key = (pthread_key_t)_iStorage;
	if (auto ErrNo = pthread_key_delete(Key))
		DMibErrorSystemImp(NPlatform::fg_FormatErrno("pthread_key_delete (thread local free)", ErrNo));
}

#ifdef DPlatformFamily_macOS
umint NSys::g_ThreadSelfOffset = 0;
umint NSys::g_ThreadLocalOffset = 0;
namespace NMib
{
	namespace NSys
	{
		umint g_ThreadLocalOffsetPThread = 0;
	}
}
#endif

void NSys::fg_Thread_SetLocalDestructor(umint _ThreadID, umint _iStorage, void *_pData)
{
	umint ThisThread = fg_Thread_GetCurrentUID();
	if (ThisThread == _ThreadID)
	{
		pthread_key_t Key = (pthread_key_t)_iStorage;
		if (auto ErrNo = pthread_setspecific(Key, _pData))
			DMibErrorSystemImp(NPlatform::fg_FormatErrno("pthread_setspecific (thread local set)", ErrNo));
		return;
	}
#ifdef DPlatformFamily_macOS
	// The thread UID is the pthread_t and the thread specific data lives at
	// g_ThreadLocalOffsetPThread from it, matching fg_Thread_GetLocal
	NAtomic::TCAtomic<void *> *pThreadLocal = (NAtomic::TCAtomic<void *> *)(fg_UncheckedAddress<uint8 *>(_ThreadID) + g_ThreadLocalOffsetPThread + _iStorage * sizeof(void *));
	pThreadLocal->f_Exchange(_pData);
#elif defined(DPlatformFamily_Linux) && defined(DMibAssumeGlibc)
	fg_Glibc_Thread_SetLocal(_ThreadID, _iStorage, _pData);
#else
	DMibPDebugBreak; // Should never get here
#endif
}

#ifndef DMibStaticThreadLocals

umint NSys::fg_Thread_AllocLocal()
{
#	if defined(DPlatformFamily_Linux) && defined(DMibConfig_LinuxOptimizeGlibcThreadLocals)
	return fg_Glibc_Thread_AllocLocal(false, nullptr);
#	else
	pthread_key_t Key = 0;
	if (auto ErrNo = pthread_key_create(&Key, nullptr))
		DMibErrorSystemImp(NPlatform::fg_FormatErrno("pthread_key_create (thread local alloc)", ErrNo));
	else if (Key == 0)
	{
		if (auto ErrNo = pthread_key_create(&Key, nullptr))
			DMibErrorSystemImp(NPlatform::fg_FormatErrno("pthread_key_create (thread local alloc)", ErrNo));
		DMibFastCheck(Key != 0);
	}
	if (auto ErrNo = pthread_setspecific(Key, nullptr))
		DMibErrorSystemImp(NPlatform::fg_FormatErrno("pthread_setspecific (thread local alloc)", ErrNo));
	return (umint)Key;
#	endif
}

#	if defined(DPlatformFamily_Linux) && defined(DMibConfig_LinuxOptimizeGlibcThreadLocals)
umint NSys::fg_Thread_AllocLocalFast()
{
	return fg_Glibc_Thread_AllocLocal(true, nullptr);
}
#	endif

void NSys::fg_Thread_FreeLocal(umint _iStorage)
{
	pthread_key_t Key = (pthread_key_t)_iStorage;
	if (auto ErrNo = pthread_key_delete(Key))
		DMibErrorSystemImp(NPlatform::fg_FormatErrno("pthread_key_delete (thread local free)", ErrNo));
}

void NSys::fg_Thread_SetLocal(umint _iStorage, void *_pData)
{
	pthread_key_t Key = (pthread_key_t)_iStorage;
	if (auto ErrNo = pthread_setspecific(Key, _pData))
		DMibErrorSystemImp(NPlatform::fg_FormatErrno("pthread_setspecific (thread local set)", ErrNo));
}

void NSys::fg_Thread_SetLocal(umint _ThreadID, umint _iStorage, void *_pData)
{
	umint ThisThread = fg_Thread_GetCurrentUID();
	if (ThisThread == _ThreadID)
	{
		fg_Thread_SetLocal(_iStorage, _pData);
		return;
	}
#	ifdef DPlatformFamily_macOS
	// The thread UID is the pthread_t and the thread specific data lives at
	// g_ThreadLocalOffsetPThread from it, matching fg_Thread_GetLocal
	NAtomic::TCAtomic<void *> *pThreadLocal = (NAtomic::TCAtomic<void *> *)(fg_UncheckedAddress<uint8 *>(_ThreadID) + g_ThreadLocalOffsetPThread + _iStorage * sizeof(void *));
	pThreadLocal->f_Exchange(_pData);
#	elif defined(DPlatformFamily_Linux) && defined(DMibAssumeGlibc)
	fg_Glibc_Thread_SetLocal(_ThreadID, _iStorage, _pData);
#	else
	DMibPDebugBreak; // Should never get here
#	endif
}

// NOLINTBEGIN(malterlib-thread-local-storage): the thread-local storage primitive, an axiom no list proves: of the calling thread its own slot, of another the platform's storage of that thread
void *NSys::fg_Thread_GetLocal(umint _ThreadID, umint _iStorage)
{
	if (NSys::fg_Thread_GetCurrentUID() == _ThreadID)
		return fg_Thread_GetLocal(_iStorage);

#	if defined(DPlatformFamily_macOS)
	NAtomic::TCAtomic<void *> *pThreadLocal = (NAtomic::TCAtomic<void *> *)(fg_UncheckedAddress<uint8 *>(_ThreadID) + g_ThreadLocalOffsetPThread + _iStorage * sizeof(void *));
	return pThreadLocal->f_Load();
#	elif defined(DPlatformFamily_Linux) && defined(DMibAssumeGlibc)
	return fg_Glibc_Thread_GetLocal(_ThreadID, _iStorage);
#	else
	DMibPDebugBreak; // Should never get here
#	endif

	return nullptr;
}
// NOLINTEND(malterlib-thread-local-storage)

#endif

void *NSys::fg_Thread_GetLocalFast(umint _ThreadID, umint _iStorage)
{
#if defined(DPlatformFamily_Linux) && defined(DMibConfig_LinuxOptimizeGlibcThreadLocals) && !defined(DMibStaticThreadLocals)
	DMibFastCheck(_iStorage > 0 && _iStorage < gc_nGlibcThreadLocalsPerLevel2);
	if (NSys::fg_Thread_GetCurrentUID() == _ThreadID)
		return fg_Thread_GetLocalFast(_iStorage);

	return fg_Glibc_Thread_GetLocalFast(_ThreadID, _iStorage);
#else
	return fg_Thread_GetLocal(_ThreadID, _iStorage);
#endif
}

void *NSys::fg_Thread_GetLocalAlwaysSet(umint _ThreadID, umint _iStorage)
{
#if defined(DPlatformFamily_Linux) && defined(DMibConfig_LinuxOptimizeGlibcThreadLocals) && !defined(DMibStaticThreadLocals)
	if (NSys::fg_Thread_GetCurrentUID() == _ThreadID)
		return fg_Thread_GetLocalAlwaysSet(_iStorage);

	return fg_Glibc_Thread_GetLocalAlwaysSet(_ThreadID, _iStorage);
#else
	return fg_Thread_GetLocal(_ThreadID, _iStorage);
#endif
}

void *NSys::fg_Thread_GetLocalAlwaysSetFast(umint _ThreadID, umint _iStorage)
{
#if defined(DPlatformFamily_Linux) && defined(DMibConfig_LinuxOptimizeGlibcThreadLocals) && !defined(DMibStaticThreadLocals)
	DMibFastCheck(_iStorage > 0 && _iStorage < gc_nGlibcThreadLocalsPerLevel2);
	if (NSys::fg_Thread_GetCurrentUID() == _ThreadID)
		return fg_Thread_GetLocalAlwaysSetFast(_iStorage);

	return fg_Glibc_Thread_GetLocalAlwaysSetFast(_ThreadID, _iStorage);
#else
	return fg_Thread_GetLocal(_ThreadID, _iStorage);
#endif
}

void NSys::fg_Thread_Sleep(fp32 _Seconds)
{
#ifdef DPlatformFamily_macOS
	if (g_bForking)
		return; // System needs to handle atfork before this works
#endif

	// Sleeping may be interrupted via EINTR so we ensure we sleep the whole time period.
	struct timespec Timeout;
	Timeout.tv_sec = _Seconds.f_ToInt();
	Timeout.tv_nsec = ((_Seconds - (fp32)Timeout.tv_sec) * 1000000000.0).f_ToInt();

	while (nanosleep(&Timeout, &Timeout) != 0 && errno == EINTR)
		;
}

#ifndef DMibConfig_FutexImplemented
#	include "Malterlib_Core_PlatformImp_FutexEmulation.hpp"
#endif

#include "Malterlib_Core_PlatformImp_FutexSync.hpp"

#ifndef DPlatformFamily_Emscripten

struct CThreadStartParams
{
	FThreadProc *m_fThreadProc;
	void *m_pThreadParam;
	umint m_ParentThreadID;
	CStrNonTracked m_ThreadName;
	EExecutionPriority m_Priority;
	bool m_bSetPriority; // False when thread creation already carried the priority, as the macOS quality of service attribute does
};

namespace
{
	struct CSetPriorityError
	{
		ch8 const *m_pFunction = nullptr; // nullptr when the priority was set
		int m_ErrNo = 0;
	};

	struct CThreadCreateParams
	{
		FThreadProc *m_fThreadProc = nullptr;
		void *m_pParam = nullptr;
		EExecutionPriority m_Priority = EExecutionPriority_Normal;
		umint m_StackSize = 0;
		ch8 const *m_pThreadName = nullptr;
		umint m_Affinity = 0;
		umint m_ParentThreadID = 0; // The logical parent, which differs from the creating thread when creation was handed off
#	if defined(DMibPLinuxKernel)
		cpu_set_t const *m_pInheritedAffinity = nullptr; // The logical parent's affinity when creation was handed off
#	endif
	};

	CSetPriorityError fg_POSIX_SetThreadPriority(void *_pThread, EExecutionPriority _Priority);

#	if defined(DMibPLinuxKernel)
	// Lets the pthread_create interposer tell our creations from foreign ones
#		ifdef DMibDynamicLibrary
	__attribute__((visibility("hidden"))) __thread bool __attribute__((tls_model("local-dynamic"))) g_bLinuxOwnThreadCreate = false;
#		else
	__attribute__((visibility("hidden"))) __thread bool __attribute__((tls_model("local-exec"))) g_bLinuxOwnThreadCreate = false;
#		endif

	CSetPriorityError fg_Linux_SetThreadPriority(void *_pThread, EExecutionPriority _Priority);
	bool fg_Linux_RouteThreadCreate(CThreadCreateParams const &_Params, void * &o_pThread, umint &o_ThreadID);
	void fg_Linux_EnsureThreadSpawnHelper();
#	endif
}

static void *fg_POSIX_CreateThread(DMibKeepsArgument CThreadCreateParams const &_Params, umint &o_ThreadID);

void *fg_ThreadStartRoutine(void *_pParams)
{
	signal(SIGPIPE, SIG_IGN);
	signal(SIGHUP, SIG_IGN);

	NStorage::TCUniquePointer<CThreadStartParams, CAllocator_NonTrackedHeap> pThreadParams = fg_Explicit((CThreadStartParams *)_pParams);

	CThreadStartParams StartParams = *pThreadParams;

#	ifdef DUseGlibcDummyThreadLocalLevel2
	CGlibcDummyThreadLocalLevel2 DummyThreadLocalLevel2;
	fg_Glibc_InstallDummyThreadLocalLevel2(DummyThreadLocalLevel2);
#	endif

	fg_GetSys()->f_ThreadLocalCreateThread(NSys::fg_Thread_GetCurrentUID(), StartParams.m_ParentThreadID);

#	ifdef DUseGlibcDummyThreadLocalLevel2
	fg_Glibc_ReplaceDummyThreadLocalLevel2(DummyThreadLocalLevel2);
#	endif

	pThreadParams.f_Clear();

#	if DMibEnableSafeCheck > 0
	fg_GetSys()->f_ThreadLocalSetThreadName(NSys::fg_Thread_GetCurrentUID(), StartParams.m_ThreadName.f_GetStr());
#	endif

#	ifdef DPlatformFamily_Linux
	if (NLocal::g_fPThreadSetnameNP)
		NLocal::g_fPThreadSetnameNP(pthread_self(), StartParams.m_ThreadName.f_GetStr());
#	elif defined(DPlatformFamily_macOS)
#		if DPlatformVersion < 1060
	if (CSystem::ms_PlatformVersion >= 10'06'00)
#		endif
		pthread_setname_np(StartParams.m_ThreadName.f_GetStr());
#	elif defined(DPlatformFamily_Emscripten)
#	else
#		error "Implement this"
#	endif

	// The thread sets its own priority so that it never runs the thread procedure at the priority it
	// inherited from the creating thread. The scheduling attributes of pthread_create cannot do this, as
	// they are only honored together with PTHREAD_EXPLICIT_SCHED, which makes creation itself fail when
	// the OS denies the policy
	if (StartParams.m_bSetPriority)
	{
		CSetPriorityError Error = fg_POSIX_SetThreadPriority(NSys::fg_Thread_GetCurrent(), StartParams.m_Priority);
		if (Error.m_pFunction)
		{
			DMibDTraceSafe
				(
					"Thread '{}' runs below its requested priority {}: {} failed: {}\n"
					, StartParams.m_ThreadName
					, (int)StartParams.m_Priority
					, Error.m_pFunction
					, strerror(Error.m_ErrNo)
				)
			;
		}
	}

	aint ReturnCode = StartParams.m_fThreadProc(StartParams.m_pThreadParam);

	return fg_UncheckedAddress<void *>(umint(ReturnCode));
}

#	if defined(DMibPMachKernel)
namespace
{
	struct CPrioMap
	{
		umint m_MalterlibPriority;
		int m_Scheduler;
	};

	// Only the fallback for threads fg_SetMachPriority and the quality of service classes do not cover
	static constexpr CPrioMap gc_MalterlibToPOSIXPriorityMap[] =
		{
			{0x0000, SCHED_OTHER}
			, {0x4000, SCHED_RR}
			, {0xe000, SCHED_FIFO}
			, {0x10000, SCHED_FIFO}
			, {~umint(0), 0}
		}
	;
};

static void fg_POSIX_MapThreadPriority(EExecutionPriority _Priority, int &o_Sched, int &o_Prio)
{
	CPrioMap const *pCurEntry = & gc_MalterlibToPOSIXPriorityMap[0];
	CPrioMap const *pNextEntry;

	while (pCurEntry->m_MalterlibPriority != ~umint(0))
	{
		pNextEntry = pCurEntry + 1;

		if (_Priority < pNextEntry->m_MalterlibPriority)
		{
			o_Sched = pCurEntry->m_Scheduler;

			int MinPrio = sched_get_priority_min(o_Sched);
			int MaxPrio = sched_get_priority_max(o_Sched);

			if (MaxPrio > MinPrio)
				o_Prio = MinPrio + ((fp64(_Priority) / fp64(EExecutionPriority_Highest)) * fp64(MaxPrio - MinPrio)).f_ToInt();
			else
				o_Prio = MinPrio;
			// DMibLog(Info, "Prio found: {} = {} = {} -> {} CurEntry: {}", _Priority, o_Prio, MinPrio, MaxPrio, pCurEntry->m_MalterlibPriority);

			return;
		}

		++pCurEntry;
	}

	o_Sched = SCHED_OTHER;
	int MinPrio = sched_get_priority_min(o_Sched);
	int MaxPrio = sched_get_priority_max(o_Sched);
	o_Prio = (MaxPrio - MinPrio) >> 1;
	// DMibLog(Info, "Prio not found: {}", o_Prio);
}

#		include <mach/mach_time.h>
bool fg_SetMachPriority(void *_pThread, EExecutionPriority _Priority)
{
	if (_Priority == EExecutionPriority_Lowest)
	{
		thread_precedence_policy Policy;
		Policy.importance = 0;

		auto Ret = thread_policy_set(pthread_mach_thread_np((pthread_t)_pThread), THREAD_PRECEDENCE_POLICY, (integer_t *)&Policy, THREAD_PRECEDENCE_POLICY_COUNT);
		if (Ret == KERN_SUCCESS)
			return true;
		else
			DMibDTrace("thread_policy_set failed: {}\n", Ret);
	}
	if (_Priority == EExecutionPriority_Highest)
	{
		thread_time_constraint_policy Policy;
		fg_MemClear(Policy);
		struct mach_timebase_info TimeBaseInfo;
		mach_timebase_info(&TimeBaseInfo);
		uint64_t AbsTime = (uint64(1000000000) * TimeBaseInfo.denom) / TimeBaseInfo.numer;
		Policy.period = AbsTime / 240; // HZ/160
		Policy.computation = AbsTime / 480; // HZ/3300;
		Policy.constraint = AbsTime / 241; // HZ/2200;
		Policy.preemptible = 1;

		auto Ret = thread_policy_set(pthread_mach_thread_np((pthread_t)_pThread), THREAD_TIME_CONSTRAINT_POLICY, (integer_t *)&Policy, THREAD_TIME_CONSTRAINT_POLICY_COUNT);
		if (Ret == KERN_SUCCESS)
			return true;
		else
			DMibDTrace("thread_policy_set failed: {}\n", mach_error_string(Ret));
	}
	return false;
}
#	endif

auto NSys::fg_Thread_Create
	(
		FThreadProc *_fThreadProc
		, void *_pParam
		, EExecutionPriority _Priority
		, umint _StackSize
		, bool _bSuspended
		, ch8 const *_pThreadName
		, umint _Affinity
		, umint &_ThreadID
	)
	-> void *
{
	CThreadCreateParams Params;
	Params.m_fThreadProc = _fThreadProc;
	Params.m_pParam = _pParam;
	Params.m_Priority = _Priority;
	Params.m_StackSize = _StackSize;
	Params.m_pThreadName = _pThreadName;
	Params.m_Affinity = _Affinity;
	Params.m_ParentThreadID = NSys::fg_Thread_GetCurrentUID();

#	if defined(DMibPLinuxKernel)
	// A thread cannot raise itself above the scheduling it inherits from its creator
	void *pThread;
	if (fg_Linux_RouteThreadCreate(Params, pThread, _ThreadID))
		return pThread;
#	endif

	return fg_POSIX_CreateThread(Params, _ThreadID);
}

static void *fg_POSIX_CreateThread(DMibKeepsArgument CThreadCreateParams const &_Params, umint &o_ThreadID)
{
	int Result;
	umint StackSize = _Params.m_StackSize;

	struct CData
	{
		CData()
			: mp_bThreadAttribsRequired(false)
		{
		}

		~CData()
		{
			if (mp_bThreadAttribsRequired)
				pthread_attr_destroy(&mp_ThreadAttribs);
		}

		pthread_attr_t *f_UseThreadAttribs()
		{
			if (!mp_bThreadAttribsRequired)
			{
				mp_bThreadAttribsRequired = true;

				int Result = pthread_attr_init(&mp_ThreadAttribs);
				if (Result != 0)
					DMibError(NMib::NPlatform::fg_FormatErrno("pthread_attr_init (create thread)", Result));
			}

			return &mp_ThreadAttribs;
		}

		pthread_attr_t *f_GetThreadAttribs()
		{
			return mp_bThreadAttribsRequired ? &mp_ThreadAttribs : nullptr;
		}

	private:
		bool mp_bThreadAttribsRequired = false;
		pthread_attr_t mp_ThreadAttribs;
	};

	CData Data;

	bool bAlreadySetPriority = false;
#	ifdef DPlatformFamily_macOS
	if (&pthread_attr_set_qos_class_np)
	{
		int RelativePriority;
		auto QosClass = NMib::NPlatform::fg_PriorityToQualityOfService(_Params.m_Priority, RelativePriority);
		if (!pthread_attr_set_qos_class_np(Data.f_UseThreadAttribs(), QosClass, RelativePriority))
			bAlreadySetPriority = true;
	}
#	endif

#	if defined DMibSanitizerEnabled_Address
	if (StackSize == 0)
		StackSize = 512 * 1024;
	StackSize *= 4;
#	endif

#	if DMibPPtrBits == 32
	// The OS default stack (RLIMIT_STACK, usually 8 MiB on Linux) exhausts the
	// 32-bit address space when many threads are created, so use a smaller
	// default
	if (StackSize == 0)
		StackSize = 1024 * 1024;
#	endif

	if (StackSize != 0)
		pthread_attr_setstacksize(Data.f_UseThreadAttribs(), StackSize);

#	if defined(DMibPLinuxKernel)
	if (_Params.m_Affinity)
	{
		// It is likely that we could just pass the affinity as the cpuset but that would not be super portable.
		// For processors with > 32 (or 64) CPUs we will need to switch to a dynamic cpu_set_t
		cpu_set_t AffinitySet;
		CPU_ZERO(&AffinitySet);

		umint const nBits = sizeof(_Params.m_Affinity) * 8;
		for (umint iBit = 0; iBit < nBits; ++iBit)
		{
			if (_Params.m_Affinity & (1 << iBit))
				CPU_SET(iBit, &AffinitySet);
		}

		Result = pthread_attr_setaffinity_np(Data.f_UseThreadAttribs(), sizeof(cpu_set_t), &AffinitySet);

		if (Result != 0)
			DMibError(NMib::NPlatform::fg_FormatErrno("pthread_attr_setaffinity_np (create thread)", Result));
	}
	else if (_Params.m_pInheritedAffinity)
	{
		Result = pthread_attr_setaffinity_np(Data.f_UseThreadAttribs(), sizeof(cpu_set_t), _Params.m_pInheritedAffinity);

		if (Result != 0)
			DMibError(NMib::NPlatform::fg_FormatErrno("pthread_attr_setaffinity_np (create thread)", Result));
	}
#	endif // DMibPLinuxKernel

	NStorage::TCUniquePointer<CThreadStartParams, CAllocator_NonTrackedHeap> pThreadParams = fg_Construct();
	pThreadParams->m_fThreadProc = _Params.m_fThreadProc;
	pThreadParams->m_pThreadParam = _Params.m_pParam;
	pThreadParams->m_ParentThreadID = _Params.m_ParentThreadID;
	pThreadParams->m_ThreadName = _Params.m_pThreadName;
	pThreadParams->m_Priority = _Params.m_Priority;
	pThreadParams->m_bSetPriority = !bAlreadySetPriority;
#	ifdef DPlatformFamily_Linux
	pThreadParams->m_ThreadName = pThreadParams->m_ThreadName.f_Left(15);
#	endif

	pthread_t ThreadID;

#	if defined(DMibPLinuxKernel)
	bool bPreviousOwnThreadCreate = g_bLinuxOwnThreadCreate;
	g_bLinuxOwnThreadCreate = true;
#	endif
	Result = pthread_create(&ThreadID, Data.f_GetThreadAttribs(), &fg_ThreadStartRoutine, pThreadParams.f_Get());
#	if defined(DMibPLinuxKernel)
	g_bLinuxOwnThreadCreate = bPreviousOwnThreadCreate;
#	endif
	if (Result != 0)
		DMibError(NMib::NPlatform::fg_FormatErrno("pthread_create (create thread)", Result));

	pThreadParams.f_Detach();

#	if defined(DMibPMachKernel)
	if (_Params.m_Affinity)
	{
		mach_port_t MachThread = pthread_mach_thread_np(ThreadID);
		thread_affinity_policy Policy;
		Policy.affinity_tag = _Params.m_Affinity;
		thread_policy_set(MachThread, THREAD_AFFINITY_POLICY, (integer_t *)&Policy, THREAD_AFFINITY_POLICY_COUNT);
	}
#	endif // DMibPMachKernel

	o_ThreadID = (umint)ThreadID;
	return fg_UncheckedAddress<void *>(umint(ThreadID));
}

void NSys::fg_Thread_SetAffinity(void *_pThread, umint _Affinity)
{
	pthread_t ThreadID = (pthread_t)_pThread;

#	if defined(DMibPMachKernel)

	struct thread_affinity_policy Policy;
	Policy.affinity_tag = _Affinity;
	thread_policy_set(pthread_mach_thread_np(ThreadID), THREAD_AFFINITY_POLICY, (integer_t *)&Policy, THREAD_AFFINITY_POLICY_COUNT);

#	elif defined(DMibPLinuxKernel)

	// It is likely that we could just pass _Affinity as the cpuset but that would not be super portable.
	// For processors with > 32 (or 64) CPUs we will need to switch to a dynamic cpu_set_t
	cpu_set_t AffinitySet;
	CPU_ZERO(&AffinitySet);

	umint const nBits = sizeof(_Affinity) * 8;
	for (umint iBit = 0; iBit < nBits; ++iBit)
	{
		if (_Affinity & (1 << iBit))
			CPU_SET(iBit, &AffinitySet);
	}

	pthread_setaffinity_np(ThreadID, sizeof(cpu_set_t), &AffinitySet);

#	endif // DMibPLinuxKernel
}

void *NSys::fg_Thread_BeginDestroy(void *_pThread)
{
	return _pThread;
}

void NSys::fg_Thread_WillNotBlockUntilExit(void *_pThreadDestroyContext)
{
	if (_pThreadDestroyContext != nullptr)
		pthread_detach((pthread_t)_pThreadDestroyContext);
}

void NSys::fg_Thread_BlockUntilExit(void *_pThreadDestroyContext)
{
	if (_pThreadDestroyContext != nullptr)
		pthread_join((pthread_t)_pThreadDestroyContext, nullptr);
}

void NSys::fg_Thread_EndDestroy(void *_pThreadDestroyContext)
{
}

namespace
{
	// The OS denies priority increases to unprivileged processes, so the caller decides whether a
	// failure is fatal. On Linux a thread that ended up under SCHED_IDLE, which an external scheduler
	// such as ananicy can do to any process, can only leave it with CAP_SYS_NICE or a raised RLIMIT_NICE
	CSetPriorityError fg_POSIX_SetThreadPriority(void *_pThread, EExecutionPriority _Priority)
	{
#	if defined(DMibPLinuxKernel)
		return fg_Linux_SetThreadPriority(_pThread, _Priority);
#	else
#		ifdef DPlatformFamily_macOS
		if (&pthread_set_qos_class_self_np && _pThread == NSys::fg_Thread_GetCurrent())
		{
			int RelativePriority;
			auto QosClass = NMib::NPlatform::fg_PriorityToQualityOfService(_Priority, RelativePriority);
			int ErrNo = pthread_set_qos_class_self_np(QosClass, RelativePriority);
			if (ErrNo)
				return {"pthread_set_qos_class_self_np (set thread priority)", ErrNo};

			return {};
		}
#		endif

#		if defined(DMibPMachKernel)
		if (fg_SetMachPriority(_pThread, _Priority))
			return {};
#		endif
		int Scheduler = SCHED_OTHER;
		sched_param ScheduleParams;
		pthread_getschedparam((pthread_t)_pThread, &Scheduler, &ScheduleParams); // We need to do this to get the correct quantum

		fg_POSIX_MapThreadPriority(_Priority, Scheduler, ScheduleParams.sched_priority);

		int Result = pthread_setschedparam((pthread_t)_pThread, Scheduler, &ScheduleParams);

		if (Result != 0)
			return {"pthread_setschedparam (set thread priority)", Result};

		return {};
#	endif
	}
}

#	if !defined(DMibPLinuxKernel)
bool NSys::fg_Thread_CanRestorePriority()
{
	return true;
}

bool NSys::fg_Thread_RegisterSpawnServer(FThreadSpawnServerWake *_fWake, void *_pContext)
{
	return false; // Threads set their own priority freely here, so creation never needs to be handed off
}

void NSys::fg_Thread_UnregisterSpawnServer(void *_pContext)
{
}

void NSys::fg_Thread_ServeSpawnRequests()
{
}
#	endif

void NSys::fg_Thread_SetPriority(void *_pThread, EExecutionPriority _Priority)
{
	CSetPriorityError Error = fg_POSIX_SetThreadPriority(_pThread, _Priority);

	if (Error.m_pFunction)
		DMibError(NPlatform::fg_FormatErrno(Error.m_pFunction, Error.m_ErrNo));
}

bool NSys::fg_Thread_TrySetPriority(void *_pThread, EExecutionPriority _Priority)
{
	return fg_POSIX_SetThreadPriority(_pThread, _Priority).m_pFunction == nullptr;
}

void NSys::fg_Thread_Destroy(void *_pThread)
{
}

void const *NSys::fg_Thread_GetStartAddress(umint _ThreadID)
{
	return nullptr;
}

umint NSys::fg_Thread_GetCurrentUIDAlternate()
{
#	ifdef DPlatformFamily_macOS
	if (&pthread_threadid_np)
	{
		uint64_t ThreadID;
		pthread_threadid_np(pthread_self(), &ThreadID);
		return ThreadID;
	}
#		if DPlatformVersion < 1060
	else
		return fg_Thread_GetCurrentUID();
#		endif
#	elif defined(DPlatformFamily_Linux)
	return syscall(SYS_gettid);
#	elif defined(DPlatformFamily_Emscripten)
	return fg_Thread_GetCurrentUID();
#	else
#		error "Implement this";
#	endif
}

DMibCastsAwayConst umint NSys::fg_GetThreadSelf_Safe()
{
	return (umint)pthread_self();
}

DMibCastsAwayConst umint NSys::fg_GetThreadLocal_Safe(umint _iVariable)
{
	return (umint)pthread_getspecific((pthread_key_t)_iVariable);
}

#endif
