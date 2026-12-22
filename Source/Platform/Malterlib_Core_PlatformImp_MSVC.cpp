// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#define _CRT_DECLARE_GLOBAL_VARIABLES_DIRECTLY // NOLINT(malterlib-macro-naming)

#pragma warning(disable:4996)
#pragma warning(disable:4091)
#define PSAPI_VERSION 1 // NOLINT(malterlib-macro-naming)

#include <Mib/Core/Core>
#include <Mib/Core/IoStream>
#include <Mib/Core/OnScopeExitCatch>

#include "Malterlib_Core_PlatformImp_MSVC_WindowsDefines.h"
#include "Malterlib_Core_PlatformImp_Windows_CrossModule.h"
#include <wincrypt.h>

#include <Mib/Cryptography/UUID>
#include <Mib/Cryptography/RandomID>
#include <Mib/Cryptography/Hashes/SHA>
#include <Mib/Core/PlatformSpecific/WindowsFilePath>
#include <Mib/Core/PlatformSpecific/WindowsError>
#include <Mib/Core/PlatformSpecific/WindowsRegistry>
#include <Mib/Core/PlatformSpecific/WindowsOptional>
#include <Mib/Core/PlatformSpecific/WindowsFile>
#include <Mib/Core/PlatformSpecific/WindowsInject>
#include <Mib/Core/PlatformSpecific/WindowsUnixPermissions>
#include <Mib/Core/PlatformSpecific/Windows>
#include <Mib/Process/ProcessLaunch>
#include <TlHelp32.h>
#include <AclAPI.h>
#include <malloc.h>

using namespace NMib;
using namespace NMib::NMemory;
using namespace NMib::NStr;
using namespace NMib::NContainer;
using namespace NMib::NIntrusive;
using namespace NMib::NStorage;
using namespace NMib::NAtomic;
using namespace NMib::NNetwork;
using namespace NMib::NThread;
using namespace NMib::NMisc;
using namespace NMib::NSystem;
using namespace NMib::NFile;
using namespace NMib::NException;
using namespace NMib::NTime;
using namespace NMib::NFunction;
using namespace NMib::NStorage;

HINSTANCE g_pDllInstanceHandle = 0;
bool g_bIsDll = false;

static NAtomic::TCAtomic<smint> gs_LibraryRefCount{smint(-1)};
static umint gs_ThreadLocalParentThread = 0xFFFFFFFF;

VOID (WINAPI *g_fOrgExitProcess)(__in UINT _ExitCode) = nullptr;
BOOL (WINAPI *g_fOrgTerminateProcess)(__in HANDLE _pProcess, __in UINT _ExitCode) = nullptr;

extern NAtomic::TCAtomic<smint> g_bDoneMalterlibInitAll;

#pragma warning(disable:4344)

#undef int

HINSTANCE fg_Win32_GetInstance(void const *_pCode);

namespace NMib::NPlatform
{
	extern void fg_GenerateExcetionHandler(void *_pData, LONG (*_fCallback)(struct _EXCEPTION_POINTERS *_pExceptionInfo, void *_pData));

	void *fg_GetWindowsDllInstance()
	{
		return g_pDllInstanceHandle;
	}
}

#ifdef DArchitecture_x64
#	define DDefaultCallingConv
#else
#	define DDefaultCallingConv __cdecl
#endif

#ifdef DArchitecture_x64
extern "C" umint fg_MalterlibGetFramePtr_X86_64();
extern "C" umint fg_MalterlibGetRDTSC_X86_64();
extern "C" uint32 fg_MalterlibGetCurrentThreadID_X86_64();
#endif

//#define DEnableTlsFastThreadLocal

#define DMibSystemVersion "1_0_0"

#if DMibConfig_MalterlibMemoryManager_Debug
#	define DMibSystemManagerPrefix "Debug" DMibSystemVersion
#else
#	define DMibSystemManagerPrefix "Release" DMibSystemVersion
#endif

static umint fsg_GetStackTrace(umint *_pStack, umint _nMaxDepth, umint _StackFrame);

//#include "sal.h"
extern "C" void DDefaultCallingConv fg_MalterlibInitStdLib();

#define DMibGuid "213391DE-87DB-4c39-9095-A31E6F14625B"

static SYSTEM_INFO gs_SysInfo; // useful information about the system

namespace NLocal
{
#define PROCESS_CALLBACK_FILTER_ENABLED     0x1 // NOLINT(malterlib-macro-naming)

	constinit COptionalFunctions g_OptionalFunctions = {};
	constinit OSVERSIONINFOEX g_VersionInfo = {0};
}

static inline_small struct CSystemWindowsMSVC *fg_GetLocalSys();
//static inline_small class CSharedSystemWindowsMSVC &GetLocalSharedSys();

void fg_DestroySystem();
void __cdecl fg_DestroyMalterlib();
void __cdecl fg_DestroyMalterlibAggregates();
void __cdecl fg_CreateMalterlib();

struct CWin32File
{
	virtual ~CWin32File();

	virtual CWStrPtr f_GetName() const = 0;
	virtual void f_Delete() = 0;
	virtual bool f_IsNonTracked() = 0;

	void *m_pFile;
	NMib::NFile::EFileOpen m_Flags;
};

CWin32File::~CWin32File()
{
}

template <typename t_CStr, typename t_CAllocator>
struct TCWin32File : public CWin32File
{
	TCWin32File(t_CStr const &_FileName);

	virtual CWStrPtr f_GetName() const override;

	virtual void f_Delete() override;

	virtual bool f_IsNonTracked() override;

private:
	t_CStr mp_FileName;
};

template <typename t_CStr, typename t_CAllocator>
TCWin32File<t_CStr, t_CAllocator>::TCWin32File(t_CStr const &_FileName)
	: mp_FileName(_FileName)
{
}

template <typename t_CStr, typename t_CAllocator>
CWStrPtr TCWin32File<t_CStr, t_CAllocator>::f_GetName() const
{
	CWStrPtr Ret;
	Ret.f_SetConstPtr(mp_FileName.f_GetStr(), mp_FileName.f_GetLen());
	return Ret;
}

template <typename t_CStr, typename t_CAllocator>
void TCWin32File<t_CStr, t_CAllocator>::f_Delete()
{
	TCUniquePointer<TCWin32File, t_CAllocator> pPtr = fg_Explicit(this);
}

template <typename t_CStr, typename t_CAllocator>
bool TCWin32File<t_CStr, t_CAllocator>::f_IsNonTracked()
{
	return !t_CAllocator::mc_Reporting;
}

namespace
{
	inline_small bool fg_IsGoodStackPtr(void *_pAddr, umint _Len, umint _StackStart, umint _StackEnd)
	{
		umint StackStart = _StackStart;
		umint StackEnd = _StackEnd;
		umint AddrStart = (umint)_pAddr;
		umint AddrEnd = AddrStart + _Len;

		if (AddrEnd < AddrStart)
			return false;

		return AddrEnd <= StackStart && AddrStart >= StackEnd;
	}
}

#include "Malterlib_Core_PlatformImp_MSVC_LocalSys.cpp"
#include "Malterlib_Core_PlatformImp_MSVC_NTSpecific.cpp"
#include "Malterlib_Core_PlatformImp_MSVC_CPUUsageMonitor.cpp"

// Note: These needs to be named exactly like this to be compatible with old version of library (when Malterlib was named Ids)
#if defined(DArchitecture_x64) || defined(DArchitecture_arm64)
#	pragma comment(linker, "/export:IdsFreeLibraryExternal=fg_IdsFreeLibraryExternal")
#	pragma comment(linker, "/export:IdsLoadLibraryExternal=fg_IdsLoadLibraryExternal")
#else
#	pragma comment(linker, "/export:IdsFreeLibraryExternal=_fg_IdsFreeLibraryExternal")
#	pragma comment(linker, "/export:IdsLoadLibraryExternal=_fg_IdsLoadLibraryExternal")
#endif

extern "C" void __cdecl fg_IdsFreeLibraryExternal()
{
	if (--gs_LibraryRefCount == 0)
		fg_GetLocalSys()->f_DestroyThreadSpecific();
}

extern "C" void __cdecl fg_IdsLoadLibraryExternal()
{
	++gs_LibraryRefCount;
}

namespace NMib
{
	namespace NSys
	{
		static LPTOP_LEVEL_EXCEPTION_FILTER gs_fExpectedFilter = nullptr;
		void fg_Windows_ExpectedFilter(LPTOP_LEVEL_EXCEPTION_FILTER _fFilter)
		{
			gs_fExpectedFilter = _fFilter;
		}
	}
}

void *NSys::fg_LoadLibrary(CFStr256 const &_Library)
{
	if (!_Library.f_IsEmpty())
	{
		CFWStr256 LibPath = NMib::NFile::NPlatform::fg_ConvertToWindowsPath<CFWStr256, CFWStr256>(_Library, false);

		void *pRet = LoadLibraryW(LibPath.f_GetStr());
		if (pRet)
		{
			void (__cdecl *fMalterlibLoadLibraryExternal)();
			fMalterlibLoadLibraryExternal = (void (__cdecl *)())GetProcAddress((HMODULE)pRet, "IdsLoadLibraryExternal");
			if (fMalterlibLoadLibraryExternal)
				fMalterlibLoadLibraryExternal();
		}

		if (gs_fExpectedFilter)
		{
			LPTOP_LEVEL_EXCEPTION_FILTER fFilterNew = SetUnhandledExceptionFilter(gs_fExpectedFilter);
			if (fFilterNew != gs_fExpectedFilter)
				DMibDTrace("---------------------------------------- Restored unhandled exception filter after DLL load\n", 0);
		}
		return pRet;
	}
	else
	{
		HMODULE pModule;
		// NOTE: GetModuleHandleEx is used over GetModuleHandle as it increments the modules ref-count and we want that so
		// behaviour is the same across platforms (dlopen increments the ref of the exe as well).
		if (GetModuleHandleExW(0, NULL, &pModule))
			return pModule;
		else
			return nullptr;
	}
}

void *NSys::fg_LoadLibrary(CStr const &_Library)
{
	if (!_Library.f_IsEmpty())
	{
		CWStr LibPath = NMib::NFile::NPlatform::fg_ConvertToWindowsPath(_Library, false);

		void *pRet = LoadLibraryW(LibPath.f_GetStr());
		if (pRet)
		{
			void (__cdecl *fMalterlibLoadLibraryExternal)();
			fMalterlibLoadLibraryExternal = (void (__cdecl *)())GetProcAddress((HMODULE)pRet, "IdsLoadLibraryExternal");
			if (fMalterlibLoadLibraryExternal)
				fMalterlibLoadLibraryExternal();
		}

		if (gs_fExpectedFilter)
		{
			LPTOP_LEVEL_EXCEPTION_FILTER fFilterNew = SetUnhandledExceptionFilter(gs_fExpectedFilter);
			if (fFilterNew != gs_fExpectedFilter)
				DMibDTrace("---------------------------------------- Restored unhandled exception filter after DLL load\n", 0);
		}
		return pRet;
	}
	else
	{
		HMODULE pModule;
		// NOTE: GetModuleHandleEx is used over GetModuleHandle as it increments the modules ref-count and we want that so
		// behaviour is the same across platforms (dlopen increments the ref of the exe as well).
		if (GetModuleHandleExW(0, NULL, &pModule))
			return pModule;
		else
			return nullptr;
	}
}

void *NSys::fg_LoadLibrary(CStrNonTracked const &_Library)
{
	if (!_Library.f_IsEmpty())
	{
		CWStrNonTracked LibPath = NMib::NFile::NPlatform::fg_ConvertToWindowsPath<CWStrNonTracked, CWStrNonTracked>(_Library, false);

		void *pRet = LoadLibraryW(LibPath.f_GetStr());
		if (pRet)
		{
			void (__cdecl *fMalterlibLoadLibraryExternal)();
			fMalterlibLoadLibraryExternal = (void (__cdecl *)())GetProcAddress((HMODULE)pRet, "IdsLoadLibraryExternal");
			if (fMalterlibLoadLibraryExternal)
				fMalterlibLoadLibraryExternal();
		}

		if (gs_fExpectedFilter)
		{
			LPTOP_LEVEL_EXCEPTION_FILTER fFilterNew = SetUnhandledExceptionFilter(gs_fExpectedFilter);
			if (fFilterNew != gs_fExpectedFilter)
				DMibDTrace("---------------------------------------- Restored unhandled exception filter after DLL load\n", 0);
		}
		return pRet;
	}
	else
	{
		HMODULE pModule;
		// NOTE: GetModuleHandleEx is used over GetModuleHandle as it increments the modules ref-count and we want that so
		// behaviour is the same across platforms (dlopen increments the ref of the exe as well).
		if (GetModuleHandleExW(0, NULL, &pModule))
			return pModule;
		else
			return nullptr;
	}
}

void NSys::fg_FreeLibrary(void *_pModule)
{
	void (__cdecl *fMalterlibFreeLibraryExternal)();
	fMalterlibFreeLibraryExternal = (void (__cdecl *)())GetProcAddress((HMODULE)_pModule, "IdsFreeLibraryExternal");
	if (fMalterlibFreeLibraryExternal)
		fMalterlibFreeLibraryExternal();
	FreeLibrary((HMODULE)_pModule);

	if (gs_fExpectedFilter)
	{
		LPTOP_LEVEL_EXCEPTION_FILTER fFilterNew = SetUnhandledExceptionFilter(gs_fExpectedFilter);
		if (fFilterNew != gs_fExpectedFilter)
			DMibDTrace("--------------------------------------- Restored unhandled exception filter after DLL unload\n", 0);
	}
}

void *NSys::fg_GetLibrarySymbol(void *_pModule, char const *_pSymbol)
{
	return (void *)GetProcAddress((HMODULE)_pModule, _pSymbol);
}

void *NSys::fg_GetExeData(char const *_pSegment, char const *_pSection, unsigned long long &_nDataBytes)
{
	return nullptr;
}

bool NSys::fg_System_BeingDebugged()
{
	UndocumentedPEB *pPeb = fg_GetPEB(fg_GetTEB());
	return pPeb->BeingDebugged != false;
}

inline_never bool NSys::fg_Compiler_AlwaysFalse()
{
	return false;
}

void (* volatile g_fFuncMakeActive)(void const *_pReference) = nullptr;

inline_never assure_used bool NSys::fg_Compiler_MakeActive(void const *_pReference)
{
	if (g_fFuncMakeActive)
		g_fFuncMakeActive(_pReference);
	return true;
}

struct CMemoryToucher : public CVirtualDestructor
{
	CMemoryToucher(fp64 _CPUUsage);
	~CMemoryToucher();

private:
	struct CInternal;
	TCUniquePointer<CInternal> mp_pInternal;
};

void NSys::fg_Mem_EnableMemoryToucher(bool _bEnabled, fp64 _CPUUsage)
{
	auto pLocalSys = fg_GetLocalSys();
	DMibLock(pLocalSys->m_MemoryToucherLock);
	if (_bEnabled)
		pLocalSys->m_pMemoryToucher = fg_Construct<CMemoryToucher>(_CPUUsage);
	else
		pLocalSys->m_pMemoryToucher.f_Clear();
}

namespace
{
	template <typename tf_CStrType>
	tf_CStrType fg_RemoveEscapeWinPath(tf_CStrType &_Str)
	{
		tf_CStrType Ret;
		typename tf_CStrType::CChar const *pParse = _Str;
		int Mode = 0;
		while (*pParse)
		{
			if (Mode == 0)
			{
				if (*pParse == '"')
				{
					Mode = 1;
					++pParse;
					continue;
				}
			}
			else if (Mode == 1)
			{
				if (*pParse == '"')
				{
					Mode = 0;
					++pParse;
					continue;
				}
			}
			Ret.f_AddChar(*pParse);
			++pParse;
		}
		return Ret;
	}

	template <typename tf_CStrType>
	tf_CStrType fg_GetWinPathSepEscaped(tf_CStrType &_Str, ch8 const *_pSep)
	{
		tf_CStrType Ret;
		typename tf_CStrType::CChar const *pParse = _Str;
		int32 Pos = 0;
		if (pParse[Pos] == '"')
		{
			Pos++;
			while (pParse[Pos])
			{
				if (pParse[Pos] == '"')
					break;
				Pos++;
			}
		}

		aint iFind = fg_StrFind(pParse + Pos, _pSep);
		if (iFind >= 0)
		{
			Ret = _Str.f_Left(iFind + Pos);
			_Str = _Str.f_Extract(iFind + 1 + Pos);
		}
		else
		{
			Ret = _Str;
			_Str = "";
		}
		Ret = Ret.f_TrimLeft();
		Ret = Ret.f_TrimRight();
		if (Ret[0] == '"')
			Ret = fg_RemoveEscapeWinPath(Ret);
		return Ret;
	}
}

[[maybe_unused]] static umint fsg_GetStackTrace(umint *_pStack, umint _nMaxDepth, umint _StackFrame)
{
	CUndocumentedTEB *pTEB = fg_GetTEB();
	umint StackStart = (umint)pTEB->Tib.StackBase;
	umint StackEnd = (umint)pTEB->Tib.StackLimit;

	umint *pStack = _pStack;

	try
	{
		umint StackFrame = _StackFrame;
		while (_nMaxDepth)
		{
			if (!fg_IsGoodStackPtr((void *)StackFrame, sizeof(umint) * 2, StackStart, StackEnd))
				break;
			*pStack = *((umint *)(StackFrame + sizeof(umint)));
			++pStack;
			StackFrame = *((umint *)(StackFrame));
			--_nMaxDepth;
		}
	}
	catch (...)
	{
	}
	if (pStack != _pStack && !pStack[-1])
		return (pStack - 1) - _pStack;
	else
		return pStack - _pStack;
}

#include "winnt.h"

inline_never umint NSys::fg_System_GetStackTrace(CMibCodeAddress *_pStack, umint _nMaxDepth)
{
#if defined(DArchitecture_x64) || defined(DArchitecture_arm64)

	if (NLocal::g_VersionInfo.dwMajorVersion < 0x06)
		_nMaxDepth = fg_Min(_nMaxDepth, 63);

	return RtlCaptureStackBackTrace(0, _nMaxDepth, (void **)_pStack, nullptr);
#else

	try
	{
		umint RegEBP = (umint)_ReturnAddress();
#	ifdef DArchitecture_x64
		RegEBP = fg_MalterlibGetFramePtr_X86_64();
#	else
		__asm
		{
			mov RegEBP, ebp
		}
#	endif

		//RegEBP = *((umint *)(RegEBP));
		return fsg_GetStackTrace((umint *)_pStack, _nMaxDepth, RegEBP);
	}
	catch (...)
	{
	}
	return 0;
#endif
}

inline_never CMibCodeAddress NSys::fg_System_GetStackTrace(aint _iDepth)
{
#if defined(DArchitecture_x64) || defined(DArchitecture_arm64)
	CMibCodeAddress StackTrace[1];
	if (RtlCaptureStackBackTrace(_iDepth + 1, 1, (void **)StackTrace, nullptr) > 0)
		return StackTrace[0];
	else
		return 0;
#else

	CUndocumentedTEB *pTEB = fg_GetTEB();
	umint StackStart = (umint)pTEB->Tib.StackBase;
	umint StackEnd = (umint)pTEB->Tib.StackLimit;
	umint Ret = 0;
	try
	{
		umint RegEBP;
#	ifdef DArchitecture_x64
		RegEBP = fg_MalterlibGetFramePtr_X86_64();
#	else
		__asm
		{
			mov RegEBP, ebp
		}
#	endif

		RegEBP = *((umint *)(RegEBP));

		umint Caller = 0;
		while (_iDepth)
		{
			if (!fg_IsGoodStackPtr((void *)RegEBP, 8, StackStart, StackEnd))
				return 0;
			Caller = *((umint *)(RegEBP + 4));
			RegEBP = *((umint *)(RegEBP));
			--_iDepth;
		}
		Ret = Caller;
	}
	catch (...)
	{
	}
	return (CMibCodeAddress)Ret;
#endif
}

#if DMibConfig_Tests_Enable
namespace
{
	// Test runners capture stderr, not OutputDebugString. Avoid heap and console-subsystem dependencies during teardown.
	void fg_WriteTestDebugOutput(ch8 const *_pData, DWORD _Length)
	{
		DWORD LastError = GetLastError();
		HANDLE pOutput = GetStdHandle(STD_ERROR_HANDLE);
		while (_Length)
		{
			DWORD Written = 0;
			if (!WriteFile(pOutput, _pData, _Length, &Written, nullptr) || !Written)
				break;

			_pData += Written;
			_Length -= Written;
		}

		SetLastError(LastError);
	}

	void fg_WriteTestDebugOutput(ch16 const *_pData, DWORD _Length)
	{
		DWORD LastError = GetLastError();
		ch8 UTF8[2048 * 3];
		int Length = WideCharToMultiByte(CP_UTF8, 0, _pData, int(_Length), UTF8, sizeof(UTF8), nullptr, nullptr);
		if (Length > 0)
			fg_WriteTestDebugOutput(UTF8, DWORD(Length));

		SetLastError(LastError);
	}
}
#endif

void NSys::fg_DebugOutput(ch8 const *_pToOutput)
{
	ch8 Temp[2048];
	umint Len = fg_StrLen(_pToOutput);
	while (Len)
	{
		ch8 *pTemp = NMib::NStr::fg_StrCopy(Temp, _pToOutput, 2048);
		umint nChars = pTemp - Temp;
		Len -= nChars;
		_pToOutput += nChars;
		OutputDebugStringA(Temp);
#if DMibConfig_Tests_Enable
		if (!IsDebuggerPresent())
			fg_WriteTestDebugOutput(Temp, DWORD(nChars));
#endif
	}
}

void NSys::fg_DebugOutput(ch16 const *_pToOutput)
{
	ch16 Temp[2048];
	umint Len = fg_StrLen(_pToOutput);
	while (Len)
	{
		ch16 *pTemp = NMib::NStr::fg_StrCopy(Temp, _pToOutput, 2048);
		umint nChars = pTemp - Temp;
		Len -= nChars;
		_pToOutput += nChars;
		OutputDebugStringW(Temp);
#if DMibConfig_Tests_Enable
		if (!IsDebuggerPresent())
			fg_WriteTestDebugOutput(Temp, DWORD(nChars));
#endif
	}
}

void NSys::fg_DebugOutput(ch32 const *_pToOutput)
{
	CUStr Temp = _pToOutput;
	while (!Temp.f_IsEmpty())
	{
		CUStr ThisTime = Temp.f_Left(1024 + 512);
		Temp = Temp.f_Extract(1024 + 512);
		fg_DebugOutput(CWStr(ThisTime).f_GetStr());
	}
}

void NSys::fg_DebugOutput(CWStrNonTracked const &_Output)
{
	CWStrNonTracked Temp = _Output;
	while (!Temp.f_IsEmpty())
	{
		CWStrNonTracked ThisTime = Temp.f_Left(1024 + 512);
		Temp = Temp.f_Extract(1024 + 512);
		fg_DebugOutput(ThisTime.f_GetStr());
	}
}

void NSys::fg_DebugOutput(CStrNonTracked const &_Output)
{
	return fg_DebugOutput(CWStrNonTracked(_Output));
}

void NSys::fg_DebugOutput(CUStrNonTracked const &_Output)
{
	return fg_DebugOutput(CWStrNonTracked(_Output));
}

void NSys::fg_System_ReportContractViolation(NMib::NStr::CStrNonTracked const &_Message)
{
	fg_GetLocalSys()->f_DebugReportContractViolation(_Message);
}

NMib::NStr::CStrNonTracked NSys::fg_System_GetContractViolationMessage()
{
	return fg_GetLocalSys()->f_DebugContractViolationMessage();
}

namespace
{
	template <typename tf_CWinStr, typename tf_CUTF8Str, typename tf_CStr>
	void fg_ConsoleOutputHelper(tf_CStr const &_Str, DWORD _StdHandle, bool _bRaw)
	{
		static bool s_bEnableTerminalProcessing = true;
		if (s_bEnableTerminalProcessing)
		{
			s_bEnableTerminalProcessing = false;
			uint32 Mode = 0;
			auto fEnableVT = [&](HANDLE _pFile)
				{
					if (GetConsoleMode(_pFile, &Mode))
					{
						Mode |= ENABLE_VIRTUAL_TERMINAL_PROCESSING;
						SetConsoleMode(_pFile, Mode);
					}
				}
			;
			fEnableVT(GetStdHandle(STD_OUTPUT_HANDLE));
			fEnableVT(GetStdHandle(STD_ERROR_HANDLE));
		}

		tf_CWinStr WideChar = NStr::NPlatform::fg_StrToWindows<tf_CWinStr>(_Str);
#if defined(DMibDebug) || DMibConfig_Tests_Enable || defined(DConfig_Profile)
		if (!_bRaw && NSys::fg_System_BeingDebugged())
			NSys::fg_DebugOutput(WideChar.f_GetStr()); // Output to trace in debug
#endif
		// printf("%s", _pToOutput);

		uint32 Written = 0;
		HANDLE pConsole = GetStdHandle(_StdHandle);
		if (pConsole)
		{
			if (GetFileType(pConsole) == FILE_TYPE_CHAR)
			{
				ch16 const *pOut = WideChar;
				umint Len = WideChar.f_GetLen();
				while (Len)
				{
					ch16 Temp[2048];
					ch16 *pTemp = NMib::NStr::fg_StrCopy(Temp, pOut, 2048);
					umint nChars = pTemp - Temp;
					Len -= nChars;
					pOut += nChars;
					if (!WriteConsoleW(pConsole, Temp, nChars, &Written, nullptr))
					{
						// CFStr256 Error = NMib::NPlatform::fg_Win32_GetLastErrorStr();
						// DMibError((CFStr256::CFormat("Windows returned an error from WriteFile(Console): {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
						break;
					}
				}
			}
			else
			{
				tf_CUTF8Str Output = _Str;
				ch8 const *pOut = Output;
				umint Len = fg_StrLen(Output);
				while (Len)
				{
					ch8 Temp[2048];
					ch8 *pTemp = NMib::NStr::fg_StrCopy(Temp, pOut, 2048);
					umint nChars = pTemp - Temp;
					Len -= nChars;
					pOut += nChars;
					if (!WriteFile(pConsole, Temp, nChars, &Written, nullptr))
					{
						// CFStr256 Error = NMib::NPlatform::fg_Win32_GetLastErrorStr();
						// DMibDTrace("Windows returned an error from WriteFile(Console): {}", NMib::NPlatform::fg_Win32_GetLastErrorStr());
						break;
					}
				}
			}
		}
	}
}

bool NSys::fg_ConsoleOutputValid()
{
	HANDLE pConsole = GetStdHandle(STD_OUTPUT_HANDLE);
	if (pConsole)
	{
		int FileType = GetFileType(pConsole);
		if (FileType == FILE_TYPE_UNKNOWN)
		{
			if (GetLastError() != NO_ERROR)
				return false;
		}
		return true;
	}
	//MessageBox(nullptr, CWStr(CWStr::CFormat(str_utf16("{} {}")) << pConsole << fileType), str_utf16("onetuho"), MB_OK);
	return false;
}

bool NSys::fg_ConsoleInputValid()
{
	HANDLE pConsole = GetStdHandle(STD_INPUT_HANDLE);
	if (pConsole)
	{
		int FileType = GetFileType(pConsole);
		if (FileType == FILE_TYPE_UNKNOWN)
		{
			if (GetLastError() != NO_ERROR)
				return false;
		}
		return true;
	}
	//MessageBox(nullptr, CWStr(CWStr::CFormat(str_utf16("{} {}")) << pConsole << fileType), str_utf16("onetuho"), MB_OK);
	return false;
}

bool NSys::fg_ConsoleInputIsTerminal()
{
	HANDLE pConsole = GetStdHandle(STD_INPUT_HANDLE);
	if (!pConsole || pConsole == INVALID_HANDLE_VALUE)
		return false;

	DWORD Mode;
	return GetConsoleMode(pConsole, &Mode) != 0;
}

// Windows has no utmpx login record. Callers can still detect OpenSSH through the environment.
bool NSys::fg_ConsoleTerminalLoginIsRemote()
{
	return false;
}

bool NSys::fg_ConsoleErrorOutputValid()
{
	HANDLE pConsole = GetStdHandle(STD_ERROR_HANDLE);
	if (pConsole)
	{
		int FileType = GetFileType(pConsole);
		if (FileType == FILE_TYPE_UNKNOWN)
		{
			if (GetLastError() != NO_ERROR)
				return false;
		}
		return true;
	}
	//MessageBox(nullptr, CWStr(CWStr::CFormat(str_utf16("{} {}")) << pConsole << fileType), str_utf16("onetuho"), MB_OK);
	return false;
}

void NSys::fg_ConsoleErrorOutputFlush()
{
	/*
	HANDLE hCon = GetStdHandle(STD_ERROR_HANDLE);
	FlushFileBuffers(hCon);
	*/
}

void NSys::fg_ConsoleOutputFlush()
{
	/*
	HANDLE hCon = GetStdHandle(STD_OUTPUT_HANDLE);
	FlushFileBuffers(hCon);
	*/
}

NSys::CConsoleProperties NSys::fg_GetConsoleProperties()
{
	NSys::CConsoleProperties Return;

	CONSOLE_SCREEN_BUFFER_INFO ConsoleScreenBufferInfo;
	fg_MemClear(ConsoleScreenBufferInfo);

	HANDLE pConsole = GetStdHandle(STD_OUTPUT_HANDLE);
	if (!GetConsoleScreenBufferInfo(pConsole, &ConsoleScreenBufferInfo))
	{
		pConsole = GetStdHandle(STD_ERROR_HANDLE);
		if (!GetConsoleScreenBufferInfo(pConsole, &ConsoleScreenBufferInfo))
			return Return;
	}

	Return.m_Width = ConsoleScreenBufferInfo.srWindow.Right - ConsoleScreenBufferInfo.srWindow.Left + 1;
	Return.m_Height = ConsoleScreenBufferInfo.srWindow.Bottom - ConsoleScreenBufferInfo.srWindow.Top + 1;

	CONSOLE_FONT_INFOEX FontInfo;
	fg_MemClear(FontInfo);
	FontInfo.cbSize = sizeof(FontInfo);
	if (GetCurrentConsoleFontEx(pConsole, FALSE, &FontInfo))
	{
		Return.m_GlyphWidth = uint32(FontInfo.dwFontSize.X);
		Return.m_GlyphHeight = uint32(FontInfo.dwFontSize.Y);
	}

	return Return;
}

void NSys::fg_ConsoleOutputRaw(CStrNonTracked const &_Str)
{
	fg_ConsoleOutputHelper<CWStrNonTracked, CStrNonTracked>(_Str, STD_OUTPUT_HANDLE, true);
}

void NSys::fg_ConsoleOutput(CStrNonTracked const &_Str)
{
	fg_ConsoleOutputHelper<CWStrNonTracked, CStrNonTracked>(_Str, STD_OUTPUT_HANDLE, false);
}

void NSys::fg_ConsoleOutput(CStrIO const &_Str)
{
	fg_ConsoleOutputHelper<CWStrIO, CStrIO>(_Str, STD_OUTPUT_HANDLE, false);
}

void NSys::fg_ConsoleOutput(ch8 const *_pStr, umint _Len)
{
	fg_ConsoleOutputHelper<CWStrNonTracked, CStrNonTracked>(CStrNonTracked(_pStr, _Len), STD_OUTPUT_HANDLE, true);
}

void NSys::fg_ConsoleOutput(NMib::NStr::CStrSpan const &_Str)
{
	fg_ConsoleOutputHelper<CFWStr1024, CFStr1024>(CFStr1024(_Str.f_GetStr(), _Str.f_GetLen()), STD_OUTPUT_HANDLE, true);
}

void NSys::fg_ConsoleErrorOutput(NMib::NStr::CStrSpan const &_Str)
{
	fg_ConsoleOutputHelper<CFWStr1024, CFStr1024>(CFStr1024(_Str.f_GetStr(), _Str.f_GetLen()), STD_ERROR_HANDLE, true);
}

namespace
{
	void fg_ConsoleOutputBinaryHelper(NMib::NContainer::CIOByteVector const &_Buffer, DWORD _StdHandle)
	{
		uint32 Written = 0;
		HANDLE pConsole = GetStdHandle(_StdHandle);

		if (!pConsole)
			return;
		uint8 const *pOut = _Buffer.f_GetArray();
		umint Len = _Buffer.f_GetLen();
		uint8 Temp[2048];
		while (Len)
		{
			umint ToCopy = fg_Min(Len, 2048u);
			NMib::NMemory::fg_MemCopy(Temp, pOut, ToCopy);
			if (!WriteFile(pConsole, Temp, ToCopy, &Written, nullptr))
				break;
			Len -= Written;
			pOut += Written;
		}
		fg_SecureMemClear(Temp);
	}
}

void NSys::fg_ConsoleOutputBinary(NMib::NContainer::CIOByteVector const &_Buffer)
{
	fg_ConsoleOutputBinaryHelper(_Buffer, STD_OUTPUT_HANDLE);
}

void NSys::fg_ConsoleErrorOutputBinary(NMib::NContainer::CIOByteVector const &_Buffer)
{
	fg_ConsoleOutputBinaryHelper(_Buffer, STD_ERROR_HANDLE);
}

void NSys::fg_ConsoleErrorOutput(NMib::NStr::CStrNonTracked const &_Str)
{
	fg_ConsoleOutputHelper<CWStrNonTracked, CStrNonTracked>(_Str, STD_ERROR_HANDLE, false);
}

void NSys::fg_ConsoleErrorOutput(NMib::NStr::CStrIO const &_Str)
{
	fg_ConsoleOutputHelper<CWStrIO, CStrIO>(_Str, STD_ERROR_HANDLE, false);
}

void *fg_AllocVirtualMemory(umint &_Size, umint _Type, ENumaNode _NumaNode, umint _Alignment, EAllocationFlag _Flags)
{
	// DMibSafeCheck(_Size == fg_AlignUp(_Size, CAllocator_Virtual::f_GranularityAlloc()), "You are wasting space");
	if (_Size == 0)
		_Size = gs_SysInfo.dwAllocationGranularity;
	CSystemWindowsMSVC *pSys = fg_GetLocalSys();

	uint32 Flags = _Type;
	void *pMem = nullptr;
	if (!pSys || pSys->m_bDestroying)
		_Flags &= ~(EAllocationFlag_LocationUp | EAllocationFlag_LocationDown);

	umint Granularity = NSys::fg_Mem_VirtualGranularityAlloc((Flags & MEM_LARGE_PAGES) != 0);
	umint Size = fg_AlignUp(_Size, fg_Max(Granularity, _Alignment));
	umint IdealSize = Size;

	if (_Alignment)
		Flags &= ~uint32(MEM_COMMIT);

	void *pOldMem = nullptr;

	while (1)
	{
		if (_NumaNode != -1 && NLocal::g_OptionalFunctions.m_fVirtualAllocExNuma)
		{
			if (_Flags & EAllocationFlag_LocationUp)
			{
				pMem = NLocal::g_OptionalFunctions.m_fVirtualAllocExNuma(GetCurrentProcess(), pOldMem, Size, Flags, PAGE_READWRITE, _NumaNode);
				if (!pMem && (Flags & MEM_LARGE_PAGES))
					pMem = NLocal::g_OptionalFunctions.m_fVirtualAllocExNuma(GetCurrentProcess(), pOldMem, Size, (Flags) & (~uint32(MEM_LARGE_PAGES)), PAGE_READWRITE, _NumaNode);
			}
			else
			{
				pMem = NLocal::g_OptionalFunctions.m_fVirtualAllocExNuma(GetCurrentProcess(), pOldMem, Size, Flags | MEM_TOP_DOWN, PAGE_READWRITE, _NumaNode);
				if (!pMem && (Flags & MEM_LARGE_PAGES))
				{
					pMem = NLocal::g_OptionalFunctions.m_fVirtualAllocExNuma
						(
							GetCurrentProcess()
							, pOldMem
							, Size
							, (Flags | MEM_TOP_DOWN) & (~uint32(MEM_LARGE_PAGES))
							, PAGE_READWRITE
							, _NumaNode
						)
					;
				}
			}

			if (!pMem)
			{
				if (_Alignment && pOldMem != nullptr)
				{
					pOldMem = nullptr;
					Size = fg_AlignUp(_Size, fg_Max(Granularity, _Alignment));
					Size += _Alignment;
					// Retry
					continue;
				}
				auto Error = NMib::NPlatform::fg_Win32_GetLastErrorStr();
				DMibErrorMemory((CFStr256::CFormat("Windows returned an error from VirtualAllocExNuma: {}") << Error).f_GetStr());
			}
		}
		else
		{
			if (_Flags & EAllocationFlag_LocationUp)
			{
				pMem = VirtualAlloc(pOldMem, Size, Flags, PAGE_READWRITE);
				if (!pMem && (Flags & MEM_LARGE_PAGES))
					pMem = VirtualAlloc(pOldMem, Size, (Flags) & (~uint32(MEM_LARGE_PAGES)), PAGE_READWRITE);
			}
			else
			{
				pMem = VirtualAlloc(pOldMem, Size, Flags | MEM_TOP_DOWN, PAGE_READWRITE);
				if (!pMem && (Flags & MEM_LARGE_PAGES))
					pMem = VirtualAlloc(pOldMem, Size, (Flags | MEM_TOP_DOWN) & (~uint32(MEM_LARGE_PAGES)), PAGE_READWRITE);
			}
			if (!pMem)
			{
				if (_Alignment && pOldMem != nullptr)
				{
					pOldMem = nullptr;
					Size = fg_AlignUp(_Size, fg_Max(Granularity, _Alignment));
					Size += _Alignment;
					// Retry
					continue;
				}
				DMibErrorMemory((CFStr256::CFormat("Windows returned an error from VirtualAlloc: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
			}
		}
		if (_Alignment)
		{
			if ((umint)pMem & (_Alignment - 1) || (Size != IdealSize))
			{
				VirtualFree(pMem, 0, MEM_RELEASE);
				if (Size == IdealSize)
				{
					Size = IdealSize + _Alignment;
					pOldMem = nullptr;
				}
				else
				{
					pOldMem = (void *)fg_AlignDown((umint)pMem + (_Alignment - 1), _Alignment);
					Size = IdealSize;
				}
				pMem = nullptr;
			}
			else
			{
				if (_Type & MEM_COMMIT)
					NSys::fg_Mem_VirtualCommit(pMem, Size);
				break;
			}
		}
		else
			break;
	}
	_Size = Size;
	return pMem;
}

void NSys::fg_Thread_SetNumaAffinity(void *_pThread, ENumaNode _NumaNode)
{
	if (!NLocal::g_OptionalFunctions.m_fVirtualAllocExNuma)
		return; // Numa nodes not supported

	if (NLocal::g_OptionalFunctions.m_fGetNumaNodeProcessorMaskEx && NLocal::g_OptionalFunctions.m_fSetThreadGroupAffinity)
	{
		GROUP_AFFINITY Affinity;
		fg_MemClear(Affinity);
		if (NLocal::g_OptionalFunctions.m_fGetNumaNodeProcessorMaskEx(_NumaNode, &Affinity))
		{
			GROUP_AFFINITY OldAffinity;
			fg_MemClear(OldAffinity);
			NLocal::g_OptionalFunctions.m_fSetThreadGroupAffinity(_pThread, &Affinity, &OldAffinity);
		}
	}
	else
	{
		ULONGLONG Mask = 0;
		if (GetNumaNodeProcessorMask(_NumaNode, &Mask))
			SetThreadAffinityMask(_pThread, Mask);
	}
}

umint NSys::fg_Mem_GetNumNumaNodes()
{
	if (!NLocal::g_OptionalFunctions.m_fVirtualAllocExNuma)
		return 0; // Numa nodes not supported

	ULONG HighestNumber;
	if (!GetNumaHighestNodeNumber(&HighestNumber))
		return 0;
	if (HighestNumber == 0)
		return 0;
	int32 Ret = 0;
	for (uint32 iNode = 0; iNode <= HighestNumber; ++iNode)
	{
		if (NLocal::g_OptionalFunctions.m_fGetNumaNodeProcessorMaskEx)
		{
			GROUP_AFFINITY Affinity;
			fg_MemClear(Affinity);
			if (NLocal::g_OptionalFunctions.m_fGetNumaNodeProcessorMaskEx(iNode, &Affinity))
				++Ret;
		}
		else
		{
			ULONGLONG Mask = 0;
			if (GetNumaNodeProcessorMask(iNode, &Mask))
				++Ret;
		}
	}

	return Ret;
}

void NSys::fg_Mem_GetNumaNodes(ENumaNode *_pNodes, umint _nNodes)
{
	if (!NLocal::g_OptionalFunctions.m_fVirtualAllocExNuma)
		return; // Numa nodes not supported

	ULONG HighestNumber;
	if (!GetNumaHighestNodeNumber(&HighestNumber))
		return;
	if (HighestNumber == 0)
		return;
	umint Ret = 0;
	for (uint32 iNode = 0; iNode <= HighestNumber; ++iNode)
	{
		if (NLocal::g_OptionalFunctions.m_fGetNumaNodeProcessorMaskEx)
		{
			GROUP_AFFINITY Affinity;
			fg_MemClear(Affinity);
			if (NLocal::g_OptionalFunctions.m_fGetNumaNodeProcessorMaskEx(iNode, &Affinity))
			{
				_pNodes[Ret] = ENumaNode(iNode);
				++Ret;
				if (Ret >= _nNodes)
					return;
			}
		}
		else
		{
			ULONGLONG Mask = 0;
			if (GetNumaNodeProcessorMask(iNode, &Mask))
			{
				_pNodes[Ret] = ENumaNode(iNode);
				++Ret;
				if (Ret >= _nNodes)
					return;
			}
		}
	}
}

void *NSys::fg_Mem_VirtualAlloc(umint &_Size, EAllocationFlag _AllocFlags, ENumaNode _NumaNode, umint _Alignment)
{
	uint32 Flags;
	if (_AllocFlags & EAllocationFlag_NoCommit)
		Flags = MEM_RESERVE;
	else
		Flags = MEM_RESERVE | MEM_COMMIT;

	if (_AllocFlags & EAllocationFlag_LargePages)
	{
		if (fg_GetLocalSys()->f_EnableLargeMemorySupport())
			Flags |= MEM_LARGE_PAGES;
	}

	return fg_AllocVirtualMemory(_Size, Flags, _NumaNode, _Alignment, _AllocFlags);
}

void *NSys::fg_Mem_VirtualRealloc(void *_pMem, umint &_Size, umint _OldSize, EAllocationFlag _AllocFlags, ENumaNode _NumaNode)
{
	if (_OldSize == 0)
		_OldSize = fg_Mem_VirtualSize(_pMem);
	fg_Mem_VirtualFree(_pMem, _OldSize);
	return fg_Mem_VirtualAlloc(_Size, _AllocFlags, _NumaNode, _AllocFlags);
}

void *NSys::fg_Mem_VirtualResize(void *_pMem, umint &_Size, umint _OldSize, EAllocationFlag _AllocFlags, ENumaNode _NumaNode)
{
	if (_OldSize == 0)
		_OldSize = fg_Mem_VirtualSize(_pMem);
	void *pNewMem = fg_Mem_VirtualAlloc(_Size, _AllocFlags, _NumaNode, _AllocFlags);
	fg_MemCopy(pNewMem, _pMem, fg_Min(_Size, _OldSize));
	fg_Mem_VirtualFree(_pMem, _OldSize);
	return pNewMem;
}

void NSys::fg_Mem_VirtualProtect(void *_pMem, umint _Size, uaint _Protect)
{
	uaint Protect = PAGE_NOACCESS;
	switch ((_Protect) & EProtect_All)
	{
	case EProtect_All: Protect = PAGE_EXECUTE_READWRITE; break;
	case EProtect_ReadWrite: Protect = PAGE_READWRITE; break;
	case EProtect_Read: Protect = PAGE_READONLY; break;
	case EProtect_Exec: Protect = PAGE_EXECUTE; break;
	case EProtect_ReadExec: Protect = PAGE_EXECUTE_READ; break;
	case EProtect_WriteExec: DMibErrorMemory("Invalid Protection Mode (EProtect_WriteExec)"); break;
	case EProtect_Write: DMibErrorMemory("Invalid Protection Mode (EProtect_Write)"); break;
	}

	if (_Protect & EProtect_NoCache)
		Protect |= PAGE_NOCACHE;
	else if (_Protect & EProtect_WriteCombine)
		Protect |= PAGE_WRITECOMBINE;

	DWORD OldProtect = 0;
	if (!VirtualProtect(_pMem, _Size, Protect, &OldProtect))
	{
		umint Address = (umint)_pMem;
		umint Size = _Size;
		while (Size)
		{
			MEMORY_BASIC_INFORMATION MemInfo;
			VirtualQuery((void *)Address, &MemInfo, sizeof(MemInfo));
			umint CurrentAddress = (umint)MemInfo.BaseAddress + MemInfo.RegionSize;
			umint ThisTime = fg_Min(Size, CurrentAddress - Address);

			if (!VirtualProtect((void *)Address, ThisTime, Protect, &OldProtect))
			{
				CFStr256 Error = (CFStr256::CFormat("Windows returned an error from VirtualProtect: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr();
				DMibErrorMemory(Error);
			}

			Size -= ThisTime;
			Address += ThisTime;
		}
	}
}

uaint NSys::fg_Mem_VirtualGetProtect(void const *_pMem)
{
	MEMORY_BASIC_INFORMATION Info;
	if (!VirtualQuery(_pMem, &Info, sizeof(Info)))
		return 0;

	switch (Info.Protect & 0xff)
	{
	case PAGE_READONLY: return EProtect_Read;
	case PAGE_READWRITE:
	case PAGE_WRITECOPY:
		return EProtect_ReadWrite;
	case PAGE_EXECUTE: return EProtect_Exec;
	case PAGE_EXECUTE_READ: return EProtect_ReadExec;
	case PAGE_EXECUTE_READWRITE:
	case PAGE_EXECUTE_WRITECOPY:
		return EProtect_All;
	default: return 0;
	}
}

void NSys::fg_Mem_VirtualCommit(void *_pMem, umint _Size)
{
#if 0 //def DMibDebug
	// Check if the range of memory already is commited

	umint Address = (umint)_pMem;
	umint Size = _Size;
	while (Size)
	{
		MEMORY_BASIC_INFORMATION MemInfo;
		VirtualQuery((void *)Address, &MemInfo, sizeof(MemInfo));
		umint CurrentAddress = (umint)MemInfo.BaseAddress + MemInfo.RegionSize;
		umint ThisTime = fg_Min(Size, CurrentAddress - Address);
		if (MemInfo.State != MEM_RESERVE || MemInfo.Type != MEM_PRIVATE)
		{
			CFStr256 Temp
				= CFStr256::CFormat("You are wasting clock cycles 0x{nfh,sf0,sj8} 0x{nfh,sf0,sj8} 0x{nfh,sf0,sj8} 0x{nfh,sf0,sj8}\n")
				<< umint(_pMem)
				<< umint(_Size)
				<< umint(CurrentAddress)
				<< umint(ThisTime)
			;
			OutputDebugStringA(Temp);
		}
		// DMibSafeCheck(MemInfo.State == MEM_RESERVE && MemInfo.Type == MEM_PRIVATE, "You are wasting clock cycles");
		Size -= ThisTime;
		Address += ThisTime;
	}

#endif
	if (!VirtualAlloc((void *)_pMem, _Size, MEM_COMMIT, PAGE_READWRITE))
		DMibErrorMemory((CFStr256::CFormat("Windows returned an error from VirtualAlloc: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
#if 0
	{
		// DMibDTrace("VirtualStupidizing\n", 0);
		umint Address = (umint)_pMem;
		while (_Size)
		{
			MEMORY_BASIC_INFORMATION MemInfo;
			VirtualQuery((void *)Address, &MemInfo, sizeof(MemInfo));
			umint CurrentAddress = (umint)MemInfo.BaseAddress + MemInfo.RegionSize;
			umint AllocBase = (umint)MemInfo.AllocationBase;
			umint NextBase = AllocBase;
			while (AllocBase == NextBase)
			{
				if (VirtualQuery((void *)CurrentAddress, &MemInfo, sizeof(MemInfo)))
				{
					NextBase = (umint)MemInfo.AllocationBase;
					CurrentAddress = (umint)MemInfo.BaseAddress + MemInfo.RegionSize;
				}
				else
					NextBase = (umint)MemInfo.BaseAddress + MemInfo.RegionSize;
			}

			umint ThisTime = fg_Min(_Size, NextBase - Address);
			_Size -= ThisTime;

			if (!VirtualAlloc((void *)Address, ThisTime, MEM_COMMIT, PAGE_READWRITE))
				DMibErrorMemory((CFStr256::CFormat("Windows returned an error from VirtualAlloc: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
			Address += ThisTime;
		}
	}
#endif
}

void NSys::fg_Mem_VirtualDecommit(void *_pMem, umint _Size)
{
#ifdef DMibDebug
	// Check if the range of memory already is commited

	umint Address = (umint)_pMem;
	umint Size = _Size;
	while (Size)
	{
		MEMORY_BASIC_INFORMATION MemInfo;
		VirtualQuery((void *)Address, &MemInfo, sizeof(MemInfo));
		DMibSafeCheck(MemInfo.State == MEM_COMMIT && MemInfo.Type == MEM_PRIVATE, "You are wasting clock cycles");
		umint CurrentAddress = (umint)MemInfo.BaseAddress + MemInfo.RegionSize;
		umint ThisTime = fg_Min(Size, CurrentAddress - Address);
		Size -= ThisTime;
		Address += ThisTime;
	}

#endif
	if (!VirtualFree((void *)_pMem, _Size, MEM_DECOMMIT))
		DMibErrorMemory((CFStr256::CFormat("Windows returned an error from VirtualFree: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
#if 0
	{
		// DMibDTrace("VirtualStupidizing2\n", 0);
		umint Address = (umint)_pMem;
		while (_Size)
		{
			MEMORY_BASIC_INFORMATION MemInfo;
			VirtualQuery((void *)Address, &MemInfo, sizeof(MemInfo));
			umint CurrentAddress = (umint)MemInfo.BaseAddress + MemInfo.RegionSize;
			umint AllocBase = (umint)MemInfo.AllocationBase;
			umint NextBase = AllocBase;
			while (AllocBase == NextBase)
			{
				if (VirtualQuery((void *)CurrentAddress, &MemInfo, sizeof(MemInfo)))
				{
					NextBase = (umint)MemInfo.AllocationBase;
					CurrentAddress = (umint)MemInfo.BaseAddress + MemInfo.RegionSize;
				}
				else
					NextBase = (umint)MemInfo.BaseAddress + MemInfo.RegionSize;
			}

			umint ThisTime = fg_Min(_Size, NextBase - Address);
			_Size -= ThisTime;

			if (!VirtualFree((void *)Address, ThisTime, MEM_DECOMMIT))
				DMibErrorMemory((CFStr256::CFormat("Windows returned an error from VirtualFree: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
			Address += ThisTime;
		}
	}
#endif
}

void NSys::fg_Mem_VirtualFree(void *_pMem, umint _Size)
{
	if (!_pMem)
		return;

	if (!VirtualFree(_pMem, 0, MEM_RELEASE))
		DMibErrorMemory((CFStr256::CFormat("Windows returned an error from VirtualFree: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
}

void *NSys::fg_InterProcess_MemAlloc(ch8 const *_pName, umint _Size, void * &_pMemory)
{
	uint64 Size = _Size; //fg_AlignUp((uint64)_Size, (uint64)gs_SysInfo.dwAllocationGranularity);
	void *pHandle = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE | SEC_COMMIT, (Size >> 32) & 0xFFFFFFFFu, Size & 0xFFFFFFFFu, _pName);
	if (!pHandle)
	{
		auto Error = GetLastError();
		DMibErrorMemory((CFStr256::CFormat("Windows returned an error from CreateFileMappingA: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());
	}
	void *pMemory = MapViewOfFile(pHandle, FILE_MAP_WRITE, 0, 0, Size);
	if (!pMemory)
	{
		auto Error = GetLastError();
		CloseHandle(pHandle);
		DMibErrorMemory((CFStr256::CFormat("Windows returned an error from MapViewOfFile: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());
	}
	_pMemory = pMemory;
	return pHandle;
}

void NSys::fg_InterProcess_MemFree(void *_pHandle, void *_pMemory)
{
	if (!UnmapViewOfFile(_pMemory))
	{
		auto Error = GetLastError();
		DMibErrorMemory((CFStr256::CFormat("Windows returned an error from UnmapViewOfFile: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());
	}
	if (!CloseHandle(_pHandle))
	{
		auto Error = GetLastError();
		DMibErrorMemory((CFStr256::CFormat("Windows returned an error from CloseHandle: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());
	}
}

umint NSys::fg_Mem_VirtualSize(void const *_pMem)
{
	MEMORY_BASIC_INFORMATION Info;
	if (!VirtualQuery(_pMem, &Info, sizeof(Info)))
		DMibErrorMemory((CFStr256::CFormat("Windows returned an error from VirtualProtect: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());

	return Info.RegionSize;
}

umint NSys::fg_Mem_VirtualTrySize(void const *_pMem)
{
	DMibPDebugBreak; // Not supported
	return 0;
}

umint NSys::fg_Mem_PageSize()
{
	return gs_SysInfo.dwPageSize;
}

namespace
{
	// CP_THREAD_ACP falls back to the process ANSI code page when the thread locale has none.
	uint32 fg_ThreadAnsiCodePage()
	{
		DWORD CodePage = 0;
		int nCharacters = GetLocaleInfoW(GetThreadLocale(), LOCALE_IDEFAULTANSICODEPAGE | LOCALE_RETURN_NUMBER, (LPWSTR)&CodePage, sizeof(CodePage) / sizeof(WCHAR));
		if (nCharacters == 0 || CodePage == CP_ACP)
			return GetACP();

		return CodePage;
	}

	// WideCharToMultiByte requires a null default character for UTF-7 and UTF-8, including when
	// an ANSI or OEM code page alias selects either one.
	ch8 const *fg_DefaultCharacter(uint32 _CodePage, ch8 const *_pDefault)
	{
		uint32 CodePage = _CodePage;
		if (CodePage == CP_ACP)
			CodePage = GetACP();
		else if (CodePage == CP_OEMCP)
			CodePage = GetOEMCP();
		else if (CodePage == CP_THREAD_ACP)
			CodePage = fg_ThreadAnsiCodePage();

		if (CodePage == CP_UTF8 || CodePage == CP_UTF7)
			return nullptr;

		return _pDefault;
	}
}

void NMib::NStr::NPlatform::fg_SystemEncodeCodePageStr(NMib::NStr::CStr const &_In, NMib::NStr::CAnsiStr &_Out, uint32 _CodePage, ch8 _ErrorChar)
{
	CWStr Temp = _In;
	ch8 ErrorStr[] = {_ErrorChar, 0};
	int Len = WideCharToMultiByte(_CodePage, 0, Temp.f_GetStr(), -1, nullptr, 0, fg_DefaultCharacter(_CodePage, ErrorStr), nullptr);
	if (WideCharToMultiByte(_CodePage, 0, Temp.f_GetStr(), -1, _Out.f_GetStr(Len), Len, fg_DefaultCharacter(_CodePage, ErrorStr), nullptr))
		;
	else
		DMibErrorSystemImp((CStr::CFormat("Windows returned an error from WideCharToMultiByte: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
}

void NMib::NStr::NPlatform::fg_SystemDecodeCodePageStr(NMib::NStr::CAnsiStr const &_In, NMib::NStr::CStr &_Out, uint32 _CodePage)
{
	CWStr Out;
	int Len = MultiByteToWideChar(_CodePage, 0, _In.f_GetStr(), -1, nullptr, 0);
	if (MultiByteToWideChar(_CodePage, 0, _In.f_GetStr(), -1, Out.f_GetStr(Len), Len))
		_Out = Out;
	else
		DMibErrorSystemImp((CStr::CFormat("Windows returned an error from MultiByteToWideChar: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
}

void NMib::NStr::NPlatform::fg_SystemDecodeCodePageStr(ch8 const *_pIn, NMib::NStr::CStr &_Out, uint32 _CodePage)
{
	CWStr Out;
	int Len = MultiByteToWideChar(_CodePage, 0, _pIn, -1, nullptr, 0);
	if (MultiByteToWideChar(_CodePage, 0, _pIn, -1, Out.f_GetStr(Len), Len))
		_Out = Out;
	else
		DMibErrorSystemImp((CStr::CFormat("Windows returned an error from MultiByteToWideChar: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
}

void NMib::NStr::NPlatform::fg_SystemEncodeAnsiStr(NMib::NStr::CStr const &_In, NMib::NStr::CAnsiStr &_Out, ch8 _ErrorChar)
{
	fg_SystemEncodeCodePageStr(_In, _Out, CP_ACP, _ErrorChar);
}

void NMib::NStr::NPlatform::fg_SystemDecodeAnsiStr(NMib::NStr::CAnsiStr const &_In, NMib::NStr::CStr &_Out)
{
	fg_SystemDecodeCodePageStr(_In, _Out, CP_ACP);
}

void NMib::NStr::NPlatform::fg_SystemDecodeAnsiStr(ch8 const *_pIn, NMib::NStr::CStr &_Out)
{
	fg_SystemDecodeCodePageStr(_pIn, _Out, CP_ACP);
}

void NMib::NStr::NPlatform::fg_SystemEncodeCodePageStr(NMib::NStr::CStrNonTracked const &_In, NMib::NStr::CAnsiStrNonTracked &_Out, uint32 _CodePage, ch8 _ErrorChar)
{
	CWStrNonTracked Temp = _In;
	CAnsiStrNonTracked Out;
	ch8 ErrorStr[] = {_ErrorChar, 0};
	int Len = WideCharToMultiByte(_CodePage, 0, Temp.f_GetStr(), -1, nullptr, 0, fg_DefaultCharacter(_CodePage, ErrorStr), nullptr);
	if (WideCharToMultiByte(_CodePage, 0, Temp.f_GetStr(), -1, Out.f_GetStr(Len), Len, fg_DefaultCharacter(_CodePage, ErrorStr), nullptr))
		_Out = Out;
	else
		DMibErrorSystemImp((CStr::CFormat("Windows returned an error from WideCharToMultiByte: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
}

void NMib::NStr::NPlatform::fg_SystemDecodeCodePageStr(NMib::NStr::CAnsiStrNonTracked const &_In, NMib::NStr::CStrNonTracked &_Out, uint32 _CodePage)
{
	CWStrNonTracked Out;
	int Len = MultiByteToWideChar(_CodePage, 0, _In.f_GetStr(), -1, nullptr, 0);
	if (MultiByteToWideChar(_CodePage, 0, _In.f_GetStr(), -1, Out.f_GetStr(Len), Len))
		_Out = Out;
	else
		DMibErrorSystemImp((CStr::CFormat("Windows returned an error from MultiByteToWideChar: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
}

void NMib::NStr::NPlatform::fg_SystemDecodeCodePageStr(ch8 const *_pIn, NMib::NStr::CStrNonTracked &_Out, uint32 _CodePage)
{
	CWStrNonTracked Out;
	int Len = MultiByteToWideChar(_CodePage, 0, _pIn, -1, nullptr, 0);
	if (MultiByteToWideChar(_CodePage, 0, _pIn, -1, Out.f_GetStr(Len), Len))
		_Out = Out;
	else
		DMibErrorSystemImp((CStr::CFormat("Windows returned an error from MultiByteToWideChar: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
}

void NMib::NStr::NPlatform::fg_SystemEncodeAnsiStr(NMib::NStr::CStrNonTracked const &_In, NMib::NStr::CAnsiStrNonTracked &_Out, ch8 _ErrorChar)
{
	fg_SystemEncodeCodePageStr(_In, _Out, CP_ACP, _ErrorChar);
}

void NMib::NStr::NPlatform::fg_SystemDecodeAnsiStr(NMib::NStr::CAnsiStrNonTracked const &_In, NMib::NStr::CStrNonTracked &_Out)
{
	fg_SystemDecodeCodePageStr(_In, _Out, CP_ACP);
}

void NMib::NStr::NPlatform::fg_SystemDecodeAnsiStr(ch8 const *_pIn, NMib::NStr::CStrNonTracked &_Out)
{
	fg_SystemDecodeCodePageStr(_pIn, _Out, CP_ACP);
}

void NSys::fg_System_ExitProcess(aint _ExitCode)
{
	HMODULE pCoreLibrary;
	// NOLINTBEGIN(malterlib-type-naming): the names in the Windows headers
	typedef void (WINAPI *PFN_EXIT_PROCESS)(UINT _ExitCode);
	// NOLINTEND(malterlib-type-naming)
	PFN_EXIT_PROCESS fCorExitProcess;

	pCoreLibrary = GetModuleHandleA("mscoree.dll");
	if (pCoreLibrary != nullptr)
	{
		fCorExitProcess = (PFN_EXIT_PROCESS)GetProcAddress(pCoreLibrary, "CorExitProcess");
		if (fCorExitProcess != nullptr)
			fCorExitProcess(_ExitCode);
	}

	/*
		* Either mscoree.dll isn't loaded,
		* or CorExitProcess isn't exported from mscoree.dll,
		* or CorExitProcess returned (should never happen).
		* Just call ExitProcess.
		*/

	::ExitProcess(_ExitCode);
}

void __cdecl fg_ValidExitProcess();
void __cdecl fg_ValidDestroyModule();

void NSys::fg_TerminateProcess(aint _ExitCode)
{
	fg_ValidExitProcess();
	fg_ValidDestroyModule();

	if (g_fOrgTerminateProcess)
		g_fOrgTerminateProcess(GetCurrentProcess(), _ExitCode);
	else
		TerminateProcess(GetCurrentProcess(), _ExitCode);
}

// Filters --OutputPID and its argument from a parameters-only string (no executable prefix).
static NStr::CStr fsg_FilterOutputPID(NStr::CStr const &_Params)
{
	// Fast check: if --OutputPID is not present, return as-is
	if (_Params.f_Find("--OutputPID") < 0)
		return _Params;

	// Prepend a dummy executable so fs_ParseCommandLineWindows can parse correctly
	CStr Executable;
	auto Params = NMib::NProcess::CProcessLaunchParams::fs_ParseCommandLineWindows("_ " + _Params, Executable);

	TCVector<CStr> FilteredParams;
	for (auto iParam = Params.f_GetIterator(); iParam; ++iParam)
	{
		if (*iParam == "--OutputPID")
		{
			++iParam; // Skip the pipe base name argument
			if (!iParam)
				break;
			continue;
		}
		FilteredParams.f_InsertLast(*iParam);
	}
	return NMib::NProcess::CProcessLaunchParams::fs_GetParamsWindows(FilteredParams);
}

NStr::CStr NSys::fg_CommandLineParameters()
{
	LPWSTR pCommandLine = GetCommandLineW();

	int Mode = 0;

	while (*pCommandLine)
	{
		ch16 Temp = *pCommandLine;
		switch (Mode)
		{
		case 0:
			{
				if (Temp == '"')
					Mode = 1;
				else if (fg_CharIsWhiteSpace(Temp))
				{
					while (*pCommandLine && fg_CharIsWhiteSpace(*pCommandLine))
						++pCommandLine;
					return fsg_FilterOutputPID(CWStr(pCommandLine));
				}
			}
			break;
		case 1:
			{
				if (Temp == '"')
					Mode = 0;
			}
			break;
		}

		++pCommandLine;
	}

	return "";
}

void NSys::fg_Thread_Sleep(fp32 _Seconds)
{
	umint MilliSec = (_Seconds * 1000.0).f_ToInt();

	Sleep(MilliSec);
}

bool g_bProcessDetached = false;

void fg_SetThreadLocalForOtherThread(umint _ThreadID, umint _iStorage, void *_pData)
{
	using namespace NMib::NThread::NPlatform;

	DMibFastCheck(_iStorage < CWindowsThreadLocals::mc_ThreadLocalSlots);

	HANDLE pThread = OpenThread(THREAD_QUERY_INFORMATION | THREAD_GET_CONTEXT | THREAD_SUSPEND_RESUME, false, _ThreadID);
	if (pThread)
	{
		[[maybe_unused]] bool bSuccess = false;
		CFStr256 ErrorStr;
		if (SuspendThread(pThread) != 0xFFFFFFFF)
		{
			NLocal::THREAD_BASIC_INFORMATION ThreadInfo;
			if
			(
				NT_SUCCESS
				(
					NLocal::g_OptionalFunctions.m_fNtQueryInformationThread
					(
						pThread
						, (::THREADINFOCLASS)NLocal::ThreadBasicInformation
						, &ThreadInfo
						, sizeof(NLocal::THREAD_BASIC_INFORMATION)
						, 0
					)
				)
			)
			{
				CWindowsCrossModuleThreadInfo * &pThreadInfo =
					*
					(
						(CWindowsCrossModuleThreadInfo **)((uint8 *)ThreadInfo.TebBaseAddress + CWindowsThreadLocals::ms_ThreadLocalsExtendedLocactionOffset)
					)
				;

				if (!pThreadInfo)
				{
					NLocal::g_OptionalFunctions.m_fRtlAcquirePebLock();
					auto Cleanup = g_OnScopeExit / [&]
						{
							NLocal::g_OptionalFunctions.m_fRtlReleasePebLock();
						}
					;
					if (!pThreadInfo)
					{
						auto pNewInfo = CWindowsCrossModuleProcessInfo::fs_CreateThreadInfo(_ThreadID);
						if (fg_Volatile(pThreadInfo))
							DMibPDebugBreak;

						CWindowsCrossModuleProcessInfo::ms_pThis->m_ThreadInfos.f_Insert(pNewInfo);
						pThreadInfo = pNewInfo;
					}
				}

				pThreadInfo->m_ThreadLocals.m_ThreadLocals[_iStorage] = _pData;
				bSuccess = true;
			}
			else
				ErrorStr = "NtQueryInformationThread: " + NMib::NPlatform::fg_Win32_GetLastErrorStr(GetLastError());

			ResumeThread(pThread);
		}
		else
			ErrorStr = "SuspendThread: " + NMib::NPlatform::fg_Win32_GetLastErrorStr(GetLastError());
		CloseHandle(pThread);

		// if (!bSuccess && !g_bProcessDetached)
		// 	DMibError((CFStr256::CFormat("Failed to set thread storage for another thread ({}): {}") << _ThreadID << ErrorStr).f_GetStr());
	}
}

void *fg_GetThreadLocalForOtherThread(umint _ThreadID, umint _iStorage)
{
	using namespace NMib::NThread::NPlatform;

	DMibFastCheck(_iStorage < CWindowsThreadLocals::mc_ThreadLocalSlots);

	void *pRet = nullptr;
	HANDLE pThread = OpenThread(THREAD_QUERY_INFORMATION | THREAD_GET_CONTEXT | THREAD_SUSPEND_RESUME, false, _ThreadID);
	if (pThread)
	{
		bool bSuccess = false;
		CFStr256 ErrorStr;
		if (SuspendThread(pThread) != 0xFFFFFFFF)
		{
			NLocal::THREAD_BASIC_INFORMATION ThreadInfo;
			if
			(
				NT_SUCCESS
				(
					NLocal::g_OptionalFunctions.m_fNtQueryInformationThread
					(
						pThread
						, (::THREADINFOCLASS)NLocal::ThreadBasicInformation
						, &ThreadInfo
						, sizeof(NLocal::THREAD_BASIC_INFORMATION)
						, 0
					)
				)
			)
			{
				CWindowsCrossModuleThreadInfo *pThreadInfo =
					*
					(
						(CWindowsCrossModuleThreadInfo **)((uint8 *)ThreadInfo.TebBaseAddress + CWindowsThreadLocals::ms_ThreadLocalsExtendedLocactionOffset)
					)
				;

				if (pThreadInfo)
					pRet = pThreadInfo->m_ThreadLocals.m_ThreadLocals[_iStorage];

				bSuccess = true;
			}
			else
				ErrorStr = "NtQueryInformationThread: " + NMib::NPlatform::fg_Win32_GetLastErrorStr(GetLastError());

			ResumeThread(pThread);
		}
		else
			ErrorStr = "SuspendThread: " + NMib::NPlatform::fg_Win32_GetLastErrorStr(GetLastError());
		CloseHandle(pThread);

		if (!bSuccess && !g_bProcessDetached)
			DMibError((CFStr256::CFormat("Failed to get thread storage for another thread ({}): {}") << _ThreadID << ErrorStr).f_GetStr());
	}

	return pRet;
}

void fg_SetThreadLocalForOtherThreadFast(umint _ThreadID, umint _iStorage, void *_pData)
{
	DMibFastCheck(_iStorage >= NLocal::fg_TlsIndexToTebOffset(0));
	DMibFastCheck(_iStorage < NLocal::fg_TlsIndexToTebOffset(64));

	HANDLE pThread = OpenThread(THREAD_QUERY_INFORMATION | THREAD_GET_CONTEXT | THREAD_SUSPEND_RESUME, false, _ThreadID);
	if (pThread)
	{
		[[maybe_unused]] bool bSuccess = false;
		CFStr256 ErrorStr;
		if (SuspendThread(pThread) != 0xFFFFFFFF)
		{
			NLocal::THREAD_BASIC_INFORMATION ThreadInfo;
			if
			(
				NT_SUCCESS
				(
					NLocal::g_OptionalFunctions.m_fNtQueryInformationThread
					(
						pThread
						, (::THREADINFOCLASS)NLocal::ThreadBasicInformation
						, &ThreadInfo
						, sizeof(NLocal::THREAD_BASIC_INFORMATION)
						, 0
					)
				)
			)
			{
				void **pTlsLocation = (void **)((uint8 *)ThreadInfo.TebBaseAddress + _iStorage);

				*pTlsLocation = _pData;

				bSuccess = true;
			}
			else
				ErrorStr = "NtQueryInformationThread: " + NMib::NPlatform::fg_Win32_GetLastErrorStr(GetLastError());

			ResumeThread(pThread);
		}
		else
			ErrorStr = "SuspendThread: " + NMib::NPlatform::fg_Win32_GetLastErrorStr(GetLastError());
		CloseHandle(pThread);

		// if (!bSuccess && !g_bProcessDetached)
		// 	DMibError((CFStr256::CFormat("Failed to set thread storage for another thread ({}): {}") << _ThreadID << ErrorStr).f_GetStr());
	}
}

void *fg_GetThreadLocalForOtherThreadFast(umint _ThreadID, umint _iStorage)
{
	DMibFastCheck(_iStorage >= NLocal::fg_TlsIndexToTebOffset(0));
	DMibFastCheck(_iStorage < NLocal::fg_TlsIndexToTebOffset(64));

	void *pRet = nullptr;
	HANDLE pThread = OpenThread(THREAD_QUERY_INFORMATION | THREAD_GET_CONTEXT | THREAD_SUSPEND_RESUME, false, _ThreadID);
	if (pThread)
	{
		bool bSuccess = false;
		CFStr256 ErrorStr;
		if (SuspendThread(pThread) != 0xFFFFFFFF)
		{
			NLocal::THREAD_BASIC_INFORMATION ThreadInfo;
			if
			(
				NT_SUCCESS
				(
					NLocal::g_OptionalFunctions.m_fNtQueryInformationThread
					(
						pThread
						, (::THREADINFOCLASS)NLocal::ThreadBasicInformation
						, &ThreadInfo
						, sizeof(NLocal::THREAD_BASIC_INFORMATION)
						, 0
					)
				)
			)
			{
				void **pTlsLocation = (void **)((uint8 *)ThreadInfo.TebBaseAddress + _iStorage);

				pRet = *pTlsLocation;

				bSuccess = true;
			}
			else
				ErrorStr = "NtQueryInformationThread: " + NMib::NPlatform::fg_Win32_GetLastErrorStr(GetLastError());

			ResumeThread(pThread);
		}
		else
			ErrorStr = "SuspendThread: " + NMib::NPlatform::fg_Win32_GetLastErrorStr(GetLastError());
		CloseHandle(pThread);

		if (!bSuccess && !g_bProcessDetached)
			DMibError((CFStr256::CFormat("Failed to get thread storage for another thread ({}): {}") << _ThreadID << ErrorStr).f_GetStr());
	}

	return pRet;
}

DWORD WINAPI fg_TlsAllocInternal()
{
	CUndocumentedTEB *pTEB = fg_GetTEB();
	UndocumentedPEB *pPEB = fg_GetPEB(pTEB);
	DWORD Index = TLS_OUT_OF_INDEXES;

	NLocal::g_OptionalFunctions.m_fRtlAcquirePebLock();
	auto Cleanup = g_OnScopeExit / [&]
		{
			NLocal::g_OptionalFunctions.m_fRtlReleasePebLock();
		}
	;

	Index = NLocal::g_OptionalFunctions.m_fRtlFindClearBitsAndSet(pPEB->TlsBitmap, 1, 0);
	if (Index != ~0U)
	{
		pTEB->TlsSlots[Index] = 0;

		return NLocal::fg_TlsIndexToTebOffset(Index);
	}
	else
		return TLS_OUT_OF_INDEXES;
}

umint NSys::fg_Thread_AllocLocal()
{
	using namespace NMib::NThread::NPlatform;

	auto Index = CWindowsCrossModuleProcessInfo::fs_AllocThreadLocal();
	if (Index == TLS_OUT_OF_INDEXES)
		DMibErrorSystemImp("Thread_AllocStorage: Out of indices");
	return Index;
}

void NSys::fg_Thread_FreeLocal(umint _iStorage)
{
	using namespace NMib::NThread::NPlatform;

	CWindowsCrossModuleProcessInfo::fs_FreeThreadLocal(_iStorage);
}

void NSys::fg_Thread_SetLocal(umint _ThreadID, umint _iStorage, void *_pData)
{
	if (NSys::fg_Thread_GetCurrentUID() == _ThreadID)
		return fg_Thread_SetLocal(_iStorage, _pData);

	fg_SetThreadLocalForOtherThread(_ThreadID, _iStorage, _pData);
}

void NSys::fg_Thread_SetLocal(umint _iStorage, void *_pData)
{
	using namespace NMib::NThread::NPlatform;

	if (!CWindowsCrossModuleProcessInfo::fs_SetThreadLocal(_iStorage, _pData))
		DMibErrorSystemImp("Thread_FreeStorage: Failed to set Thread Storage Value");
}

#if defined(DArchitecture_x64) || defined(DArchitecture_arm64)
umint g_OffsetThreadLocalOffset = 0x1780;
#else
umint g_OffsetThreadLocalOffset = 0xf94;
#endif

thread_local umint g_DebugTIB = (umint)fg_GetTEB();

void *NSys::fg_Thread_GetLocal(umint _ThreadID, umint _iStorage)
{
	if (NSys::fg_Thread_GetCurrentUID() == _ThreadID)
		return fg_Thread_GetLocal(_iStorage);

	return fg_GetThreadLocalForOtherThread(_ThreadID, _iStorage);
}

void *NSys::fg_Thread_GetLocalAlwaysSet(umint _ThreadID, umint _iStorage)
{
	if (NSys::fg_Thread_GetCurrentUID() == _ThreadID)
		return fg_Thread_GetLocal(_iStorage);

	return fg_GetThreadLocalForOtherThread(_ThreadID, _iStorage);
}

umint NSys::fg_Thread_AllocLocalFast()
{
	DWORD Return = fg_TlsAllocInternal();
	if (Return == TLS_OUT_OF_INDEXES)
		DMibErrorSystemImp("fg_Thread_AllocLocalFast: Out of indices");
	return Return;
}

void NSys::fg_Thread_FreeLocalFast(umint _iStorage)
{
	uint32 Index = NLocal::fg_TebOffsetToTlsIndex(_iStorage);

	if (!TlsFree(Index))
		DMibErrorSystemImp("fg_Thread_FreeLocalFast: Failed to free Thread Storage Index");
}

void NSys::fg_Thread_SetLocalFast(umint _iStorage, void *_pData)
{
	uint32 Index = NLocal::fg_TebOffsetToTlsIndex(_iStorage);

	if (!TlsSetValue(Index, _pData))
		DMibErrorSystemImp("fg_Thread_SetLocalFast: Failed to set Thread Storage Value");
}

void NSys::fg_Thread_SetLocalFast(umint _ThreadID, umint _iStorage, void *_pData)
{
	if (NSys::fg_Thread_GetCurrentUID() == _ThreadID)
		return fg_Thread_SetLocalFast(_iStorage, _pData);

	fg_SetThreadLocalForOtherThreadFast(_ThreadID, _iStorage, _pData);
}

void *NSys::fg_Thread_GetLocalFast(umint _ThreadID, umint _iStorage)
{
	if (NSys::fg_Thread_GetCurrentUID() == _ThreadID)
		return fg_Thread_GetLocalFast(_iStorage);

	return fg_GetThreadLocalForOtherThreadFast(_ThreadID, _iStorage);
}

void *NSys::fg_Thread_GetLocalAlwaysSetFast(umint _ThreadID, umint _iStorage)
{
	if (NSys::fg_Thread_GetCurrentUID() == _ThreadID)
		return fg_Thread_GetLocalFast(_iStorage);

	return fg_GetThreadLocalForOtherThreadFast(_ThreadID, _iStorage);
}

bool fg_Win32_RunningWine()
{
	return NLocal::g_OptionalFunctions.m_fWineGetVersion != nullptr;
}

NStr::CFStr256 fg_Win32_WineVersion()
{
	if (NLocal::g_OptionalFunctions.m_fWineGetVersion)
		return NLocal::g_OptionalFunctions.m_fWineGetVersion();
	return "";
}

void __cdecl fg_FixFunctionPointers()
{
}

void __cdecl fg_FixFunctionPointers_Alloc()
{
}

void fg_LoadFunctionPointers()
{
	using namespace NLocal;
	if (!g_pKernel32)
	{
		g_pKernel32 = GetModuleHandle(str_utf16("kernel32.dll"));
		g_pNtDll = GetModuleHandle(str_utf16("ntdll.dll"));
		g_pAdvAPI32 = GetModuleHandle(str_utf16("advapi32.dll"));
		auto &Functions = g_OptionalFunctions;

		(FARPROC &)Functions.m_fGetLogicalProcessorInformation = GetProcAddress(g_pKernel32, "GetLogicalProcessorInformation");
		(FARPROC &)Functions.m_fRtlAcquirePebLock = GetProcAddress(g_pNtDll, "RtlAcquirePebLock");
		(FARPROC &)Functions.m_fRtlReleasePebLock = GetProcAddress(g_pNtDll, "RtlReleasePebLock");
		(FARPROC &)Functions.m_fRtlFindClearBitsAndSet = GetProcAddress(g_pNtDll, "RtlFindClearBitsAndSet");
		(FARPROC &)Functions.m_fRtlClearBits = GetProcAddress(g_pNtDll, "RtlClearBits");
		(FARPROC &)Functions.m_fNtQueryInformationThread = GetProcAddress(g_pNtDll, "NtQueryInformationThread");

		(FARPROC &)Functions.m_fGetNativeSystemInfo = GetProcAddress(g_pKernel32, "GetNativeSystemInfo");
#if !defined(DMibSanitizerEnabled_Address) && !defined(DArchitecture_arm64)
		(FARPROC &)Functions.m_fAddVectoredExceptionHandler = GetProcAddress(g_pKernel32, "AddVectoredExceptionHandler");
		(FARPROC &)Functions.m_fRemoveVectoredExceptionHandler = GetProcAddress(g_pKernel32, "RemoveVectoredExceptionHandler");
#endif

		(FARPROC &)Functions.m_fSetProcessUserModeExceptionPolicy = GetProcAddress(g_pKernel32, "SetProcessUserModeExceptionPolicy");
		(FARPROC &)Functions.m_fGetProcessUserModeExceptionPolicy = GetProcAddress(g_pKernel32, "GetProcessUserModeExceptionPolicy");

		(FARPROC &)Functions.m_pKiUserApcDispatcher = GetProcAddress(g_pNtDll, "KiUserApcDispatcher");
		(FARPROC &)Functions.m_pKiUserCallbackDispatcher = GetProcAddress(g_pNtDll, "KiUserCallbackDispatcher");

		(FARPROC &)Functions.m_fWineGetVersion = GetProcAddress(g_pNtDll, "wine_get_version");

		(FARPROC &)Functions.m_fLargePageMinimum = GetProcAddress(g_pKernel32, "GetLargePageMinimum");

		(FARPROC &)Functions.m_fVirtualAllocExNuma = GetProcAddress(g_pKernel32, "VirtualAllocExNuma");
		(FARPROC &)Functions.m_fGetNumaNodeProcessorMaskEx = GetProcAddress(g_pKernel32, "GetNumaNodeProcessorMaskEx");
		(FARPROC &)Functions.m_fSetThreadGroupAffinity = GetProcAddress(g_pKernel32, "SetThreadGroupAffinity");

		(FARPROC &)Functions.m_fWTSGetActiveConsoleSessionId = GetProcAddress(g_pKernel32, "WTSGetActiveConsoleSessionId");

		(FARPROC &)Functions.m_fCreateProcessWithTokenW = GetProcAddress(g_pAdvAPI32, "CreateProcessWithTokenW");
		(FARPROC &)Functions.m_fCreateSymbolicLinkW = GetProcAddress(g_pKernel32, "CreateSymbolicLinkW");
		(FARPROC &)Functions.m_fCreateHardLinkW = GetProcAddress(g_pKernel32, "CreateHardLinkW");

		(FARPROC &)Functions.m_fWow64DisableWow64FsRedirection = GetProcAddress(g_pKernel32, "Wow64DisableWow64FsRedirection");
		(FARPROC &)Functions.m_fWow64RevertWow64FsRedirection = GetProcAddress(g_pKernel32, "Wow64RevertWow64FsRedirection");

		(FARPROC &)Functions.m_fNtSetInformationProcess = GetProcAddress(g_pNtDll, "NtSetInformationProcess");

		(FARPROC &)Functions.m_fSetProcessInformation = GetProcAddress(g_pKernel32, "SetProcessInformation");

		(FARPROC &)Functions.m_fCancelSynchronousIo = GetProcAddress(g_pKernel32, "CancelSynchronousIo");
		(FARPROC &)Functions.m_fCancelIoEx = GetProcAddress(g_pKernel32, "CancelIoEx");

		(FARPROC &)Functions.m_fNtCreateFile = GetProcAddress(g_pNtDll, "NtCreateFile");
		(FARPROC &)Functions.m_fNtDeviceIoControlFile = GetProcAddress(g_pNtDll, "NtDeviceIoControlFile");
		(FARPROC &)Functions.m_fNtSetInformationFile = GetProcAddress(g_pNtDll, "NtSetInformationFile");
		(FARPROC &)Functions.m_fRtlNtStatusToDosError = GetProcAddress(g_pNtDll, "RtlNtStatusToDosError");
		(FARPROC &)Functions.m_fNtCreateWaitCompletionPacket = GetProcAddress(g_pNtDll, "NtCreateWaitCompletionPacket");
		(FARPROC &)Functions.m_fNtAssociateWaitCompletionPacket = GetProcAddress(g_pNtDll, "NtAssociateWaitCompletionPacket");
		(FARPROC &)Functions.m_fNtCancelWaitCompletionPacket = GetProcAddress(g_pNtDll, "NtCancelWaitCompletionPacket");

		(FARPROC &)Functions.m_fNtQuerySystemInformation = GetProcAddress(g_pNtDll, "NtQuerySystemInformation");

		(FARPROC &)Functions.m_fNtGetNextThread = GetProcAddress(g_pNtDll, "NtGetNextThread");

		(FARPROC &)Functions.m_fGetThreadId = GetProcAddress(g_pKernel32, "GetThreadId");
		(FARPROC &)Functions.m_fSetThreadDescription = GetProcAddress(g_pKernel32, "SetThreadDescription");

		(FARPROC &)Functions.m_fNtQueryInformationProcess = GetProcAddress(g_pNtDll, "NtQueryInformationProcess");
		(FARPROC &)Functions.m_fLdrDisableThreadCalloutsForDll = GetProcAddress(g_pNtDll, "LdrDisableThreadCalloutsForDll");
		(FARPROC &)Functions.m_fRtlGetVersion = GetProcAddress(g_pNtDll, "RtlGetVersion");

		(FARPROC &)Functions.m_fGetFileInformationByHandleEx = GetProcAddress(g_pKernel32, "GetFileInformationByHandleEx");

		(FARPROC &)Functions.m_fPrivIsDllSynchronizationHeld = GetProcAddress(g_pKernel32, "PrivIsDllSynchronizationHeld");

		(FARPROC &)Functions.m_fSystemTimeToTzSpecificLocalTimeEx = GetProcAddress(g_pKernel32, "SystemTimeToTzSpecificLocalTimeEx");
		(FARPROC &)Functions.m_fTzSpecificLocalTimeToSystemTimeEx = GetProcAddress(g_pKernel32, "TzSpecificLocalTimeToSystemTimeEx");
		(FARPROC &)Functions.m_fGetTimeZoneInformationForYear = GetProcAddress(g_pKernel32, "GetTimeZoneInformationForYear");

		g_VersionInfo.dwOSVersionInfoSize = sizeof(g_VersionInfo);
		if (Functions.m_fRtlGetVersion)
			Functions.m_fRtlGetVersion((PRTL_OSVERSIONINFOW)&g_VersionInfo);
		else
			GetVersionExW((OSVERSIONINFO *)&g_VersionInfo);

		CSystem::ms_PlatformVersion = g_VersionInfo.dwMajorVersion * 10'000'000 + g_VersionInfo.dwMinorVersion * 1'000'000 + g_VersionInfo.dwBuildNumber;
	}
}

NAtomic::TCAtomic<smint> g_bDoneMalterlibInitAll {0};

extern "C" void __cdecl __security_init_cookie(void);

namespace NLocal
{
	// NOLINTBEGIN(malterlib-variable-naming): the declarations of the Windows SDK, with their names
	// NOLINTBEGIN(malterlib-type-naming): the names in the Windows headers
	// NOLINTBEGIN(malterlib-conceptual-prefix): the declarations of the Windows SDK, with their names
	typedef enum
	{
		StateInitialized
		, StateReady
		, StateRunning
		, StateStandby
		, StateTerminated
		, StateWait
		, StateTransition
		, StateUnknown
	} THREAD_STATE;

	typedef enum
	{
		Executive
		, FreePage
		, PageIn
		, PoolAllocation
		, DelayExecution
		, Suspended
		, UserRequest
		, WrExecutive
		, WrFreePage
		, WrPageIn
		, WrPoolAllocation
		, WrDelayExecution
		, WrSuspended
		, WrUserRequest
		, WrEventPair
		, WrQueue
		, WrLpcReceive
		, WrLpcReply
		, WrVirtualMemory
		, WrPageOut
		, WrRendezvous
		, Spare2
		, Spare3
		, Spare4
		, Spare5
		, Spare6
		, WrKernel
		, MaximumWaitReason
	} KWAIT_REASON;

	typedef struct _VM_COUNTERS
	{
		SIZE_T PeakVirtualSize;
		SIZE_T VirtualSize;
		ULONG PageFaultCount;
		SIZE_T PeakWorkingSetSize;
		SIZE_T WorkingSetSize;
		SIZE_T QuotaPeakPagedPoolUsage;
		SIZE_T QuotaPagedPoolUsage;
		SIZE_T QuotaPeakNonPagedPoolUsage;
		SIZE_T QuotaNonPagedPoolUsage;
		SIZE_T PagefileUsage;
		SIZE_T PeakPagefileUsage;
	} VM_COUNTERS, *PVM_COUNTERS;

	typedef struct _SYSTEM_THREAD
	{
		LARGE_INTEGER KernelTime;
		LARGE_INTEGER UserTime;
		LARGE_INTEGER CreateTime;
		ULONG WaitTime;
		PVOID StartAddress;
		CLIENT_ID ClientId;
		KPRIORITY Priority;
		KPRIORITY BasePriority;
		ULONG ContextSwitchCount;
		THREAD_STATE State;
		KWAIT_REASON WaitReason;
		DWORD Reserved;
	} SYSTEM_THREAD, *PSYSTEM_THREAD;

	typedef struct _SYSTEM_PROCESS_INFORMATION
	{
		ULONG NextEntryOffset;
		ULONG NumberOfThreads;
		ULONG Reserved1[6];
		LARGE_INTEGER CreateTime;
		LARGE_INTEGER UserTime;
		LARGE_INTEGER KernelTime;
		UNICODE_STRING ImageName;
		KPRIORITY BasePriority;
		HANDLE UniqueProcessId;
		HANDLE InheritedFromUniqueProcessId;
		ULONG HandleCount;
		ULONG SessionId;
		ULONG PageDirectoryBase;
		VM_COUNTERS VirtualMemoryCounters;
		SIZE_T PrivatePageCount;
		IO_COUNTERS IoCounters;
		SYSTEM_THREAD Threads[1];
	} SYSTEM_PROCESS_INFORMATION, *PSYSTEM_PROCESS_INFORMATION;

	typedef enum _SYSTEM_INFORMATION_CLASS
	{
		SystemBasicInformation                  // 0
		, SystemProcessorInformation            // 1
		, SystemPerformanceInformation          // 2
		, SystemTimeOfDayInformation            // 3
		, SystemPathInformation                 // 4
		, SystemProcessInformation              // 5
		, SystemCallCountInformation            // 6
		, SystemDeviceInformation               // 7
		, SystemProcessorPerformanceInformation // 8
		, SystemFlagsInformation                // 9
		, SystemCallTimeInformation             // 10
		, SystemModuleInformation               // 11
		, SystemLocksInformation                // 12
		, SystemStackTraceInformation           // 13
		, SystemPagedPoolInformation            // 14
		, SystemNonPagedPoolInformation         // 15
		, Undocumented_SystemHandleInformation  // 16
		, SystemObjectInformation               // 17
		, SystemPageFileInformation             // 18
		, SystemVdmInstemulInformation          // 19
		, SystemVdmBopInformation               // 20
		, SystemFileCacheInformation            // 21
		, SystemPoolTagInformation              // 22
		, SystemInterruptInformation            // 23
		, SystemDpcBehaviorInformation          // 24
		, SystemFullMemoryInformation           // 25
		, SystemLoadGdiDriverInformation        // 26
		, SystemUnloadGdiDriverInformation      // 27
		, SystemTimeAdjustmentInformation       // 28
		, SystemSummaryMemoryInformation        // 29
		, SystemNextEventIdInformation          // 30
		, SystemEventIdsInformation             // 31
		, SystemCrashDumpInformation            // 32
		, SystemExceptionInformation            // 33
		, SystemCrashDumpStateInformation       // 34
		, SystemKernelDebuggerInformation       // 35
		, SystemContextSwitchInformation        // 36
		, SystemRegistryQuotaInformation        // 37
		, SystemExtendServiceTableInformation   // 38
		, SystemPrioritySeperation              // 39
		, SystemPlugPlayBusInformation          // 40
		, SystemDockInformation                 // 41
		, SystemPowerInformation                // 42
		, SystemProcessorSpeedInformation       // 43
		, SystemCurrentTimeZoneInformation      // 44
		, SystemLookasideInformation            // 45
	} SYSTEM_INFORMATION_CLASS, *PSYSTEM_INFORMATION_CLASS;

	// NOLINTEND(malterlib-conceptual-prefix)
	// NOLINTEND(malterlib-type-naming)
	// NOLINTEND(malterlib-variable-naming)
}

void fg_EnumProcessThreads(TCFunctionNoAlloc<void (umint _ThreadID)> const &_fOnThread);

void fg_InitMalterlibAllEnumOtherThreads()
{
	umint ThisUID = NSys::fg_Thread_GetCurrentUID();
	fg_EnumProcessThreads
		(
			[&](umint _ThreadID)
			{
				fg_GetLocalSys()->f_ThreadLocalCreateThread(_ThreadID, ThisUID);
			}
		)
	;
}

void fg_EnumProcessThreadsInternal(TCFunctionNoAlloc<bool (umint _ThreadID, HANDLE _pThread)> const &_fOnThread)
{
	umint ThisUID = NSys::fg_Thread_GetCurrentUID();
	uint32 CurrentProcess = GetCurrentProcessId();

	//
	if (NLocal::g_OptionalFunctions.m_fNtGetNextThread && NLocal::g_OptionalFunctions.m_fGetThreadId)
	{
		auto pCurrentProcess = GetCurrentProcess();
		HANDLE pThread = nullptr;
		NLocal::g_OptionalFunctions.m_fNtGetNextThread(pCurrentProcess, nullptr, THREAD_QUERY_INFORMATION | THREAD_GET_CONTEXT | THREAD_SUSPEND_RESUME, 0, 0, &pThread);
		while (pThread)
		{
			auto ThreadID = NLocal::g_OptionalFunctions.m_fGetThreadId(pThread);

			bool bCloseHandle = true;
			if (ThreadID && ThreadID != ThisUID)
				bCloseHandle = !_fOnThread(ThreadID, pThread);
			HANDLE pPreviousThread = pThread;
			pThread = nullptr;
			NLocal::g_OptionalFunctions.m_fNtGetNextThread(pCurrentProcess, pPreviousThread, THREAD_QUERY_INFORMATION | THREAD_GET_CONTEXT | THREAD_SUSPEND_RESUME, 0, 0, &pThread);
			if (bCloseHandle)
				CloseHandle(pPreviousThread);
		}

		return;
	}

	while (NLocal::g_OptionalFunctions.m_fNtQuerySystemInformation)
	{
		DWORD NeededSize = 0;
		NLocal::g_OptionalFunctions.m_fNtQuerySystemInformation(SystemProcessInformation, nullptr, 0, &NeededSize);
		if (!NeededSize)
			break;

		NeededSize *= 2;
		TCVector<uint8, NMemory::CAllocator_VirtualNoTracking> Data;
		Data.f_SetLen(NeededSize);
		NLocal::SYSTEM_PROCESS_INFORMATION *pInfo = (NLocal::SYSTEM_PROCESS_INFORMATION *)Data.f_GetArray();

		if (NLocal::g_OptionalFunctions.m_fNtQuerySystemInformation(SystemProcessInformation, pInfo, NeededSize, &NeededSize))
			break;

		int32 SizeLeft = NeededSize;
		while (SizeLeft > 0)
		{
			if ((umint)pInfo->UniqueProcessId == CurrentProcess)
			{
				for (umint iThread = 0; iThread < pInfo->NumberOfThreads; ++iThread)
				{
					auto &Thread = pInfo->Threads[iThread];
					umint ThreadID = (umint)Thread.ClientId.UniqueThread;
					if (Thread.State != NLocal::StateTerminated && ThreadID != ThisUID)
						_fOnThread((umint)ThreadID, nullptr);
				}
				return;
			}

			if (!pInfo->NextEntryOffset)
				break;
			SizeLeft -= pInfo->NextEntryOffset;
			pInfo = (NLocal::SYSTEM_PROCESS_INFORMATION *)((umint)pInfo + pInfo->NextEntryOffset);
		}
		break;
	}

	{
		HANDLE pSnapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, GetCurrentProcessId());
		if (pSnapshot != INVALID_HANDLE_VALUE)
		{
			THREADENTRY32 ThreadEntry;
			ThreadEntry.dwSize = sizeof(ThreadEntry);
			if (Thread32First(pSnapshot, &ThreadEntry))
			{
				do
				{
					if
					(
						(ThreadEntry.dwSize >= (FIELD_OFFSET(THREADENTRY32, th32OwnerProcessID) + sizeof(ThreadEntry.th32OwnerProcessID)))
						&& ThreadEntry.th32OwnerProcessID == CurrentProcess
						&& ThreadEntry.th32ThreadID != ThisUID
					)
					{
						//DMibTrace("Process {} Thread {}\n", ThreadEntry.th32OwnerProcessID, ThreadEntry.th32ThreadID);
						_fOnThread(ThreadEntry.th32ThreadID, nullptr);
					}
					ThreadEntry.dwSize = sizeof(ThreadEntry);
				}
				while (Thread32Next(pSnapshot, &ThreadEntry));
			}
			CloseHandle(pSnapshot);
		}
	}
}

namespace
{
	struct CEnumThreadEntry
	{
		umint m_ThreadID;
		HANDLE m_pThread;
	};

	struct CEnumThreadEntrySort
	{
		COrdering_Partial operator () (CEnumThreadEntry const &_Left, CEnumThreadEntry const &_Right) const;

		COrdering_Partial operator () (CEnumThreadEntry const &_Left, umint _Right) const;

		COrdering_Partial operator () (umint _Left, CEnumThreadEntry const &_Right) const;
	};

	COrdering_Partial CEnumThreadEntrySort::operator () (CEnumThreadEntry const &_Left, CEnumThreadEntry const &_Right) const
	{
		return _Left.m_ThreadID <=> _Right.m_ThreadID;
	}

	COrdering_Partial CEnumThreadEntrySort::operator () (CEnumThreadEntry const &_Left, umint _Right) const
	{
		return _Left.m_ThreadID <=> _Right;
	}

	COrdering_Partial CEnumThreadEntrySort::operator () (umint _Left, CEnumThreadEntry const &_Right) const
	{
		return _Left <=> _Right.m_ThreadID;
	}

	bool fg_ThreadReady(HANDLE _pThread, bool &o_bValid)
	{
		NLocal::THREAD_BASIC_INFORMATION ThreadInfo;
		if
		(
			!NT_SUCCESS
			(
				NLocal::g_OptionalFunctions.m_fNtQueryInformationThread(_pThread, (::THREADINFOCLASS)NLocal::ThreadBasicInformation, &ThreadInfo, sizeof(NLocal::THREAD_BASIC_INFORMATION), 0)
			)
		)
		{
			return false;
		}
		CUndocumentedTEB *pOtherTEB = (CUndocumentedTEB *)ThreadInfo.TebBaseAddress;
		if (!pOtherTEB)
			return false;

		if (NLocal::g_VersionInfo.dwMajorVersion >= 10 && (pOtherTEB->LoaderWorker || pOtherTEB->SkipThreadAttach))
			o_bValid = false;

		return true;
	}
}

void fg_EnumProcessThreads(TCFunctionNoAlloc<void (umint _ThreadID)> const &_fOnThread)
{
	// Enum threads
	//	Suspend thread
	// Repeat until no change
	// Let user do thread manipulation
	// Resume threads

	struct CState
	{
		TCVector<CEnumThreadEntry, NMemory::CAllocator_VirtualNoTracking> m_Threads;
		umint m_nEnum = 0;
		umint m_nSuspend = 0;
		umint m_nReady = 0;
		umint m_nOpen = 0;
		bool m_bDoneSomething = true;
	};

	CState State;

	while (State.m_bDoneSomething)
	{
		State.m_bDoneSomething = false;
		umint nStartingThreads = State.m_Threads.f_GetLen();
		++State.m_nEnum;
		fg_EnumProcessThreadsInternal
			(
				[&](umint _ThreadID, HANDLE _pThread) -> bool
				{
					if (State.m_Threads.f_BinarySearch(CEnumThreadEntrySort(), _ThreadID, nStartingThreads) >= 0)
						return false;
					State.m_bDoneSomething = true;
					bool bOwnThread = !_pThread;
					if (!_pThread)
					{
						_pThread = OpenThread(THREAD_QUERY_INFORMATION | THREAD_GET_CONTEXT | THREAD_SUSPEND_RESUME, false, _ThreadID);
						if (!_pThread)
						{
							++State.m_nOpen;
							return false;
						}
					}
					if (SuspendThread(_pThread) == 0xFFFFFFFF)
					{
						FILETIME CreationTime = {0};
						FILETIME ExitTime = {0};
						FILETIME KernelTime = {0};
						FILETIME UserTime = {0};

						GetThreadTimes(_pThread, &CreationTime, &ExitTime, &KernelTime, &UserTime);

						if (bOwnThread)
							CloseHandle(_pThread);

						if (ExitTime.dwHighDateTime != 0 || ExitTime.dwLowDateTime != 0)
						{
							// Thread has exited, so we are not interested in it
							auto &NewThread = State.m_Threads.f_Insert();
							NewThread.m_ThreadID = _ThreadID;
							NewThread.m_pThread = nullptr;
						}
						++State.m_nSuspend;
						return false;
					}
					bool bValid = true;
					if (!fg_ThreadReady(_pThread, bValid))
					{
						ResumeThread(_pThread);
						if (bOwnThread)
							CloseHandle(_pThread);
						++State.m_nReady;
						return false;
					}
					if (!bValid)
					{
						ResumeThread(_pThread);
						if (bOwnThread)
							CloseHandle(_pThread);
						auto &NewThread = State.m_Threads.f_Insert();
						NewThread.m_ThreadID = _ThreadID;
						NewThread.m_pThread = nullptr;
						return false;
					}

					auto &NewThread = State.m_Threads.f_Insert();
					NewThread.m_ThreadID = _ThreadID;
					NewThread.m_pThread = _pThread;
					return true;
				}
			)
		;
		State.m_Threads.f_Sort(CEnumThreadEntrySort());
	}

	for (auto &Thread : State.m_Threads)
	{
		if (Thread.m_pThread)
			_fOnThread(Thread.m_ThreadID);
	}

	for (auto &Thread : State.m_Threads)
	{
		if (Thread.m_pThread)
		{
			ResumeThread(Thread.m_pThread);
			CloseHandle(Thread.m_pThread);
		}
	}
}

void fg_CheckProcessStop()
{
	using namespace NStr;
	ch16 OutputVariable[257];
	uint32 Size = GetEnvironmentVariableW(L"MalterlibLaunchStopProcess", OutputVariable, 256);

	if (!Size || Size > 256)
		return;

	NStr::CFWStr256 Value(OutputVariable, Size);

	uint32 ProcessID = Value.f_ToInt(uint32(0));
	if (!ProcessID)
	{
		fg_ConsoleOutputHelper<CFWStr256, CFStr256>("Invalid process ID\n", STD_ERROR_HANDLE, true);
		NMib::NSys::fg_TerminateProcess(1);
		return;
	}

	FreeConsole();
	if (!AttachConsole(ProcessID))
	{
		fg_ConsoleOutputHelper<CFWStr256, CFStr256>(fg_Format<CFStr256>("Failed to attach to console: {}\n", NMib::NPlatform::fg_Win32_GetLastErrorStr()), STD_ERROR_HANDLE, true);
		NMib::NSys::fg_TerminateProcess(1);
		return;
	}

	// Disable Ctrl-C handling for our program
	SetConsoleCtrlHandler(nullptr, true);

	if (!GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, ProcessID))
	{
		fg_ConsoleOutputHelper<CFWStr256, CFStr256>(fg_Format<CFStr256>("Failed to generate CTRL_BREAK_EVENT: {}\n", NMib::NPlatform::fg_Win32_GetLastErrorStr()), STD_ERROR_HANDLE, true);
		NMib::NSys::fg_TerminateProcess(1);
		return;
	}

	FreeConsole();

	NMib::NSys::fg_TerminateProcess(0);
}

void fg_MakeTlsActive();

#if DMibConfig_EnableRepoDebugInfo
extern "C" ch8 const g_Malterlib_RepoInfo[];
#endif

inline_never void fg_InitMalterlibAllInternalComplex(void *_pInstance)
{
	using namespace NMib::NThread::NPlatform;

	fg_LoadFunctionPointers();

	{
		auto pTeb = fg_GetTEB();
		UndocumentedPEB *pPeb = fg_GetPEB(pTeb);

		if (_pInstance == nullptr || _pInstance == pPeb->ImageBaseAddress)
		{
			g_bIsDll = false;
			g_pDllInstanceHandle = (HINSTANCE)(pPeb->ImageBaseAddress);
		}
		else
		{
			g_bIsDll = true;
			g_pDllInstanceHandle = (HINSTANCE)_pInstance;
		}
	}

	// Windows runs the threads it creates for console events only after the program has loaded, so none of them can come before this.
	if (!g_bIsDll)
		NMib::NPlatform::fg_InstallConsoleStopHandling();

	fg_CheckProcessStop();

	fg_Windows_InitCrossModule();

	fg_CreateMalterlib();

	fg_FixFunctionPointers_Alloc();

	umint ThisUID = NSys::fg_Thread_GetCurrentUID();
	fg_GetLocalSys()->f_ThreadLocalCreateThread(ThisUID, 0);

	fg_InitMalterlibAllEnumOtherThreads();

	g_bDoneMalterlibInitAll.f_FetchAdd(1);

	fg_GetLocalSys()->f_InitModuleThreaded();

	NSys::fg_Compiler_MakeActive(&g_OffsetThreadLocalOffset);
	NSys::fg_Compiler_MakeActive(&g_DebugTIB);
#if DMibConfig_EnableRepoDebugInfo
	NSys::fg_Compiler_MakeActive(&g_Malterlib_RepoInfo);
#endif

	fg_MakeTlsActive();

	g_bDoneMalterlibInitAll.f_FetchAdd(1);
}

inline_never bool __cdecl fg_InitMalterlibAllInternal(void *_pInstance)
{
	smint Expected = 0;
	if (!g_bDoneMalterlibInitAll.f_CompareExchangeStrong(Expected, 1))
		return false;

	if (!NMib::NSys::fg_HW_MeetsMinimumRequirements())
	{
		MessageBoxA
			(
				NULL
				, "Your computer does not meet the minimum system requirements for this application.\n\nPlease upgrade or use a newer computer."
				, "Malterlib based application"
				, MB_ICONERROR | MB_OK
			)
		;
		NMib::NSys::fg_TerminateProcess(0);
	}

	// Init security cookies the first thing we do

	fg_FixFunctionPointers();

	// We need to keep this function as simple as possible so no security cookie is inserted in this function
	__security_init_cookie();

	fg_InitMalterlibAllInternalComplex(_pInstance);
	return true;
}

void __cdecl fg_InitMalterlibAll(void *_pInstance)
{
	fg_InitMalterlibAllInternal(_pInstance);
}

void * __cdecl fg_MalterlibAllocNonTracked(size_t _Size)
{
	umint Size = _Size;
	void *pMem = CAllocator_NonTrackedHeap::f_Alloc(Size);
	memset(pMem, 0, _Size);
	return pMem;
}

bool NMib::NPlatform::fg_ThisThreadOwnsDllLock()
{
	if (NLocal::g_OptionalFunctions.m_fPrivIsDllSynchronizationHeld)
	{
		BOOL bHeld = false;
		NLocal::g_OptionalFunctions.m_fPrivIsDllSynchronizationHeld(&bHeld);
		return bHeld != 0;
	}
	UndocumentedPEB *pPeb = fg_GetPEB(fg_GetTEB());
	return (uint32)(umint)pPeb->LoaderLock->OwningThread == GetCurrentThreadId();
}

namespace
{
	bool g_bTerminatedThread = false;
	bool g_bCheckedTerminatedThread = false;

	bool fg_CheckTerminatedThread()
	{
		if (g_bCheckedTerminatedThread)
			return g_bTerminatedThread;
		g_bCheckedTerminatedThread = true;
		bool bTerminatedThread = false;
		umint nThreads = 0;
		fg_GetSys()->f_ThreadEnum
			(
				[&](umint _ThreadID)
				{
					++nThreads;
					HANDLE pThread = OpenThread(THREAD_QUERY_INFORMATION | THREAD_GET_CONTEXT, false, _ThreadID);
					if (!pThread)
					{
						//DMibTraceSafe("BAD thread: {}\n", _ThreadID);
						bTerminatedThread = true;
					}
					else
					{
						NLocal::THREAD_BASIC_INFORMATION ThreadInfo;
						if
						(
							NT_SUCCESS
							(
								NLocal::g_OptionalFunctions.m_fNtQueryInformationThread
								(
									pThread
									, (::THREADINFOCLASS)NLocal::ThreadBasicInformation
									, &ThreadInfo
									, sizeof(NLocal::THREAD_BASIC_INFORMATION)
									, 0
								)
							)
						)
						{
							//DMibTraceSafe("Good thread: {}\n", _ThreadID);
						}
						else
						{
							//DMibTraceSafe("BAD thread 2: {}\n", _ThreadID);
							bTerminatedThread = true;
						}

						CloseHandle(pThread);
					}
				}
			)
		;

		if (nThreads > 1)
		{
			//DMibTraceSafe("More than one thread at exit: {}\n", nThreads);
			bTerminatedThread = true;
		}

		g_bTerminatedThread = bTerminatedThread;
		return bTerminatedThread;
	}

	bool fg_TerminatedThread()
	{
		//if (g_bIsDll)
		{
			if (NLocal::g_OptionalFunctions.m_fLdrDisableThreadCalloutsForDll)
			{
				auto Ret = NLocal::g_OptionalFunctions.m_fLdrDisableThreadCalloutsForDll((void *)(umint)1);

				// Due to an implementation detail in ntdll.dll this means that the process is currently exiting
				if (Ret == 0)
					return fg_CheckTerminatedThread();
			}
		}

		return false;
	}

#if DMibEnableSafeCheck > 0
	// Wait at most 250 ms for a snapshot of other registered threads to exit while diagnostics and TLS are still available.
	void fg_WaitForOtherRegisteredThreads()
	{
		constexpr umint c_MaxThreads = 64;
		umint Threads[c_MaxThreads];
		umint nThreads = 0;
		umint ThisUID = NSys::fg_Thread_GetCurrentUID();
		fg_GetSys()->f_ThreadEnum
			(
				[&](umint _ThreadID)
				{
					if (_ThreadID != ThisUID && nThreads < c_MaxThreads)
						Threads[nThreads++] = _ThreadID;
				}
			)
		;

		DWORD Deadline = GetTickCount() + 250;
		for (umint iThread = 0; iThread < nThreads; ++iThread)
		{
			int32 Remaining = (int32)(Deadline - GetTickCount());
			if (Remaining <= 0)
				return;

			HANDLE pThread = OpenThread(SYNCHRONIZE, false, (DWORD)Threads[iThread]);
			if (!pThread)
				continue;

			WaitForSingleObject(pThread, (DWORD)Remaining);
			CloseHandle(pThread);
		}
	}
#endif
}

void __cdecl fg_MalterlibFreeNonTracked(void *_pMem)
{
	if (!fg_TerminatedThread()) // If thread was terminated incorretly it's not safe to delete memory
		CAllocator_NonTrackedHeap::f_FreeNoSize(_pMem);
}

extern NMib::NAtomic::TCAtomic<bool> g_bSysDeleted;

namespace
{
	constinit bool g_bThreadLocalContextDestroyed = false;

	void fg_NotifyThreadDetached()
	{
		auto ReportControlThread = g_OnScopeExit / []
			{
				NMib::NPlatform::fg_OnConsoleControlThreadDetached();
			}
		;

		if (g_bThreadLocalContextDestroyed)
			return;

		fg_GetLocalSys()->f_OnThreadDestroyed();
		NThread::NPlatform::CWindowsCrossModuleProcessInfo::fs_DestroyThreadInfo();
	}
}

// wow64 allocates temporary exception/context records on the 32-bit stack a few hundred
// bytes below the stack pointer that was captured when the 64-bit loader called into
// 32-bit code. Loader callbacks are entered right at that pointer, so everything they
// call lives inside this scratch zone and can be overwritten at any time (observed up to
// ~0xC00 bytes below the callout point; a /GS cookie check then fastfails the process
// with 0xC0000409). The callback trampolines below open a stack gap so all real work
// runs below the zone. The trampolines themselves must not carry a /GS cookie (their
// frames stay inside the zone) and the bodies must not inline back into them.
// For DLLs the CRT's own dllmain_dispatch/init code between _pRawDllMain and the TLS
// callbacks still runs inside the zone; that exposure is inherent to every x86 DLL and
// cannot be wrapped from here.

#ifdef DArchitecture_x86
namespace
{
	// Escaping the gap address through a volatile global stops the optimizer from
	// shrinking the allocation (volatile local accesses alone do not preserve its size).
	void * volatile g_pLoaderStackGapEscape;
}
#endif

inline_never BOOL WINAPI fg_MalterlibDllMainBody(HANDLE _pInstance, DWORD _Reason, void *_pReserved)
{
	using namespace NMib::NThread::NPlatform;

	if (_Reason == DLL_PROCESS_ATTACH)
	{
		fg_InitMalterlibAllInternal(_pInstance);
		//DMibDTraceSafe("fg_MalterlibDllMain({}): Process attach {} {}\r\n", NSys::fg_Thread_GetCurrentUID(), _pInstance, _pReserved);
		++gs_LibraryRefCount;
	}
	else if (_Reason == DLL_PROCESS_DETACH)
	{
		//DMibDTraceSafe("fg_MalterlibDllMain({}): Process detach {} {}\r\n", NSys::fg_Thread_GetCurrentUID(), _pInstance, _pReserved);
	}
	else if (_Reason == DLL_THREAD_ATTACH)
	{
		//DMibDTraceSafe("fg_MalterlibDllMain({}): Thread attach {} {}\r\n", NSys::fg_Thread_GetCurrentUID(), _pInstance, _pReserved);
	}
	else if (_Reason == DLL_THREAD_DETACH)
		fg_NotifyThreadDetached();

	return 1;
}

extern "C" mark_no_stack_protector inline_never BOOL WINAPI fg_MalterlibDllMain(HANDLE _pInstance, DWORD _Reason, void *_pReserved)
{
#ifdef DArchitecture_x86
	g_pLoaderStackGapEscape = _alloca(0x1800);
#endif
	return fg_MalterlibDllMainBody(_pInstance, _Reason, _pReserved);
}

extern "C" BOOL (WINAPI * const _pRawDllMain)(HANDLE _pInstance, DWORD _Reason, LPVOID _pReserved) = &fg_MalterlibDllMain;

inline_never void NTAPI fg_TLSCallbackBody(void *_pInstance, DWORD _Reason, void *_pReserved)
{
	using namespace NMib::NThread::NPlatform;

	if (_Reason == DLL_PROCESS_ATTACH)
	{
		fg_InitMalterlibAllInternal(_pInstance);
		//DMibDTraceSafe("fg_TLSCallback({}): Process attach {} {} {}\r\n", NSys::fg_Thread_GetCurrentUID(), _pInstance, _pReserved, g_bIsDll);
	}
	else if (_Reason == DLL_PROCESS_DETACH)
	{
		g_bProcessDetached = true;
		if (!g_bSysDeleted && !g_bIsDll)
		{
			if (fg_CheckTerminatedThread())
				return;
			fg_DestroyMalterlib();
			//fg_GetLocalSys()->f_OnThreadDestroyed();

			//DMibDTraceSafe("fg_TLSCallback({}): Process detach {} {} {}\r\n", NSys::fg_Thread_GetCurrentUID(), _pInstance, _pReserved, g_bIsDll);
		}
	}
	else if (_Reason == DLL_THREAD_ATTACH)
	{
		//DMibDTraceSafe("fg_TLSCallback({}): Thread attach {} {} {}\r\n", NSys::fg_Thread_GetCurrentUID(), _pInstance, _pReserved, g_bIsDll);
		if (!g_bSysDeleted && !g_bThreadLocalContextDestroyed)
		{
			// Seems to be needed in Wine to wait until dll/process initialization is done (Windows does not start new threads in Ldr code).
			while (g_bDoneMalterlibInitAll.f_Load() < 2)
				Sleep(1);
			umint ParentThread = (umint)NSys::fg_Thread_GetLocal(gs_ThreadLocalParentThread);
			fg_GetLocalSys()->f_OnThreadCreated(NSys::fg_Thread_GetCurrentUID(), ParentThread);
		}
	}
	else if (_Reason == DLL_THREAD_DETACH && !g_bIsDll)
		fg_NotifyThreadDetached();
}

mark_no_stack_protector inline_never void NTAPI fg_TLSCallback(void *_pInstance, DWORD _Reason, void *_pReserved)
{
#ifdef DArchitecture_x86
	g_pLoaderStackGapEscape = _alloca(0x1800);
#endif
	fg_TLSCallbackBody(_pInstance, _Reason, _pReserved);
}

extern "C" mark_no_stack_protector inline_never BOOL NTAPI fg_MalterlibDllMainCallback(void *_pInstance, DWORD _Reason, void *_pReserved)
{
#ifdef DArchitecture_x86
	g_pLoaderStackGapEscape = _alloca(0x1800);
#endif
	if (_Reason == DLL_PROCESS_DETACH && !g_bSysDeleted && g_bIsDll && _pReserved)
	{
		if (fg_CheckTerminatedThread())
		{
			//DMibTraceSafe("DETECTED thread TERMINATION, not running C cleanup\n", 0);
			return true;
		}
	}
	fg_TLSCallback(_pInstance, _Reason, _pReserved);
	return false;
}

// put a pointer in a special segment

#ifdef _M_IX86
#	pragma comment (linker, "/INCLUDE:__tls_used")
#else
#	pragma comment (linker, "/INCLUDE:_tls_used")
#endif

#pragma section(".CRT$XLB",long,read)

extern "C" __declspec(allocate(".CRT$XLB")) PIMAGE_TLS_CALLBACK g_MalterlibTlsCallback = fg_TLSCallback;

void fg_MakeTlsActive()
{
	NSys::fg_Compiler_MakeActive(0, &g_MalterlibTlsCallback);
}

struct CThreadParameters
{
	FThreadProc *m_fProc;
	void *m_pParam;
	NStr::CStrNonTracked m_Name;
};

void fg_SetThreadName(DWORD _ThreadID, CHAR const *_pThreadName)
{
#if DMibEnableSafeCheck > 0
	fg_GetLocalSys()->f_ThreadLocalSetThreadName(_ThreadID, _pThreadName);
#endif

	// Thread descriptions support later debugger/profiler attachment on Windows 10 1607+; retain the exception protocol for attached debuggers.
	if (auto fSetThreadDescription = NLocal::g_OptionalFunctions.m_fSetThreadDescription)
	{
		WCHAR Name[256];
		if (MultiByteToWideChar(CP_UTF8, 0, _pThreadName, -1, Name, 256) > 0)
		{
			if (_ThreadID == GetCurrentThreadId())
				fSetThreadDescription(GetCurrentThread(), Name);
			else if (HANDLE pThread = OpenThread(THREAD_SET_LIMITED_INFORMATION, FALSE, _ThreadID))
			{
				fSetThreadDescription(pThread, Name);
				CloseHandle(pThread);
			}
		}
	}

	UndocumentedPEB *pPeb = fg_GetPEB(fg_GetTEB());
	if (!pPeb->BeingDebugged)
		return;

	THREADNAME_INFO ThreadNameInfo;
	ThreadNameInfo.dwType = 0x1000;
	ThreadNameInfo.szName = _pThreadName;
	ThreadNameInfo.dwThreadID = _ThreadID;
	ThreadNameInfo.dwFlags = 0;

	__try
	{
		RaiseException(MS_VC_EXCEPTION, 0, sizeof(ThreadNameInfo) / sizeof(ULONG_PTR), (ULONG_PTR *)&ThreadNameInfo);
	}
	__except(EXCEPTION_CONTINUE_EXECUTION)
	{
	}
}

DWORD WINAPI fg_MalterlibMSVC_ThreadProc(void *_pParameter)
{
	TCUniquePointer<CThreadParameters, NMemory::CAllocator_NonTrackedHeap> pThreadParameters = fg_Explicit((CThreadParameters *)_pParameter);
	FThreadProc *fProc = pThreadParameters->m_fProc;
	void *pParam = pThreadParameters->m_pParam;
	fg_SetThreadName(GetCurrentThreadId(), pThreadParameters->m_Name);
	pThreadParameters.f_Clear();
	return fProc(pParam);
}

namespace
{
	int fg_TranslateThreadPrio(EExecutionPriority _Priority)
	{
		int Prio = THREAD_PRIORITY_NORMAL;
		if (_Priority < EExecutionPriority_Low)
			Prio = THREAD_PRIORITY_IDLE;
		else if (_Priority < EExecutionPriority_BelowNormal)
			Prio = THREAD_PRIORITY_LOWEST;
		else if (_Priority < EExecutionPriority_Normal)
			Prio = THREAD_PRIORITY_BELOW_NORMAL;
		else if (_Priority < EExecutionPriority_AboveNormal)
			Prio = THREAD_PRIORITY_NORMAL;
		else if (_Priority < EExecutionPriority_High)
			Prio = THREAD_PRIORITY_ABOVE_NORMAL;
		else if (_Priority < EExecutionPriority_Highest)
			Prio = THREAD_PRIORITY_HIGHEST;
		else
			Prio = THREAD_PRIORITY_TIME_CRITICAL;

		return Prio;
	}
}

void *NSys::fg_Thread_BeginDestroy(void *_pThread)
{
	HANDLE pRet = INVALID_HANDLE_VALUE;
	if (!DuplicateHandle(GetCurrentProcess(), _pThread, GetCurrentProcess(), &pRet, SYNCHRONIZE, false, 0))
		DMibErrorSystemImp((CFStr256::CFormat("Windows returned an error from DuplicateHandle: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
	return pRet;
	//return OpenThread(SYNCHRONIZE, false, (uint32)_pThread);
}

void NSys::fg_Thread_WillNotBlockUntilExit(void *_pThreadDestroyContext)
{
}

void NSys::fg_Thread_BlockUntilExit(void *_pThreadDestroyContext)
{
	if (NMib::NPlatform::fg_ThisThreadOwnsDllLock())
	{
		Sleep(10);
		return;
	}
	if (_pThreadDestroyContext != INVALID_HANDLE_VALUE)
		WaitForSingleObject(_pThreadDestroyContext, INFINITE);
}

void NSys::fg_Thread_EndDestroy(void *_pThreadDestroyContext)
{
	if (_pThreadDestroyContext != INVALID_HANDLE_VALUE)
		CloseHandle(_pThreadDestroyContext);
}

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
	TCUniquePointer<CThreadParameters, NMemory::CAllocator_NonTrackedHeap> pThreadParameters = fg_Construct();

	pThreadParameters->m_fProc = _fThreadProc;
	pThreadParameters->m_pParam = _pParam;
	pThreadParameters->m_Name = _pThreadName;

	DWORD ThreadID;
	HANDLE pThread = CreateThread(nullptr, _StackSize, fg_MalterlibMSVC_ThreadProc, pThreadParameters.f_Get(), CREATE_SUSPENDED, &ThreadID);
	if (!pThread)
		DMibErrorSystemImp((CFStr256::CFormat("Windows returned an error from CreateThread: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());

	pThreadParameters.f_Detach();

	// This is needed to fix a wine bug where the TebAddress is not set for the thread until after a while
	while (1)
	{
		NLocal::THREAD_BASIC_INFORMATION ThreadInfo;
		if
		(
			NT_SUCCESS
			(
				NLocal::g_OptionalFunctions.m_fNtQueryInformationThread(pThread, (::THREADINFOCLASS)NLocal::ThreadBasicInformation, &ThreadInfo, sizeof(NLocal::THREAD_BASIC_INFORMATION), 0)
			)
		)
		{
			if (fg_Volatile(ThreadInfo.TebBaseAddress))
				break;
		}
	}

	NSys::fg_Thread_SetLocal(ThreadID, gs_ThreadLocalParentThread, (void *)NSys::fg_Thread_GetCurrentUID());

	_ThreadID = ThreadID;
	if (_Affinity)
		SetThreadAffinityMask(pThread, _Affinity);

	fg_Thread_SetPriority(pThread, _Priority);

	if (!_bSuspended)
		ResumeThread(pThread);

	return pThread;
}

void NSys::fg_Thread_EnumOtherThreadsInProcess(NFunction::TCFunctionNoAlloc<void (umint _ThreadID)> const &_fOnThread)
{
	fg_EnumProcessThreads(_fOnThread);
}

// The Win32 start address identifies a foreign thread by the module that created it once the thread itself is gone
void const *NSys::fg_Thread_GetStartAddress(umint _ThreadID)
{
	auto fQuery = NLocal::g_OptionalFunctions.m_fNtQueryInformationThread;
	if (!fQuery)
		return nullptr;

	bool bCurrent = _ThreadID == GetCurrentThreadId();
	HANDLE pThread = bCurrent ? GetCurrentThread() : OpenThread(THREAD_QUERY_INFORMATION, false, (DWORD)_ThreadID);
	if (!pThread)
		return nullptr;

	PVOID pStart = nullptr;
	if (!NT_SUCCESS(fQuery(pThread, (::THREADINFOCLASS)NLocal::ThreadQuerySetWin32StartAddress, &pStart, sizeof(pStart), nullptr)))
		pStart = nullptr;

	if (!bCurrent)
		CloseHandle(pThread);

	return pStart;
}

void NSys::fg_Thread_Suspend(void *_pThread)
{
	if (SuspendThread(_pThread) == 0xFFFFFFFF)
		DMibErrorSystemImp((CFStr256::CFormat("Windows returned an error from SuspendThread: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
}

void NSys::fg_Thread_Resume(void *_pThread)
{
	if (ResumeThread(_pThread) == 0xFFFFFFFF)
		DMibErrorSystemImp((CFStr256::CFormat("Windows returned an error from ResumeThread: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
}

void NSys::fg_Thread_SetPriority(void *_pThread, EExecutionPriority _Priority)
{
	if (!SetThreadPriority(_pThread, fg_TranslateThreadPrio(_Priority)))
		DMibErrorSystemImp((CFStr256::CFormat("Windows returned an error from SetThreadPriority: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
}

bool NSys::fg_Thread_TrySetPriority(void *_pThread, EExecutionPriority _Priority)
{
	return SetThreadPriority(_pThread, fg_TranslateThreadPrio(_Priority)) != 0;
}

bool NSys::fg_Thread_CanRestorePriority()
{
	return true;
}

bool NSys::fg_Thread_RegisterSpawnServer(FThreadSpawnServerWake *_fWake, void *_pContext)
{
	return false; // A thread starts at normal priority whatever its creator holds, so creation is never handed off
}

void NSys::fg_Thread_UnregisterSpawnServer(void *_pContext)
{
}

void NSys::fg_Thread_ServeSpawnRequests()
{
}

void NSys::fg_Thread_SetAffinity(void *_pThread, umint _Affinity)
{
	if (!SetThreadAffinityMask(_pThread, _Affinity))
		DMibErrorSystemImp((CFStr256::CFormat("Windows returned an error from SetThreadAffinityMask: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
}

void NSys::fg_Thread_Destroy(void *_pThread)
{
	if (_pThread != INVALID_HANDLE_VALUE)
		CloseHandle(_pThread);
}

void NSys::fg_Process_SetCrossModuleMemoryManagerInterface(void *_pInterface)
{
	DMibFastCheck(!fg_GetSys()->f_IsDll());

	if (!FindAtom(str_utf16("IdsCrossModuleMemManAtom")))
	{
		AddAtomW(str_utf16("IdsCrossModuleMemManAtom"));
		umint Pointer = (umint)_pInterface;
		for (umint iBit = 0; iBit < sizeof(umint) * 8; ++iBit)
		{
			if (Pointer & (umint(1) << iBit))
				AddAtom(CFWStr128(CFWStr128::CFormat(str_utf16("IdsCrossModuleMemManAtom{}")) << iBit));
		}
	}
	else
		DMibFastCheck(false); // Should not be possible

	DMibFastCheck(fg_Process_GetCrossModuleMemoryManagerInterface() == _pInterface);
}

void *NSys::fg_Process_GetCrossModuleMemoryManagerInterface()
{
	umint Pointer = 0;
	// This needs to be named exactly like this to be compatible with old versions of library (when Malterlib was named Ids)
	if (FindAtomW(str_utf16("IdsCrossModuleMemManAtom")))
	{
		for (umint iBit = 0; iBit < sizeof(umint) * 8; ++iBit)
		{
			if (FindAtomW(CFWStr128(CFWStr128::CFormat(str_utf16("IdsCrossModuleMemManAtom{}")) << iBit)))
				Pointer |= (umint(1) << iBit);
		}
	}
	return (void *)Pointer;
}

void NSys::fg_Security_GenerateHighEntropyData(uint8 *_pData, umint _nBytes)
{
	HCRYPTPROV Provider = 0;

	// Entropy failure is unrecoverable; callers require this path not to throw.
	if (!CryptAcquireContextW(&Provider, 0, 0, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT | CRYPT_SILENT))
		DMibPDebugBreak;

	auto Cleanup = fg_OnScopeExit
		(
			[&]()
			{
				CryptReleaseContext(Provider, 0);
			}
		)
	;
	if (!CryptGenRandom(Provider, _nBytes, _pData))
		DMibPDebugBreak;
}

#include "rpc.h"
#pragma comment(lib, "rpcrt4.lib")

void NSys::fg_System_GenerateUUID(NCryptography::CUniversallyUniqueIdentifier &_UUID)
{
	UUID Ret;
	HRESULT ErrorCode = UuidCreate(&Ret);
	if (ErrorCode != RPC_S_OK)
		DMibError((CFStr256::CFormat("Windows returned an error from UuidCreate: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(ErrorCode)).f_GetStr());

	_UUID.m_TimeLow = Ret.Data1;
	_UUID.m_TimeMid = Ret.Data2;
	_UUID.m_TimeHiAndVersion = Ret.Data3;
	_UUID.m_ClockSequenceHiAndReserved = Ret.Data4[0];
	_UUID.m_ClockSquenceLow = Ret.Data4[1];
	_UUID.m_Node[0] = Ret.Data4[2];
	_UUID.m_Node[1] = Ret.Data4[3];
	_UUID.m_Node[2] = Ret.Data4[4];
	_UUID.m_Node[3] = Ret.Data4[5];
	_UUID.m_Node[4] = Ret.Data4[6];
	_UUID.m_Node[5] = Ret.Data4[7];

	DMibFastCheck
		(
			CFStr256
			(
				CFStr256::CFormat("{{{nfh,sj8,sf0}-{nfh,sj4,sf0}-{nfh,sj4,sf0}-{nfh,sj2,sf0}{nfh,sj2,sf0}-{nfh,sj2,sf0}{nfh,sj2,sf0}{nfh,sj2,sf0}{nfh,sj2,sf0}{nfh,sj2,sf0}{nfh,sj2,sf0}}")
				<< Ret.Data1
				<< Ret.Data2
				<< Ret.Data3
				<< Ret.Data4[0]
				<< Ret.Data4[1]
				<< Ret.Data4[2]
				<< Ret.Data4[3]
				<< Ret.Data4[4]
				<< Ret.Data4[5]
				<< Ret.Data4[6]
				<< Ret.Data4[7]
			)
			.f_CmpNoCase(_UUID.f_GetAsStaticString())
			== 0
		)
	;
}

NStr::CStr NSys::fg_System_GenerateUUID()
{
	UUID Ret;
	HRESULT ErrorCode = UuidCreate(&Ret);
	if (ErrorCode != RPC_S_OK)
		DMibError((CStr::CFormat("Windows returned an error from UuidCreate: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(ErrorCode)).f_GetStr());

	// {7EE072A7-458D-491f-ACCF-447AD4BE8DBF}
	return CStr
		(
			CStr::CFormat("{{{nfh,sj8,sf0}-{nfh,sj4,sf0}-{nfh,sj4,sf0}-{nfh,sj2,sf0}{nfh,sj2,sf0}-{nfh,sj2,sf0}{nfh,sj2,sf0}{nfh,sj2,sf0}{nfh,sj2,sf0}{nfh,sj2,sf0}{nfh,sj2,sf0}}")
			<< Ret.Data1
			<< Ret.Data2
			<< Ret.Data3
			<< Ret.Data4[0]
			<< Ret.Data4[1]
			<< Ret.Data4[2]
			<< Ret.Data4[3]
			<< Ret.Data4[4]
			<< Ret.Data4[5]
			<< Ret.Data4[6]
			<< Ret.Data4[7]
		)
	;
}

bool NSys::fg_Clipboard_Supported()
{
	return true;
}

bool NSys::fg_Clipboard_SetText(NStr::CStr const &_Text)
{
	NStr::CWStr Wide = _Text;

	// SetClipboardData needs an owner window. A message-only window suffices because text is transferred immediately.
	NStr::CFStr256 ClassName = NStr::CFStr256::CFormat("MalterlibClipboardClass_PID_0x{nfh}") << (umint)GetCurrentProcessId();

	WNDCLASSA WndClass;
	memset(&WndClass, 0, sizeof(WndClass));
	WndClass.lpszClassName = ClassName;
	WndClass.lpfnWndProc = &DefWindowProcA;
	WndClass.hInstance = g_pDllInstanceHandle;
	if (!RegisterClassA(&WndClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
		return false;

	HWND pWindow = CreateWindowExA(0, ClassName, ClassName, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, g_pDllInstanceHandle, nullptr);
	if (!pWindow)
		return false;

	bool bSuccess = false;

	if (OpenClipboard(pWindow))
	{
		EmptyClipboard();

		umint nBytes = (Wide.f_GetLen() + 1) * sizeof(ch16);
		HGLOBAL pGlobalMem = GlobalAlloc(GMEM_MOVEABLE, nBytes);
		if (pGlobalMem)
		{
			if (uint8 *pMem = (uint8 *)GlobalLock(pGlobalMem))
			{
				fg_MemCopy(pMem, Wide.f_GetStr(), nBytes);
				GlobalUnlock(pGlobalMem);

				if (SetClipboardData(CF_UNICODETEXT, pGlobalMem))
					bSuccess = true;
			}

			if (!bSuccess)
				GlobalFree(pGlobalMem);
		}

		CloseClipboard();
	}

	DestroyWindow(pWindow);

	return bSuccess;
}

bool NSys::fg_Clipboard_GetText(NStr::CStr &o_Text)
{
	if (!OpenClipboard(nullptr))
		return false;

	bool bSuccess = false;

	HANDLE pData = GetClipboardData(CF_UNICODETEXT);
	if (pData)
	{
		ch16 const *pWide = (ch16 const *)GlobalLock(pData);
		if (pWide)
		{
			o_Text = NStr::CStr(NStr::CWStr(pWide));
			GlobalUnlock(pData);
			bSuccess = true;
		}
	}

	CloseClipboard();

	return bSuccess;
}

uint16 NSys::fg_Langague_GetSystemLanguage(NMib::NStr::CStr &_Language)
{
	return GetUserDefaultUILanguage();
}

void *NSys::fg_Module_Get(umint &_ModuleSize)
{
	MEMORY_BASIC_INFORMATION MemInfo;
	if (VirtualQuery((void *)&NSys::fg_Module_Get, &MemInfo, sizeof(MemInfo)))
	{
		uint8 *pBase = (uint8 *)MemInfo.AllocationBase;
		uint8 *pTest = (uint8 *)MemInfo.BaseAddress + MemInfo.RegionSize;
		_ModuleSize = pTest - pBase;

		VirtualQuery(pTest, &MemInfo, sizeof(MemInfo));
		while (MemInfo.AllocationBase == pBase)
		{
			pTest = (uint8 *)MemInfo.BaseAddress + MemInfo.RegionSize;
			_ModuleSize = pTest - pBase;
			VirtualQuery(pTest, &MemInfo, sizeof(MemInfo));
		}
		return pBase;
	}
	return nullptr;
}

NStr::CStr NSys::fg_Process_GetCommandLine()
{
	CStr CommandLine = CWStr(GetCommandLineW());

	// Fast check: if --OutputPID is not present, return as-is
	if (CommandLine.f_Find("--OutputPID") < 0)
		return CommandLine;

	CStr Executable;
	auto Params = NMib::NProcess::CProcessLaunchParams::fs_ParseCommandLineWindows(CommandLine, Executable);

	TCVector<CStr> FilteredParams;
	for (auto iParam = Params.f_GetIterator(); iParam; ++iParam)
	{
		if (*iParam == "--OutputPID")
		{
			++iParam; // Skip the pipe base name argument
			if (!iParam)
				break;
			continue;
		}
		FilteredParams.f_InsertLast(*iParam);
	}

	CStr Return;
	if (Executable.f_FindChar(' ') >= 0)
		Return = "\"" + Executable + "\"";
	else
		Return = Executable;

	CStr ParamsStr = NMib::NProcess::CProcessLaunchParams::fs_GetParamsWindows(FilteredParams);
	if (!ParamsStr.f_IsEmpty())
		Return += " " + ParamsStr;

	return Return;
}

NContainer::TCMap<NMib::NStr::CStr, NMib::NStr::CStr> NSys::fg_Process_GetEnvironmentVariables_NonProtected()
{
	TCMap<NMib::NStr::CStr, NMib::NStr::CStr> Ret;
	LPWSTR pStrings = GetEnvironmentStringsW();
	if (!pStrings)
		DMibError((CStr::CFormat("Windows returned an error from GetEnvironmentStringsW: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
	LPWSTR pStringsOrig = pStrings;
	auto Cleanup = fg_OnScopeExit
		(
			[&]
			{
				if (pStringsOrig)
					FreeEnvironmentStringsW(pStringsOrig);
			}
		)
	;
	while (pStrings && *pStrings)
	{
		CStr String = CWStr(pStrings);
		CStr Key;
		CStr Value;
		if (String[0] == '=')
		{
			String = String.f_Extract(1);
			Key = "=" + fg_GetStrSep(String, "=");
		}
		else
			Key = fg_GetStrSep(String, "=");
		Value = String;
		Ret[Key] = Value;
		pStrings += fg_StrLen(pStrings) + 1;
	}

	return Ret;
}

NMib::NStr::CStr NSys::fg_Process_GetEnvironmentVariable_NonProtected(NMib::NStr::CStr const &_VariableName)
{
	NMib::NStr::CWStr Temp;
	ch16 *pStr = Temp.f_GetStr(NMib::NStr::NPlatform::gc_MaxWindowsEnvVarLength);
	pStr[0] = 0;
	GetEnvironmentVariableW(NMib::NStr::NPlatform::fg_StrToWindows(_VariableName), pStr, NMib::NStr::NPlatform::gc_MaxWindowsEnvVarLength);
	Temp.f_TrimSize();
	return Temp;
}

bool NSys::fg_Process_GetEnvironmentVariable_NonProtected(NMib::NStr::CStr const &_VariableName, NMib::NStr::CStr &_Value)
{
	NMib::NStr::CWStr Temp;
	ch16 *pStr = Temp.f_GetStr(NMib::NStr::NPlatform::gc_MaxWindowsEnvVarLength);
	pStr[0] = 0;
	if (!GetEnvironmentVariableW(NMib::NStr::NPlatform::fg_StrToWindows(_VariableName), pStr, NMib::NStr::NPlatform::gc_MaxWindowsEnvVarLength))
		return false;

	Temp.f_TrimSize();
	_Value = fg_Move(Temp);
	return true;
}

void NMib::NSys::fg_Process_SetEnvironmentVariable_Unsafe(NMib::NStr::CStr const &_VariableName, NMib::NStr::CStr const &_Value)
{
	if (!SetEnvironmentVariableW(NMib::NStr::NPlatform::fg_StrToWindows(_VariableName), NMib::NStr::NPlatform::fg_StrToWindows(_Value)))
		DMibError((CStr::CFormat("Windows returned an error from SetEnvironmentVariableW: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
}

NMib::NStr::CStrNonTracked NSys::fg_Process_GetEnvironmentVariable_NonProtected(NMib::NStr::CStrNonTracked const &_VariableName)
{
	NMib::NStr::CWStrNonTracked Temp;
	ch16 *pStr = Temp.f_GetStr(NMib::NStr::NPlatform::gc_MaxWindowsEnvVarLength);
	pStr[0] = 0;
	GetEnvironmentVariableW(NMib::NStr::NPlatform::fg_StrToWindows<NMib::NStr::CWStrNonTracked>(_VariableName), pStr, NMib::NStr::NPlatform::gc_MaxWindowsEnvVarLength);
	Temp.f_TrimSize();
	return Temp;
}

bool NSys::fg_Process_GetEnvironmentVariable_NonProtected(NMib::NStr::CStrNonTracked const &_VariableName, NMib::NStr::CStrNonTracked &_Value)
{
	NMib::NStr::CWStrNonTracked Temp;
	ch16 *pStr = Temp.f_GetStr(NMib::NStr::NPlatform::gc_MaxWindowsEnvVarLength);
	pStr[0] = 0;
	if (!GetEnvironmentVariableW(NMib::NStr::NPlatform::fg_StrToWindows<NMib::NStr::CWStrNonTracked>(_VariableName), pStr, NMib::NStr::NPlatform::gc_MaxWindowsEnvVarLength))
		return false;

	Temp.f_TrimSize();
	_Value = fg_Move(Temp);
	return true;
}

NMib::NStr::CFStr256 NSys::fg_Process_GetEnvironmentVariable_NonProtected(NMib::NStr::CFStr256 const &_VariableName)
{
	NMib::NStr::CFWStr256 Temp;
	ch16 *pStr = Temp.f_GetStr(256);
	pStr[0] = 0;
	GetEnvironmentVariableW(NMib::NStr::NPlatform::fg_StrToWindows<NMib::NStr::CFWStr256>(_VariableName), pStr, 256);
	return Temp;
}

void NMib::NSys::fg_Process_SetEnvironmentVariable_Unsafe(NMib::NStr::CStrNonTracked const &_VariableName, NMib::NStr::CStrNonTracked const &_Value)
{
	if
	(
		!SetEnvironmentVariableW
		(
			NMib::NStr::NPlatform::fg_StrToWindows<NMib::NStr::CWStrNonTracked>(_VariableName)
			, NMib::NStr::NPlatform::fg_StrToWindows<NMib::NStr::CWStrNonTracked>(_Value)
		)
	)
	{
		DMibError((CStr::CFormat("Windows returned an error from SetEnvironmentVariableW: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
	}
}

#if _MSC_VER >= 1900
// NOLINTBEGIN(malterlib-type-naming): the names in the Windows headers
typedef enum _crt_argv_mode
{
	_crt_argv_no_arguments
	, _crt_argv_unexpanded_arguments
	, _crt_argv_expanded_arguments
} _crt_argv_mode;

// NOLINTEND(malterlib-type-naming)

extern "C" _crt_argv_mode __CRTDECL _get_startup_argv_mode();
extern "C" errno_t __cdecl _configure_wide_argv(_crt_argv_mode const _Mode);
extern int __argc;
extern "C" char **__argv;
extern wchar_t **__wargv;
#else
extern "C" _CRTIMP int __argc;
extern "C" _CRTIMP wchar_t **__wargv;
extern "C" wchar_t *_wcmdln;
extern "C" int __cdecl _wsetargv();
#endif

void NSys::fg_Process_GetCommandLineArgs(NContainer::TCVector<NMib::NStr::CStr> &_List)
{
#if _MSC_VER < 1900
	if (_wcmdln == nullptr)
		_wcmdln = GetCommandLineW();
	if (__wargv == nullptr)
		_wsetargv();

	int NumArgs = __argc;
	for (int iArgument = 0; iArgument < NumArgs; ++iArgument)
	{
		CStr Arg = CWStr(__wargv[iArgument]);
		if (Arg == "--OutputPID")
		{
			++iArgument; // Skip the pipe base name argument
			continue;
		}
		_List.f_Insert(Arg);
	}
#else
	if (!__wargv)
		_configure_wide_argv(_get_startup_argv_mode());

	int NumArgs = __argc;
	for (int iArgument = 0; iArgument < NumArgs; ++iArgument)
	{
		CStr Arg = CWStr(__wargv[iArgument]);
		if (Arg == "--OutputPID")
		{
			++iArgument; // Skip the pipe base name argument
			continue;
		}
		_List.f_Insert(Arg);
	}
#endif
}

NMib::NStr::CStr NSys::fg_System_GetCPUName()
{
	NMib::NPlatform::CWin32_Registry Registry(NMib::NPlatform::CWin32_Registry::ERegRoot_LocalMachine);
	if (Registry.f_ValueExists("HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", "ProcessorNameString"))
		return Registry.f_Read_Str("HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", "ProcessorNameString");

	return "Unknown";
}

umint NSys::fg_Thread_GetPhysicalCores()
{
	HMODULE pKernel32 = NLocal::g_pKernel32;
	if (pKernel32)
	{
		if (NLocal::g_OptionalFunctions.m_fGetLogicalProcessorInformation)
		{
			DWORD BufferLength = 0;
			CByteVector Buffer;
			bool bDone = false;
			bool bError = false;
			while (!bDone)
			{
				BufferLength = Buffer.f_GetLen();
				bool bRet = NLocal::g_OptionalFunctions.m_fGetLogicalProcessorInformation((PSYSTEM_LOGICAL_PROCESSOR_INFORMATION)Buffer.f_GetArray(), &BufferLength);

				if (!bRet)
				{
					if (GetLastError() == ERROR_INSUFFICIENT_BUFFER)
						Buffer.f_SetLen(BufferLength);
					else
					{
						bError = true;
						bDone = true;
					}
				}
				else
					bDone = true;
			}

			if (!bError)
			{
				umint nPhysicalCores = 0;
				umint ByteOffset = 0;

				PSYSTEM_LOGICAL_PROCESSOR_INFORMATION pLPI = (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION)Buffer.f_GetArray();

				while (ByteOffset < BufferLength)
				{
					switch (pLPI->Relationship)
					{
					case RelationProcessorCore: nPhysicalCores += 1; break;

					default: break;
					}
					ByteOffset += sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION);
					pLPI++;
				}
				return nPhysicalCores;
			}
		}
	}

	return gs_SysInfo.dwNumberOfProcessors;
}

umint NSys::fg_Thread_GetVirtualCores()
{
	return gs_SysInfo.dwNumberOfProcessors;
}

void NSys::fg_Thread_SmallestSleep()
{
	// timeBeginPeriod(1);
	Sleep(1);
	// timeEndPeriod(1);
	// return 0.015;
}

void NSys::fg_Thread_Yield()
{
	// yield_cpu;
	// timeBeginPeriod(1);
	if (!SwitchToThread())
		SleepEx(1, false);
	// timeEndPeriod(1);
	// return 0.015;
}

namespace NMib::NThread
{
	static_assert(sizeof(uint32) == sizeof(CLowLevelLockAggregate::m_Lock));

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
		m_Lock = NSys::fg_Thread_GetCurrentUID();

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

	bool CLowLevelLockAggregate::f_TryLock()
	{
		DMibSanitizerAnnotate_MutexPreLock(this, __tsan_mutex_write_reentrant | __tsan_mutex_try_lock);

		uint32 CurrentThreadID = NSys::fg_Thread_GetCurrentUID();
		uint32 PrevioustThreadID = 0;
		if (!m_Lock.f_CompareExchangeStrong(PrevioustThreadID, CurrentThreadID, gc_MemoryOrder_Acquire, gc_MemoryOrder_Acquire))
		{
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
		uint32 CurrentThreadID = NSys::fg_Thread_GetCurrentUID();
		while (true)
		{
			uint32 PrevioustThreadID = 0;
			if (m_Lock.f_CompareExchangeWeak(PrevioustThreadID, CurrentThreadID, gc_MemoryOrder_Acquire, gc_MemoryOrder_Acquire))
				break;

			WaitOnAddress(&m_Lock, &PrevioustThreadID, sizeof(PrevioustThreadID), INFINITE);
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
		m_Lock.f_Exchange(0, NAtomic::gc_MemoryOrder_Release);
		WakeByAddressSingle(&m_Lock);

		DMibSanitizerAnnotate_MutexPostUnlock(this, 0);
	}

	bool CLowLevelLockAggregate::f_TryLockNoSanitize()
	{
		uint32 CurrentThreadID = NSys::fg_Thread_GetCurrentUID();
		uint32 PrevioustThreadID = 0;
		if (!m_Lock.f_CompareExchangeStrong(PrevioustThreadID, CurrentThreadID, gc_MemoryOrder_Acquire, gc_MemoryOrder_Acquire))
			return false;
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
		uint32 CurrentThreadID = NSys::fg_Thread_GetCurrentUID();
		while (true)
		{
			uint32 PrevioustThreadID = 0;
			if (m_Lock.f_CompareExchangeWeak(PrevioustThreadID, CurrentThreadID, gc_MemoryOrder_Acquire, gc_MemoryOrder_Acquire))
				break;

			WaitOnAddress(&m_Lock, &PrevioustThreadID, sizeof(PrevioustThreadID), INFINITE);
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
		m_Lock.f_Exchange(0, NAtomic::gc_MemoryOrder_Release);
		WakeByAddressSingle(&m_Lock);
	}
}

void NSys::fg_Futex_Wait(uint32 volatile *_pAddress, uint32 _Expected)
{
	uint32 Expected = _Expected;
	WaitOnAddress((VOID volatile *)_pAddress, &Expected, sizeof(uint32), INFINITE);
}

bool NSys::fg_Futex_WaitTimeout(uint32 volatile *_pAddress, uint32 _Expected, fp64 _Timeout)
{
	if (_Timeout <= 0.0)
		return true;

	// Long waits are capped at an int32-safe millisecond count (~24.8 days; the
	// conversion must not overflow a 32-bit aint) and their expiry is reported as
	// a spurious wake so the caller re-arms against its deadline instead of
	// timing out early
	DWORD TimeoutMs;
	bool bCapped = false;
	if (_Timeout >= fp64(2147483.0))
	{
		TimeoutMs = 2147483000;
		bCapped = true;
	}
	else
		TimeoutMs = (DWORD)(_Timeout * 1000.0).f_Ceil().f_ToInt();

	uint32 Expected = _Expected;
	if (!WaitOnAddress((VOID volatile *)_pAddress, &Expected, sizeof(uint32), TimeoutMs))
		return GetLastError() == ERROR_TIMEOUT && !bCapped;

	return false;
}

void NSys::fg_Futex_WakeOne(uint32 volatile *_pAddress)
{
	WakeByAddressSingle((PVOID)_pAddress);
}

void NSys::fg_Futex_WakeCount(uint32 volatile *_pAddress, uint32 _nToWake)
{
	// Windows has no wake-count API; wakes with no waiters are cheap
	while (_nToWake--)
		WakeByAddressSingle((PVOID)_pAddress);
}

void NSys::fg_Futex_WakeAll(uint32 volatile *_pAddress)
{
	WakeByAddressAll((PVOID)_pAddress);
}

void *NSys::fg_Thread_GetCurrent()
{
	return (void *)(umint)GetCurrentThread();
}

#if 0
umint NSys::fg_Thread_GetCurrentUID()
{
	return (umint)GetCurrentThreadId();
}
#endif

#include "Malterlib_Core_PlatformImp_FutexSync.hpp"

void NSys::fg_Message(ch8 const *_pMessageType, ch8 const *_pToOutput)
{
	HWND pParentWindow = nullptr;
	BOOL bNonInteractive = FALSE;

	/*
	* If the current process isn't attached to a visible WindowStation,
	* (e.g. a non-interactive service), then we need to set the
	* MB_SERVICE_NOTIFICATION flag, else the message box will be
	* invisible, hanging the program.
	*
	* This check only applies to Windows NT-based systems (for which we
	* retrieved the address of GetProcessWindowStation above).
	*/

	DWORD Type = MB_OK;
	HWINSTA pWindowStation;
	USEROBJECTFLAGS UserObjectFlags;
	DWORD nDummy;

	bool bCopy = !NMib::NStr::fg_StrCmpNoCase(_pMessageType, "Copy");

	CStrVMem Message = _pToOutput;
	CStrVMem Message2;

	if (bCopy)
	{
		Message2 = Message.f_Replace("\n", "\r\n");
		Message = "Test\n\n" + Message + "\n\nIf you want to put the message in clipboard press OK.";
		// CStr Message2 = "Test";
		// Message = Message2;
		// CFStr256 Message3 = "Test";
		// Message3 = "hula" + Message3;

		Type = MB_OKCANCEL;
	}

	if (!NMib::NStr::fg_StrCmpNoCase(_pMessageType, "Fatal Error"))
		Type |= MB_ICONERROR;

	if
	(
		(nullptr == (pWindowStation = GetProcessWindowStation()))
		|| !GetUserObjectInformationA(pWindowStation, UOI_FLAGS, &UserObjectFlags, sizeof(UserObjectFlags), &nDummy)
		|| (UserObjectFlags.dwFlags & WSF_VISIBLE) == 0
	)
	{
		bNonInteractive = TRUE;
	}

	if (bNonInteractive)
	{
		if (NLocal::g_VersionInfo.dwMajorVersion >= 4)
			Type |= MB_SERVICE_NOTIFICATION;
		else
			Type |= MB_SERVICE_NOTIFICATION_NT3X;
	}
	else
	{
		pParentWindow = GetActiveWindow();

		if (pParentWindow != nullptr)
			pParentWindow = GetLastActivePopup(pParentWindow);
	}

	DWORD Answer = MessageBoxA(pParentWindow, Message, _pMessageType, Type);

	if (bCopy)
	{
		if (Answer == IDOK)
		{
			if (OpenClipboard(nullptr))
			{
				EmptyClipboard();
				HGLOBAL pGlobalMem = GlobalAlloc(GMEM_MOVEABLE, Message2.f_GetSize());
				if (pGlobalMem)
				{
					uint8 *pMem = (uint8 *)GlobalLock(pGlobalMem);
					fg_MemCopy(pMem, Message2.f_GetStr(), Message2.f_GetSize());
					GlobalUnlock(pGlobalMem);
					// Place the handle on the clipboard.

					SetClipboardData(CF_TEXT, pGlobalMem);
				}

				CloseClipboard();
			}
		}
	}
}

void NSys::fg_Message(ch16 const *_pMessageType, ch16 const *_pToOutput)
{
	HWND pParentWindow = nullptr;
	BOOL bNonInteractive = FALSE;

	/*
	* If the current process isn't attached to a visible WindowStation,
	* (e.g. a non-interactive service), then we need to set the
	* MB_SERVICE_NOTIFICATION flag, else the message box will be
	* invisible, hanging the program.
	*
	* This check only applies to Windows NT-based systems (for which we
	* retrieved the address of GetProcessWindowStation above).
	*/

	HWINSTA pWindowStation;
	USEROBJECTFLAGS UserObjectFlags;
	DWORD nDummy;
	DWORD Type = MB_OK;

	if (!NMib::NStr::fg_StrCmpNoCase(_pMessageType, "Fatal Error"))
		Type |= MB_ICONERROR;

	if
	(
		(nullptr == (pWindowStation = GetProcessWindowStation()))
		|| !GetUserObjectInformationA(pWindowStation, UOI_FLAGS, &UserObjectFlags, sizeof(UserObjectFlags), &nDummy)
		|| (UserObjectFlags.dwFlags & WSF_VISIBLE) == 0
	)
	{
		bNonInteractive = TRUE;
	}

	if (bNonInteractive)
	{
		if (NLocal::g_VersionInfo.dwMajorVersion >= 4)
			Type |= MB_SERVICE_NOTIFICATION;
		else
			Type |= MB_SERVICE_NOTIFICATION_NT3X;
	}
	else
	{
		pParentWindow = GetActiveWindow();

		if (pParentWindow != nullptr)
			pParentWindow = GetLastActivePopup(pParentWindow);
	}

	MessageBoxW(pParentWindow, (LPCWSTR)_pToOutput, (LPCWSTR)_pMessageType, Type);
}

EFileSystemFeature NSys::NFile::fg_GetFileSystemFeatures()
{
	return EFileSystemFeature_HasDrives;
}

namespace
{
	template <typename tf_CWinStr, typename tf_CStr, bool tf_bThrow>
	auto fg_GetAttributesInternalWithAttribs
		(
			ch16 const *_pFileName
			, uint32 _FileAttribs
			, bool _bUnixPermissions = true
			, bool _bFollowLinks = false
			, NMib::NPlatform::CUnixPermissionsFile const *_pFile = nullptr
		)
		-> EFileAttrib
	;

	// Stored modes can be stale once the ACL controls access.
	EFileAttrib fg_GetStoredAttributes(EFileAttrib _Attributes)
	{
		if (NMib::NPlatform::g_bUnixPermissions)
			return _Attributes & ~(EFileAttrib_AllUnixPermissions | EFileAttrib_UnixAttributesValid);

		return _Attributes;
	}
}

bool NSys::NFile::fg_FileExists(CStr const &_FileName, EFileAttrib _AttribMask)
{
	if (_FileName.f_IsEmpty())
		return false;
	CStr Drive = NMib::NFile::CFile::fs_GetDrive(_FileName);
	CWStr Temp = NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_FileName);
	CWStr DriveW = NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(Drive);
	if (Temp.f_CmpNoCase(DriveW) == 0)
	{
		// GetDriveType needs a trailing backslash. UNC server names arrive without one.
		if (!DriveW.f_EndsWith("\\"))
			DriveW += "\\";

		UINT Ret = GetDriveType(DriveW);
		if ((_AttribMask & NMib::NFile::EFileAttrib_Directory) && Ret != DRIVE_NO_ROOT_DIR)
			return true;
		return false;
	}
	else
	{
		uint32 Attribs = GetFileAttributesW(Temp);

		if (Attribs == INVALID_FILE_ATTRIBUTES)
			return false;

		auto MalterlibAttribs = fg_GetAttributesInternalWithAttribs<CWStr, CStr, false>(Temp, Attribs, (_AttribMask & EFileAttrib_AllUnixPermissions) != 0, true);

		return (_AttribMask & MalterlibAttribs) != EFileAttrib_None;
	}
}

bool NSys::NFile::fg_FileExists(CStrNonTracked const &_FileName, EFileAttrib _AttribMask)
{
	if (_FileName.f_IsEmpty())
		return false;
	CStrNonTracked Drive = NMib::NFile::CFile::fs_GetDrive(_FileName);
	CWStrNonTracked Temp = NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_FileName);
	CWStrNonTracked DriveW = NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(Drive);
	if (Temp.f_CmpNoCase(DriveW) == 0)
	{
		// GetDriveType needs a trailing backslash. UNC server names arrive without one.
		if (!DriveW.f_EndsWith("\\"))
			DriveW += "\\";

		UINT Ret = GetDriveType(DriveW);
		if ((_AttribMask & NMib::NFile::EFileAttrib_Directory) && Ret != DRIVE_NO_ROOT_DIR)
			return true;
		return false;
	}
	else
	{
		uint32 Attribs = GetFileAttributesW(Temp);

		if (Attribs == INVALID_FILE_ATTRIBUTES)
			return false;

		auto MalterlibAttribs = fg_GetAttributesInternalWithAttribs<CWStrNonTracked, CStrNonTracked, false>(Temp, Attribs, (_AttribMask & EFileAttrib_AllUnixPermissions) != 0, true);

		return (_AttribMask & MalterlibAttribs) != EFileAttrib_None;
	}
}

// From: http://blog.aaronballman.com/2011/08/how-to-check-access-rights/
ECheckFileRights NSys::NFile::fg_CheckFileRights(CStr const &_File, NMib::NFile::EFileRight _Rights)
{
	DWORD GenericRights = ((_Rights & EFileRight_Read) ? GENERIC_READ : 0) | ((_Rights & EFileRight_Write) ? GENERIC_WRITE : 0) | ((_Rights & EFileRight_Execute) ? GENERIC_EXECUTE : 0);

	CWStr Path;
	Path = NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal<CWStr, CWStr>(_File);

	// AccessCheck ignores the read-only attribute and volume flag. Check both when available. The read-only
	// attribute on a directory does not prevent file creation.
	if (_Rights & EFileRight_Write)
	{
		uint32 Attribs = GetFileAttributesW(Path);

		if (Attribs != INVALID_FILE_ATTRIBUTES)
		{
			// CreateFileW follows native symbolic links and junctions. For an emulated link it opens the file
			// containing the target path. Discard a reparse point's own attributes if the target lookup fails.
			bool bReparsePoint = (Attribs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
			DWORD VolumeFlags = 0;

			HANDLE pFile = CreateFileW(Path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);

			if (pFile != INVALID_HANDLE_VALUE)
			{
				BY_HANDLE_FILE_INFORMATION Information;

				if (GetFileInformationByHandle(pFile, &Information))
					Attribs = Information.dwFileAttributes;
				else if (bReparsePoint)
					Attribs = INVALID_FILE_ATTRIBUTES;

				if (!GetVolumeInformationByHandleW(pFile, nullptr, 0, nullptr, nullptr, &VolumeFlags, nullptr, 0))
					VolumeFlags = 0;

				CloseHandle(pFile);
			}
			else if (bReparsePoint)
				Attribs = INVALID_FILE_ATTRIBUTES;

			if (Attribs != INVALID_FILE_ATTRIBUTES && (Attribs & FILE_ATTRIBUTE_READONLY) && !(Attribs & FILE_ATTRIBUTE_DIRECTORY))
				return ECheckFileRights_NoAccess;

			if (VolumeFlags & FILE_READ_ONLY_VOLUME)
				return ECheckFileRights_NoAccess;
		}
	}

	// GetFileSecurity can return a native symbolic link's own descriptor. Use a handle to query the target.
	// An existence check needs no descriptor, but even a zero-access open can fail.
	HANDLE pSecurityFile = CreateFileW
		(
			Path
			, GenericRights ? READ_CONTROL : 0
			, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE
			, nullptr
			, OPEN_EXISTING
			, FILE_FLAG_BACKUP_SEMANTICS
			, nullptr
		)
	;
	if (pSecurityFile == INVALID_HANDLE_VALUE)
	{
		DWORD LastError = ::GetLastError();
		if (LastError == ERROR_FILE_NOT_FOUND || LastError == ERROR_PATH_NOT_FOUND)
			return ECheckFileRights_DoesNotExist;

		return ECheckFileRights_NoAccess;
	}

	// AccessCheck rejects an empty access mask.
	if (!GenericRights)
	{
		::CloseHandle(pSecurityFile);

		return ECheckFileRights_Access;
	}

	PSECURITY_DESCRIPTOR pSecurityDescriptor = nullptr;
	DWORD SecurityResult = ::GetSecurityInfo
		(
			pSecurityFile
			, SE_FILE_OBJECT
			, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION
			, nullptr
			, nullptr
			, nullptr
			, nullptr
			, &pSecurityDescriptor
		)
	;
	::CloseHandle(pSecurityFile);

	if (SecurityResult != ERROR_SUCCESS)
		return ECheckFileRights_NoAccess;

	auto FreeSecurityDescriptor = g_OnScopeExit / [&]
		{
			::LocalFree(pSecurityDescriptor);
		}
	;

	bool bRet = false;
	HANDLE pToken = NULL;
	if (::OpenProcessToken(::GetCurrentProcess(), TOKEN_IMPERSONATE | TOKEN_QUERY | TOKEN_DUPLICATE | STANDARD_RIGHTS_READ, &pToken))
	{
		HANDLE pImpersonatedToken = NULL;
		if (::DuplicateToken(pToken, SecurityImpersonation, &pImpersonatedToken))
		{
			GENERIC_MAPPING Mapping = {0xFFFFFFFF};
			PRIVILEGE_SET Privileges = {0};
			DWORD GrantedAccess = 0, PrivilegesLength = sizeof(Privileges);
			BOOL bResult = FALSE;

			Mapping.GenericRead = FILE_GENERIC_READ;
			Mapping.GenericWrite = FILE_GENERIC_WRITE;
			Mapping.GenericExecute = FILE_GENERIC_EXECUTE;
			Mapping.GenericAll = FILE_ALL_ACCESS;

			::MapGenericMask(&GenericRights, &Mapping);
			if (::AccessCheck(pSecurityDescriptor, pImpersonatedToken, GenericRights, &Mapping, &Privileges, &PrivilegesLength, &GrantedAccess, &bResult))
				bRet = (bResult == TRUE);

			::CloseHandle(pImpersonatedToken);
		}
		::CloseHandle(pToken);
	}

	return bRet ? ECheckFileRights_Access : ECheckFileRights_NoAccess;
}

namespace
{
	template <typename tf_CWinStr, typename tf_CStr, bool tf_bOnLink = false>
	void fg_SetAttributesInternal(ch16 const *_pFileName, EFileAttrib _Attributes, HANDLE _pOpenFile = nullptr);
	bool fg_FinishCreatedFile(HANDLE _pFile, DWORD _Access, NMib::NPlatform::CUnixPermissionsSecurity const &_Security, EFileAttrib _Attributes);

	// A path may name a link even when the open handle refers to its target.
	bool fg_IsOpenLink(HANDLE _pFile)
	{
		FILE_ATTRIBUTE_TAG_INFO Info{};
		return GetFileInformationByHandleEx(_pFile, FileAttributeTagInfo, &Info, sizeof(Info))
			&& (Info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
			&& IsReparseTagNameSurrogate(Info.ReparseTag)
		;
	}

	template <typename tf_CWinStr, typename tf_CStr>
	void fg_SetAttributesOfOpenFile(HANDLE _pFile, ch16 const *_pFileName, EFileAttrib _Attributes)
	{
		if (fg_IsOpenLink(_pFile))
			fg_SetAttributesInternal<tf_CWinStr, tf_CStr, true>(_pFileName, _Attributes, _pFile);
		else
			fg_SetAttributesInternal<tf_CWinStr, tf_CStr>(_pFileName, _Attributes, _pFile);
	}
}

template <typename tf_CWinStr, typename tf_CErrorStr, typename tf_CStr>
void *fg_OpenHelper(tf_CStr const &_FileName, NMib::NFile::EFileOpen _OpenFlags, NMib::NFile::EFileAttrib _Attributes)
{
	if ((_OpenFlags & (NMib::NFile::EFileOpen_Read | NMib::NFile::EFileOpen_Write | NMib::NFile::EFileOpen_ReadAttribs | NMib::NFile::EFileOpen_WriteAttribs)) == 0)
		DMibErrorFile(tf_CErrorStr("Open flags contain neither read, read attribs, wriwe or write attribs flags, one of them must be specified"));

	if ((_OpenFlags & (NMib::NFile::EFileOpen_DontCreate | NMib::NFile::EFileOpen_DontOpenExisting)) == (NMib::NFile::EFileOpen_DontCreate | NMib::NFile::EFileOpen_DontOpenExisting))
		DMibErrorFile(tf_CErrorStr("Conflicting open flags (both don't open existing and don't create)"));

	if
	(
		(_OpenFlags & (NMib::NFile::EFileOpen_DontOpenExisting | NMib::NFile::EFileOpen_Read | NMib::NFile::EFileOpen_Write))
		== (NMib::NFile::EFileOpen_DontOpenExisting | NMib::NFile::EFileOpen_Read)
	)
	{
		DMibErrorFile(tf_CErrorStr("You are trying to open a file that does not exist for read access only, this makes no sence)"));
	}

	uint32 CreateDisposition = 0;

	if (_OpenFlags & NMib::NFile::EFileOpen_Directory)
		_OpenFlags |= NMib::NFile::EFileOpen_DontCreate | NMib::NFile::EFileOpen_DontTruncate;

	if (_OpenFlags & NMib::NFile::EFileOpen_DontOpenExisting)
		CreateDisposition = CREATE_NEW;
	else if (_OpenFlags & NMib::NFile::EFileOpen_DontCreate)
	{
		if (_OpenFlags & NMib::NFile::EFileOpen_DontTruncate)
			CreateDisposition = OPEN_EXISTING;
		else
			CreateDisposition = TRUNCATE_EXISTING;
	}
	else
	{
		if (_OpenFlags & NMib::NFile::EFileOpen_Write)
		{
			if (_OpenFlags & NMib::NFile::EFileOpen_DontTruncate)
				CreateDisposition = OPEN_ALWAYS;
			else
				CreateDisposition = CREATE_ALWAYS;
		}
		else
			CreateDisposition = OPEN_EXISTING;
	}

	uint32 OpenFlags = 0;
	if (_OpenFlags & NMib::NFile::EFileOpen_Write)
		OpenFlags |= FILE_GENERIC_WRITE;
	if (_OpenFlags & NMib::NFile::EFileOpen_Read)
		OpenFlags |= FILE_GENERIC_READ;
	if (_OpenFlags & NMib::NFile::EFileOpen_ReadAttribs)
		OpenFlags |= FILE_READ_ATTRIBUTES | FILE_READ_EA;
	if (_OpenFlags & NMib::NFile::EFileOpen_WriteAttribs)
		OpenFlags |= FILE_WRITE_ATTRIBUTES | FILE_WRITE_EA;

	uint32 ShareFlags = 0;

	if (_OpenFlags & NMib::NFile::EFileOpen_ShareRead)
		ShareFlags |= FILE_SHARE_READ;
	if (_OpenFlags & NMib::NFile::EFileOpen_ShareWrite)
		ShareFlags |= FILE_SHARE_WRITE;
	if (_OpenFlags & NMib::NFile::EFileOpen_ShareDelete)
		ShareFlags |= FILE_SHARE_DELETE;

	uint32 FlagsAndAttribs = 0;
	if (_OpenFlags & NMib::NFile::EFileOpen_Temporary)
		FlagsAndAttribs |= FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE;
	if (_OpenFlags & NMib::NFile::EFileOpen_WriteThrough)
		FlagsAndAttribs |= FILE_FLAG_WRITE_THROUGH;
	if (_OpenFlags & NMib::NFile::EFileOpen_NoCache)
		FlagsAndAttribs |= FILE_FLAG_NO_BUFFERING;
	if (_OpenFlags & NMib::NFile::EFileOpen_Directory)
		FlagsAndAttribs |= FILE_FLAG_BACKUP_SEMANTICS;
	if (_OpenFlags & NMib::NFile::EFileOpen_Link)
		FlagsAndAttribs |= FILE_FLAG_OPEN_REPARSE_POINT;

	tf_CWinStr FileName;
	if (_OpenFlags & EFileOpen_RawFileName)
		FileName = NStr::NPlatform::fg_StrToWindows<tf_CWinStr>(_FileName);
	else
		FileName = NFile::NPlatform::fg_ConvertToWindowsPathLocal<tf_CWinStr, tf_CWinStr>(_FileName);

	// An inherited ACL could allow access before a separate mode change takes effect.
	NMib::NPlatform::CUnixPermissionsSecurity Security;
	SECURITY_ATTRIBUTES SecurityAttributes{sizeof(SecurityAttributes), nullptr, FALSE};
	bool bCreates = CreateDisposition == CREATE_NEW || CreateDisposition == CREATE_ALWAYS || CreateDisposition == OPEN_ALWAYS;
	if (bCreates && (_Attributes & EFileAttrib_UnixAttributesValid) && NMib::NPlatform::g_bUnixPermissions)
	{
		if (DWORD Error = Security.f_CreateForNew(FileName, _Attributes))
		{
			DMibErrorFile
				(
					(typename tf_CErrorStr::CFormat("Could not build the initial DACL for '{}'. Windows reported error {}") << FileName << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error))
					.f_GetStr()
				)
			;
		}
		SecurityAttributes.lpSecurityDescriptor = &Security.m_Descriptor;
	}

	void *pFile = CreateFileW(FileName, OpenFlags, ShareFlags, SecurityAttributes.lpSecurityDescriptor ? &SecurityAttributes : nullptr, CreateDisposition, FlagsAndAttribs, nullptr);
	bool bCreatedWithMode = SecurityAttributes.lpSecurityDescriptor && (CreateDisposition == CREATE_NEW || GetLastError() != ERROR_ALREADY_EXISTS);

	if (pFile == INVALID_HANDLE_VALUE)
	{
		DWORD Error = GetLastError();

		tf_CErrorStr Message =
			(
				typename tf_CErrorStr::CFormat("CreateFileW failed for '{}' (access 0x{nfh,sf0,sj8}, share 0x{nfh,sf0,sj8}, disposition {}, flags 0x{nfh,sf0,sj8}). {}")
				<< FileName
				<< OpenFlags
				<< ShareFlags
				<< CreateDisposition
				<< FlagsAndAttribs
				<< NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)
			)
			.f_GetStr()
		;

		// CLockFile retries both sharing and lock violations.
		if (Error == ERROR_SHARING_VIOLATION || Error == ERROR_LOCK_VIOLATION)
			DMibErrorFileLocked(Message);

		DMibErrorFile(Message);
	}

	auto CloseFile = g_OnScopeExit / [&]
		{
			CloseHandle(pFile);
		}
	;

	TCUniquePointer<TCWin32File<tf_CWinStr, typename tf_CWinStr::CAllocator>, typename tf_CWinStr::CAllocator> pNewFile = fg_Construct(FileName);
	pNewFile->m_pFile = pFile;
	pNewFile->m_Flags = _OpenFlags;

	if (_Attributes != EFileAttrib_None && !(bCreatedWithMode && fg_FinishCreatedFile(pFile, OpenFlags, Security, _Attributes)))
		fg_SetAttributesOfOpenFile<tf_CWinStr, tf_CStr>(pFile, pNewFile->f_GetName(), _Attributes);

	CloseFile.f_Clear();

	return pNewFile.f_Detach();
}

void *NSys::NFile::fg_Open(CStr const &_FileName, NMib::NFile::EFileOpen _OpenFlags, NMib::NFile::EFileAttrib _Attributes)
{
	return fg_OpenHelper<CWStr, CStr>(_FileName, _OpenFlags, _Attributes);
}

void *NSys::NFile::fg_Open(CStrNonTracked const &_FileName, NMib::NFile::EFileOpen _OpenFlags, NMib::NFile::EFileAttrib _Attributes)
{
	return fg_OpenHelper<CWStrNonTracked, CStrNonTracked>(_FileName, _OpenFlags, _Attributes);
}

void NSys::NFile::fg_Close(void *_pFile)
{
	auto Cleanup = g_OnScopeExit / [&]
		{
			((CWin32File *)_pFile)->f_Delete();
		}
	;

	if (!CloseHandle(((CWin32File *)_pFile)->m_pFile))
		DMibErrorFile((CStr::CFormat("Windows returned an error from CloseHandle: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
}

CMibFilePos NMib::NSys::NFile::fg_GetSize(NMib::NStr::CStr const &_FileName)
{
	WIN32_FIND_DATAW FindData;
	void *pFindHandle;
	pFindHandle = FindFirstFileW(NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_FileName), &FindData);

	if (pFindHandle != INVALID_HANDLE_VALUE)
	{
		FindClose(pFindHandle);
		return (CMibFilePos(FindData.nFileSizeHigh) << 32) | CMibFilePos(FindData.nFileSizeLow);
	}
	DMibErrorFile((CStr::CFormat("Windows returned an error from FindFirstFile({}): {}") << _FileName << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
}

void *NSys::NFile::fg_GetOSFile(void *_pFile)
{
	return ((CWin32File *)_pFile)->m_pFile;
}

// ReadFile and WriteFile take a 32-bit byte count. Chunk the transfer before passing it to Windows.
umint NSys::NFile::fg_Read(void *_pFile, void *_pData, CMibFilePos const &_Offset, umint _NumBytes)
{
	umint ReturnBytes = 0;
	uint8 *pData = (uint8 *)_pData;
	CMibFilePos Offset = _Offset;

	while (ReturnBytes < _NumBytes)
	{
		uint32 ThisTime = uint32(fg_Min(_NumBytes - ReturnBytes, umint(1) * 1024 * 1024 * 1024));
		uint32 BytesRead;

		OVERLAPPED Overlapped;
		NMib::NMemory::fg_MemClear(Overlapped);
		Overlapped.Offset = Offset & 0xffffffffll;
		Overlapped.OffsetHigh = (Offset >> 32) & 0xffffffffll;

		if (!ReadFile(((CWin32File *)_pFile)->m_pFile, pData, ThisTime, &BytesRead, &Overlapped))
		{
			DMibErrorFile
				(
					(CStr::CFormat("Windows returned an error from ReadFile({}): {}") << ((CWin32File *)_pFile)->f_GetName() << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr()
				)
			;
		}

		ReturnBytes += BytesRead;
		pData += BytesRead;
		Offset += BytesRead;

		if (BytesRead != ThisTime)
			break;
	}

	return ReturnBytes;
}

umint NSys::NFile::fg_Write(void *_pFile, void const *_pData, CMibFilePos const &_Offset, umint _NumBytes)
{
	umint ReturnBytes = 0;
	uint8 const *pData = (uint8 const *)_pData;
	CMibFilePos Offset = _Offset;

	while (ReturnBytes < _NumBytes)
	{
		uint32 ThisTime = uint32(fg_Min(_NumBytes - ReturnBytes, umint(1) * 1024 * 1024 * 1024));
		uint32 BytesWritten;

		OVERLAPPED Overlapped;
		NMib::NMemory::fg_MemClear(Overlapped);
		Overlapped.Offset = Offset & 0xffffffffll;
		Overlapped.OffsetHigh = (Offset >> 32) & 0xffffffffll;

		if (!WriteFile(((CWin32File *)_pFile)->m_pFile, pData, ThisTime, &BytesWritten, &Overlapped))
		{
			DMibErrorFile
				(
					(CStr::CFormat("Windows returned an error from WriteFile({}): {}") << ((CWin32File *)_pFile)->f_GetName() << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr()
				)
			;
		}

		ReturnBytes += BytesWritten;
		pData += BytesWritten;
		Offset += BytesWritten;

		if (BytesWritten != ThisTime)
			break;
	}

	return ReturnBytes;
}

void NSys::NFile::fg_Flush(void *_pFile)
{
	if (!FlushFileBuffers(((CWin32File *)_pFile)->m_pFile))
	{
		DMibErrorFile
			(
				(CStr::CFormat("Windows returned an error from FlushFileBuffers({}): {}") << ((CWin32File *)_pFile)->f_GetName() << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr()
			)
		;
	}
}

void NSys::NFile::fg_LockRange(void *_pFile, CMibFilePos const &_Offset, CMibFilePos const &_NumBytes, NMib::NFile::EFileLock _Flags)
{
	OVERLAPPED Overlapped;
	NMib::NMemory::fg_MemClear(Overlapped);
	Overlapped.Offset = _Offset & 0xffffffffll;
	Overlapped.OffsetHigh = (_Offset >> 32) & 0xffffffffll;
	uint32 Flags = 0;
	if (!(Flags & NMib::NFile::EFileLock_Block))
		Flags |= LOCKFILE_FAIL_IMMEDIATELY;
	if (Flags & NMib::NFile::EFileLock_PreventRead)
		Flags |= LOCKFILE_EXCLUSIVE_LOCK;
	if (!LockFileEx(((CWin32File *)_pFile)->m_pFile, Flags, 0, _NumBytes & 0xffffffffll, (_NumBytes >> 32) & 0xffffffffll, &Overlapped))
		DMibErrorFile((CStr::CFormat("Windows returned an error from LockFileEx({}): {}") << ((CWin32File *)_pFile)->f_GetName() << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
}

void NSys::NFile::fg_UnlockRange(void *_pFile, CMibFilePos const &_Offset, CMibFilePos const &_NumBytes)
{
	OVERLAPPED Overlapped;
	NMib::NMemory::fg_MemClear(Overlapped);
	Overlapped.Offset = _Offset & 0xffffffffll;
	Overlapped.OffsetHigh = (_Offset >> 32) & 0xffffffffll;
	if (!UnlockFileEx(((CWin32File *)_pFile)->m_pFile, 0, _NumBytes & 0xffffffffll, (_NumBytes >> 32) & 0xffffffffll, &Overlapped))
	{
		DMibErrorFile
			(
				(CStr::CFormat("Windows returned an error from UnlockFileEx({}): {}") << ((CWin32File *)_pFile)->f_GetName() << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr()
			)
		;
	}
}

struct CMalterlibExtendedAttributes
{
	CMalterlibExtendedAttributes();

	template <typename tf_CStream>
	void f_Feed(tf_CStream &_Stream) const;

	template <typename tf_CStream>
	void f_Consume(tf_CStream &_Stream);

	bool operator == (CMalterlibExtendedAttributes const &_Right) const noexcept;

	static constexpr uint32 mc_Version = 0x101;

	EFileAttrib m_ExtendedAttributes;
};

CMalterlibExtendedAttributes::CMalterlibExtendedAttributes()
	: m_ExtendedAttributes(NFile::EFileAttrib_None)
{
}

template <typename tf_CStream>
void CMalterlibExtendedAttributes::f_Feed(tf_CStream &_Stream) const
{
	_Stream << mc_Version;
	_Stream << m_ExtendedAttributes;
}

template <typename tf_CStream>
void CMalterlibExtendedAttributes::f_Consume(tf_CStream &_Stream)
{
	uint32 Version;
	_Stream >> Version;
	if (Version > mc_Version)
		return;
	_Stream >> m_ExtendedAttributes;
}

bool CMalterlibExtendedAttributes::operator == (CMalterlibExtendedAttributes const &_Right) const noexcept
{
	return m_ExtendedAttributes == _Right.m_ExtendedAttributes;
}

namespace
{
	template <typename tf_CStr>
	bool fg_HasStoredAttributes(tf_CStr const &_StreamName, CMalterlibExtendedAttributes const &_Attributes)
	{
		try
		{
			TCBinaryStreamFile<> Stream;
			Stream.f_Open(_StreamName, EFileOpen_Read | EFileOpen_ShareAll | EFileOpen_RawFileName);
			if (!Stream.f_GetLength())
				return false;

			CMalterlibExtendedAttributes Stored;
			Stream >> Stored;

			return Stored == _Attributes;
		}
		catch (CExceptionFile const &)
		{
			return false;
		}
	}

	void fg_SplitAttributes(EFileAttrib _Attributes, uint32 &o_FileAttribs, EFileAttrib &o_ExtraAttributes)
	{
		o_ExtraAttributes = fg_GetStoredAttributes(_Attributes);

		o_ExtraAttributes &= ~NMib::NFile::EFileAttrib_File;

		if (!(_Attributes & EFileAttrib_EmulatedLink))
		{
			o_ExtraAttributes &= ~NMib::NFile::EFileAttrib_Directory;
			o_ExtraAttributes &= ~NMib::NFile::EFileAttrib_Link;
		}

		o_FileAttribs = 0;
		if (_Attributes & NMib::NFile::EFileAttrib_Hidden)
		{
			o_ExtraAttributes &= ~NMib::NFile::EFileAttrib_Hidden;
			o_FileAttribs |= FILE_ATTRIBUTE_HIDDEN;
		}
		if (_Attributes & NMib::NFile::EFileAttrib_ReadOnly)
		{
			o_ExtraAttributes &= ~NMib::NFile::EFileAttrib_ReadOnly;
			o_FileAttribs |= FILE_ATTRIBUTE_READONLY;
		}
		if (_Attributes & NMib::NFile::EFileAttrib_System)
		{
			o_ExtraAttributes &= ~NMib::NFile::EFileAttrib_System;
			o_FileAttribs |= FILE_ATTRIBUTE_SYSTEM;
		}
		if (_Attributes & NMib::NFile::EFileAttrib_Archive)
		{
			o_ExtraAttributes &= ~NMib::NFile::EFileAttrib_Archive;
			o_FileAttribs |= FILE_ATTRIBUTE_ARCHIVE;
		}
	}

	// Changing native flags through the handle requires FILE_WRITE_ATTRIBUTES.
	bool fg_SetFileAttributesOfHandle(NMib::NPlatform::CUnixPermissionsFile &_File, uint32 _FileAttribs)
	{
		// FILE_ATTRIBUTE_NORMAL represents an empty set of flags.
		constexpr DWORD c_Fixed
			= FILE_ATTRIBUTE_NORMAL
			| FILE_ATTRIBUTE_DIRECTORY
			| FILE_ATTRIBUTE_REPARSE_POINT
			| FILE_ATTRIBUTE_SPARSE_FILE
			| FILE_ATTRIBUTE_COMPRESSED
			| FILE_ATTRIBUTE_ENCRYPTED
			| FILE_ATTRIBUTE_INTEGRITY_STREAM
		;
		if ((_File.m_Attributes & ~c_Fixed) == (_FileAttribs & ~c_Fixed))
			return true;

		FILE_BASIC_INFO Info{}; // Zero timestamps leave the file times unchanged.
		Info.FileAttributes = _FileAttribs ? _FileAttribs : FILE_ATTRIBUTE_NORMAL;

		if (!SetFileInformationByHandle(_File.m_pFile, FileBasicInfo, &Info, sizeof(Info)))
			return false;
		_File.m_Attributes = (_File.m_Attributes & c_Fixed & ~DWORD(FILE_ATTRIBUTE_NORMAL)) | _FileAttribs;

		return true;
	}

	// Return false if the creation handle alone cannot finish the attribute update.
	bool fg_FinishCreatedFile(HANDLE _pFile, DWORD _Access, NMib::NPlatform::CUnixPermissionsSecurity const &_Security, EFileAttrib _Attributes)
	{
		uint32 FileAttribs;
		EFileAttrib ExtraAttributes;
		fg_SplitAttributes(_Attributes, FileAttribs, ExtraAttributes);

		NMib::NPlatform::CUnixPermissionsFile File;
		return !ExtraAttributes
			&& (_Access & FILE_WRITE_ATTRIBUTES)
			&& File.f_Borrow(_pFile, _Access) == ERROR_SUCCESS
			&& _Security.f_IsAppliedTo(File, _Attributes)
			&& fg_SetFileAttributesOfHandle(File, FileAttribs)
		;
	}

	template <typename tf_CStr>
	void fg_CheckSetPermissions(ch16 const *_pFileName, DWORD _Error)
	{
		if (!_Error)
			return;

		DMibErrorFile
			(
				(typename tf_CStr::CFormat("Could not update the Windows access control list for '{}' ({})") << _pFileName << NMib::NPlatform::fg_UnixPermissions_GetErrorStr(_Error))
				.f_GetStr()
			)
		;
	}

	template <typename tf_CWinStr, typename tf_CStr, bool tf_bOnLink>
	void fg_SetAttributesInternal(ch16 const *_pFileName, EFileAttrib _Attributes, HANDLE _pOpenFile)
	{
		uint32 FileAttribs;
		EFileAttrib ExtraAttributes;
		fg_SplitAttributes(_Attributes, FileAttribs, ExtraAttributes);

		using NMib::NPlatform::CUnixPermissionsFile;
		using EStream = CUnixPermissionsFile::EStream;

		CUnixPermissionsFile File;
		bool bUseHandle = false;
		if (NMib::NPlatform::g_bUnixPermissions)
		{
			// f_Open may have followed a native link. Compare IDs against the same target.
			auto Follow = _pOpenFile && !tf_bOnLink ? CUnixPermissionsFile::EFollow::mc_All : CUnixPermissionsFile::EFollow::mc_None;
			DWORD Access = READ_CONTROL | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES | ((_Attributes & EFileAttrib_UnixAttributesValid) ? WRITE_DAC : 0);
			bUseHandle = !File.f_Open(_pFileName, Access, Follow) && (File.m_Access & FILE_WRITE_ATTRIBUTES) && (!File.f_IsReparsePoint() || (tf_bOnLink && File.f_IsNativeLink()));
		}
		if (_pOpenFile && File.m_pFile != INVALID_HANDLE_VALUE && !File.f_IsSameFile(_pOpenFile))
			DMibErrorFile((typename tf_CStr::CFormat("Could not set attributes for '{}'. The file identifiers differ.") << _pFileName).f_GetStr());

		auto fSetFileAttributes = [&](uint32 _FileAttribs) -> bool
			{
				return bUseHandle ? fg_SetFileAttributesOfHandle(File, _FileAttribs) : SetFileAttributesW(_pFileName, _FileAttribs);
			}
		;

		tf_CWinStr ExtendedAttribName;
		bool bChangesStream = false;
		EStream Stream = EStream::mc_Unknown;
		if (!tf_bOnLink && CFile::CSetAttributeEmulationScope::fs_IsEmulationEnabled())
		{
			tf_CWinStr OriginalFileName(_pFileName);
			// Older versions of the library use this exact stream name.
			ExtendedAttribName = OriginalFileName + ":IdsExtAttribs:$DATA";
			if (OriginalFileName.f_GetLen() < 260 && ExtendedAttribName.f_GetLen() >= 260)
				ExtendedAttribName = NFile::NPlatform::fg_ConvertToWindowsPathLocal(NFile::NPlatform::fg_ConvertFromWindowsPathInternal<tf_CWinStr>(ExtendedAttribName));

			if (bUseHandle)
				Stream = File.f_FindStream(NMib::NPlatform::gc_AttributeStream);
			if (Stream == EStream::mc_Unknown)
				Stream = GetFileAttributesW(ExtendedAttribName) != INVALID_FILE_ATTRIBUTES ? EStream::mc_Exists : EStream::mc_Missing;
			bChangesStream = ExtraAttributes || Stream == EStream::mc_Exists;
		}

		// Read-only can block both writes and deletions of the attribute stream.
		bool bReadOnlyLast = bChangesStream && (_Attributes & NMib::NFile::EFileAttrib_ReadOnly);
		if (bReadOnlyLast)
			FileAttribs &= ~FILE_ATTRIBUTE_READONLY;

		if (!FileAttribs)
			FileAttribs = FILE_ATTRIBUTE_NORMAL;

		if (!fSetFileAttributes(FileAttribs))
		{
			DMibErrorFile
				(
					(typename tf_CStr::CFormat("Could not set file attributes for '{}'. Windows reported error {}") << _pFileName << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr()
				)
			;
		}

		using ELinkType = NMib::NPlatform::EUnixPermissionsLink;
		// A stream update may need a temporary mode even when the caller supplied none.
		bool bSetModeOnHandle = bUseHandle && (!bChangesStream || (File.m_Access & WRITE_DAC));
		bool bStreamUpdated = false; // The handle can reuse the new link type when setting the final mode.
		auto fSetPermissionsAs = [&](EFileAttrib _Permissions, ELinkType _Link)
			{
				if (!(_Permissions & EFileAttrib_UnixAttributesValid) || !NMib::NPlatform::g_bUnixPermissions)
					return;

				DWORD Error;
				if (bSetModeOnHandle)
					Error = NMib::NPlatform::fg_UnixPermissions_Set(File, _pFileName, _Permissions, _Link);
				else
					Error = NMib::NPlatform::fg_UnixPermissions_Set(_pFileName, _Permissions, _Link, _pOpenFile);
				fg_CheckSetPermissions<tf_CStr>(_pFileName, Error);
			}
		;
		auto fGetLinkOfHandle = [&]() -> ELinkType
			{
				if (Stream == EStream::mc_Unknown)
					return NMib::NPlatform::fg_UnixPermissions_GetLink(File, _pFileName);

				return NMib::NPlatform::fg_UnixPermissions_GetLink(File, _pFileName, Stream);
			}
		;
		auto fSetPermissions = [&](EFileAttrib _Permissions)
			{
				if (!(_Permissions & EFileAttrib_UnixAttributesValid) || !NMib::NPlatform::g_bUnixPermissions)
					return;

				// A temporary DACL for a new link must already omit group and other write access.
				ELinkType Link = NMib::NPlatform::fg_UnixPermissions_LinkFromFlags(bChangesStream ? ExtraAttributes : EFileAttrib_None);
				if (Link == ELinkType::mc_None && bSetModeOnHandle)
					fSetPermissionsAs(_Permissions, bStreamUpdated ? Link : fGetLinkOfHandle());
				else if (Link == ELinkType::mc_None)
					fg_CheckSetPermissions<tf_CStr>(_pFileName, NMib::NPlatform::fg_UnixPermissions_SetMode(_pFileName, _Permissions, tf_bOnLink, EFileAttrib_None, _pOpenFile));
				else
					fSetPermissionsAs(_Permissions, Link);
			}
		;

		auto fGetPermissions = [&](EFileAttrib &o_Permissions) -> DWORD
			{
				return bUseHandle ? NMib::NPlatform::fg_UnixPermissions_Get(File, o_Permissions) : NMib::NPlatform::fg_UnixPermissions_Get(_pFileName, o_Permissions);
			}
		;

		if constexpr (tf_bOnLink)
		{
			fSetPermissions(_Attributes);

			return;
		}

		EFileAttrib FinalPermissions = _Attributes;
		bool bTemporaryPermissions = false;
		bool bTemporarilyWritable = bReadOnlyLast;
		bool bStreamWritten = false;
		ELinkType PreviousLink = ELinkType::mc_None;
		EFileAttrib PreviousPermissions = EFileAttrib_None;
		// This cleanup guard must work before the memory manager is ready.
		auto RestorePermissions = g_OnScopeExit / [&]
			{
				try
				{
					if (bTemporarilyWritable)
						fSetFileAttributes(FileAttribs | FILE_ATTRIBUTE_READONLY);
					// A failed conversion must not leave the link marker on an ordinary file.
					if (bTemporaryPermissions && bStreamWritten)
						fSetPermissions(FinalPermissions);
					else if (bTemporaryPermissions)
						fSetPermissionsAs(PreviousPermissions, PreviousLink);
				}
				catch (NException::CException const &)
				{
				}
			}
		;

		if (bChangesStream && ExtraAttributes)
		{
			CMalterlibExtendedAttributes NewAttribs;
			NewAttribs.m_ExtendedAttributes = ExtraAttributes;
			if (Stream == EStream::mc_Missing || !fg_HasStoredAttributes(tf_CStr(ExtendedAttribName), NewAttribs))
			{
				auto fWriteStream = [&]
					{
						TCBinaryStreamFile<> Stream;
						Stream.f_Open(tf_CStr(ExtendedAttribName), EFileOpen_Write | EFileOpen_ShareAll | EFileOpen_RawFileName);
						Stream << NewAttribs;
						Stream.f_Close(); // The file destructor suppresses flush errors.
					}
				;

				// The file cache also needs read access.
				constexpr EFileAttrib c_Needed = EFileAttrib_UserRead | EFileAttrib_UserWrite;
				bool bWritten = false;
				if (!(_Attributes & EFileAttrib_UnixAttributesValid))
				{
					// The caller may be able to write the stream without permission to change the DACL.
					try
					{
						fWriteStream();
						bWritten = true;
					}
					catch (CExceptionFile const &)
					{
						EFileAttrib Current = EFileAttrib_None;
						if (!NMib::NPlatform::g_bUnixPermissions || fGetPermissions(Current) != ERROR_SUCCESS || (Current & c_Needed) == c_Needed)
							throw;
						FinalPermissions = Current | EFileAttrib_UnixAttributesValid;
					}
				}
				if (!bWritten)
				{
					if (NMib::NPlatform::g_bUnixPermissions)
					{
						PreviousLink = bUseHandle ? fGetLinkOfHandle() : NMib::NPlatform::fg_UnixPermissions_GetLink(_pFileName, true);
						if (fGetPermissions(PreviousPermissions) == ERROR_SUCCESS)
							PreviousPermissions |= EFileAttrib_UnixAttributesValid;
						else
							PreviousPermissions = EFileAttrib_UnixAttributesValid | EFileAttrib_UserRead | EFileAttrib_UserWrite;
					}
					bTemporaryPermissions = true;
					fSetPermissions(FinalPermissions | c_Needed);
					fWriteStream();
					bStreamWritten = true;
					bStreamUpdated = true;
				}
			}
		}
		else if (bChangesStream && !DeleteFileW(ExtendedAttribName))
		{
			// A concurrent deletion can yield access denied even when the stream is already gone.
			DWORD Error = GetLastError();
			if (GetFileAttributesW(ExtendedAttribName) != INVALID_FILE_ATTRIBUTES)
			{
				DMibErrorFile
					(
						(typename tf_CStr::CFormat("Could not delete attribute stream '{}'. Error {}") << ExtendedAttribName << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr()
					)
				;
			}

			// The stream can be missing on a native link while its target still has emulated link flags.
			Stream = EStream::mc_Unknown;
			bChangesStream = false;
		}

		bStreamUpdated = bChangesStream;

		if (bReadOnlyLast)
		{
			if (FileAttribs == FILE_ATTRIBUTE_NORMAL)
				FileAttribs = 0;
			FileAttribs |= FILE_ATTRIBUTE_READONLY;
			if (!fSetFileAttributes(FileAttribs))
			{
				DMibErrorFile
					(
						(typename tf_CStr::CFormat("Could not set file attributes for '{}'. Windows reported error {}") << _pFileName << NMib::NPlatform::fg_Win32_GetLastErrorStr())
						.f_GetStr()
					)
				;
			}
		}

		bTemporarilyWritable = false;

		// The final mode can revoke access needed to update the attribute stream.
		fSetPermissions(FinalPermissions);

		if (bChangesStream && NMib::NPlatform::g_bUnixPermissions)
		{
			// A caller who can write the stream may lack WRITE_DAC to update the link marker and grants.
			using namespace NMib::NPlatform;
			CUnixPermissionsFile Opened;
			if (!bUseHandle && Opened.f_Open(_pFileName, READ_CONTROL | FILE_READ_ATTRIBUTES, CUnixPermissionsFile::EFollow::mc_All))
				Opened.f_Close();
			CUnixPermissionsFile &Current = bUseHandle ? File : Opened;

			EFileAttrib Marked = fg_UnixPermissions_GetEmulatedLinkFlags(Current);
			EFileAttrib Permissions = EFileAttrib_None;
			auto Link = fg_UnixPermissions_LinkFromFlags(ExtraAttributes);
			bool bExplicitMode = Marked || (Link != EUnixPermissionsLink::mc_None && fg_UnixPermissions_HasExplicit(Current));
			if (bExplicitMode && fg_UnixPermissions_LinkFromFlags(Marked) != Link && fg_UnixPermissions_Get(Current, Permissions) == ERROR_SUCCESS)
				fg_UnixPermissions_Set(_pFileName, Permissions, Link, _pOpenFile);
		}

		bTemporaryPermissions = false;
	}

	// An interrupted write can leave an empty stream. The DACL may still identify the link.
	template <typename tf_CWinStr, typename tf_CStr>
	EFileAttrib fg_ReadStoredAttributes(ch16 const *_pFileName, NMib::NPlatform::CUnixPermissionsFile::EStream _Stream = NMib::NPlatform::CUnixPermissionsFile::EStream::mc_Unknown)
	{
		// The stream suffix alone can push a path past MAX_PATH.
		auto fConvertLong = [](tf_CWinStr const &_Path) -> tf_CWinStr
			{
				if (_Path.f_GetLen() < 260)
					return _Path;

				return NFile::NPlatform::fg_ConvertToWindowsPathLocal(NFile::NPlatform::fg_ConvertFromWindowsPathInternal<tf_CWinStr>(_Path));
			}
		;
		tf_CWinStr FileName = fConvertLong(tf_CWinStr(_pFileName));
		tf_CWinStr ExtendedAttribName = FileName + ":IdsExtAttribs:$DATA";
		if (FileName.f_GetLen() < 260)
			ExtendedAttribName = fConvertLong(ExtendedAttribName);

		using EStream = NMib::NPlatform::CUnixPermissionsFile::EStream;
		if (_Stream == EStream::mc_Missing || (_Stream == EStream::mc_Unknown && GetFileAttributesW(ExtendedAttribName) == INVALID_FILE_ATTRIBUTES))
			return EFileAttrib_None;

		try
		{
			TCBinaryStreamFile<> Stream;
			Stream.f_Open(tf_CStr(ExtendedAttribName), EFileOpen_Read | EFileOpen_ShareAll | EFileOpen_RawFileName);
			if (Stream.f_GetLength())
			{
				CMalterlibExtendedAttributes Attributes;
				Stream >> Attributes;

				return fg_GetStoredAttributes(Attributes.m_ExtendedAttributes);
			}
		}
		catch (CExceptionFile const &)
		{
		}

		return NMib::NPlatform::g_bUnixPermissions ? NMib::NPlatform::fg_UnixPermissions_GetEmulatedLinkFlags(FileName) : EFileAttrib_None;
	}

	template <typename tf_CWinStr, typename tf_CStr, bool tf_bThrow>
	auto fg_GetAttributesInternalWithAttribs
		(
			ch16 const *_pFileName
			, uint32 _FileAttribs
			, bool _bUnixPermissions
			, bool _bFollowLinks
			, NMib::NPlatform::CUnixPermissionsFile const *_pFile // Optional handle opened without following the final reparse point.
		)
		-> EFileAttrib
	{
		if (_FileAttribs == INVALID_FILE_ATTRIBUTES)
		{
			if constexpr (tf_bThrow)
			{
				DMibErrorFile
					(
						(typename tf_CStr::CFormat("Windows returned an error from GetFileAttributes({}): {}") << _pFileName << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr()
					)
				;
			}
			else
				return EFileAttrib_None;
		}

		uint32 MalterlibAttr = 0;
		if (_FileAttribs & FILE_ATTRIBUTE_DIRECTORY)
			MalterlibAttr |= NMib::NFile::EFileAttrib_Directory;
		else
			MalterlibAttr |= NMib::NFile::EFileAttrib_File;
		if (_FileAttribs & FILE_ATTRIBUTE_REPARSE_POINT)
			MalterlibAttr |= NMib::NFile::EFileAttrib_Link;
		if (_FileAttribs & FILE_ATTRIBUTE_HIDDEN)
			MalterlibAttr |= NMib::NFile::EFileAttrib_Hidden;
		if (_FileAttribs & FILE_ATTRIBUTE_READONLY)
			MalterlibAttr |= NMib::NFile::EFileAttrib_ReadOnly;
		if (_FileAttribs & FILE_ATTRIBUTE_SYSTEM)
			MalterlibAttr |= NMib::NFile::EFileAttrib_System;
		if (_FileAttribs & FILE_ATTRIBUTE_ARCHIVE)
			MalterlibAttr |= NMib::NFile::EFileAttrib_Archive;

		tf_CWinStr FileName(_pFileName);
		if (FileName.f_GetLen() >= 260)
			FileName = NFile::NPlatform::fg_ConvertToWindowsPathLocal(NFile::NPlatform::fg_ConvertFromWindowsPathInternal<tf_CWinStr>(FileName));

		using CUnixPermissionsFile = NMib::NPlatform::CUnixPermissionsFile;
		bool bReadPermissions = _bUnixPermissions && NMib::NPlatform::g_bUnixPermissions;
		CUnixPermissionsFile File;
		if (!_pFile && bReadPermissions && !File.f_Open(FileName, READ_CONTROL | FILE_READ_ATTRIBUTES, CUnixPermissionsFile::EFollow::mc_None, _FileAttribs))
			_pFile = &File;

		if (CFile::CSetAttributeEmulationScope::fs_IsEmulationEnabled())
		{
			auto Stream = _pFile ? _pFile->f_FindStream(NMib::NPlatform::gc_AttributeStream) : CUnixPermissionsFile::EStream::mc_Unknown;
			MalterlibAttr |= fg_ReadStoredAttributes<tf_CWinStr, tf_CStr>(_pFileName, Stream);
		}

		if (bReadPermissions)
		{
			EFileAttrib Permissions = EFileAttrib_AllUnixPermissions;
			bool bIsReparsePoint = (_FileAttribs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
			bool bIsEmulatedLink = (MalterlibAttr & EFileAttrib_Link) && !bIsReparsePoint;

			// Following an emulated link here means reporting 0777 without resolving its stored path.
			if (!bIsEmulatedLink || !_bFollowLinks)
			{
				// Unix sockets are reparse points without a link target.
				auto fIsNativeLink = [&]
					{
						return _pFile ? _pFile->f_IsNativeLink() : NMib::NPlatform::fg_UnixPermissions_IsNativeLink(FileName);
					}
				;
				bool bOnLink = bIsEmulatedLink || (bIsReparsePoint && !_bFollowLinks && fIsNativeLink());
				DWORD Error;
				if (_pFile && (bOnLink || !bIsReparsePoint))
					Error = NMib::NPlatform::fg_UnixPermissions_Get(*_pFile, Permissions);
				else
					Error = NMib::NPlatform::fg_UnixPermissions_Get(FileName, Permissions, bOnLink);
				// For a missing target or a Unix socket, the link's own mode may be the only one we can read.
				if (bIsReparsePoint && !bOnLink && (Error == ERROR_FILE_NOT_FOUND || Error == ERROR_PATH_NOT_FOUND || Error == ERROR_CANT_ACCESS_FILE))
					Error = NMib::NPlatform::fg_UnixPermissions_Get(FileName, Permissions, true);
				if (Error)
					Permissions = EFileAttrib_None;
			}
			MalterlibAttr |= Permissions;
		}

		return (EFileAttrib)MalterlibAttr;
	}

	template <typename tf_CWinStr, typename tf_CStr, bool tf_bThrow>
	EFileAttrib fg_GetAttributesInternal(ch16 const *_pFileName, bool _bFollowLinks = false)
	{
		using CUnixPermissionsFile = NMib::NPlatform::CUnixPermissionsFile;
		CUnixPermissionsFile File;
		if (NMib::NPlatform::g_bUnixPermissions && !File.f_Open(_pFileName, READ_CONTROL | FILE_READ_ATTRIBUTES, CUnixPermissionsFile::EFollow::mc_None))
			return fg_GetAttributesInternalWithAttribs<tf_CWinStr, tf_CStr, tf_bThrow>(_pFileName, File.m_Attributes, true, _bFollowLinks, &File);

		return fg_GetAttributesInternalWithAttribs<tf_CWinStr, tf_CStr, tf_bThrow>(_pFileName, GetFileAttributesW(_pFileName), true, _bFollowLinks);
	}
}

namespace NMib::NPlatform
{
	// An emulated link needs link permissions even when _bFollowLinks is true.
	EUnixPermissionsLink fg_UnixPermissions_GetLink(ch16 const *_pPath, bool _bFollowLinks)
	{
		CUnixPermissionsFile File;
		if (DWORD Error = File.f_Open(_pPath, FILE_READ_ATTRIBUTES, _bFollowLinks ? CUnixPermissionsFile::EFollow::mc_All : CUnixPermissionsFile::EFollow::mc_ExceptLinks))
		{
			bool bMissing = _bFollowLinks || Error == ERROR_FILE_NOT_FOUND || Error == ERROR_PATH_NOT_FOUND;
			return bMissing ? EUnixPermissionsLink::mc_None : EUnixPermissionsLink::mc_Native;
		}

		return fg_UnixPermissions_GetLink(File, _pPath);
	}

	EUnixPermissionsLink fg_UnixPermissions_GetLink(CUnixPermissionsFile const &_File, ch16 const *_pPath)
	{
		if (_File.f_IsNativeLink())
			return EUnixPermissionsLink::mc_Native;

		return fg_UnixPermissions_GetLink(_File, _pPath, _File.f_FindStream(gc_AttributeStream));
	}

	EUnixPermissionsLink fg_UnixPermissions_GetLink(CUnixPermissionsFile const &_File, ch16 const *_pPath, CUnixPermissionsFile::EStream _Stream)
	{
		if (_File.f_IsNativeLink())
			return EUnixPermissionsLink::mc_Native;
		if (_File.f_IsReparsePoint() || _Stream == CUnixPermissionsFile::EStream::mc_Missing)
			return EUnixPermissionsLink::mc_None;

		CWStrNonTracked Path = _pPath; // Files can be opened before the memory manager is initialized.
		if (_File.m_bFollowed)
		{
			// A native link can point to an emulated link with its own attribute stream.
			DWORD nCharacters = GetFinalPathNameByHandleW(_File.m_pFile, nullptr, 0, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
			if (!nCharacters)
				return EUnixPermissionsLink::mc_None;

			CWStrNonTracked Target;
			DWORD nWritten = GetFinalPathNameByHandleW(_File.m_pFile, Target.f_GetStr(nCharacters + 1), nCharacters, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
			if (!nWritten || nWritten >= nCharacters)
				return EUnixPermissionsLink::mc_None;

			Target.f_SetStrLen(nWritten);
			Path = Target;
		}

		// The stored link flags affect permissions even when attribute emulation is disabled.
		return fg_UnixPermissions_LinkFromFlags(fg_ReadStoredAttributes<CWStrNonTracked, CStrNonTracked>(Path, _Stream));
	}
}

namespace
{
	// After a rename, reopening the original path could affect a different file.
	template <typename tf_CWinStr>
	tf_CWinStr fg_GetNameOfOpenFile(CWin32File &_File)
	{
		if (NMib::NPlatform::g_bUnixPermissions)
		{
			// A share may reject normalized names, and a volume may lack a drive letter.
			for (DWORD Flags : {FILE_NAME_NORMALIZED | VOLUME_NAME_DOS, FILE_NAME_OPENED | VOLUME_NAME_DOS, FILE_NAME_OPENED | VOLUME_NAME_GUID})
			{
				DWORD nCharacters = GetFinalPathNameByHandleW(_File.m_pFile, nullptr, 0, Flags);
				if (!nCharacters)
					continue;

				tf_CWinStr Path;
				DWORD nWritten = GetFinalPathNameByHandleW(_File.m_pFile, Path.f_GetStr(nCharacters + 1), nCharacters, Flags);
				Path.f_SetStrLen(nWritten < nCharacters ? nWritten : 0);
				if (Path)
					return Path;
			}
		}

		return _File.f_GetName();
	}
}

NMib::NFile::EFileAttrib NSys::NFile::fg_GetSupportedAttributes()
{
	using namespace NMib::NFile;
	return EFileAttrib_Directory
		| EFileAttrib_Link
		| EFileAttrib_Hidden
		| EFileAttrib_ReadOnly
		| EFileAttrib_System
		| EFileAttrib_File
		| EFileAttrib_Archive
		| EFileAttrib_EmulatedLink
		| (NMib::NPlatform::g_bUnixPermissions ? EFileAttrib_AllUnixPermissions : EFileAttrib_None)
	;
}

NMib::NFile::EFileAttrib NSys::NFile::fg_GetValidAttributes()
{
	return NMib::NPlatform::g_bUnixPermissions ? EFileAttrib_UnixAttributesValid : EFileAttrib_None;
}

umint NSys::NFile::fg_MaximumPathLength()
{
	return NMib::NFile::NPlatform::gc_MaxWindowsPath;
}

void NSys::NFile::fg_SetAttributes(void *_pFile, EFileAttrib _Attributes)
{
	auto *pFile = ((CWin32File *)_pFile);
	if (pFile->f_IsNonTracked())
		fg_SetAttributesOfOpenFile<CWStrNonTracked, CStrNonTracked>(pFile->m_pFile, fg_GetNameOfOpenFile<CWStrNonTracked>(*pFile), _Attributes);
	else
		fg_SetAttributesOfOpenFile<CWStr, CStr>(pFile->m_pFile, fg_GetNameOfOpenFile<CWStr>(*pFile), _Attributes);
}

void NSys::NFile::fg_SetAttributes(NMib::NStr::CStr const &_FileName, EFileAttrib _Attributes)
{
	fg_SetAttributesInternal<CWStr, CStr>(NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_FileName), _Attributes);
}

void NSys::NFile::fg_SetAttributesOnLink(NMib::NStr::CStr const &_FileName, EFileAttrib _Attributes)
{
	fg_SetAttributesInternal<CWStr, CStr, true>(NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_FileName), _Attributes);
}

EFileAttrib NSys::NFile::fg_GetAttributes(void *_pFile)
{
	auto *pFile = ((CWin32File *)_pFile);
	if (pFile->f_IsNonTracked())
		return fg_GetAttributesInternal<CWStrNonTracked, CStrNonTracked, true>(fg_GetNameOfOpenFile<CWStrNonTracked>(*pFile));
	else
		return fg_GetAttributesInternal<CWStr, CStr, true>(fg_GetNameOfOpenFile<CWStr>(*pFile));
}

EFileAttrib NSys::NFile::fg_GetAttributes(NMib::NStr::CStr const &_FileName)
{
	return fg_GetAttributesInternal<CWStr, CStr, true>(NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_FileName), true);
}

EFileAttrib NSys::NFile::fg_GetAttributesOnLink(NMib::NStr::CStr const &_FileName)
{
	return fg_GetAttributesInternal<CWStr, CStr, true>(NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_FileName));
}

namespace NMib::NPlatform
{
	// Returns volume and file ID (128-bit where supported, otherwise 64-bit index); false preserves the platform error.
	bool fg_GetUniqueFileIdentifier(HANDLE _pFile, NMib::NFile::CUniqueFileIdentifier &o_Identifier)
	{
		if (NLocal::g_OptionalFunctions.m_fGetFileInformationByHandleEx)
		{
			Undocumented_FILE_ID_INFO FileIDInfo;
			if (NLocal::g_OptionalFunctions.m_fGetFileInformationByHandleEx(_pFile, Undocumented_FileIdInfo, &FileIDInfo, sizeof(FileIDInfo)))
			{
				o_Identifier.m_VolumeID = FileIDInfo.VolumeSerialNumber;
				o_Identifier.m_FileID = 0;
				fg_MemCopy(&o_Identifier.m_FileID, &FileIDInfo.FileId, fg_Min(sizeof(o_Identifier.m_FileID), sizeof(FileIDInfo.FileId)));

				return true;
			}
		}

		BY_HANDLE_FILE_INFORMATION FileInfo;
		if (!GetFileInformationByHandle(_pFile, &FileInfo))
			return false;

		o_Identifier.m_VolumeID = FileInfo.dwVolumeSerialNumber;
		o_Identifier.m_FileID = uint64(FileInfo.nFileIndexHigh) << 32;
		o_Identifier.m_FileID += FileInfo.nFileIndexLow;

		return true;
	}
}

NMib::NFile::CUniqueFileIdentifier NSys::NFile::fg_GetUniqueIdentifier(void *_pFile)
{
	auto pFile = ((CWin32File *)_pFile);

	NMib::NFile::CUniqueFileIdentifier FileID;
	if (!NMib::NPlatform::fg_GetUniqueFileIdentifier(pFile->m_pFile, FileID))
		DMibErrorFile((CStr::CFormat("Windows returned an error from GetFileInformationByHandle({}): {}") << pFile->f_GetName() << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());

	return FileID;
}

NMib::NFile::CUniqueFileIdentifier NSys::NFile::fg_GetUniqueIdentifier(NMib::NStr::CStr const &_FileName)
{
	CFile File;
	auto FileOpenFlags = EFileOpen_ShareAll | EFileOpen_ReadAttribs;
	if (CFile::fs_FileExists(_FileName, EFileAttrib_Directory))
		FileOpenFlags |= EFileOpen_Directory;
	File.f_Open(_FileName, FileOpenFlags);

	return File.f_GetUniqueIdentifier();
}

NMib::NFile::CUniqueFileIdentifier NSys::NFile::fg_GetUniqueIdentifierOnLink(NMib::NStr::CStr const &_FileName)
{
	return fg_GetUniqueIdentifier(_FileName);
}

CMibFilePos NSys::NFile::fg_GetSize(void *_pFile)
{
	CMibFilePos Ret;
	if (!GetFileSizeEx(((CWin32File *)_pFile)->m_pFile, (LARGE_INTEGER *)&Ret))
	{
		DMibErrorFile
			(
				(CStr::CFormat("Windows returned an error from GetFileSizeEx({}): {}") << ((CWin32File *)_pFile)->f_GetName() << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr()
			)
		;
	}
	return Ret;
}

void NSys::NFile::fg_SetSize(void *_pFile, CMibFilePos const &_Size)
{
	CMibFilePos NewOffset;

	if (!SetFilePointerEx(((CWin32File *)_pFile)->m_pFile, *((LARGE_INTEGER *)&_Size), (LARGE_INTEGER *)&NewOffset, FILE_BEGIN))
	{
		DMibErrorFile
			(
				(CStr::CFormat("Windows returned an error from SetFilePointerEx({}): {}") << ((CWin32File *)_pFile)->f_GetName() << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr()
			)
		;
	}

	if (NewOffset != _Size)
		DMibErrorFile("Failed to move file pointer to file size location");

	if (!SetEndOfFile(((CWin32File *)_pFile)->m_pFile))
	{
		DMibErrorFile
			(
				(CStr::CFormat("Windows returned an error from SetEndOfFile({}): {}") << ((CWin32File *)_pFile)->f_GetName() << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr()
			)
		;
	}
}

void NSys::NFile::fg_FileEnumOtherHandles(NMib::NStr::CStr const &_FileName, NContainer::TCVector<NMib::NFile::CFileHandle> &_HandleInfo)
{
	CStr CommonPath = NMib::NFile::CFile::fs_GetPath(_FileName);
	CStr TestFileName = CommonPath + "/" + CStr(NSys::fg_System_GenerateUUID());
	CStr FindFile = NMib::NFile::CFile::fs_GetFile(_FileName);
	void *pFile;
	try
	{
		pFile = NSys::NFile::fg_Open(TestFileName, NMib::NFile::EFileOpen_Write, NMib::NFile::EFileAttrib_None);
	}
	catch (NException::CException)
	{
		// Just fail
		return;
	}

	void *pFileHandle = ((CWin32File *)pFile)->m_pFile;
	uint32 CurrentProcessID = GetCurrentProcessId();

	CHandleInformation Info;
	TCVector<CHandleInformation::CHandleInfo> Handles;
	Info.f_EnumHandles(Handles);

	CHandleInformation::CHandleInfo *pThisHandle = nullptr;
	umint nHandles = Handles.f_GetLen();
	CStr ToTrace;
	for (umint iHandle = 0; iHandle < nHandles; ++iHandle)
	{
		CHandleInformation::CHandleInfo &Handle = Handles[iHandle];
		DMibDTrace("{} - {} - {}\r\n", Handle.m_HandleName, Handle.m_ProcessID, Handle.m_HandleID);
		if (Handle.m_ProcessID == CurrentProcessID && Handle.m_HandleID == (uint32)(umint)pFileHandle)
		{
			pThisHandle = &Handle;
			break;
		}
	}
	if (pThisHandle)
	{
		CStr BasePath = NMib::NFile::CFile::fs_GetPath(pThisHandle->m_HandleName.f_ReplaceChar('\\', '/'));
		CStr FileToFind = BasePath + "/" + FindFile;
		umint nHandles = Handles.f_GetLen();
		for (umint iHandle = 0; iHandle < nHandles; ++iHandle)
		{
			CHandleInformation::CHandleInfo &Handle = Handles[iHandle];
			if (Handle.m_HandleName.f_ReplaceChar('\\', '/') == FileToFind)
			{
				NMib::NFile::CFileHandle &NewHandle = _HandleInfo.f_Insert();
				NewHandle.m_Process = Handle.m_ProcessName;
				NewHandle.m_ProcessID = Handle.m_ProcessID;
				NewHandle.m_HandleID = Handle.m_HandleID;
			}
		}
	}

	NSys::NFile::fg_Close(pFile);
	try
	{
		NSys::NFile::fg_Delete(TestFileName);
	}
	catch (NException::CException)
	{
	}
}

void NSys::NFile::fg_FileEnumOtherHandles(void *_pFile, NContainer::TCVector<NMib::NFile::CFileHandle> &_HandleInfo)
{
	void *pFileHandle = ((CWin32File *)_pFile)->m_pFile;
	uint32 CurrentProcessID = GetCurrentProcessId();

	CHandleInformation Info;
	TCVector<CHandleInformation::CHandleInfo> Handles;
	Info.f_EnumHandles(Handles);

	CHandleInformation::CHandleInfo *pThisHandle = nullptr;
	umint nHandles = Handles.f_GetLen();
	CStr ToTrace;
	for (umint iHandle = 0; iHandle < nHandles; ++iHandle)
	{
		CHandleInformation::CHandleInfo &Handle = Handles[iHandle];
		if (Handle.m_ProcessID == CurrentProcessID && Handle.m_HandleID == (uint32)(umint)pFileHandle)
		{
			pThisHandle = &Handle;
			break;
		}
	}
	if (pThisHandle)
	{
		umint nHandles = Handles.f_GetLen();
		for (umint iHandle = 0; iHandle < nHandles; ++iHandle)
		{
			CHandleInformation::CHandleInfo &Handle = Handles[iHandle];
			if (Handle.m_HandleName == pThisHandle->m_HandleName && &Handle != pThisHandle)
			{
				NMib::NFile::CFileHandle &NewHandle = _HandleInfo.f_Insert();
				NewHandle.m_Process = Handle.m_ProcessName;
				NewHandle.m_ProcessID = Handle.m_ProcessID;
				NewHandle.m_HandleID = Handle.m_HandleID;
			}
		}
	}
}

void NSys::NFile::fg_SetCreationTime(void *_pFile, NTime::CTime const &_Time)
{
	FILETIME Time;
	NMib::NFile::NPlatform::fg_Win32_MalterlibTimeToFileTime(_Time, Time);

	if (!SetFileTime(((CWin32File *)_pFile)->m_pFile, &Time, nullptr, nullptr))
		DMibErrorFile((CStr::CFormat("Windows returned an error from SetFileTime({}): {}") << ((CWin32File *)_pFile)->f_GetName() << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
}

void NSys::NFile::fg_SetAccessTime(void *_pFile, NTime::CTime const &_Time)
{
	FILETIME Time;
	NMib::NFile::NPlatform::fg_Win32_MalterlibTimeToFileTime(_Time, Time);

	if (!SetFileTime(((CWin32File *)_pFile)->m_pFile, nullptr, &Time, nullptr))
		DMibErrorFile((CStr::CFormat("Windows returned an error from SetFileTime({}): {}") << ((CWin32File *)_pFile)->f_GetName() << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
}

void NSys::NFile::fg_SetWriteTime(void *_pFile, NTime::CTime const &_Time)
{
	FILETIME Time;
	NMib::NFile::NPlatform::fg_Win32_MalterlibTimeToFileTime(_Time, Time);

	if (!SetFileTime(((CWin32File *)_pFile)->m_pFile, nullptr, nullptr, &Time))
		DMibErrorFile((CStr::CFormat("Windows returned an error from SetFileTime({}): {}") << ((CWin32File *)_pFile)->f_GetName() << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
}

NTime::CTime NSys::NFile::fg_GetCreationTime(void *_pFile)
{
	FILETIME Time;
	if (!GetFileTime(((CWin32File *)_pFile)->m_pFile, &Time, nullptr, nullptr))
		DMibErrorFile((CStr::CFormat("Windows returned an error from GetFileTime({}): {}") << ((CWin32File *)_pFile)->f_GetName() << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());

	return NMib::NFile::NPlatform::fg_Win32_FileTimeToMalterlibTime(Time);
}

NTime::CTime NSys::NFile::fg_GetAccessTime(void *_pFile)
{
	FILETIME Time;
	if (!GetFileTime(((CWin32File *)_pFile)->m_pFile, nullptr, &Time, nullptr))
		DMibErrorFile((CStr::CFormat("Windows returned an error from GetFileTime({}): {}") << ((CWin32File *)_pFile)->f_GetName() << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());

	return NMib::NFile::NPlatform::fg_Win32_FileTimeToMalterlibTime(Time);
}

NTime::CTime NSys::NFile::fg_GetWriteTime(void *_pFile)
{
	FILETIME Time;
	if (!GetFileTime(((CWin32File *)_pFile)->m_pFile, nullptr, nullptr, &Time))
		DMibErrorFile((CStr::CFormat("Windows returned an error from GetFileTime({}): {}") << ((CWin32File *)_pFile)->f_GetName() << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());

	return NMib::NFile::NPlatform::fg_Win32_FileTimeToMalterlibTime(Time);
}

void NSys::NFile::fg_SetCreationTime(NMib::NStr::CStr const &_FileName, NTime::CTime const &_Time)
{
	CFile File;
	auto FileOpenFlags = EFileOpen_ShareAll | EFileOpen_ReadAttribs | EFileOpen_WriteAttribs;
	if (CFile::fs_FileExists(CStr(_FileName), EFileAttrib_Directory))
		FileOpenFlags |= EFileOpen_Directory;
	File.f_Open(_FileName, FileOpenFlags);
	File.f_SetCreationTime(_Time);
}

void NSys::NFile::fg_SetAccessTime(NMib::NStr::CStr const &_FileName, NTime::CTime const &_Time)
{
	CFile File;
	auto FileOpenFlags = EFileOpen_ShareAll | EFileOpen_ReadAttribs | EFileOpen_WriteAttribs;
	if (CFile::fs_FileExists(CStr(_FileName), EFileAttrib_Directory))
		FileOpenFlags |= EFileOpen_Directory;
	File.f_Open(_FileName, FileOpenFlags);
	File.f_SetAccessTime(_Time);
}

void NSys::NFile::fg_SetWriteTime(NMib::NStr::CStr const &_FileName, NTime::CTime const &_Time)
{
	CFile File;
	auto FileOpenFlags = EFileOpen_ShareAll | EFileOpen_ReadAttribs | EFileOpen_WriteAttribs;
	if (CFile::fs_FileExists(CStr(_FileName), EFileAttrib_Directory))
		FileOpenFlags |= EFileOpen_Directory;
	File.f_Open(_FileName, FileOpenFlags);
	File.f_SetWriteTime(_Time);
}

void NSys::NFile::fg_SetCreationTimeOnLink(NMib::NStr::CStr const &_FileName, NTime::CTime const &_Time)
{
	CFile File;
	auto FileOpenFlags = EFileOpen_ShareAll | EFileOpen_ReadAttribs | EFileOpen_WriteAttribs | EFileOpen_Link;
	if (CFile::fs_FileExists(CStr(_FileName), EFileAttrib_Directory))
		FileOpenFlags |= EFileOpen_Directory;
	File.f_Open(_FileName, FileOpenFlags);
	File.f_SetCreationTime(_Time);
}

void NSys::NFile::fg_SetAccessTimeOnLink(NMib::NStr::CStr const &_FileName, NTime::CTime const &_Time)
{
	CFile File;
	auto FileOpenFlags = EFileOpen_ShareAll | EFileOpen_ReadAttribs | EFileOpen_WriteAttribs | EFileOpen_Link;
	if (CFile::fs_FileExists(CStr(_FileName), EFileAttrib_Directory))
		FileOpenFlags |= EFileOpen_Directory;
	File.f_Open(_FileName, FileOpenFlags);
	File.f_SetAccessTime(_Time);
}

void NSys::NFile::fg_SetWriteTimeOnLink(NMib::NStr::CStr const &_FileName, NTime::CTime const &_Time)
{
	CFile File;
	auto FileOpenFlags = EFileOpen_ShareAll | EFileOpen_ReadAttribs | EFileOpen_WriteAttribs | EFileOpen_Link;
	if (CFile::fs_FileExists(CStr(_FileName), EFileAttrib_Directory))
		FileOpenFlags |= EFileOpen_Directory;
	File.f_Open(_FileName, FileOpenFlags);
	File.f_SetWriteTime(_Time);
}

NTime::CTime NSys::NFile::fg_GetCreationTime(NMib::NStr::CStr const &_FileName)
{
	auto FileOpenFlags = EFileOpen_ShareAll | EFileOpen_ReadAttribs;
	if (CFile::fs_FileExists(CStr(_FileName), EFileAttrib_Directory))
		FileOpenFlags |= EFileOpen_Directory;

	CFile File;
	File.f_Open(CStr(_FileName), FileOpenFlags);
	return File.f_GetCreationTime();
}

NTime::CTime NSys::NFile::fg_GetAccessTime(NMib::NStr::CStr const &_FileName)
{
	auto FileOpenFlags = EFileOpen_ShareAll | EFileOpen_ReadAttribs;
	if (CFile::fs_FileExists(CStr(_FileName), EFileAttrib_Directory))
		FileOpenFlags |= EFileOpen_Directory;

	CFile File;
	File.f_Open(CStr(_FileName), FileOpenFlags);
	return File.f_GetAccessTime();
}

NTime::CTime NSys::NFile::fg_GetWriteTime(NMib::NStr::CStr const &_FileName)
{
	auto FileOpenFlags = EFileOpen_ShareAll | EFileOpen_ReadAttribs;
	if (CFile::fs_FileExists(CStr(_FileName), EFileAttrib_Directory))
		FileOpenFlags |= EFileOpen_Directory;

	CFile File;
	File.f_Open(CStr(_FileName), FileOpenFlags);
	return File.f_GetWriteTime();
}

NTime::CTime NSys::NFile::fg_GetCreationTimeOnLink(NMib::NStr::CStr const &_FileName)
{
	auto FileOpenFlags = EFileOpen_ShareAll | EFileOpen_ReadAttribs | EFileOpen_Link;
	if (CFile::fs_FileExists(CStr(_FileName), EFileAttrib_Directory))
		FileOpenFlags |= EFileOpen_Directory;

	CFile File;
	File.f_Open(CStr(_FileName), FileOpenFlags);
	return File.f_GetCreationTime();
}

NTime::CTime NSys::NFile::fg_GetAccessTimeOnLink(NMib::NStr::CStr const &_FileName)
{
	auto FileOpenFlags = EFileOpen_ShareAll | EFileOpen_ReadAttribs | EFileOpen_Link;
	if (CFile::fs_FileExists(CStr(_FileName), EFileAttrib_Directory))
		FileOpenFlags |= EFileOpen_Directory;

	CFile File;
	File.f_Open(CStr(_FileName), FileOpenFlags);
	return File.f_GetAccessTime();
}

NTime::CTime NSys::NFile::fg_GetWriteTimeOnLink(NMib::NStr::CStr const &_FileName)
{
	auto FileOpenFlags = EFileOpen_ShareAll | EFileOpen_ReadAttribs | EFileOpen_Link;
	if (CFile::fs_FileExists(CStr(_FileName), EFileAttrib_Directory))
		FileOpenFlags |= EFileOpen_Directory;

	CFile File;
	File.f_Open(CStr(_FileName), FileOpenFlags);
	return File.f_GetWriteTime();
}

void *NSys::NFile::fg_ChangeNotification_Open(CStr const &_FileName, NMib::NFile::EFileChange _OpenFlags, NMib::NThread::CSemaphoreAggregate *_pReportTo)
{
	return fg_GetLocalSys()->m_FileChangeNoticationContext->f_Open(_FileName, _OpenFlags, _pReportTo);
}

void NSys::NFile::fg_ChangeNotification_Close(void *_pNotification)
{
	fg_GetLocalSys()->m_FileChangeNoticationContext->f_Close(_pNotification);
}

bool NSys::NFile::fg_ChangeNotification_Changed(void *_pNotification)
{
	return fg_GetLocalSys()->m_FileChangeNoticationContext->f_Changed(_pNotification);
}

bool NSys::NFile::fg_ChangeNotification_GetNotification(void *_pNotification, NMib::NStr::CStr &_Path, NMib::NFile::EFileChangeNotification &_Notification, NMib::NStr::CStr &_PathFrom)
{
	return fg_GetLocalSys()->m_FileChangeNoticationContext->f_GetNotification(_pNotification, _Path, _Notification, _PathFrom);
}

bool NSys::NFile::fg_ChangeNotification_Supported()
{
	return true;
}

namespace
{
	using NMib::NPlatform::EUnixPermissionsClass;

	ch8 const *fg_GetClassName(EUnixPermissionsClass _Class)
	{
		return _Class == EUnixPermissionsClass::mc_User ? "owner" : "group";
	}

	CStr fg_GetAccountOfFile(ch16 const *_pPath, bool _bOnLink, EUnixPermissionsClass _Class)
	{
		if (!NMib::NPlatform::g_bUnixPermissions)
			return {};

		CStr Name;
		if (DWORD Error = NMib::NPlatform::fg_UnixPermissions_GetAccount(_pPath, _bOnLink, _Class, Name))
			DMibErrorFile("Could not read the {} of '{}' (error {})"_f << fg_GetClassName(_Class) << _pPath << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error));

		return Name;
	}

	void fg_SetAccountOfFile(ch16 const *_pPath, bool _bOnLink, EUnixPermissionsClass _Class, CStr const &_Name, HANDLE _pOpenFile = nullptr)
	{
		if (!NMib::NPlatform::g_bUnixPermissions)
			return;

		if (DWORD Error = NMib::NPlatform::fg_UnixPermissions_SetAccount(_pPath, _bOnLink, _Class, _Name, _pOpenFile))
		{
			DMibErrorFile
				(
					"Could not set the {} of '{}' to the Windows account '{}' ({})"_f << fg_GetClassName(_Class) << _pPath << _Name << NMib::NPlatform::fg_UnixPermissions_GetErrorStr(Error)
				)
			;
		}
	}
}

namespace
{
	void fg_SetAccountOfOpenFile(CWin32File &_File, EUnixPermissionsClass _Class, CStr const &_Name)
	{
		fg_SetAccountOfFile(fg_GetNameOfOpenFile<CWStr>(_File), fg_IsOpenLink(_File.m_pFile), _Class, _Name, _File.m_pFile);
	}
}

NMib::NStr::CStr NSys::NFile::fg_GetOwnerOnLink(NMib::NStr::CStr const &_Path)
{
	return fg_GetAccountOfFile(NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_Path), true, EUnixPermissionsClass::mc_User);
}

NMib::NStr::CStr NSys::NFile::fg_GetGroupOnLink(NMib::NStr::CStr const &_Path)
{
	return fg_GetAccountOfFile(NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_Path), true, EUnixPermissionsClass::mc_Group);
}

CStr NSys::NFile::fg_GetOwner(CStr const &_Path)
{
	return fg_GetAccountOfFile(NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_Path), false, EUnixPermissionsClass::mc_User);
}

CStr NSys::NFile::fg_GetGroup(CStr const &_Path)
{
	return fg_GetAccountOfFile(NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_Path), false, EUnixPermissionsClass::mc_Group);
}

void NSys::NFile::fg_SetOwner(CStr const &_Path, CStr const &_Owner)
{
	fg_SetAccountOfFile(NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_Path), false, EUnixPermissionsClass::mc_User, _Owner);
}

void NSys::NFile::fg_SetGroup(CStr const &_Path, CStr const &_Group)
{
	fg_SetAccountOfFile(NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_Path), false, EUnixPermissionsClass::mc_Group, _Group);
}

void NSys::NFile::fg_SetOwner(void *_pFile, NMib::NStr::CStr const &_Owner)
{
	fg_SetAccountOfOpenFile(*(CWin32File *)_pFile, EUnixPermissionsClass::mc_User, _Owner);
}

void NSys::NFile::fg_SetGroup(void *_pFile, NMib::NStr::CStr const &_Group)
{
	fg_SetAccountOfOpenFile(*(CWin32File *)_pFile, EUnixPermissionsClass::mc_Group, _Group);
}

void NSys::NFile::fg_SetOwnerOnLink(CStr const &_Path, CStr const &_Owner)
{
	fg_SetAccountOfFile(NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_Path), true, EUnixPermissionsClass::mc_User, _Owner);
}

void NSys::NFile::fg_SetGroupOnLink(CStr const &_Path, CStr const &_Group)
{
	fg_SetAccountOfFile(NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_Path), true, EUnixPermissionsClass::mc_Group, _Group);
}

struct CWin32FileFind
{
	CWin32FileFind();

	~CWin32FileFind();

	EFileAttrib f_ParseAttrib();

	CWStr m_FullPath;
	CStr m_LastFullName;
	WIN32_FIND_DATAW m_FindData;
	void *m_pFindHandle;
	umint m_Mode;
};

CWin32FileFind::CWin32FileFind()
{
	m_pFindHandle = nullptr;
	m_Mode = 0;
}

CWin32FileFind::~CWin32FileFind()
{
	if (m_pFindHandle)
		FindClose(m_pFindHandle);
}

EFileAttrib CWin32FileFind::f_ParseAttrib()
{
	uint32 FileAttribs = m_FindData.dwFileAttributes;
	CWStr OriginalFileName = m_FullPath + m_FindData.cFileName;

	EFileAttrib MalterlibAttr = fg_GetAttributesInternalWithAttribs<CWStr, CStr, false>(OriginalFileName, FileAttribs);

	return MalterlibAttr;
}

//fs_GetExpandedPath

HINSTANCE fg_Win32_GetInstance(void const *_pCode)
{
	MEMORY_BASIC_INFORMATION MemInfo;
	if (VirtualQuery(_pCode, &MemInfo, sizeof(MemInfo)))
		return (HINSTANCE)MemInfo.AllocationBase;
	return nullptr;
}

void *NSys::NFile::fg_FindOpen(CStr const &_FindPattern)
{
	CWStr FindPattern = NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_FindPattern);

	CWStr FullPath;
	if (FindPattern.f_Cmp("\\\\?\\UNC\\", 8) == 0)
	{
		FullPath = "/" + FindPattern.f_Extract(7);
		FullPath.f_SetAt(0, '/');
	}
	else if (FindPattern.f_Cmp("\\\\?\\", 4) == 0)
		FullPath = FindPattern.f_Extract(4);
	else
		FullPath = FindPattern;
	fg_StrReplaceChar(FullPath, '\\', '/');
	int iEnd = fg_StrFindCharReverse(FullPath, '/');

	if (iEnd >= 0)
		FullPath.f_GetStrUniqueWritable()[iEnd + 1] = 0;
	else
		DMibErrorFile("Could not find the end of the path");

	CWin32FileFind *pFind = fg_ConstructObject<CWin32FileFind>(NMemory::CDefaultAllocator());

	FullPath.f_SetModified();

	pFind->m_FullPath = FullPath;
	pFind->m_pFindHandle = FindFirstFileW(FindPattern, &pFind->m_FindData);
	if (pFind->m_pFindHandle == INVALID_HANDLE_VALUE)
	{
		// As on POSIX, a missing directory or no match is an empty result, and any other failure fails the find.
		DWORD Error = GetLastError();
		if (Error != ERROR_FILE_NOT_FOUND && Error != ERROR_PATH_NOT_FOUND && Error != ERROR_NO_MORE_FILES)
		{
			fg_DeleteObject(NMemory::CDefaultAllocator(), pFind);
			DMibErrorFile((CStr::CFormat("Windows returned an error from FindFirstFile({}): {}") << _FindPattern << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr());
		}
	}
	return pFind;
}

CStr const *NSys::NFile::fg_FindNext(void *_pFindContext, EFileAttrib &_FileAttribs)
{
	CWin32FileFind *pFind = (CWin32FileFind *)_pFindContext;

	if (pFind->m_pFindHandle == INVALID_HANDLE_VALUE)
		return nullptr;

	if (pFind->m_Mode == 2)
		return nullptr;
	else
	{
		bool bFound = false;
		while (!bFound)
		{
			if (pFind->m_Mode == 0)
				++pFind->m_Mode;
			else if (pFind->m_Mode == 1)
			{
				if (!FindNextFileW(pFind->m_pFindHandle, &pFind->m_FindData))
				{
					DWORD Error = GetLastError();
					++pFind->m_Mode;
					if (Error != ERROR_NO_MORE_FILES)
					{
						DMibErrorFile
							(
								(CStr::CFormat("Windows returned an error from FindNextFile({}): {}") << pFind->m_FullPath << NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)).f_GetStr()
							)
						;
					}
					return nullptr;
				}
			}

			bFound = fg_StrCmp(pFind->m_FindData.cFileName, ".") != 0 && fg_StrCmp(pFind->m_FindData.cFileName, "..") != 0;
		}
	}

	pFind->m_LastFullName = pFind->m_FullPath + pFind->m_FindData.cFileName;
	fg_StrReplaceChar(pFind->m_LastFullName, '\\', '/');
	_FileAttribs = pFind->f_ParseAttrib();
	return &pFind->m_LastFullName;
}

void NSys::NFile::fg_FindClose(void *_pFindContext)
{
	CWin32FileFind *pFind = (CWin32FileFind *)_pFindContext;
	fg_DeleteObject(NMemory::CDefaultAllocator(), pFind);
}

static DWORD CALLBACK fsg_CopyProgressRoutine
	(
		LARGE_INTEGER _TotalFileSize
		, LARGE_INTEGER _TotalBytesTransferred
		, LARGE_INTEGER _StreamSize
		, LARGE_INTEGER _StreamBytesTransferred
		, DWORD _StreamNumber
		, DWORD _CallbackReason
		, HANDLE _pSourceFile
		, HANDLE _pDestinationFile
		, void *_pData
	)
{
	NMib::NFile::CFileProgress *pProgress = (NMib::NFile::CFileProgress *)_pData;
	pProgress->f_Progress(_TotalBytesTransferred.QuadPart, _TotalFileSize.QuadPart);

	return PROGRESS_CONTINUE;
}

bool NMib::NSys::fg_System_GetOperatingSystemVersion(int &o_Major, int &o_Minor, int &o_Fix, EOperatingSystemArch &o_Arch, bool _bForceUpdate)
{
	OSVERSIONINFOEXW VersionInfo;
	fg_MemClear(VersionInfo);
	VersionInfo.dwOSVersionInfoSize = sizeof(VersionInfo);
	if (!GetVersionExW((OSVERSIONINFO *)&VersionInfo))
		return false;

	o_Major = VersionInfo.dwMajorVersion;
	o_Minor = VersionInfo.dwMinorVersion;
	o_Fix = VersionInfo.dwBuildNumber;

	switch (gs_SysInfo.dwProcessorType)
	{
	case PROCESSOR_ARCHITECTURE_INTEL: o_Arch = EOperatingSystemArch_X86; break;
	case PROCESSOR_ARCHITECTURE_AMD64: o_Arch = EOperatingSystemArch_X64; break;
	case PROCESSOR_ARCHITECTURE_ARM64: o_Arch = EOperatingSystemArch_Arm64; break;
	default: o_Arch = EOperatingSystemArch_Unknown; break;
	}

	return true;
}

void NSys::NFile::fg_Duplicate(NMib::NStr::CStr const &_FileFrom, NMib::NStr::CStr const &_FileTo)
{
	DMibErrorFile("Not supported");
}

bool NSys::NFile::fg_TryDuplicate(NMib::NStr::CStr const &_FileFrom, NMib::NStr::CStr const &_FileTo)
{
	return false;
}

bool NSys::NFile::fg_TryCloneData(NMib::NStr::CStr const &_FileFrom, NMib::NStr::CStr const &_FileTo)
{
	return false;
}

void NSys::NFile::fg_Copy(CStr const &_FileFrom, CStr const &_FileTo, NMib::NFile::CFileProgress &_Progress)
{
	BOOL Cancel = false;
	uint32 Flags = 0;
	if (NLocal::g_VersionInfo.dwMajorVersion > 5 || (NLocal::g_VersionInfo.dwMajorVersion == 5 && NLocal::g_VersionInfo.dwMinorVersion >= 1))
		Flags |= COPY_FILE_ALLOW_DECRYPTED_DESTINATION;

	if
	(
		!CopyFileExW
		(
			NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_FileFrom)
			, NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_FileTo)
			, fsg_CopyProgressRoutine
			, &_Progress
			, &Cancel
			, Flags
		)
	)
	{
		DMibErrorFile((CStr::CFormat("Windows returned an error from CopyFile({}, {}): {}") << _FileFrom << _FileTo << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
	}
}

void NSys::NFile::fg_Copy(CStr const &_FileFrom, CStr const &_FileTo)
{
	if (!CopyFileW(NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_FileFrom), NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_FileTo), false))
		DMibErrorFile((CStr::CFormat("Windows returned an error from CopyFile({}, {}): {}") << _FileFrom << _FileTo << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
}

bool NSys::NFile::fg_CanCreateSymbolicLink(EFileAttrib _Type, ESymbolicLinkFlag _Flags)
{
	if (_Type & EFileAttrib_Directory && !(_Flags & ESymbolicLinkFlag_Relative))
		return true;

	return fg_GetLocalSys()->f_EnableSymLinkSupport();
}

constexpr uint32 gc_EmulateLinkVersion = 0x101;

void NSys::NFile::fg_CreateSymbolicLink(NMib::NStr::CStr const &_FileFrom, NMib::NStr::CStr const &_FileTo, EFileAttrib _Type, ESymbolicLinkFlag _Flags)
{
	fg_GetLocalSys()->f_EnableSymLinkSupport();

	HRESULT CreateSymbolicLinkWError = 0;
	DWORD Flags = 0;
	if (NLocal::g_OptionalFunctions.m_fCreateSymbolicLinkW)
	{
		if (_Type & EFileAttrib_Directory)
			Flags |= 1;

		CWStr ToMount;
		if (_Flags & ESymbolicLinkFlag_Relative)
			ToMount = CWStr(_FileFrom).f_ReplaceChar('/', '\\');
		else if (_Flags & ESymbolicLinkFlag_ConvertToDevicePath)
		{
			ToMount = L"\\\\?\\GLOBALROOT" + NMib::NFile::NPlatform::fg_ConvertToDevicePath(_FileFrom);
			//ToMount.f_SetAt(1, '\\');
		}
		else
			ToMount = NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_FileFrom);

		if
		(
			(NLocal::g_VersionInfo.dwMajorVersion > 10)
			|| (NLocal::g_VersionInfo.dwMajorVersion == 10 && NLocal::g_VersionInfo.dwMinorVersion > 0)
			|| (NLocal::g_VersionInfo.dwMajorVersion == 10 && NLocal::g_VersionInfo.dwBuildNumber >= 14972)
		)
		{
			Flags |= 2; // SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE
		}

		if (NLocal::g_OptionalFunctions.m_fCreateSymbolicLinkW(NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_FileTo), ToMount, Flags))
			return;
		else
			CreateSymbolicLinkWError = GetLastError();
	}

	if (_Type & EFileAttrib_Directory && !(_Flags & ESymbolicLinkFlag_Relative))
	{ // Attempt using a reparse point first.
		CWStr ToMount;

		if (_Flags & ESymbolicLinkFlag_Relative)
			ToMount = CWStr(_FileFrom).f_ReplaceChar('/', '\\');
		else if (_Flags & ESymbolicLinkFlag_ConvertToDevicePath)
			ToMount = NMib::NFile::NPlatform::fg_ConvertToDevicePath(_FileFrom);
		else
		{
			ToMount = NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_FileFrom, true);
			ToMount.f_SetAt(1, '?');
		}

		NMib::NStr::CStr DestFile = _FileTo;

		if (NMib::NFile::CFile::fs_FileExists(DestFile)) // Relax to allow existing empty dir if _Type is dir?
			DMibErrorFile("Destination directory exists");

		EFileOpen TargetFileOpenFlags = EFileOpen_Write | EFileOpen_Link;

		if (_Type & EFileAttrib_Directory)
		{
			TargetFileOpenFlags |= EFileOpen_Directory;
			CFile::fs_CreateDirectory(DestFile);
		}

		CFile TargetFile;

		TargetFile.f_Open(DestFile, TargetFileOpenFlags);

		umint nPathBytes = ToMount.f_GetLen() * sizeof(ch16);

		umint Size = sizeof(REPARSE_DATA_BUFFER) + nPathBytes;
		REPARSE_DATA_BUFFER *pReparseData = (REPARSE_DATA_BUFFER *)NMemory::fg_Alloc(Size);
		fg_MemClear(pReparseData, Size);
		auto Cleanup = fg_OnScopeExit
			(
				[&]
				{
					NMemory::fg_Free(pReparseData, Size);
				}
			)
		;

		{
			pReparseData->ReparseTag = IO_REPARSE_TAG_MOUNT_POINT;
			pReparseData->ReparseDataLength = nPathBytes + 12;
			pReparseData->Reserved = 0;
			pReparseData->MountPointReparseBuffer.SubstituteNameOffset = 0;
			pReparseData->MountPointReparseBuffer.SubstituteNameLength = nPathBytes;
			pReparseData->MountPointReparseBuffer.PrintNameOffset = nPathBytes + 2;
			pReparseData->MountPointReparseBuffer.PrintNameLength = 0;
			fg_StrCopy(pReparseData->MountPointReparseBuffer.PathBuffer, ToMount);
		}

		umint nIOControlBytes = pReparseData->ReparseDataLength + 8;

		DWORD Return;

		if (DeviceIoControl(TargetFile.f_GetOSFile(), FSCTL_SET_REPARSE_POINT, pReparseData, nIOControlBytes, nullptr, 0, &Return, nullptr))
			return;
		else
			DMibDTrace("DeviceIoControl(FSCTL_SET_REPARSE_POINT): {}\r\n", NMib::NPlatform::fg_Win32_GetLastErrorStr());
	}

	if (_Flags & ESymbolicLinkFlag_AllowEmulation)
	{
		TCBinaryStreamFile<> File;
		File.f_Open(_FileTo, EFileOpen_Write | EFileOpen_ShareAll);
		File << gc_EmulateLinkVersion;
		File << _FileFrom;
		File.m_File.f_SetAttributes(File.m_File.f_GetAttributes() | EFileAttrib_Link | EFileAttrib_EmulatedLink | _Type); // Save link emulated

		return;
	}

	if (!NLocal::g_OptionalFunctions.m_fCreateSymbolicLinkW)
		DMibErrorFile("CreateSymbolicLink is not support on this version of Windows");

	DMibErrorFile
		(
			(
				CStr::CFormat("Windows returned an error from CreateSymbolicLinkW({}, {}, {}): {}")
				<< _FileTo
				<< _FileFrom
				<< Flags
				<< NMib::NPlatform::fg_Win32_GetLastErrorStr(CreateSymbolicLinkWError)
			)
			.f_GetStr()
		)
	;
}

NMib::NStr::CStr NSys::NFile::fg_ResolveSymbolicLink(NMib::NStr::CStr const &_FileFrom)
{
	// fg_GetLocalSys()->f_EnableBackupSupport();
	auto Attribs = fg_GetAttributesInternal<CWStr, CStr, false>(NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_FileFrom));
	if (Attribs & EFileAttrib_EmulatedLink)
	{
		TCBinaryStreamFile<> File;
		File.f_Open(_FileFrom, EFileOpen_Read | EFileOpen_ShareAll);

		uint32 Version;
		File >> Version;
		if (Version > gc_EmulateLinkVersion)
			DMibErrorFile(CStr(CStr::CFormat("Invalid emulated link version ({nfh} > {nfh})") << Version << gc_EmulateLinkVersion));
		CStr Link;
		File >> Link;

		return Link;
	}

	EFileOpen TargetFileOpenFlags = EFileOpen_ReadAttribs | EFileOpen_Link;
	if (Attribs & EFileAttrib_Directory)
		TargetFileOpenFlags |= EFileOpen_Directory;

	CFile TargetFile;
	TargetFile.f_Open(_FileFrom, TargetFileOpenFlags);

	umint Size = sizeof(REPARSE_DATA_BUFFER) + 65536 * sizeof(ch16);
	REPARSE_DATA_BUFFER *pReparseData = (REPARSE_DATA_BUFFER *)NMemory::fg_Alloc(Size);
	fg_MemClear(pReparseData, Size);
	auto Cleanup = fg_OnScopeExit
		(
			[&]
			{
				NMemory::fg_Free(pReparseData, Size);
			}
		)
	;

	umint nIOControlBytes = Size;

	DWORD Return;

	if (!DeviceIoControl(TargetFile.f_GetOSFile(), FSCTL_GET_REPARSE_POINT, nullptr, 0, pReparseData, nIOControlBytes, &Return, nullptr))
	{
		DMibErrorFile
			(
				(CStr::CFormat("Windows returned an error from DeviceIoControl(FSCTL_GET_REPARSE_POINT, {}): {}") << _FileFrom << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr()
			)
		;
	}

	CWStr ReturnString;
	switch (pReparseData->ReparseTag)
	{
	case IO_REPARSE_TAG_MOUNT_POINT:
		ReturnString = CWStr
			(
				pReparseData->MountPointReparseBuffer.PathBuffer + pReparseData->MountPointReparseBuffer.SubstituteNameOffset / 2
				, pReparseData->MountPointReparseBuffer.SubstituteNameLength / 2
			)
		;
		break;
	case IO_REPARSE_TAG_SYMLINK:
		ReturnString = CWStr
			(
				pReparseData->SymbolicLinkReparseBuffer.PathBuffer + pReparseData->SymbolicLinkReparseBuffer.SubstituteNameOffset / 2
				, pReparseData->SymbolicLinkReparseBuffer.SubstituteNameLength / 2
			)
		;
		break;
	default: DMibErrorFile(CStr(CStr::CFormat("Unrecognized reparse tag: {nfh}") << pReparseData->ReparseTag));
	}
	if (ReturnString.f_StartsWith("\\??"))
		ReturnString.f_SetAt(1, '\\');
	if (ReturnString.f_StartsWith("\\\\?"))
		return NMib::NFile::NPlatform::fg_ConvertFromWindowsPath(ReturnString);
	return ReturnString.f_ReplaceChar('\\', '/');
}

void NSys::NFile::fg_CreateHardLink(NMib::NStr::CStr const &_FileFrom, NMib::NStr::CStr const &_FileTo)
{
	if (!NLocal::g_OptionalFunctions.m_fCreateHardLinkW)
		DMibErrorFile("CreateHardLink is not support on this version of Windows");

	if
	(
		!NLocal::g_OptionalFunctions.m_fCreateHardLinkW
		(
			NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_FileTo)
			, NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_FileFrom)
			, nullptr
		)
	)
	{
		DMibErrorFile((CStr::CFormat("Windows returned an error from CreateHardLinkW({}, {}): {}") << _FileTo << _FileFrom << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
	}
}

void NSys::NFile::fg_Rename(NMib::NStr::CStr const &_FileFrom, NMib::NStr::CStr const &_FileTo, NMib::NFile::CFileProgress &_Progress)
{
	if
	(
		!MoveFileWithProgressW
		(
			NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_FileFrom)
			, NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_FileTo)
			, fsg_CopyProgressRoutine
			, &_Progress
			, MOVEFILE_WRITE_THROUGH | MOVEFILE_COPY_ALLOWED | MOVEFILE_REPLACE_EXISTING
		)
	)
	{
		DMibErrorFile((CStr::CFormat("Windows returned an error from MoveFile({}, {}): {}") << _FileFrom << _FileTo << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
	}
}

void NSys::NFile::fg_Rename(CStr const &_FileFrom, CStr const &_FileTo)
{
	if
	(
		!MoveFileExW
		(
			NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_FileFrom)
			, NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_FileTo)
			, MOVEFILE_WRITE_THROUGH | MOVEFILE_COPY_ALLOWED | MOVEFILE_REPLACE_EXISTING
		)
	)
	{
		DMibErrorFile((CStr::CFormat("Windows returned an error from MoveFile({}, {}): {}") << _FileFrom << _FileTo << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
	}
}

namespace
{
	struct CWindowsHandle
	{
		CWindowsHandle() = default;

		CWindowsHandle(HANDLE _pHandle);

		CWindowsHandle(CWindowsHandle &&_Other);

		~CWindowsHandle();

		void f_Clear();

		operator bool () const;

		HANDLE m_pHandle = nullptr;
	};

	CWindowsHandle::CWindowsHandle(HANDLE _pHandle)
		: m_pHandle(_pHandle)
	{
	}

	CWindowsHandle::CWindowsHandle(CWindowsHandle &&_Other)
		: m_pHandle(fg_Exchange(_Other.m_pHandle, nullptr))
	{
	}

	CWindowsHandle::~CWindowsHandle()
	{
		if (m_pHandle)
			CloseHandle(m_pHandle);
	}

	void CWindowsHandle::f_Clear()
	{
		if (m_pHandle)
			CloseHandle(fg_Exchange(m_pHandle, nullptr));
	}

	CWindowsHandle::operator bool () const
	{
		return !!m_pHandle;
	}

	template <typename tf_CWStr>
	static CWindowsHandle fg_OpenForRenameOrDelete(tf_CWStr const &_WindowsFile, DWORD _Access = DELETE)
	{
		// File systems without reparse points can reject FILE_FLAG_OPEN_REPARSE_POINT.
		for (DWORD Flags : {DWORD(FILE_FLAG_OPEN_REPARSE_POINT), DWORD(0)})
		{
			HANDLE pFile = CreateFileW
				(
					_WindowsFile
					, _Access
					, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE
					, nullptr
					, OPEN_EXISTING
					, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_BACKUP_SEMANTICS | Flags
					, nullptr
				)
			;
			if (pFile != INVALID_HANDLE_VALUE)
				return pFile;

			if (GetLastError() != ERROR_INVALID_PARAMETER)
				break;
		}

		return {};
	}

	template <typename tf_CWStr>
	static CWindowsHandle fg_PreparePosixSemanticsRenameOrDelete(tf_CWStr const &_WindowsFile)
	{
		if (NLocal::g_VersionInfo.dwBuildNumber < 14393) // Windows 10 RS1
		{
			SetLastError(0);
			return {};
		}

		return fg_OpenForRenameOrDelete(_WindowsFile);
	}
}

#ifndef FILE_RENAME_IGNORE_READONLY_ATTRIBUTE
#	define FILE_RENAME_IGNORE_READONLY_ATTRIBUTE 0x00000040 // NOLINT(malterlib-macro-naming)
#endif

enum class ERenameOpenFile
{
	mc_Posix // Some file systems allow replacing an open file with POSIX semantics.
	, mc_Replace
	, mc_KeepExisting
};

// The handle needs DELETE access.
static bool fg_RenameOpenFile(HANDLE _pFile, CWStr const &_FileTo, ERenameOpenFile _Rename)
{
	umint SizeNeeded = sizeof(FILE_RENAME_INFO) + (_FileTo.f_GetLen() + 1) * sizeof(ch16);

	TCVector<umint> Buffer;
	Buffer.f_SetLen((SizeNeeded + sizeof(umint) - 1) / sizeof(umint));

	FILE_RENAME_INFO *pRenameInfo = (FILE_RENAME_INFO *)Buffer.f_GetArray();

	pRenameInfo->RootDirectory = NULL;
	pRenameInfo->FileNameLength = _FileTo.f_GetLen() * sizeof(ch16);
	pRenameInfo->Flags = 0;
	fg_StrCopy(pRenameInfo->FileName, _FileTo.f_GetStr());

	if (_Rename != ERenameOpenFile::mc_Posix)
	{
		pRenameInfo->ReplaceIfExists = _Rename == ERenameOpenFile::mc_Replace;
		return SetFileInformationByHandle(_pFile, FileRenameInfo, pRenameInfo, SizeNeeded) != FALSE;
	}

	pRenameInfo->Flags = FILE_RENAME_FLAG_POSIX_SEMANTICS | FILE_RENAME_FLAG_REPLACE_IF_EXISTS;
	if (NLocal::g_VersionInfo.dwBuildNumber >= 17763) // Windows 10 RS5
		pRenameInfo->Flags |= FILE_RENAME_IGNORE_READONLY_ATTRIBUTE;

	return SetFileInformationByHandle(_pFile, FILE_INFO_BY_HANDLE_CLASS(22) /*FileRenameInfoEx*/, pRenameInfo, SizeNeeded) != FALSE;
}

// Windows may allow renaming a file it refuses to replace.
// Another process can claim the destination name between moves.
static bool fg_ReplaceByMovingAway(CWStr const &_FileFrom, CWStr const &_FileTo, CStr const &_Destination)
{
	constexpr DWORD c_OldAccess = DELETE | FILE_READ_ATTRIBUTES;
	CWindowsHandle NewHandle = fg_OpenForRenameOrDelete(_FileFrom);
	CWindowsHandle OldHandle = fg_OpenForRenameOrDelete(_FileTo, c_OldAccess);
	if (!NewHandle || !OldHandle)
		return false;

	// Cloud storage can mark a directory as a reparse point without making it a link.
	NMib::NPlatform::CUnixPermissionsFile Destination;
	if (Destination.f_Borrow(OldHandle.m_pHandle, c_OldAccess) != ERROR_SUCCESS || ((Destination.m_Attributes & FILE_ATTRIBUTE_DIRECTORY) && !Destination.f_IsNativeLink()))
		return false;

	CStr OldFile = "{}~{}.TMP"_f << _Destination << NCryptography::fg_FastRandomID();
	auto OldFileW = NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(OldFile);
	auto fRename = [](HANDLE _pFile, CWStr const &_To) -> bool
		{
			return fg_RenameOpenFile(_pFile, _To, ERenameOpenFile::mc_Posix) || fg_RenameOpenFile(_pFile, _To, ERenameOpenFile::mc_Replace);
		}
	;
	if (!fRename(OldHandle.m_pHandle, OldFileW))
	{
		if (!MoveFileExW(_FileTo, OldFileW, MOVEFILE_REPLACE_EXISTING))
			return false;

		// MoveFileExW may have moved a different file. Never reuse the original handle for cleanup or restoration.
		CWindowsHandle MovedHandle = fg_OpenForRenameOrDelete(OldFileW, c_OldAccess);
		fg_Swap(OldHandle.m_pHandle, MovedHandle.m_pHandle);
	}

	if (!fRename(NewHandle.m_pHandle, _FileTo) && !MoveFileExW(_FileFrom, _FileTo, MOVEFILE_REPLACE_EXISTING))
	{
		// Restoring the old name must not overwrite another file.
		if (!fg_RenameOpenFile(OldHandle.m_pHandle, _FileTo, ERenameOpenFile::mc_KeepExisting))
			MoveFileExW(OldFileW, _FileTo, 0);

		return false;
	}

	// Cleanup failure does not undo the replacement.
	if (!NMib::NPlatform::fg_SetPosixDeleteDisposition(OldHandle.m_pHandle))
	{
		if (Destination.m_Attributes & FILE_ATTRIBUTE_READONLY)
			SetFileAttributesW(OldFileW, Destination.m_Attributes & ~FILE_ATTRIBUTE_READONLY);

		FILE_DISPOSITION_INFO Disposition{.DeleteFile = TRUE};
		SetFileInformationByHandle(OldHandle.m_pHandle, FileDispositionInfo, &Disposition, sizeof(Disposition));
	}

	return true;
}

void NSys::NFile::fg_AtomicReplace(CStr const &_FileFrom, CStr const &_FileTo)
{
	auto FileFrom = NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_FileFrom);
	auto FileTo = NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_FileTo);
	DWORD PosixReplaceError = 0;
	if (auto FileHandle = fg_PreparePosixSemanticsRenameOrDelete(FileFrom))
	{
		if (fg_RenameOpenFile(FileHandle.m_pHandle, FileTo, ERenameOpenFile::mc_Posix))
			return;

		PosixReplaceError = GetLastError();
	}

	if (PosixReplaceError == ERROR_ACCESS_DENIED && fg_ReplaceByMovingAway(FileFrom, FileTo, _FileTo))
		return;

	if (!CFile::fs_FileExists(_FileTo))
	{
		CFile::fs_RenameFile(_FileFrom, _FileTo);
		return;
	}

	// ReplaceFileW can retain the old DACL and the stream identifying an emulated link.
	NTime::CStopwatch Stopwatch{true};
	umint nTries = 0;
	while (!MoveFileExW(FileFrom, FileTo, MOVEFILE_REPLACE_EXISTING))
	{
		DWORD MoveError = GetLastError();
		bool bInUse = MoveError == ERROR_ACCESS_DENIED || MoveError == ERROR_SHARING_VIOLATION;
		if (bInUse && fg_ReplaceByMovingAway(FileFrom, FileTo, _FileTo))
			return;

		// Another process may briefly block renames.
		++nTries;
		if (bInUse && (Stopwatch.f_GetTime() < 0.1 || nTries < 10))
		{
			Sleep(0);
			continue;
		}

		CStr MoveFileError = "MoveFileEx failed for '{}' to '{}'. Error {}"_f << _FileFrom << _FileTo << NMib::NPlatform::fg_Win32_GetLastErrorStr(MoveError);

		if (PosixReplaceError)
		{
			DMibErrorFile
				(
					"Windows returned an error from SetFileInformationByHandle(AtomicReplace)({}, {}): {}\n{}"_f
					<< _FileFrom
					<< _FileTo
					<< NMib::NPlatform::fg_Win32_GetLastErrorStr(PosixReplaceError)
					<< MoveFileError
				)
			;
		}

		DMibErrorFile(MoveFileError);
	}
}

NMib::NStream::CFilePos NSys::NFile::fg_GetFreeSpace(NMib::NStr::CStr const &_Path)
{
	ULARGE_INTEGER FreeSpace;
	CWStr Path = NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_Path);
	if (Path.f_GetAt(Path.f_GetLen() - 1) == ':')
		Path += "\\";
	if (!GetDiskFreeSpaceExW(Path, &FreeSpace, nullptr, nullptr))
		DMibErrorFile((CStr::CFormat("Windows returned an error from GetDiskFreeSpaceExW({}): {}") << Path << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());

	return FreeSpace.QuadPart;
}

NMib::NStream::CFilePos NSys::NFile::fg_GetUsedSpace(NMib::NStr::CStr const &_Path)
{
	ULARGE_INTEGER FreeSpace;
	ULARGE_INTEGER TotalSpace;
	CWStr Path = NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_Path);
	if (Path.f_GetAt(Path.f_GetLen() - 1) == ':')
		Path += "\\";
	if (!GetDiskFreeSpaceExW(Path, &FreeSpace, &TotalSpace, nullptr))
		DMibErrorFile((CStr::CFormat("Windows returned an error from GetDiskFreeSpaceExW({}): {}") << Path << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());

	return TotalSpace.QuadPart - FreeSpace.QuadPart;
}

NMib::NStream::CFilePos NSys::NFile::fg_GetTotalSpace(NMib::NStr::CStr const &_Path)
{
	ULARGE_INTEGER FreeSpace;
	ULARGE_INTEGER TotalSpace;
	CWStr Path = NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_Path);
	if (Path.f_GetAt(Path.f_GetLen() - 1) == ':')
		Path += "\\";
	if (!GetDiskFreeSpaceExW(Path, &FreeSpace, &TotalSpace, nullptr))
		DMibErrorFile((CStr::CFormat("Windows returned an error from GetDiskFreeSpaceExW({}): {}") << Path << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());

	return TotalSpace.QuadPart;
}

NContainer::TCVector<NStr::CStr> NSys::NFile::fg_GetMounts(NMib::NFile::EFileMountType _Types)
{
	if (!(_Types & NMib::NFile::EFileMountType_Block))
		return {}; // We don't support special devices on Windows

	if ((_Types & (EFileMountType_Local | EFileMountType_Remote)) == EFileMountType_None)
		return {};

	using namespace NMib::NStr;

	NContainer::TCVector<CWStr> Volumes;
	CWStr VolumePath;
	HANDLE pFind = FindFirstVolumeW(VolumePath.f_GetStr(NMib::NFile::NPlatform::gc_MaxWindowsPath), NMib::NFile::NPlatform::gc_MaxWindowsPath);
	if (pFind == INVALID_HANDLE_VALUE)
	{
		auto LastError = GetLastError();
		if (LastError == ERROR_NO_MORE_FILES)
			return {};

		DMibErrorFile((CStr::CFormat("Windows returned an error from FindFirstVolumeW(): {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(LastError)).f_GetStr());
	}
	VolumePath.f_SetModified();

	auto Cleanup = g_OnScopeExit / [&]
		{
			FindVolumeClose(pFind);
		}
	;

	Volumes.f_Insert(VolumePath);

	while (true)
	{
		if (!FindNextVolumeW(pFind, VolumePath.f_GetStr(NMib::NFile::NPlatform::gc_MaxWindowsPath), NMib::NFile::NPlatform::gc_MaxWindowsPath))
		{
			auto LastError = GetLastError();
			if (LastError == ERROR_NO_MORE_FILES)
				break;
			DMibErrorFile((CStr::CFormat("Windows returned an error from FindNextVolumeW(): {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(LastError)).f_GetStr());
		}
		VolumePath.f_SetModified();

		Volumes.f_Insert(VolumePath);
	}

	NContainer::TCVector<CStr> Return;

	auto fAddPath = [&](CWStr const &_Path)
		{
			uint32 DriveType = GetDriveTypeW(_Path.f_GetStr());
			if (DriveType == DRIVE_REMOTE)
			{
				if (!(_Types & NMib::NFile::EFileMountType_Remote))
					return;
			}
			else
			{
				if (!(_Types & NMib::NFile::EFileMountType_Local))
					return;
			}

			Return.f_Insert(NMib::NFile::NPlatform::fg_ConvertFromWindowsPath(_Path));
		}
	;

	for (auto &Volume : Volumes)
	{
		fAddPath(Volume);

		HANDLE pFindVolume = FindFirstVolumeMountPointW(Volume.f_GetStr(), VolumePath.f_GetStr(NMib::NFile::NPlatform::gc_MaxWindowsPath), NMib::NFile::NPlatform::gc_MaxWindowsPath);
		if (pFindVolume == INVALID_HANDLE_VALUE)
		{
			auto LastError = GetLastError();
			if (LastError == ERROR_NO_MORE_FILES)
				continue;

			DMibErrorFile((CStr::CFormat("Windows returned an error from FindFirstVolumeMountPointW({}): {}") << Volume << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
		}
		VolumePath.f_SetModified();

		auto Cleanup = g_OnScopeExit / [&]
			{
				FindVolumeMountPointClose(pFindVolume);
			}
		;

		fAddPath(VolumePath);

		while (true)
		{
			if (!FindNextVolumeMountPointW(pFindVolume, VolumePath.f_GetStr(NMib::NFile::NPlatform::gc_MaxWindowsPath), NMib::NFile::NPlatform::gc_MaxWindowsPath))
			{
				auto LastError = GetLastError();
				if (LastError == ERROR_NO_MORE_FILES)
					break;
				DMibErrorFile((CStr::CFormat("Windows returned an error from FindNextVolumeW(): {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(LastError)).f_GetStr());
			}
			VolumePath.f_SetModified();

			fAddPath(VolumePath);
		}
	}

	return Return;
}

namespace
{
	bool fg_DirectoryExists(ch16 const *_pFileDirectory)
	{
		uint32 Attribs = GetFileAttributesW(_pFileDirectory);

		if (Attribs == INVALID_FILE_ATTRIBUTES)
			return false;

		if ((Attribs & FILE_ATTRIBUTE_DIRECTORY))
			return true;

		return false;
	}

	bool fg_ReparsePointDirectoryExists(ch16 const *_pFileDirectory)
	{
		uint32 Attribs = GetFileAttributesW(_pFileDirectory);

		if (Attribs == INVALID_FILE_ATTRIBUTES)
			return false;

		if ((Attribs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
			return true;

		return false;
	}
}

template <typename tf_CWinStr, typename tf_CErrorStr, typename tf_CStr>
void fg_CreateDirectoryHelper(tf_CStr const &_FileDirectory, EFileAttrib _Attributes = EFileAttrib_None, EFileAttrib _ParentAttributes = EFileAttrib_None)
{
	// CreateDirectoryW has a special 248 character limit...
	tf_CWinStr NewPath = NFile::NPlatform::fg_ConvertToWindowsPath<tf_CWinStr, tf_CWinStr>(_FileDirectory, true, -1, false);

	if (fg_DirectoryExists(NewPath))
		return;

	ch16 *pDir = NewPath.f_GetStrUniqueWritable();

	ch16 *pDirCheck;
	if (fg_StrCmpNoCase(pDir, "\\\\?\\UNC\\", 8) == 0)
		pDirCheck = pDir + 8;
	else if (fg_StrStartsWith(pDir, "\\\\?\\"))
		pDirCheck = pDir + 4;
	else
		pDirCheck = pDir;

	aint iCurrentPath = NMib::NStr::fg_StrFindChar(pDirCheck, '\\');
	if (iCurrentPath < 0)
		return;
	ch16 const *pCurrentPath = pDirCheck + iCurrentPath;

	pCurrentPath = fg_StrAdd(pCurrentPath + 1, NMib::NStr::fg_StrFindChar(pCurrentPath + 1, '\\'));

	while (1)
	{
		tf_CWinStr Current;
		if (!pCurrentPath)
			Current = pDir;
		else
			Current.f_AddStr(pDir, pCurrentPath - pDir);

		if (!fg_DirectoryExists(Current))
		{
			NMib::NPlatform::CUnixPermissionsSecurity Security;
			SECURITY_ATTRIBUTES SecurityAttributes{sizeof(SecurityAttributes), nullptr, FALSE};
			EFileAttrib Attributes = pCurrentPath ? _ParentAttributes : _Attributes;
			if ((Attributes & EFileAttrib_UnixAttributesValid) && NMib::NPlatform::g_bUnixPermissions)
			{
				if (DWORD Error = Security.f_CreateForNew(Current, Attributes, true))
				{
					DMibErrorFile
						(
							(
								typename tf_CErrorStr::CFormat("Could not build the initial DACL for '{}'. Windows reported error {}")
								<< Current
								<< NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)
							)
							.f_GetStr()
						)
					;
				}
				SecurityAttributes.lpSecurityDescriptor = &Security.m_Descriptor;
			}

			if (!CreateDirectoryW(Current, SecurityAttributes.lpSecurityDescriptor ? &SecurityAttributes : nullptr))
			{
				DWORD Error = GetLastError();
				if (Error == ERROR_ALREADY_EXISTS)
					Error = 0;
				if (Error)
				{
					DMibErrorFile
						(
							(
								typename tf_CErrorStr::CFormat("Windows returned an error from CreateDirectory({}, {}): {}")
								<< Current
								<< _FileDirectory
								<< NMib::NPlatform::fg_Win32_GetLastErrorStr(Error)
							)
							.f_GetStr()
						)
					;
				}
			}
			else if (SecurityAttributes.lpSecurityDescriptor)
			{
				// A server can assign another group than the one the access control list was built for.
				NMib::NPlatform::CUnixPermissionsFile Directory;
				constexpr DWORD c_Access = READ_CONTROL | FILE_READ_ATTRIBUTES | WRITE_DAC;
				DWORD Error = Directory.f_Open(Current, c_Access, NMib::NPlatform::CUnixPermissionsFile::EFollow::mc_None);
				if (Error)
					Error = NMib::NPlatform::fg_UnixPermissions_HasPermissions(Current, true) ? Error : ERROR_SUCCESS; // A link can have replaced the directory.
				else if (!Security.f_IsAppliedTo(Directory, Attributes))
					Error = NMib::NPlatform::fg_UnixPermissions_Set(Directory, Current, Attributes, NMib::NPlatform::EUnixPermissionsLink::mc_None);

				if (Error)
				{
					// A retry would take the directory as it is.
					Directory.f_Close();
					RemoveDirectoryW(Current);
					fg_CheckSetPermissions<tf_CErrorStr>(Current, Error);
				}
			}
		}
		if (!pCurrentPath)
			break;

		pCurrentPath = fg_StrAdd(pCurrentPath + 1, NMib::NStr::fg_StrFindChar(pCurrentPath + 1, '\\'));
	}
}

void NSys::NFile::fg_CreateDirectory(CStr const &_FileDirectory)
{
	fg_CreateDirectoryHelper<CWStr, CStr>(_FileDirectory);
}

void NSys::NFile::fg_CreateDirectory(CStrNonTracked const &_FileDirectory)
{
	fg_CreateDirectoryHelper<CWStrNonTracked, CStrNonTracked>(_FileDirectory);
}

// Check the parent mode even if all parents exist, as on POSIX. Directories created without a mode inherit the permissions of their parent.
void NSys::NFile::fg_CreateDirectory(CStr const &_FileDirectory, NMib::NFile::EFileAttrib _Attributes, NMib::NFile::EFileAttrib _ParentAttributes)
{
	constexpr EFileAttrib c_OwnerAccess = EFileAttrib_UserWrite | EFileAttrib_UserExecute;
	if (NMib::NPlatform::g_bUnixPermissions && (_ParentAttributes & EFileAttrib_UnixAttributesValid) && (_ParentAttributes & c_OwnerAccess) != c_OwnerAccess)
		DMibErrorFile(CStr::CFormat("The parent directory mode for '{}' must grant the owner write and search permissions") << _FileDirectory);

	fg_CreateDirectoryHelper<CWStr, CStr>(_FileDirectory, _Attributes, _ParentAttributes);
}

void NSys::NFile::fg_DeleteDirectory(CStr const &_File);
void NSys::NFile::fg_DeleteDirectory(CStrNonTracked const &_File);

#ifndef FILE_DISPOSITION_FLAG_IGNORE_READONLY_ATTRIBUTE
#	define FILE_DISPOSITION_FLAG_IGNORE_READONLY_ATTRIBUTE  0x00000010 // NOLINT(malterlib-macro-naming)
#endif

namespace NMib::NPlatform
{
	// Unlink the name immediately and delete on final handle close. False preserves the platform error.
	bool fg_SetPosixDeleteDisposition(HANDLE _pFile)
	{
		FILE_DISPOSITION_INFO_EX Disposition;

		Disposition.Flags = FILE_DISPOSITION_FLAG_DELETE | FILE_DISPOSITION_FLAG_POSIX_SEMANTICS;
		if (NLocal::g_VersionInfo.dwBuildNumber >= 17763) // Windows 10 RS5
			Disposition.Flags |= FILE_DISPOSITION_FLAG_IGNORE_READONLY_ATTRIBUTE;

		return !!SetFileInformationByHandle(_pFile, FILE_INFO_BY_HANDLE_CLASS(21) /*FileDispositionInfoEx*/, &Disposition, sizeof(Disposition));
	}
}

template <typename tf_CWStr, bool tf_bThrowError, typename tf_CStr>
static bool fg_DeleteGeneric(tf_CStr &_File)
{
	auto FileName = NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal<tf_CWStr>(_File);

	DWORD PosixSemanticsError = 0;
	DWORD PosixSemanticsOpenError = 0;

	if (auto FileHandle = fg_PreparePosixSemanticsRenameOrDelete(FileName))
	{
		if (NMib::NPlatform::fg_SetPosixDeleteDisposition(FileHandle.m_pHandle))
			return true;

		if constexpr (tf_bThrowError)
			PosixSemanticsError = GetLastError();
		else
			return false;
	}
	else if constexpr (tf_bThrowError)
		PosixSemanticsOpenError = GetLastError();

	if (!DeleteFileW(FileName))
	{
		if (fg_ReparsePointDirectoryExists(FileName))
		{
			NSys::NFile::fg_DeleteDirectory(_File);
			return true;
		}

		if constexpr (tf_bThrowError)
		{
			CStr DeleteFileError = "Windows returned an error from DeleteFile({}): {}"_f << _File << NMib::NPlatform::fg_Win32_GetLastErrorStr();
			if (PosixSemanticsError)
			{
				DMibErrorFile
					(
						"Windows returned an error from SetFileInformationByHandle(Delete)({}): {}\n{}"_f
						<< _File
						<< NMib::NPlatform::fg_Win32_GetLastErrorStr(PosixSemanticsError)
						<< DeleteFileError
					)
				;
			}
			else if (PosixSemanticsOpenError)
			{
				DMibErrorFile
					(
						"Windows returned an error from CreateFileW(Delete)({}): {}\n{}"_f << _File << NMib::NPlatform::fg_Win32_GetLastErrorStr(PosixSemanticsOpenError) << DeleteFileError
					)
				;
			}
			else
				DMibErrorFile(DeleteFileError);
		}
		else
			return false;
	}

	return true;
}

void NSys::NFile::fg_Delete(CStr const &_File)
{
	fg_DeleteGeneric<CWStr, true>(_File);
}

void NSys::NFile::fg_Delete(CStrNonTracked const &_File)
{
	fg_DeleteGeneric<CWStrNonTracked, true>(_File);
}

void NSys::NFile::fg_DeleteDirectory(CStr const &_File)
{
	NTime::CStopwatch Stopwatch{true};
	umint nTries = 0;

l_Retry:

	++nTries;

	if (!RemoveDirectoryW(NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_File)))
	{
		auto Error = GetLastError();
		if (Error == ERROR_DIR_NOT_EMPTY)
		{
			if (Stopwatch.f_GetTime() < 0.1 || nTries < 10)
			{
				Sleep(0);
				goto l_Retry;
			}
		}
		DMibErrorFile((CStr::CFormat("Windows returned an error from RemoveDirectory({}): {}") << _File << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
	}
}

void NSys::NFile::fg_DeleteDirectory(CStrNonTracked const &_File)
{
	NTime::CStopwatch Stopwatch{true};
	umint nTries = 0;

l_Retry:

	++nTries;

	if (!RemoveDirectoryW(NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal<CWStrNonTracked, CWStrNonTracked>(_File)))
	{
		auto Error = GetLastError();
		if (Error == ERROR_DIR_NOT_EMPTY)
		{
			if (Stopwatch.f_GetTime() < 0.1 || nTries < 10)
			{
				Sleep(0);
				goto l_Retry;
			}
		}
		DMibErrorFile((CStrNonTracked::CFormat("Windows returned an error from RemoveDirectory({}): {}") << _File << NMib::NPlatform::fg_Win32_GetLastErrorStr()).f_GetStr());
	}
}

void NSys::NFile::fg_SetCurrentDirectory(NMib::NStr::CStr const &_Directory)
{
	if (!SetCurrentDirectoryW(NMib::NFile::NPlatform::fg_ConvertToWindowsPathLocal(_Directory)))
		DMibErrorFile((CStr::CFormat("Windows returned an error from SetCurrentDirectoryW({}): {}") << _Directory << NMib::NPlatform::fg_Win32_GetLastErrorStr(0)).f_GetStr());
}

ch8 const *NSys::NFile::fg_GetDllExtension()
{
	return ".dll";
}

CStr NSys::NFile::fg_GetProgramDirectory()
{
	return fg_GetLocalSys()->m_ProgramDir_CStr;
}

CStr NSys::NFile::fg_GetProgramPath()
{
	return fg_GetLocalSys()->m_ProgramPath_CStr;
}

CStr NSys::NFile::fg_GetProgramPathForExecutableContents()
{
	return fg_GetProgramPath();
}

CStr NSys::NFile::fg_GetCurrentDirectory()
{
	CWStr Ret;
	if (!GetCurrentDirectoryW(NMib::NFile::NPlatform::gc_MaxWindowsPath, Ret.f_GetStr(NMib::NFile::NPlatform::gc_MaxWindowsPath)))
		DMibErrorFile((CStr::CFormat("Windows returned an error from GetCurrentDirectoryW: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(0)).f_GetStr());
	Ret.f_SetModified();
	return NMib::NFile::NPlatform::fg_ConvertFromWindowsPath(Ret);
}

#include <shlobj.h>
NStr::CStr NSys::NFile::fg_GetUserProgramDirectory()
{
	WCHAR Path[MAX_PATH];
	if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA | CSIDL_FLAG_CREATE, nullptr, 0, Path)))
	{
		CStr FileName = NMib::NFile::CFile::fs_GetFileNoExt(fg_GetProgramPath());
		aint iFind = FileName.f_FindReverse("_x");
		if (iFind >= 0)
			FileName = FileName.f_Left(iFind);

		CStr Ret = NMib::NFile::NPlatform::fg_ConvertFromWindowsPath(CWStr(Path));
		Ret += "/";
		Ret += FileName;
		return Ret;
	}

	return fg_GetProgramDirectory();
}

NStr::CStr NSys::NFile::fg_GetUserLocalProgramDirectory()
{
	WCHAR Path[MAX_PATH];
	if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE, nullptr, 0, Path)))
	{
		CStr FileName = NMib::NFile::CFile::fs_GetFileNoExt(fg_GetProgramPath());
		aint iFind = FileName.f_FindReverse("_x");
		if (iFind >= 0)
			FileName = FileName.f_Left(iFind);
		CStr Ret = NMib::NFile::NPlatform::fg_ConvertFromWindowsPath(CWStr(Path));
		Ret += "/";
		Ret += FileName;
		return Ret;
	}

	return fg_GetProgramDirectory();
}

NStr::CStr NSys::NFile::fg_GetUserLocalProgramCacheDirectory()
{
	return fg_GetUserLocalProgramDirectory();
}

NStr::CStr NSys::NFile::fg_GetTemporaryDirectory()
{
	WCHAR Path[MAX_PATH];
	if (SUCCEEDED(GetTempPath(MAX_PATH, Path)))
	{
		CStr FileName = NMib::NFile::CFile::fs_GetFileNoExt(fg_GetProgramPath());
		aint iFind = FileName.f_FindReverse("_x");
		if (iFind >= 0)
			FileName = FileName.f_Left(iFind);
		CStr Ret = NMib::NFile::NPlatform::fg_ConvertFromWindowsPath(CWStr(Path));
		Ret += "/";
		Ret += FileName;
		return Ret;
	}

	return fg_GetProgramDirectory();
}

NStr::CStr NSys::NFile::fg_GetRawTemporaryDirectory()
{
	WCHAR Path[MAX_PATH];
	if (SUCCEEDED(GetTempPath(MAX_PATH, Path)))
		return NMib::NFile::NPlatform::fg_ConvertFromWindowsPath(CWStr(Path));

	return fg_GetProgramDirectory();
}

NMib::NStr::CStr NSys::NFile::fg_GetUserHomeDirectory()
{
	WCHAR Path[MAX_PATH];
	if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROFILE | CSIDL_FLAG_CREATE, nullptr, 0, Path)))
		return NMib::NFile::NPlatform::fg_ConvertFromWindowsPath(CWStr(Path));

	return fg_GetProgramDirectory();
}

CStr NSys::NFile::fg_GetModulePath(void *_pCode)
{
	MEMORY_BASIC_INFORMATION MemInfo;
	if (VirtualQuery(_pCode, &MemInfo, sizeof(MemInfo)))
	{
		CWStr BaseName;
		if (!GetModuleFileName((HMODULE)MemInfo.AllocationBase, BaseName.f_GetStr(1024), 1024))
		{
			DMibError
				(
					(
						CStr::CFormat("Windows returned an error from GetModuleFileName(0x{nfh,sj*2,sf0}): {}")
						<< (umint)MemInfo.AllocationBase
						<< NMib::NPlatform::fg_Win32_GetLastErrorStr()
						<< sizeof(umint) * 2
					)
					.f_GetStr()
				)
			;
		}
		return NMib::NFile::NPlatform::fg_ConvertFromWindowsPath(BaseName);
	}

	return "";
}

CStrNonTracked NSys::NFile::fg_GetProgramPathNonTracked()
{
	return fg_GetLocalSys()->m_ProgramPath_CStrNonTracked;
}

CStrNonTracked NSys::NFile::fg_GetProgramDirectoryNonTracked()
{
	return fg_GetLocalSys()->m_ProgramDir_CStrNonTracked;
}

CStrNonTracked NSys::NFile::fg_GetCurrentDirectoryNonTracked()
{
	CWStrNonTracked Ret;
	if (!GetCurrentDirectoryW(NMib::NFile::NPlatform::gc_MaxWindowsPath, Ret.f_GetStr(NMib::NFile::NPlatform::gc_MaxWindowsPath)))
		DMibErrorFile((CStr::CFormat("Windows returned an error from GetCurrentDirectoryW: {}") << NMib::NPlatform::fg_Win32_GetLastErrorStr(0)).f_GetStr());
	Ret.f_SetModified();
	return NMib::NFile::NPlatform::fg_ConvertFromWindowsPath<CWStrNonTracked, CStrNonTracked>(Ret);
}

CStrNonTracked NSys::NFile::fg_GetUserProgramDirectoryNonTracked()
{
	WCHAR Path[MAX_PATH];
	if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA | CSIDL_FLAG_CREATE, nullptr, 0, Path)))
	{
		CStrNonTracked FileName = NMib::NFile::CFile::fs_GetFileNoExt(fg_GetProgramPathNonTracked());
		aint iFind = FileName.f_FindReverse("_x");
		if (iFind >= 0)
			FileName = FileName.f_Left(iFind);

		CStrNonTracked Ret = NMib::NFile::NPlatform::fg_ConvertFromWindowsPath<CWStrNonTracked, CStrNonTracked>(CWStrNonTracked(Path));
		Ret += "/";
		Ret += FileName;
		return Ret;
	}
	return fg_GetProgramDirectoryNonTracked();
}

CStrNonTracked NSys::NFile::fg_GetUserLocalProgramDirectoryNonTracked()
{
	WCHAR Path[MAX_PATH];
	if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE, nullptr, 0, Path)))
	{
		CStrNonTracked FileName = NMib::NFile::CFile::fs_GetFileNoExt(fg_GetProgramPathNonTracked());
		aint iFind = FileName.f_FindReverse("_x");
		if (iFind >= 0)
			FileName = FileName.f_Left(iFind);
		CStrNonTracked Ret = NMib::NFile::NPlatform::fg_ConvertFromWindowsPath<CWStrNonTracked, CStrNonTracked>(CWStrNonTracked(Path));
		Ret += "/";
		Ret += FileName;
		return Ret;
	}

	return fg_GetProgramDirectoryNonTracked();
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
	WCHAR Path[MAX_PATH];
	if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROFILE | CSIDL_FLAG_CREATE, nullptr, 0, Path)))
	{
		CStrNonTracked FileName = NMib::NFile::CFile::fs_GetFileNoExt(fg_GetProgramPathNonTracked());
		aint iFind = FileName.f_FindReverse("_x");
		if (iFind >= 0)
			FileName = FileName.f_Left(iFind);
		CStrNonTracked Ret = NMib::NFile::NPlatform::fg_ConvertFromWindowsPath<CWStrNonTracked, CStrNonTracked>(CStrNonTracked(Path));
		return Ret;
	}

	return fg_GetProgramDirectoryNonTracked();
}

CStrNonTracked NSys::NFile::fg_GetUserLocalProgramCacheDirectoryNonTracked()
{
	return fg_GetUserLocalProgramDirectoryNonTracked();
}

CStrNonTracked NSys::NFile::fg_GetTemporaryDirectoryNonTracked()
{
	WCHAR Path[MAX_PATH];
	if (SUCCEEDED(GetTempPath(MAX_PATH, Path)))
	{
		CStrNonTracked FileName = NMib::NFile::CFile::fs_GetFileNoExt(fg_GetProgramPathNonTracked());
		aint iFind = FileName.f_FindReverse("_x");
		if (iFind >= 0)
			FileName = FileName.f_Left(iFind);
		CStrNonTracked Ret = NMib::NFile::NPlatform::fg_ConvertFromWindowsPath<CWStrNonTracked, CStrNonTracked>(CStrNonTracked(Path));
		Ret += "/";
		Ret += FileName;
		return Ret;
	}

	return fg_GetProgramDirectoryNonTracked();
}

CStrNonTracked NSys::NFile::fg_GetRawTemporaryDirectoryNonTracked()
{
	WCHAR Path[MAX_PATH];
	if (SUCCEEDED(GetTempPath(MAX_PATH, Path)))
		return NMib::NFile::NPlatform::fg_ConvertFromWindowsPath<CWStrNonTracked, CStrNonTracked>(CStrNonTracked(Path));
	return fg_GetProgramDirectoryNonTracked();
}

CStrNonTracked NSys::NFile::fg_GetModulePathNonTracked(void *_pCode)
{
	MEMORY_BASIC_INFORMATION MemInfo;
	if (VirtualQuery(_pCode, &MemInfo, sizeof(MemInfo)))
	{
		CWStrNonTracked BaseName;
		if (!GetModuleFileName((HMODULE)MemInfo.AllocationBase, BaseName.f_GetStr(1024), 1024))
		{
			DMibError
				(
					(
						CStr::CFormat("Windows returned an error from GetModuleFileName(0x{nfh,sj*2,sf0}): {}")
						<< (umint)MemInfo.AllocationBase
						<< NMib::NPlatform::fg_Win32_GetLastErrorStr()
						<< sizeof(umint) * 2
					)
					.f_GetStr()
				)
			;
		}
		return NMib::NFile::NPlatform::fg_ConvertFromWindowsPath<CWStrNonTracked, CStrNonTracked>(BaseName);
	}

	return "";
}

// *************************************************************************************************************************
// Net Implementation
// *************************************************************************************************************************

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
	return CWindowsAddress::fs_FromNative(_pAddress, _Size).f_Detach();
}

NSys::NNetwork::CAddress NSys::NNetwork::fg_DuplicateAddress(NSys::NNetwork::CAddress _pToCopy)
{
	return (NSys::NNetwork::CAddress)fg_GetLocalSys()->m_SocketContext->f_DuplicateAddress((CWindowsAddress *)_pToCopy);
}

::NMib::NNetwork::ENetAddressType NSys::NNetwork::fg_GetAddressType(NSys::NNetwork::CAddress _pAddress)
{
	DMibSafeCheck(_pAddress != nullptr, "Address is null!");
	return fg_GetLocalSys()->m_SocketContext->f_GetAddressType(*(CWindowsAddress *)_pAddress);
}

uint32 NSys::NNetwork::fg_GetAddressScopeID(NSys::NNetwork::CAddress _pAddress)
{
	DMibSafeCheck(_pAddress != nullptr, "Address is null!");
	return static_cast<CWindowsAddress const *>(_pAddress)->f_GetScopeID();
}

bool NSys::NNetwork::fg_GetAddressRaw(NSys::NNetwork::CAddress _pAddress, ::NMib::NNetwork::ENetAddressType _ExpectedType, void *o_pRawData, umint _nDataBytes)
{
	DMibSafeCheck(_pAddress != nullptr, "Address is null!");
	return fg_GetLocalSys()->m_SocketContext->f_GetAddressRaw(*(CWindowsAddress *)_pAddress, _ExpectedType, o_pRawData, _nDataBytes);
}

NSys::NNetwork::CAddress NSys::NNetwork::fg_SetAddressRaw(NSys::NNetwork::CAddress _pAddress, ::NMib::NNetwork::ENetAddressType _Type, void const *_pRawData, umint _nDataBytes)
{
	DMibSafeCheck(_pAddress != nullptr, "Address is null!");
	return (NSys::NNetwork::CAddress)fg_GetLocalSys()->m_SocketContext->f_SetAddressRaw((CWindowsAddress *)_pAddress, _Type, _pRawData, _nDataBytes);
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

void *NSys::NNetwork::fg_AsyncResolveAddress_Open(NMib::NStr::CStr const &_Address, ::NMib::NNetwork::ENetAddressType _PreferType, NMib::NFunction::TCFunctionMutable<void ()> &&_fOnFinish)
{
	return fg_GetLocalSys()->m_SocketContext->f_AsyncResolveAddress_Open(_Address, _PreferType, fg_Move(_fOnFinish));
}

bool NSys::NNetwork::fg_AsyncResolveAddress_GetResult(void *_pResolver, NSys::NNetwork::CAddress &o_pAddress, NMib::NStr::CStr &_Error)
{
	return fg_GetLocalSys()->m_SocketContext->f_AsyncResolveAddress_GetResult(_pResolver, (CWindowsAddress * &)o_pAddress, _Error);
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
	return fg_GetLocalSys()->m_SocketContext->f_CompareAddresses(*(CWindowsAddress *)_pFirst, *(CWindowsAddress *)_pSecond);
}

void NSys::NNetwork::fg_FreeAddress(NSys::NNetwork::CAddress _pAddress) // It is OK to free a nullptr address
{
	return fg_GetLocalSys()->m_SocketContext->f_FreeAddress((CWindowsAddress *)_pAddress);
}

NMib::NStr::CStr NSys::NNetwork::fg_GetAddressString(NSys::NNetwork::CAddress _pAddress, ENetAddressStringFlag _Flags)
{
	DMibSafeCheck(_pAddress != nullptr, "Address is null!");
	return fg_GetLocalSys()->m_SocketContext->f_GetAddressString(*(CWindowsAddress *)_pAddress, _Flags);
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
	return fg_GetLocalSys()->m_SocketContext->f_AsyncConnect(*(CWindowsAddress *)_pAddress, fg_Move(_fOnStateChange), (CWindowsAddress *)_pBindAddress);
}

void NSys::NNetwork::fg_StartSocket(void *_pSocket)
{
	return fg_GetLocalSys()->m_SocketContext->f_StartSocket((CWindowsSocket *)_pSocket);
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
	return fg_GetLocalSys()->m_SocketContext->f_Listen(*(CWindowsAddress *)_pAddress, fg_Move(_fOnStateChange), _Flags);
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
	return fg_GetLocalSys()->m_SocketContext->f_ListenDatagram(*(CWindowsAddress *)_pAddress, fg_Move(_fOnStateChange), _Flags);
}

void *NSys::NNetwork::fg_Accept(void *_pSocket, NMib::NFunction::TCFunctionMovable<void (::NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange)
{
	return fg_GetLocalSys()->m_SocketContext->f_Accept((CWindowsSocket *)_pSocket, fg_Move(_fOnStateChange));
}

void NSys::NNetwork::fg_Close(void *_pSocket) // Closes the socket and connectio
{
	fg_GetLocalSys()->m_SocketContext->f_Close((CWindowsSocket *)_pSocket);
}

void NSys::NNetwork::fg_Shutdown(void *_pSocket) // Closes the socket and connectio
{
	fg_GetLocalSys()->m_SocketContext->f_Shutdown((CWindowsSocket *)_pSocket);
}

umint NSys::NNetwork::fg_Receive(void *_pSocket, void *_pData, umint _DataLen, bool &o_bEndOfStream)
{
	return fg_GetLocalSys()->m_SocketContext->f_Receive((CWindowsSocket *)_pSocket, _pData, _DataLen, o_bEndOfStream);
}

umint NSys::NNetwork::fg_Send(void *_pSocket, void const *_pData, umint _DataLen) // Returns bytes sen
{
	return fg_GetLocalSys()->m_SocketContext->f_Send((CWindowsSocket *)_pSocket, _pData, _DataLen);
}

umint NSys::NNetwork::fg_SendVectored(void *_pSocket, NSys::CIoSpan const *_pSpans, umint _nSpans)
{
	return fg_GetLocalSys()->m_SocketContext->f_SendVectored((CWindowsSocket *)_pSocket, _pSpans, _nSpans);
}

umint NSys::NNetwork::fg_SendDatagram(void *_pSocket, NSys::NNetwork::CAddress _pAddress, void const *_pData, umint _DataLen) // Returns bytes sen
{
	return fg_GetLocalSys()->m_SocketContext->f_SendDatagram((CWindowsSocket *)_pSocket, *((CWindowsAddress *)_pAddress), _pData, _DataLen);
}

umint NSys::NNetwork::fg_ReceiveDatagram(void *_pSocket, NSys::NNetwork::CAddress _pAddress, void *_pData, umint _DataLen) // Returns bytes sen
{
	return fg_GetLocalSys()->m_SocketContext->f_ReceiveDatagram((CWindowsSocket *)_pSocket, *((CWindowsAddress *)_pAddress), _pData, _DataLen);
}

bool NSys::NNetwork::fg_SendDatagram(void *_pSocket, void const *_pData, umint _DataLen)
{
	DMibErrorNet("Malterlib requires an explicit destination address for datagram sends on Windows");
}

NMib::NNetwork::CDatagramReceiveResult NSys::NNetwork::fg_ReceiveDatagram(void *_pSocket, void *_pData, umint _DataLen)
{
	DMibErrorNet("The datagram receive overload that omits the sender address is unsupported on Windows");
}

// Socket Properties & State

void NSys::NNetwork::fg_SetOnStateChange(void *_pSocket, NMib::NFunction::TCFunctionMovable<void (::NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange)
{
	fg_GetLocalSys()->m_SocketContext->f_SetOnStateChange((CWindowsSocket *)_pSocket, fg_Move(_fOnStateChange));
}

NMib::NNetwork::ENetTCPState NSys::NNetwork::fg_GetState(void *_pSocket) // Get the state of data availabl
{
	return fg_GetLocalSys()->m_SocketContext->f_GetState((CWindowsSocket *)_pSocket);
}

NMib::NStr::CStr NSys::NNetwork::fg_GetCloseReason(void *_pSocket)
{
	return fg_GetLocalSys()->m_SocketContext->f_GetCloseReason((CWindowsSocket *)_pSocket);
}

void *NSys::NNetwork::fg_InheritHandle2(void *_pSocket, NMib::NFunction::TCFunctionMovable<void (::NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange)
{
	return fg_GetLocalSys()->m_SocketContext->f_InheritHandle2((CWindowsSocket *)_pSocket, fg_Move(_fOnStateChange));
}

// Ownership transfers on entry to this platform function, which attempts to close the handle before throwing.
void *NSys::NNetwork::fg_InheritDatagramHandle(void *_pSocket, NMib::NFunction::TCFunctionMovable<void (::NMib::NNetwork::ENetTCPState _StateAdded)> &&_fOnStateChange)
{
	fg_CloseSocketHandle(_pSocket);
	DMibErrorNet("Inheriting a datagram socket is not supported on Windows");
}

NContainer::TCVector<NMib::NNetwork::CNetInterfaceAddressIPv4> NSys::NNetwork::fg_GetInterfaceAddressesIPv4()
{
	DMibErrorNet("Listing IPv4 interface addresses is not supported on Windows");
}

void *NSys::NNetwork::fg_OpenInterfaceAddressChangesIPv4()
{
	DMibErrorNet("Watching IPv4 interface address changes is not supported on Windows");
}

bool NSys::NNetwork::fg_IsInterfaceAddressChange(void const *_pMessage, umint _nBytes)
{
	return false;
}

void *NSys::NNetwork::fg_GiveUpForInherit(void *_pSocket)
{
	return fg_GetLocalSys()->m_SocketContext->f_GiveUpForInherit((CWindowsSocket *)_pSocket);
}

void NSys::NNetwork::fg_GiveUpForInheritAsync(void *_pSocket, NMib::NFunction::TCFunctionMovable<void (void *_pSocketHandle)> &&_fOnHandle)
{
	fg_GetLocalSys()->m_SocketContext->f_GiveUpForInheritAsync((CWindowsSocket *)_pSocket, fg_Move(_fOnHandle));
}

void NSys::NNetwork::fg_CloseAsync(void *_pSocket, NMib::NFunction::TCFunctionMovable<void ()> &&_fOnClosed)
{
	fg_GetLocalSys()->m_SocketContext->f_CloseAsync((CWindowsSocket *)_pSocket, fg_Move(_fOnClosed));
}

void NSys::NNetwork::fg_CloseSocketHandle(void *_pSocketHandle)
{
	fg_GetLocalSys()->m_SocketContext->f_CloseSocketHandle(_pSocketHandle);
}

void *NSys::NNetwork::fg_GetOSSocket(void *_pSocket)
{
	return fg_GetLocalSys()->m_SocketContext->f_GetOSSocket((CWindowsSocket *)_pSocket);
}

NSys::NNetwork::CAddress NSys::NNetwork::fg_GetPeerAddress(void *_pSocket)
{
	return (NSys::NNetwork::CAddress)fg_GetLocalSys()->m_SocketContext->f_GetPeerAddress((CWindowsSocket *)_pSocket);
}

bool NSys::NNetwork::fg_GetProcessIdentity(void *_pSocket, CProcessIdentity &o_LocalIdentity, CProcessIdentity &o_PeerIdentity)
{
	return fg_GetLocalSys()->m_SocketContext->f_GetProcessIdentity((CWindowsSocket *)_pSocket, o_LocalIdentity, o_PeerIdentity);
}

bool NSys::NNetwork::fg_HasUnixSocketPeerProcessIdentity()
{
	// SIO_AF_UNIX_GETPEERPID requires Windows 10 1809 (build 17763), later than AF_UNIX itself.
	auto &Version = NLocal::g_VersionInfo;
	return Version.dwMajorVersion > 10 || (Version.dwMajorVersion == 10 && Version.dwBuildNumber >= 17763);
}

// Requires SIO_TCP_INFO (Windows 10 build 15063) to size an unbuffered TCP pipeline.
bool fg_WindowsTcpInfoSupported()
{
	auto &Version = NLocal::g_VersionInfo;
	return Version.dwMajorVersion > 10 || (Version.dwMajorVersion == 10 && Version.dwBuildNumber >= 15063);
}

uint32 NSys::NNetwork::fg_GetListenPort(void *_pSocket)
{
	return fg_GetLocalSys()->m_SocketContext->f_GetListenPort((CWindowsSocket *)_pSocket);
}

#ifndef _DEBUG
#	if (_MSC_VER >= 1300)
// On vc7 we can att link time code generation
//#pragma comment(linker, "/LTCG")
#	endif
//#pragma comment(linker, "/OPT:REF")
//#pragma comment(linker, "/OPT:ICF,16")
//#pragma comment(linker, "/OPT:nowin98")
#else
#endif

#if _MSC_FULL_VER >= 140050214

#	pragma comment(linker, "/merge:.CRT=.rdata")

#else  /* _MSC_FULL_VER >= 140050214 */

#	if defined (_M_IA64) || defined (_M_AMD64)
#		pragma comment(linker, "/merge:.CRT=.rdata")
#	else  /* defined (_M_IA64) || defined (_M_AMD64) */
#		pragma comment(linker, "/merge:.CRT=.data")
#	endif  /* defined (_M_IA64) || defined (_M_AMD64) */

#endif  /* _MSC_FULL_VER >= 140050214 */

//#pragma comment(linker, "/merge:.CRT=.data")

//#pragma comment(linker, "/defaultlib:kernel32.lib")
//#pragma comment(linker, "/defaultlib:user32.lib")

//#pragma comment(linker, "/Stub:c:\\NOSTUB.EXE")

//#pragma comment(linker, "/Stub:VC7Fix\\NOSTUB.EXE")

#ifndef _DEBUG
//#pragma comment(linker,"/RELEASE")
#	pragma comment(linker,"/merge:.data=.var")
#	pragma comment(linker,"/merge:.rdata=.const")
#	pragma comment(linker,"/merge:.text=.code")
// Note that merging the .rdata section will result in LARGER exe's if you using
// MFC (esp. static link). If this is desirable, define _MERGE_RDATA_ in your project.
//#pragma comment(linker,"/merge:.rdata=.d")
//#pragma comment(linker,"/merge:.text=.data")
//#pragma comment(linker,"/merge:.reloc=.d")
//#pragma comment(linker,"/merge:.reloc=.r")
//#pragma comment(linker,"/ALIGN:0x200")
#endif // NDEBUG

//void wWinMainCRTStartup(
//void WinMainCRTStartup(
//void wmainCRTStartup(
//void mainCRTStartup(

namespace NLocal
{
	HMODULE g_pNtDll = nullptr;
	HMODULE g_pKernel32 = nullptr;
	HMODULE g_pAdvAPI32 = nullptr;
}

bool g_bValidExitProcess = false;
void __cdecl fg_ValidExitProcess()
{
	g_bValidExitProcess = true;
}

bool g_bValidDestroyModule = false;
void __cdecl fg_ValidDestroyModule()
{
	g_bValidDestroyModule = true;
}

bool g_bAllowInvalidExit = false;

VOID WINAPI fg_HookExitProcess(__in UINT _ExitCode)
{
	//DMibTraceSafe("fg_HookExitProcess {} {}\r\n", _ExitCode, g_bValidExitProcess);
	if (!g_bIsDll)
		NMib::NPlatform::fg_FinishConsoleStopHandling();

	fg_GetLocalSys()->f_DestroyThreadSpecific();
#ifdef DMibDebug
	fg_DestroyMalterlib();
#endif

	if (!g_bValidExitProcess && !g_bAllowInvalidExit)
	{
		NMib::NContainer::TCVector<CStr> GeneratedDumps;
		NSys::fg_Debug_GenerateCrashDump((CStr::CFormat("ExitProcess was called with exit code {}") << int32(_ExitCode)).f_GetStr(), "", GeneratedDumps, true);

		if (g_fOrgTerminateProcess)
			g_fOrgTerminateProcess(GetCurrentProcess(), _ExitCode);
		else
			TerminateProcess(GetCurrentProcess(), _ExitCode);
	}

	g_fOrgExitProcess(_ExitCode);
}

BOOL WINAPI fg_HookTerminateProcess(__in HANDLE _pProcess, __in UINT _ExitCode)
{
	// DMibTraceSafe("fg_HookTerminateProcess {} {}\r\n", _pProcess, _ExitCode);
	if (_pProcess == GetCurrentProcess() && !g_bAllowInvalidExit)
	{
		NMib::NContainer::TCVector<CStr> GeneratedDumps;
		NSys::fg_Debug_GenerateCrashDump((CStr::CFormat("TerminateProcess was called with exit code {}") << int32(_ExitCode)).f_GetStr(), "", GeneratedDumps, true);
	}

	return g_fOrgTerminateProcess(_pProcess, _ExitCode);
}

bool g_bPatchedExitProcess = false;
bool g_bPatchedTerminateProcess = false;
bool g_bSystemCreated = false;

void NSys::fg_DestroySystem()
{
}

void NSys::fg_Thread_DestroyLocalContext(void (*_fDestroy)())
{
	// Loader callbacks already hold this recursive lock; finalization must use the same lock order.
	auto *pLoaderLock = fg_GetPEB(fg_GetTEB())->LoaderLock;
	EnterCriticalSection(pLoaderLock);
	auto Cleanup = g_OnScopeExit / [pLoaderLock]
		{
			LeaveCriticalSection(pLoaderLock);
		}
	;

	_fDestroy();
	g_bThreadLocalContextDestroyed = true;
}

namespace NMib
{
	umint align_cacheline g_SystemMemory[sizeof(CSystemWindowsMSVC) / sizeof(umint)];
	static_assert(__alignof(g_SystemMemory) >= umint(DMibPMemoryCacheLineSize), "Alignment didn't work");
	umint g_bCreatingSystemDone = false;
	umint g_bCanUseSystemMalloc = true;
	constinit NAtomic::TCAtomic<umint> g_bCanStartThreads{0};
	umint g_bCreatedSystem = false;
	namespace NSys
	{
		namespace NPrivate
		{
			umint g_VirtualAllocGranularity = 64 * 1024;
			umint g_VirtualAllocGranularityLarge = 64 * 1024;
			umint g_PageSizeLarge = 64 * 1024;
		}
	}
}

#if defined(DMibSanitizerEnabled_Address) && defined(DCompiler_clang_cl)
extern "C" void __asan_init();

#	if !defined(DMibDynamicLibrary)
#		pragma comment(linker, "/export:__asan_get_alloc_stack")
#		pragma comment(linker, "/export:__sanitizer_print_memory_profile")

#		if !defined(DMibPSizedDestructors)
assure_used extern "C" int __asan_on_delete(void *_pMemory, size_t _Size)
{
	return NMib::NMemory::CCaptureDefaultDelete::fs_ReportDelete(_pMemory, _Size);
}
#			pragma comment(linker, "/export:__asan_on_delete")
#		endif
#	endif

#endif

void NSys::fg_CreateSystem()
{
#if defined(DMibSanitizerEnabled_Address) && defined(DCompiler_clang_cl)
	//__asan_get_alloc_stack(0, nullptr,0, nullptr);
	__asan_init();
#	if !defined(DMibDynamicLibrary)
	NSys::fg_Compiler_MakeActive(&__asan_on_error);
#	endif
#endif

	if (g_bCreatedSystem)
		return;
	g_bSystemCreated = true;
	g_bCreatedSystem = true;

	GetSystemInfo(&gs_SysInfo); // Get the system info structure. Used by various functions. Let it reside in every module for speed of access.

	NPrivate::g_PageSizeLarge = gs_SysInfo.dwPageSize;

	NPrivate::g_VirtualAllocGranularity = gs_SysInfo.dwAllocationGranularity;

	DMibFastCheck(gs_SysInfo.dwPageSize == 4096);

	if (NLocal::g_OptionalFunctions.m_fLargePageMinimum)
		NPrivate::g_PageSizeLarge = fg_Max(NLocal::g_OptionalFunctions.m_fLargePageMinimum(), gs_SysInfo.dwPageSize);

	NPrivate::g_VirtualAllocGranularityLarge = fg_Max(NPrivate::g_PageSizeLarge, NPrivate::g_VirtualAllocGranularity);

	gs_ThreadLocalParentThread = NSys::fg_Thread_AllocLocal();

	// if (!g_bIsDll)
#ifndef DMibSanitizerEnabled_Address
	{
		if (S_OK == NMib::NPlatform::fg_PatchIAT(g_pDllInstanceHandle, "KERNEL32.dll", "ExitProcess", (PVOID) fg_HookExitProcess, (PVOID *)&g_fOrgExitProcess))
			g_bPatchedExitProcess = true;
		if (S_OK == NMib::NPlatform::fg_PatchIAT(g_pDllInstanceHandle, "KERNEL32.dll", "TerminateProcess", (PVOID) fg_HookTerminateProcess, (PVOID *)&g_fOrgTerminateProcess))
			g_bPatchedTerminateProcess = true;
	}
#endif

#ifdef DMibPIR
	fg_MalterlibInitStdLib();
#endif

	// float Test = 0.0;

	CSystemWindowsMSVC *pLocalSys;
	{
		static_assert(alignof(CSystemWindowsMSVC) == DMibPMemoryCacheLineSize, "Aligment error");
		g_bCreatingSystemDone = true;
		pLocalSys = new(NMib::g_SystemMemory) CSystemWindowsMSVC();
		pLocalSys->f_Init();
	}

	if (pLocalSys)
		pLocalSys->f_InitModule();

	// Handle --OutputPID for elevated process stdio redirection.
	// When a parent process launches us elevated via ShellExecuteExW with "runas",
	// it creates named pipes and passes the pipe base name via --OutputPID.
	// We connect our stdio handles to those pipes here.
	{
		CStr CommandLine = CWStr(GetCommandLineW());
		if (CommandLine.f_Find("--OutputPID") >= 0)
		{
			CStr Executable;
			auto Params = NMib::NProcess::CProcessLaunchParams::fs_ParseCommandLineWindows(CommandLine, Executable);

			for (auto iParam = Params.f_GetIterator(); iParam; ++iParam)
			{
				if (*iParam == "--OutputPID")
				{
					++iParam;
					if (!iParam)
						break;

					CStr PipeBaseName = *iParam;

					// Open stdout pipe (write end)
					{
						CWStr StdOutPipeName = PipeBaseName + "_StdOut";
						HANDLE pStdOut = CreateFileW(StdOutPipeName.f_GetStr(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

						if (pStdOut && pStdOut != INVALID_HANDLE_VALUE)
							SetStdHandle(STD_OUTPUT_HANDLE, pStdOut);
					}

					// Open stderr pipe (write end) - may not exist if parent didn't request separate stderr
					{
						CWStr StdErrPipeName = PipeBaseName + "_StdErr";
						HANDLE pStdErr = CreateFileW(StdErrPipeName.f_GetStr(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

						if (pStdErr && pStdErr != INVALID_HANDLE_VALUE)
							SetStdHandle(STD_ERROR_HANDLE, pStdErr);
						else
							SetStdHandle(STD_ERROR_HANDLE, GetStdHandle(STD_OUTPUT_HANDLE));
					}

					// Open stdin pipe (read end)
					{
						CWStr StdInPipeName = PipeBaseName + "_StdIn";
						HANDLE pStdIn = CreateFileW(StdInPipeName.f_GetStr(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

						if (pStdIn && pStdIn != INVALID_HANDLE_VALUE)
							SetStdHandle(STD_INPUT_HANDLE, pStdIn);
					}

					break;
				}
			}
		}
	}
}

constinit NMib::NAtomic::TCAtomic<bool> g_bSysDeleted{false};
bool g_bAggregatesDestroyed = false;

void NSys::fg_Process_AllowInvalidExit(bool _bAllow)
{
	g_bAllowInvalidExit = _bAllow;
}

void __cdecl fg_CreateMalterlib()
{
	if (!g_bSystemCreated)
		NSys::fg_CreateSystem();
}

void __cdecl fg_DestroyMalterlib()
{
	if (!g_bValidDestroyModule && !g_bAllowInvalidExit)
	{
		NMib::NContainer::TCVector<CStr> GeneratedDumps;
		NSys::fg_Debug_GenerateCrashDump((CStr::CFormat("Invalid destruction sequence")).f_GetStr(), "", GeneratedDumps, true);
		if (g_fOrgTerminateProcess)
			g_fOrgTerminateProcess(GetCurrentProcess(), 541);
		else
			TerminateProcess(GetCurrentProcess(), 541);
	}
	if (g_bSystemCreated && !g_bSysDeleted)
	{
		fg_GetLocalSys()->f_DestroyThreadSpecific();

#if DMibEnableSafeCheck > 0
		// Resolve thread diagnostics while the debug subsystem still exists.
		fg_WaitForOtherRegisteredThreads();
		fg_GetLocalSys()->f_ThreadLocalDescribeOtherThreads();
#endif

		{
			// Loader callbacks serialize thread creation; let an in-flight callback finish before clearing TLS.
			auto *pLoaderLock = fg_GetPEB(fg_GetTEB())->LoaderLock;
			EnterCriticalSection(pLoaderLock);
			g_bSysDeleted = true;
			LeaveCriticalSection(pLoaderLock);
		}

		fg_GetLocalSys()->f_ExitModule();

		fg_GetLocalSys()->f_Destruct();
		if (!g_bAllowInvalidExit)
		{
			fg_GetLocalSys()->~CSystemWindowsMSVC();
			fg_DestroySystem();
		}
	}
}

void __cdecl fg_DestroyMalterlibAggregates()
{
	if (!g_bValidDestroyModule && !g_bAllowInvalidExit)
	{
		NMib::NContainer::TCVector<CStr> GeneratedDumps;
		NSys::fg_Debug_GenerateCrashDump((CStr::CFormat("Invalid destruction sequence")).f_GetStr(), "", GeneratedDumps, true);
		if (g_fOrgTerminateProcess)
			g_fOrgTerminateProcess(GetCurrentProcess(), 541);
		else
			TerminateProcess(GetCurrentProcess(), 541);
	}
	if (g_bSystemCreated && !g_bSysDeleted)
	{
		g_bAggregatesDestroyed = true;
		fg_GetLocalSys()->f_DestroyThreadSpecific();
		fg_GetLocalSys()->f_DestroyAggregates();
	}
}

void fg_DestroySystem()
{
	using namespace NMib::NThread::NPlatform;

	NSys::fg_Thread_FreeLocal(gs_ThreadLocalParentThread);

	fg_Windows_DestroyCrossModule();
}

void NMib::NSys::fg_HW_GetProcessorInfo(NMib::CProcessorInfo &_Info)
{ // Should probably be moved to a file Malterlib_x86_MSVC.cpp or similar.
	_Info.m_Architecture = NMib::EProcessorArchitecture_Unknown;
	_Info.m_Features = NMib::EProcessorFeature_None;
#if defined(DArchitecture_arm64)
	_Info.m_Architecture = EProcessorArchitecture_Arm64;
	_Info.m_Features |= EProcessorFeature_NEON;
#else
	int ProcessorInfo[4];
	__cpuid(ProcessorInfo, 0);

	int MaxInfoType = ProcessorInfo[0];

	if (MaxInfoType >= 1)
	{
		__cpuid(ProcessorInfo, 1);

		_Info.m_Features
			|= ((ProcessorInfo[3] & DMibBit(23)) ? EProcessorFeature_MMX : EProcessorFeature_None)
			| ((ProcessorInfo[3] & DMibBit(25)) ? EProcessorFeature_SSE : EProcessorFeature_None)
			| ((ProcessorInfo[3] & DMibBit(26)) ? EProcessorFeature_SSE2 : EProcessorFeature_None)
			| ((ProcessorInfo[2] & DMibBit(0)) ? EProcessorFeature_SSE3 : EProcessorFeature_None)
			| ((ProcessorInfo[2] & DMibBit(9)) ? EProcessorFeature_SSSE3 : EProcessorFeature_None)
			| ((ProcessorInfo[2] & DMibBit(19)) ? EProcessorFeature_SSE4_1 : EProcessorFeature_None)
			| ((ProcessorInfo[2] & DMibBit(20)) ? EProcessorFeature_SSE4_2 : EProcessorFeature_None)
			| ((ProcessorInfo[2] & DMibBit(31)) ? EProcessorFeature_HyperVisor : EProcessorFeature_None)
		;
	}

	_Info.m_Architecture = (sizeof(void *) == 4) ? EProcessorArchitecture_X86 : EProcessorArchitecture_X86_64;
#endif
}

bool NMib::NSys::fg_HW_GetVirtualMachineInfo(CVirtualMachineInfo &_Info)
{
	_Info.m_bDetected = false;
	_Info.m_pName = nullptr;

	CProcessorInfo ProcInfo;
	fg_HW_GetProcessorInfo(ProcInfo);

	if ((ProcInfo.m_Features & EProcessorFeature_HyperVisor))
		_Info.m_bDetected = true;

	NMib::NPlatform::CWin32_Registry Registry(NMib::NPlatform::CWin32_Registry::ERegRoot_LocalMachine);
	if (Registry.f_ValueExists("HARDWARE\\DESCRIPTION\\System\\BIOS", "SystemManufacturer"))
	{
		CStr SystemManufacturer = Registry.f_Read_Str("HARDWARE\\DESCRIPTION\\System\\BIOS", "SystemManufacturer");

		if (SystemManufacturer.f_StartsWith("VMware"))
		{
			_Info.m_bDetected = true;
			_Info.m_pName = "VMware";
		}
		else if (SystemManufacturer.f_StartsWith("Parallels"))
		{
			_Info.m_bDetected = true;
			_Info.m_pName = "Parallels";
		}
		else if (SystemManufacturer.f_StartsWith("innotek"))
		{
			_Info.m_bDetected = true;
			_Info.m_pName = "VirtualBox";
		}
		else if (SystemManufacturer.f_StartsWith("Microsoft"))
		{
			_Info.m_bDetected = true;
			_Info.m_pName = "VirtualPC";
		}
	}

	if (_Info.m_pName)
		return true;

	if (Registry.f_ValueExists("HARDWARE\\DESCRIPTION\\System\\BIOS", "SystemProductName"))
	{
		CStr SystemProductName = Registry.f_Read_Str("HARDWARE\\DESCRIPTION\\System\\BIOS", "SystemProductName");

		if (SystemProductName.f_StartsWith("VMware"))
		{
			_Info.m_bDetected = true;
			_Info.m_pName = "VMware";
		}
		else if (SystemProductName.f_StartsWith("KVM"))
		{
			_Info.m_bDetected = true;
			_Info.m_pName = "kvm";
		}
		else if (SystemProductName.f_StartsWith("Bochs"))
		{
			_Info.m_bDetected = true;
			_Info.m_pName = "kvm";
		}
	}

	if (_Info.m_bDetected && !_Info.m_pName)
		_Info.m_pName = "unknown";

	return _Info.m_bDetected;
}

NMib::NSys::EDesktopEnvironment NMib::NSys::fg_DesktopEnvironment_Get()
{
	return NMib::NSys::EDesktopEnvironment_Windows;
}
