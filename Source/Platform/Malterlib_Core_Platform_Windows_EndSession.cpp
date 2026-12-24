// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include "Malterlib_Core_Platform_Windows.h"

namespace NMib::NPlatform
{
	namespace
	{
		constinit NAtomic::TCAtomic<void (*)()> g_fEndSessionHandler = nullptr;

		// Session-end broadcasts need a hidden top-level window; message-only windows never receive them.
		struct CEndSessionThread : public NThread::CThread
		{
			NStr::CStr f_GetThreadName() override;

			aint f_Main() override;

			umint f_Stop(bool _bBlock) override;

			void f_WaitForWindow();

		private:
			static LRESULT WINAPI fsp_WindowProc(HWND _pWindow, UINT _Message, WPARAM _WParam, LPARAM _LParam);

			NThread::CEvent mp_WindowSettled;
			HWND mp_pWindow = nullptr;
		};

		NStr::CStr CEndSessionThread::f_GetThreadName()
		{
			return NStr::CStr("End Session Listener");
		}

		aint CEndSessionThread::f_Main()
		{
			NStr::CFStr256 ClassName = NStr::CFStr256::CFormat("MalterlibEndSessionClass_PID_0x{nfh}_THIS_0x{nfh}") << (umint)GetCurrentProcessId() << (umint)this;

			WNDCLASSA WndClass;
			memset(&WndClass, 0, sizeof(WndClass));
			WndClass.lpszClassName = ClassName;
			WndClass.lpfnWndProc = &fsp_WindowProc;
			WndClass.hInstance = g_pDllInstanceHandle;
			if (!RegisterClassA(&WndClass))
			{
				mp_WindowSettled.f_SetSignaled();
				return 0;
			}

			mp_pWindow = CreateWindowExA(0, ClassName, ClassName, WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr, g_pDllInstanceHandle, nullptr);
			mp_WindowSettled.f_SetSignaled();

			if (!mp_pWindow)
			{
				UnregisterClassA(ClassName, g_pDllInstanceHandle);
				return 0;
			}

			MSG Message;
			while (GetMessageA(&Message, nullptr, 0, 0) > 0)
			{
				TranslateMessage(&Message);
				DispatchMessageA(&Message);
			}

			UnregisterClassA(ClassName, g_pDllInstanceHandle);

			return 0;
		}

		umint CEndSessionThread::f_Stop(bool _bBlock)
		{
			if (f_GetState() == NThread::EThreadState_Running)
			{
				mp_WindowSettled.f_Wait();
				if (mp_pWindow)
					PostMessageA(mp_pWindow, WM_CLOSE, 0, 0);
			}

			return NThread::CThread::f_Stop(_bBlock);
		}

		void CEndSessionThread::f_WaitForWindow()
		{
			mp_WindowSettled.f_Wait();
		}

		LRESULT WINAPI CEndSessionThread::fsp_WindowProc(HWND _pWindow, UINT _Message, WPARAM _WParam, LPARAM _LParam)
		{
			switch (_Message)
			{
			case WM_ENDSESSION:
				// Another application can veto session end; commit state only for a confirmed WM_ENDSESSION.
				if (_WParam)
				{
					fg_ReportIsShuttingDown();
					if (auto fHandler = g_fEndSessionHandler.f_Load())
						fHandler();
				}
				break;

			case WM_CLOSE:
				DestroyWindow(_pWindow);
				return 0;

			case WM_DESTROY:
				PostQuitMessage(0);
				return 0;

			default: break;
			}

			return DefWindowProcA(_pWindow, _Message, _WParam, _LParam);
		}

		struct CSubSystem_Core_EndSession : public CSubSystem
		{
			CSubSystem_Core_EndSession();

			void f_DestroyThreadSpecific() override;

			CEndSessionThread m_Thread;
		};

		CSubSystem_Core_EndSession::CSubSystem_Core_EndSession()
		{
			m_Thread.f_Start(EExecutionPriority_High);
		}

		void CSubSystem_Core_EndSession::f_DestroyThreadSpecific()
		{
			m_Thread.f_Stop(true);
		}

		constinit TCSubSystem<CSubSystem_Core_EndSession, ESubSystemDestruction_BeforeMemoryManager> g_SubSystem_Core_EndSession = {DAggregateInit};
	}

	// The handler runs on a thread of its own when the session of the program ends, because of a logoff or a shutdown. Windows ends the
	// program soon after the handler returns, or when it takes longer than about five seconds. No end of a session is missed once this has
	// returned. Pass nullptr to remove the handler
	void fg_SetEndSessionHandler(void (*_fHandler)())
	{
		g_fEndSessionHandler.f_Exchange(_fHandler);
		if (!_fHandler || fg_GetSys()->f_DestroyingThreadSpecific())
			return;

		g_SubSystem_Core_EndSession->m_Thread.f_WaitForWindow();
	}

	// Returns before the window exists; the report it feeds is only read at a child process exit
	void fg_EnsureEndSessionReporting()
	{
		if (fg_GetSys()->f_DestroyingThreadSpecific())
			return;

		(void)*g_SubSystem_Core_EndSession;
	}
}
