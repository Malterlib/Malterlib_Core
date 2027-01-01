// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include <Mib/Core/Core>
#include <Mib/Debug/RemoteDebugger>
#include <Mib/Log/Log>
#include <Mib/Log/Destinations>

void fg_MalterlibMallocOverride_CanStartThreads();
void fg_MalterlibMallocOverride_DestroyThreads();
#ifdef DPlatformFamily_Linux
void fg_MalterlibThreadSpawn_CanStartThreads();
void fg_MalterlibThreadSpawn_DestroyThreads();
#endif
void fg_MalterlibMallocOverride_PreDestroyNonTrackedMemoryManager();

extern NMib::NAtomic::TCAtomic<bool> g_bSysDeleted;

namespace NMib
{
	// The size is only needed where a deleting destructor does not return the
	// size of the complete object (see -fmalterlib-sized-destructors).
	CPromiseKeepAlive::CPromiseKeepAlive(umint _AllocSize)
#ifndef DMibPSizedDestructors
		: m_VirtualAllocSize(_AllocSize)
#endif
	{
	}

	CPromiseKeepAlive::~CPromiseKeepAlive() = default;

	namespace NMemory
	{
		void fg_Mem_InitSubsystem();
	}

	umint g_bMemoryManagerNeededAfterDestroy = false;

	namespace NSys
	{
		bool fg_Compiler_MakeActive(int _Dummy, ...)
		{
			CMibArgList Args;
			DMibPArgListStart(Args, _Dummy);
			bool bRet = fg_Compiler_MakeActive(DMibPArgListNextArg(Args, void *));
			DMibPArgListEnd(Args);

			return bRet;
		}

		bool fg_HW_MeetsMinimumRequirements()
		{
			NMib::CProcessorInfo ProcessorInfo;
			fg_HW_GetProcessorInfo(ProcessorInfo);

			if (ProcessorInfo.m_Architecture == EProcessorArchitecture_X86 || ProcessorInfo.m_Architecture == EProcessorArchitecture_X86_64)
			{
				NMib::EProcessorFeature RequiredFeatures = NMib::EProcessorFeature_MMX | NMib::EProcessorFeature_SSE | NMib::EProcessorFeature_SSE2;

				return (ProcessorInfo.m_Features & RequiredFeatures) == RequiredFeatures;
			}
			else if
			(
				ProcessorInfo.m_Architecture == EProcessorArchitecture_ArmV5
				|| ProcessorInfo.m_Architecture == EProcessorArchitecture_ArmV6
				|| ProcessorInfo.m_Architecture == EProcessorArchitecture_ArmV7
				|| ProcessorInfo.m_Architecture == EProcessorArchitecture_ArmV8
			)
			{
				NMib::EProcessorFeature RequiredFeatures = NMib::EProcessorFeature_VFP;

				return (ProcessorInfo.m_Features & RequiredFeatures) == RequiredFeatures;
			}
			else if (ProcessorInfo.m_Architecture == EProcessorArchitecture_Arm64)
			{
				NMib::EProcessorFeature RequiredFeatures = NMib::EProcessorFeature_None;

				return (ProcessorInfo.m_Features & RequiredFeatures) == RequiredFeatures;
			}

			return false;
		}
	}

	namespace NPrivate
	{
		struct CSubSystem_SystemThreadLocal : public CSubSystem
		{
			NThread::TCThreadLocal<CSystemThreadLocal, NMemory::CAllocator_Heap, NThread::EThreadLocalFlag_AlwaysCreated> m_ThreadLocal;
		};

		constinit TCSubSystem<CSubSystem_SystemThreadLocal, ESubSystemDestruction_BeforeMemoryManager> g_SubSystem_SystemThreadLocal = {DAggregateInit};
	}

	bool fg_SystemThreadLocalWasCreated()
	{
		if (!NPrivate::g_SubSystem_SystemThreadLocal.f_WasCreated())
			return false;

		// Unlike f_TryGet, this also works on threads without any Malterlib thread locals.
		return NSys::fg_Thread_GetLocal(NPrivate::g_SubSystem_SystemThreadLocal.f_GetUnsafe()->m_ThreadLocal.m_ThreadLocalLocal) != nullptr;
	}

	namespace NConcurrency
	{
		void fg_ConcurrencyThreadLocalInit();
	}
	void fg_SystemThreadInit()
	{
#if defined(DPlatformFamily_Linux) && defined(DMibConfig_LinuxPThreadMonitoring)
		if (!fg_GetSys()->f_ThreadCreated())
			fg_GetSys()->f_ThreadLocalCreateThread(NSys::fg_Thread_GetCurrentUID(), 0);
#endif

		[[maybe_unused]] auto &Local = *NPrivate::g_SubSystem_SystemThreadLocal->m_ThreadLocal;
		NConcurrency::fg_ConcurrencyThreadLocalInit();
	}

	mark_nodebug inline_always_lto CSystemThreadLocal &fg_SystemThreadLocal()
	{
#ifdef DMibConfig_ManualForeignThreadInitialization
		DMibFastCheck(NPrivate::g_SubSystem_SystemThreadLocal.f_WasCreated() && NPrivate::g_SubSystem_SystemThreadLocal.f_GetUnsafe()->m_ThreadLocal.f_TryGet());
		// Make sure to call fg_SystemThreadInit() on non-Malterlib threads.

		return *NPrivate::g_SubSystem_SystemThreadLocal.f_GetUnsafe()->m_ThreadLocal.f_TryGet();
#else
		return *NPrivate::g_SubSystem_SystemThreadLocal->m_ThreadLocal;
#endif
	}

	CSystemThreadLocal &fg_SystemThreadLocal(umint _ThreadID)
	{
		return *NPrivate::g_SubSystem_SystemThreadLocal->m_ThreadLocal.f_GetForThread(_ThreadID);
	}

	namespace NException
	{
		CExceptionFilterScope::CExceptionFilterScope(CExceptionFilter &_Filter)
		{
			auto &ThreadLocal = fg_SystemThreadLocal();
			mp_pOldFilter = ThreadLocal.m_pExceptionFilter;
			ThreadLocal.m_pExceptionFilter = &_Filter;
		}

		CExceptionFilterScope::~CExceptionFilterScope()
		{
			auto &ThreadLocal = fg_SystemThreadLocal();
			ThreadLocal.m_pExceptionFilter = mp_pOldFilter;
		}

		CDisableExceptionFilterScope::CDisableExceptionFilterScope()
		{
			auto &ThreadLocal = fg_SystemThreadLocal();
			mp_pOldFilter = ThreadLocal.m_pExceptionFilter;
			ThreadLocal.m_pExceptionFilter = nullptr;
		}

		CDisableExceptionFilterScope::~CDisableExceptionFilterScope()
		{
			auto &ThreadLocal = fg_SystemThreadLocal();
			ThreadLocal.m_pExceptionFilter = mp_pOldFilter;
		}
	}

	CVirtualDestructor::~CVirtualDestructor()
	{
	}

	/************************************************************************************************\
	||¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯||
	|| CSystem
	||______________________________________________________________________________________________||
	\************************************************************************************************/

	// Main System object. Created at start of
	CSystem *g_pSys = nullptr;

	void fg_MaybeSystemThreadInit()
	{
		if (!g_pSys || !NPrivate::g_SubSystem_SystemThreadLocal.f_WasCreated() || fg_GetSys()->f_ThreadDestroyed())
			return;

		fg_SystemThreadInit();
	}

	uint32 CSystem::ms_PlatformVersion = 0;

	// dlclose runs an image's static destructors on whichever thread unloads it, before the
	// system is destroyed; the last linked object calls this ahead of them. At process exit the
	// Linux one runs after the system is gone
	extern "C" void fg_MalterlibPrepareUnloadThread()
	{
		if (::g_bSysDeleted)
			return;

		fg_MaybeSystemThreadInit();
	}

	CVirtualMachineInfo const &CSystem::f_GetVirtualMachineInfo() const
	{
		return mp_VMInfo;
	}

	void CSystem::f_RegisterProgram(NStr::CStr const &_ProgramName, NStr::CStr const &_SupportEmail, bool _bRunningAsDaemon)
	{
		mp_ProgramName = _ProgramName;
		mp_ProgramNameNonTracked = _ProgramName;
		mp_SupportEmail = _SupportEmail;
		mp_SupportEmailNonTracked = _SupportEmail;
		mp_bRunningAsDaemon = _bRunningAsDaemon;
	}

	bool CSystem::f_IsDll() const
	{
		return mp_bIsDll;
	}

	NStr::CStr const &CSystem::f_GetSupportEmail() const
	{
		return mp_SupportEmail;
	}

	NStr::CStrNonTracked const &CSystem::f_GetSupportEmailNonTracked() const
	{
		return mp_SupportEmailNonTracked;
	}

	NStr::CStr const &CSystem::f_GetProgramName() const
	{
		return mp_ProgramName;
	}

	NStr::CStr const &CSystem::f_GetCrashHandlerPath() const
	{
		return mp_CrashHandlerPath;
	}

	NStr::CStr const &CSystem::f_GetCrashHandlerServer() const
	{
		return mp_CrashHandlerServer;
	}

	NStr::CStr const &CSystem::f_GetCrashHandlerExePath() const
	{
		return mp_CrashHandlerExePath;
	}

	NStr::CStrNonTracked const &CSystem::f_GetProgramNameNonTracked() const
	{
		return mp_ProgramNameNonTracked;
	}

	bool CSystem::f_GetRunningAsDaemon() const
	{
		return mp_bRunningAsDaemon;
	}

	void CSystem::f_SetRunningAsDaemon(bool _bRunningAsDaemon)
	{
		mp_bRunningAsDaemon = _bRunningAsDaemon;
	}

	// Thread safety?
	void CSystem::f_SetProgramRoot(NStr::CStr const &_Root)
	{
		mp_ProgramRoot = _Root;
		mp_ProgramRootNonTracked = _Root;
	}

	NStr::CStr const &CSystem::f_GetProgramRoot() const
	{
		return mp_ProgramRoot;
	}

	NStr::CStrNonTracked const &CSystem::f_GetProgramRootNonTracked() const
	{
		return mp_ProgramRootNonTracked;
	}

#if DMibSysLogSeverities
	NLog::CLogger &CSystem::f_GetLogger()
	{
		return *mp_pSystemLog;
	}
#endif

	CSystem::CSystem(bool _bIsDll)
		: mp_bIsDll(_bIsDll)
#ifdef DCompiler_clang
		, mp_CommandLineData{DAggregateInit}
#endif

	{
#if defined(DMibPOverrideOperatorNew) && (defined(DPlatformFamily_Linux) || defined(DPlatformFamily_macOS))
		if (!_bIsDll)
			g_bMemoryManagerNeededAfterDestroy = true;
#endif
		// Things set in motion might need the g_pSys pointer
		mp_bInitDone = false;
		g_pSys = this;
		mp_bRunningAsDaemon = false;

#if DMibSysLogSeverities
		mp_pSystemLog = nullptr;
		mp_pDefaultLogFile = nullptr;
#endif

		// Construct things

		fp_ThreadLocalCreate();

		fp_CreateNonTrackedMemoryManager();
#if DMibConfig_Memory_Shims_EnableGlobal
		fp_CreateGlobalMemoryReporter();
#endif

		mp_CommandLineData.f_Construct();
#if DMibRemoteDebugger_Enabled
		if (NSys::fg_Process_GetEnvironmentVariable_NonProtected(NStr::CStrNonTracked("Malterlib_RemoteDebugger")) != "")
			NDebug::NRemoteDebugger::fg_RD_InitializeClient();
#endif
		fp_CreateMemoryManager();

		fg_SystemThreadInit();

		NMemory::fg_Mem_InitSubsystem();

#if defined(DPlatformFamily_macOS) && (defined(DArchitecture_arm64) || defined(DArchitecture_arm64e))
		// Init cycles frequency before any threads.
		NTime::CSystem_Time::fs_CyclesFrequency();
#endif
	}

	CSystem::~CSystem()
	{
		mp_ProgramNameNonTracked.f_Clear();
		mp_SupportEmailNonTracked.f_Clear();
		mp_ProgramRootNonTracked.f_Clear();

		fp_SubSystem_DestroyThreadLocal();

#if DMibConfig_Memory_Shims_EnableGlobal
		fp_DestroyGlobalMemoryReporter();
#endif
		fp_SubSystem_DestroyBeforeNonTrackedMemoryManager();
		fg_MalterlibMallocOverride_PreDestroyNonTrackedMemoryManager();
		fp_DestroyNonTrackedMemoryManager();

		fp_SubSystem_DestroyBeforeThreadLocals();

		fp_ThreadLocalDestroy();

		fp_SubSystem_Destroy();
	}

	void CSystem::fp_InitComplete()
	{
		mp_bInitDone = true;
	}

	void CSystem::f_PreDestructThreadSpecific()
	{
		mp_bDestroyingThreadSpecific = true;
		fp_SubSystem_PreDestroyThreadSpecific();
	}

	void CSystem::f_DestructThreadSpecific()
	{
		g_bCanStartThreads = false;

#if DMibRemoteDebugger_Enabled
		NDebug::NRemoteDebugger::fg_RD_DeinitializeClient();
#endif

#if DMibSysLogSeverities
		mp_pSystemLog->f_SetDispatcher(nullptr);
#endif

		fp_SubSystem_DestroyThreadSpecific();

		fg_MalterlibMallocOverride_DestroyThreads();
		f_MemoryManager_DestroyThreads();
#ifdef DPlatformFamily_Linux
		fg_MalterlibThreadSpawn_DestroyThreads();
#endif
	}

	void CSystem::f_Destruct()
	{
#if DMibSysLogSeverities
		if (mp_pSystemLog)
			fg_DeleteObject(NMemory::CDefaultAllocator(), mp_pSystemLog);
		mp_pSystemLog = nullptr;

		if (mp_pDefaultLogFile)
			fg_DeleteObject(NMemory::CDefaultAllocator(), mp_pDefaultLogFile);
		mp_pDefaultLogFile = nullptr;
#endif

		mp_ProgramName.f_Clear();
		mp_CrashHandlerPath.f_Clear();
		mp_CrashHandlerExePath.f_Clear();
		mp_CrashHandlerServer.f_Clear();
		mp_SupportEmail.f_Clear();
		mp_ProgramRoot.f_Clear();
		mp_CommandLineData.f_Destruct();
		fp_SubSystem_DestroyBeforeMemoryManager();
		fp_DestroyMemoryManager();
	}

	NThread::CMutual &CSystem::f_GetLock()
	{
		return mp_Lock;
	}

	void CSystem::f_Init()
	{
		// Pre-alloctate exception thread local
		NException::fg_UncaughtExceptions();
	}

	bool CSystem::f_InitDone()
	{
		return mp_bInitDone;
	}

	bool CSystem::f_DestroyingThreadSpecific()
	{
		return mp_bDestroyingThreadSpecific.f_Load();
	}

	void CSystem::f_RemoveAllLoggers()
	{
#if DMibSysLogSeverities
		while (mp_pSystemLog->f_PopGlobalDestination())
			;
#	if DMibEnableTrace > 0
		mp_TraceLoggerDestination = 0;
#	endif
		mp_StdErrLoggerDestination = 0;
		mp_FileLoggerDestination = 0;
#endif
	}

	bool CSystem::f_HasTraceLogger() const
	{
#if DMibEnableTrace > 0 && DMibSysLogSeverities != 0
		return mp_TraceLoggerDestination != 0;
#else
		return false;
#endif
	}

	void CSystem::f_RemoveTraceLogger()
	{
#if DMibEnableTrace > 0
#	if DMibSysLogSeverities
		if (mp_TraceLoggerDestination)
		{
			mp_pSystemLog->f_RemoveGlobalDestination(mp_TraceLoggerDestination);
			mp_TraceLoggerDestination = 0;
		}
#	endif
#endif
	}

	void CSystem::f_AddStdErrLogger()
	{
#if DMibSysLogSeverities
		if (!mp_StdErrLoggerDestination)
			mp_StdErrLoggerDestination = mp_pSystemLog->f_PushGlobalDestination(NLog::fg_LogTo_StdErr());
#endif
	}

	void CSystem::f_InitModule()
	{
		g_SystemModule.f_Init(this);
		fp_ParseCommandLine();
		// Set the default program root.
		mp_ProgramRoot = NSys::NFile::fg_GetProgramDirectory();
		mp_ProgramRootNonTracked = mp_ProgramRoot;

		NSys::fg_HW_GetVirtualMachineInfo(mp_VMInfo);

#if DMibSysLogSeverities
		mp_pSystemLog = fg_ConstructObject<NLog::CLogger>(NMemory::CDefaultAllocator());

		if (!mp_pSystemLog->f_ReadConfig("Malterlib_Log_Config.txt"))
		{
			[[maybe_unused]] bool bDebugOut = false;

#	if !defined(DConfig_Release)
			bDebugOut = true;
#	endif
			bool bDisableSystemLog = NSys::fg_Process_GetEnvironmentVariable_NonProtected(NStr::CStrNonTracked("MalterlibDisableSystemLog")) == "true";
			if (bDisableSystemLog)
				bDebugOut = false;

#	if DMibEnableTrace > 0
			if (bDebugOut)
				mp_TraceLoggerDestination = mp_pSystemLog->f_PushGlobalDestination(NLog::fg_LogTo_DebugOut());
#	endif
#	if DMibSysLogStdErr
			mp_StdErrLoggerDestination = mp_pSystemLog->f_PushGlobalDestination(NLog::fg_LogTo_StdErr());
#	endif
			if (!bDisableSystemLog)
				f_AddFileLogger();
		}
#endif
	}

	void CSystem::f_AddFileLogger()
	{
#if DMibSysLogSeverities
		if (!mp_FileLoggerDestination)
		{
			NLog::CLogStr ProgramName = fg_GetSys()->f_GetProgramNameNonTracked();
			if (ProgramName.f_IsEmpty())
			{
				ProgramName = NFile::CFile::fs_GetFileNoExt(NFile::CFile::fs_GetProgramPathNonTracked());

				{ // Condition the program name
					umint UnderPos = ProgramName.f_FindReverse("_");
					if (UnderPos != -1)
						ProgramName = ProgramName.f_Extract(0, UnderPos);

					umint Len = ProgramName.f_GetLen();

					umint DIPos = ProgramName.f_FindNoCase("DI");
					if (DIPos == (Len - 2))
						ProgramName = ProgramName.f_Extract(0, Len - 2);
					else
					{
						umint DPos = ProgramName.f_FindNoCase("D");
						if (DPos == Len - 1)
							ProgramName = ProgramName.f_Extract(0, Len - 1);
					}
				}
				if (ProgramName.f_IsEmpty())
					ProgramName = "Malterlib";
			}

			mp_pDefaultLogFile = fg_ConstructObject<NLog::CLogFile>(NMemory::CDefaultAllocator());
			//mp_pDefaultLogFile->m_Filename = ProgramName + "_%TIME%.txt";
			mp_pDefaultLogFile->m_Filename = ProgramName + ".log";
			mp_FileLoggerDestination = mp_pSystemLog->f_PushGlobalDestination(NLog::CFileLogger(mp_pDefaultLogFile));
		}
#endif
	}

	void CSystem::f_SetDefaultLogFileName(NLog::CLogStr const &_Name)
	{
#if DMibSysLogSeverities
		mp_pDefaultLogFile->m_Filename = _Name;
#endif
	}

	void CSystem::f_SetDefaultLogFileDirectory(NLog::CLogStr const &_Directory)
	{
#if DMibSysLogSeverities
		mp_pDefaultLogFile->m_Directory = _Directory;
#endif
	}

	void CSystem::f_InitModuleThreaded()
	{
		g_bCanStartThreads = true;
#if DMibRemoteDebugger_Enabled
		NDebug::NRemoteDebugger::fg_RD_NetworkAvailableForClient();
#endif
		f_MemoryManager_CanStartThreads();
		fg_MalterlibMallocOverride_CanStartThreads();
#ifdef DPlatformFamily_Linux
		fg_MalterlibThreadSpawn_CanStartThreads();
#endif
	}

	void CSystem::f_InitModule(FConstruct **_pCConstructorsStart, FConstruct **_pCConstructorsEnd, FConstruct **_pCppConstructors, FConstruct **_pCppConstructorsEnd)
	{
		// Call c constructors
		while (_pCConstructorsStart < _pCConstructorsEnd)
		{
			if (*_pCConstructorsStart != nullptr)
				(**_pCConstructorsStart)();
			++_pCConstructorsStart;
		}

		// Call C++ constructors
		while (_pCppConstructors < _pCppConstructorsEnd)
		{
			if (*_pCppConstructors != nullptr)
				(**_pCppConstructors)();
			++_pCppConstructors;
		}
	}

	void CSystem::f_ExitModule()
	{
		// Last thing
		fp_SubSystem_ExitModule();

		g_SystemModule.f_Destroy();
	}

	void CSystem::f_PrepareFork()
	{
#if DMibSysLogSeverities
		if (mp_pSystemLog)
			mp_pSystemLog->f_PrepareFork();

		if (mp_pDefaultLogFile)
			mp_pDefaultLogFile->f_PrepareFork();
#endif
		mp_SubSystemsLock.f_Lock();
		mp_SubSystemsLock.f_PrepareFork();
		f_ThreadLocal_PrepareFork();
		fp_SubSystem_PrepareFork_BeforeMemoryManager();
		f_MemoryManager_PrepareFork();
		fp_SubSystem_PrepareFork_AfterMemoryManager();
	}

	void CSystem::f_ForkedChild()
	{
		fp_SubSystem_ForkedChild_AfterMemoryManager();
		f_MemoryManager_ForkedChild();
		fp_SubSystem_ForkedChild_BeforeMemoryManager();
		f_ThreadLocal_ForkedChild();
		fp_SubSystem_ForkedChild_AfterThreadLocal();
		mp_SubSystemsLock.f_ForkedChild();
		mp_SubSystemsLock.f_Unlock();
#if DMibSysLogSeverities
		if (mp_pDefaultLogFile)
			mp_pDefaultLogFile->f_ForkedChild();

		if (mp_pSystemLog)
			mp_pSystemLog->f_ForkedChild();
#endif
	}

	void CSystem::f_ForkedParent()
	{
		fp_SubSystem_ForkedParent_AfterMemoryManager();
		f_MemoryManager_ForkedParent();
		fp_SubSystem_ForkedParent_BeforeMemoryManager();
		f_ThreadLocal_ForkedParent();
		fp_SubSystem_ForkedParent_AfterThreadLocal();
		mp_SubSystemsLock.f_ForkedParent();
		mp_SubSystemsLock.f_Unlock();
#if DMibSysLogSeverities
		if (mp_pDefaultLogFile)
			mp_pDefaultLogFile->f_ForkedParent();

		if (mp_pSystemLog)
			mp_pSystemLog->f_ForkedParent();
#endif
	}

	void CSystem::f_DestroyAggregates()
	{
		g_SystemModule.f_DestroyAggregates(false);
	}

	void CSystem::f_Exit(aint _ExitCode)
	{
		f_ExitModule();

		NSys::fg_System_ExitProcess(_ExitCode);
	}

	void CSystem::f_FatalError(ch8 const *_pMessage)
	{
		NSys::fg_Message("Fatal Error", _pMessage);
		f_Exit(255);
		//NSys::fg_System_ExitProcess(255);
	}

	static aint fsg_ParseCommandLine(NStr::CStr const &_Source, NStr::CStr *_pDest)
	{
		int iCurrent = 0;

		ch8 const *pCommandLine = _Source.f_GetStr();

		int Mode = 0;

		NStr::CStr Current;

		while (*pCommandLine)
		{
			ch8 Temp = *pCommandLine;

			if (NStr::fg_CharIsWhiteSpace(Temp))
			{
				if (Mode == 0)
				{
					if (_pDest)
						_pDest[iCurrent] = Current;

					Current = "";

					++iCurrent;
					while (NStr::fg_CharIsWhiteSpace(*pCommandLine))
						++pCommandLine;
					continue;
				}
				else
					Current.f_AddChar(Temp);
			}
			else
			{
				switch (Temp)
				{
				case '\'':
					if (Mode == 0)
						Mode = 2;
					else if (Mode == 2)
						Mode = 0;
					else if (Mode == 1)
						Current.f_AddChar(Temp);
					break;
				case '"':
					if (Mode == 0)
						Mode = 1;
					else if (Mode == 1)
						Mode = 0;
					else if (Mode == 2)
						Current.f_AddChar(Temp);
					break;
				case '\\':
					{
						if (Mode == 1)
						{
							ch8 Next = *(pCommandLine + 1);
							if (Next == '\\')
							{
								++pCommandLine;
								Current.f_AddChar(Next);
							}
							else if (Next == '"')
							{
								++pCommandLine;
								Current.f_AddChar(Next);
							}
							else if (Next == 'n')
							{
								++pCommandLine;
								Current.f_AddChar('\n');
							}
							else
								Current.f_AddChar(Temp);
							break;
						}
						else if (Mode == 2)
						{
							ch8 Next = *(pCommandLine + 1);
							if (Next == '\'')
							{
								++pCommandLine;
								Current.f_AddChar(Next);
							}
							else
								Current.f_AddChar(Temp);
							break;
						}
					}
				default: Current.f_AddChar(Temp); break;
				}
			}

			++pCommandLine;
		}

		if (Current.f_GetLen())
		{
			if (_pDest)
				_pDest[iCurrent] = Current;

			++iCurrent;
		}
		return iCurrent;
	}

	void CSystem::fp_ParseCommandLine()
	{
		mp_CommandLineData->m_CommandLine = NSys::fg_CommandLineParameters();

		int nParams = fsg_ParseCommandLine(mp_CommandLineData->m_CommandLine, nullptr);
		if (nParams)
		{
			mp_CommandLineData->m_CommandLineParameters.f_SetLen(nParams);
			fsg_ParseCommandLine(mp_CommandLineData->m_CommandLine, mp_CommandLineData->m_CommandLineParameters.f_GetArray());
		}
	}

	void CSystem::f_SetCrashHandler(NStr::CStr const &_Path, NStr::CStr const &_Server)
	{
		mp_CrashHandlerPath = _Path;
		mp_CrashHandlerServer = _Server;
		mp_CrashHandlerExePath = NFile::CFile::fs_GetProgramPath();
	}

	NContainer::TCVector<NStr::CStr> CSystem::fs_ParseCommandLine(NStr::CStr const &_CommandLine)
	{
		NContainer::TCVector<NStr::CStr> Ret;
		int nParams = fsg_ParseCommandLine(_CommandLine, nullptr);
		if (nParams)
		{
			Ret.f_SetLen(nParams);
			fsg_ParseCommandLine(_CommandLine, Ret.f_GetArray());
		}
		return Ret;
	}

	NStr::CStr CSystem::f_CommandLineParameters()
	{
		return mp_CommandLineData->m_CommandLine;
	}

	NContainer::TCVector<NMib::NStr::CStr> CSystem::f_GetCommandLineArgs() const
	{
		NContainer::TCVector<NMib::NStr::CStr> CommandLineArgs;
		NSys::fg_Process_GetCommandLineArgs(CommandLineArgs);
		return CommandLineArgs;
	}

	aint CSystem::f_NumCommandLineParameters()
	{
		return mp_CommandLineData->m_CommandLineParameters.f_GetLen();
	}

	NStr::CStr CSystem::f_CommandLineParameter(aint _iIndex)
	{
		return mp_CommandLineData->m_CommandLineParameters[_iIndex];
	}

	/************************************************************************************************\
	||¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯¯||
	|| CSystemModule
	||______________________________________________________________________________________________||
	\************************************************************************************************/

	constexpr CSystemModule::CSystemModule(EAggregateInitialization _Init)
		: m_pSystem{nullptr}
		, m_Aggregates{_Init}
		, m_Lock{_Init}
	{
	}

	// Make sure that our system module is aggregate
	constinit CSystemModule g_SystemModule = {DAggregateInit};

	void CSystemModule::f_DestroyAggregates(bool _bDestroySystem)
	{
		fg_GetSys()->fp_SubSystem_DestroyAggregates(_bDestroySystem);
		// Destroy aggregates in reverse order of construction
		struct CSort
		{
			inline_small auto operator () (NStorage::CAggregate const &_Left, NStorage::CAggregate const &_Right)
			{
				return _Left.m_Priority <=> _Right.m_Priority;
			}
		};

		m_Aggregates.f_MergeSort(CSort());
		NStorage::CAggregate *pAggregate = m_Aggregates.f_GetLast();
		while (pAggregate)
		{
			if (!_bDestroySystem && pAggregate->m_Priority < 128)
				break;
			pAggregate->m_fDestruct(pAggregate);
			pAggregate = m_Aggregates.f_GetLast();
		}
	}

	void CSystemModule::f_Destroy()
	{
		f_DestroyAggregates(true);

		m_Lock.f_Destruct();
		m_Aggregates.f_Destruct();
	}

	void CSystemModule::f_Init(CSystem *_pSystem)
	{
		m_Aggregates.f_Construct();
		m_Lock.f_Construct();
		m_pSystem = _pSystem;
	}

	void CSystemModule::f_AddAggregate(NStorage::CAggregate *_pAggregate)
	{
		DMibLock(m_Lock);
		DMibFastCheck(m_pSystem); // System must exist
		m_Aggregates.f_Insert(_pAggregate);
	}

	void CSystemModule::f_RemoveAggregate(NStorage::CAggregate *_pAggregate)
	{
		DMibLock(m_Lock);
		DMibFastCheck(m_pSystem); // System must exist
		m_Aggregates.f_Remove(_pAggregate);
	}

	CCoroutineThreadLocalHandler::CCoroutineThreadLocalHandler(bool _bAddToCoroutine)
	{
		if (!g_bCanStartThreads.f_Load(NAtomic::gc_MemoryOrder_Relaxed) || !_bAddToCoroutine)
			return;

		auto &ThreadLocal = fg_SystemThreadLocal();
		if (ThreadLocal.m_pCurrentCoroutineHandler)
			ThreadLocal.m_pCurrentCoroutineHandler->m_ThreadLocalHandlers.f_Insert(this);
	}

	CCoroutineThreadLocalHandler::~CCoroutineThreadLocalHandler() = default;

	void CCoroutineThreadLocalHandler::f_ResumeNoExcept() noexcept
	{
		// You need to override either f_Resume or f_ResumeNoExcept
		DMibPDebugBreak;
	}

	[[nodiscard]] NStorage::TCUniquePointer<ICOnResumeResult> CCoroutineThreadLocalHandler::f_Resume() noexcept
	{
		f_ResumeNoExcept();
		return {};
	}

	CCrossActorCallStateScope::CCrossActorCallStateScope(bool _bAddToCoroutine)
		: CCoroutineThreadLocalHandler(_bAddToCoroutine)
	{
		if (!g_bCanStartThreads.f_Load(NAtomic::gc_MemoryOrder_Relaxed))
			return;

		auto &ThreadLocal = fg_SystemThreadLocal();
		ThreadLocal.m_CrossActorStateScopes.f_Insert(this);
	}

	CCrossActorCallStateScope::~CCrossActorCallStateScope() = default;

	void CCrossActorCallStateScope::f_Suspend() noexcept
	{
		m_Link.f_Unlink();
	}

	void CCrossActorCallStateScope::f_ResumeNoExcept() noexcept
	{
		auto &ThreadLocal = fg_SystemThreadLocal();
		ThreadLocal.m_CrossActorStateScopes.f_Insert(this);
	}

	CCoroutineHandler::~CCoroutineHandler()
	{
		DMibFastCheck(m_nThreadLocalScopes == 0); // Outstanding scope
	}

#if DMibEnableSafeCheck > 0
	CDebugThreadLocalScope::CDebugThreadLocalScope(CDebugThreadLocalScope &&_Other)
		: m_pCoroutineHandler(fg_Exchange(_Other.m_pCoroutineHandler, nullptr))
		, m_bValid(fg_Exchange(_Other.m_bValid, false))
	{
	}

	CDebugThreadLocalScope::CDebugThreadLocalScope()
	{
		auto &ThreadLocal = fg_SystemThreadLocal();
		if (ThreadLocal.m_pCurrentCoroutineHandler)
			++ThreadLocal.m_pCurrentCoroutineHandler->m_nThreadLocalScopes;
		m_pCoroutineHandler = ThreadLocal.m_pCurrentCoroutineHandler;
	}

	CDebugThreadLocalScope::~CDebugThreadLocalScope()
	{
		if (!m_bValid)
			return;

		auto &ThreadLocal = fg_SystemThreadLocal();

		DMibFastCheck(m_pCoroutineHandler == ThreadLocal.m_pCurrentCoroutineHandler);

		if (ThreadLocal.m_pCurrentCoroutineHandler)
		{
			DMibFastCheck(ThreadLocal.m_pCurrentCoroutineHandler->m_nThreadLocalScopes > 0);
			--ThreadLocal.m_pCurrentCoroutineHandler->m_nThreadLocalScopes;
		}
	}
#endif
}
