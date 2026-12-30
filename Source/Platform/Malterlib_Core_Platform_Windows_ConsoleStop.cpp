// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include "Malterlib_Core_Platform_Windows.h"

namespace NMib::NPlatform
{
	namespace
	{
		constexpr umint gc_MaxControlThreads = 16;
		constexpr uint64 gc_MaxStartupMilliseconds = 5000;

		// What a stop request does while the program has no handler.
		enum class EWithoutStopHandler : uint32
		{
			mc_WaitDuringStartup // The program has not said whether it sets a handler, so wait as long as it can still be starting.
			, mc_WaitForHandler
			, mc_End
		};

		// Windows can call the control handler at any moment from the load of the program to its last instruction, so it only uses state that
		// needs neither construction nor destruction.
		constinit NAtomic::TCAtomic<void (*)() noexcept> g_fConsoleStopHandler = nullptr;
		constinit NAtomic::TCAtomic<bool> g_bHasConsoleStopHandler = false; // Also while the handler is being set.
		constinit NAtomic::TCAtomic<bool> g_bHadConsoleStopHandler = false;
		constinit NAtomic::TCAtomic<EWithoutStopHandler> g_WithoutStopHandler = EWithoutStopHandler::mc_WaitDuringStartup;
		constinit NAtomic::TCAtomic<uint64> g_LoadTime = 0; // In milliseconds since the system started.
		constinit NAtomic::TCAtomic<uint64> g_ConsoleStopPendingSince = 0; // In milliseconds since the system started, or zero.
		constinit NAtomic::TCAtomic<bool> g_bExiting = false;
		constinit NAtomic::TCAtomic<uint32> g_StopHandlerThread = 0; // The thread that calls the handler, or zero.
		constinit NAtomic::TCAtomic<uint32> g_ControlThreads[gc_MaxControlThreads] = {}; // The threads that deliver control events, until they detach.

		void fg_RemoveControlThread()
		{
			uint32 ThreadID = GetCurrentThreadId();
			for (auto &ControlThread : g_ControlThreads)
			{
				if (ControlThread.f_Load() == ThreadID)
					ControlThread.f_Store(0);
			}
		}

		void fg_AddControlThread(uint32 _ThreadID)
		{
			while (true)
			{
				for (auto &ControlThread : g_ControlThreads)
				{
					uint32 Expected = 0;
					if (ControlThread.f_CompareExchangeStrong(Expected, _ThreadID))
						return;
				}

				Sleep(1);
			}
		}

		// Calls the handler if there is one and a request waits. One thread at a time calls it, so a handler that removes itself knows that no
		// other call is running. A thread that comes meanwhile leaves its request to that thread instead of waiting, since Windows blocks changes
		// of its handlers while a control thread runs.
		void fg_DeliverConsoleStop()
		{
			while (g_fConsoleStopHandler.f_Load() && g_ConsoleStopPendingSince.f_Load() && !g_bExiting.f_Load())
			{
				uint32 Expected = 0;
				if (!g_StopHandlerThread.f_CompareExchangeStrong(Expected, GetCurrentThreadId()))
					return;

				// Without a handler the request waits for the next one, also when a program sets one after another.
				auto fHandler = g_fConsoleStopHandler.f_Load();
				if (fHandler && g_ConsoleStopPendingSince.f_Exchange(0))
					fHandler();

				g_StopHandlerThread.f_Store(0);
			}
		}

		DWORD WINAPI fg_DeliverConsoleStopThread(void *_pParameter)
		{
			fg_DeliverConsoleStop();
			return 0;
		}

		// Avoid calling the handler from the function that sets it, since the caller can hold a lock that the handler takes.
		void fg_StartConsoleStopDelivery()
		{
			DWORD ThreadID = 0;
			HANDLE pThread = CreateThread(nullptr, 0, &fg_DeliverConsoleStopThread, nullptr, CREATE_SUSPENDED, &ThreadID);
			if (!pThread)
			{
				fg_DeliverConsoleStop();
				return;
			}

			fg_AddControlThread(ThreadID);
			ResumeThread(pThread);
			CloseHandle(pThread);
		}

		// Unless the program has said that it will set a handler, only wait for one while the program can still be starting, or for a moment if it
		// has removed one. What sent the request can be waiting for the program to end, and a program that was interrupted should not go on.
		void fg_EndProgramWithoutConsoleStopHandler()
		{
			while (!g_bExiting.f_Load() && !g_bHasConsoleStopHandler.f_Load())
			{
				uint64 PendingSince = g_ConsoleStopPendingSince.f_Load();
				if (!PendingSince)
					return;

				auto WithoutStopHandler = g_WithoutStopHandler.f_Load();
				if (WithoutStopHandler == EWithoutStopHandler::mc_WaitForHandler)
					return; // Windows delivers no further request while this thread runs.

				uint64 WaitUntil = 0;
				if (WithoutStopHandler == EWithoutStopHandler::mc_WaitDuringStartup)
					WaitUntil = (g_bHadConsoleStopHandler.f_Load() ? PendingSince : g_LoadTime.f_Load()) + gc_MaxStartupMilliseconds;

				// A handler that is set at this moment takes the request instead if it clears the time first.
				if (GetTickCount64() > WaitUntil && g_ConsoleStopPendingSince.f_CompareExchangeStrong(PendingSince, 0))
					NSys::fg_TerminateProcess(aint(STATUS_CONTROL_C_EXIT));

				Sleep(10);
			}
		}

		// Console processes also learn of the end of the session here.
		void fg_ReportConsoleSessionEnd(DWORD _ControlType)
		{
			if (_ControlType == CTRL_SHUTDOWN_EVENT)
			{
				fg_ReportIsShuttingDown();
				return;
			}

			// A logoff reaches the console processes of session 0 for any user's logoff without ending them, so only a process in an
			// interactive session takes it as its own end.
			if (_ControlType == CTRL_LOGOFF_EVENT)
			{
				DWORD SessionID = 0;
				if (ProcessIdToSessionId(GetCurrentProcessId(), &SessionID) && SessionID != 0)
					fg_ReportIsShuttingDown();
			}
		}

		BOOL WINAPI fg_ConsoleControlHandler(DWORD _ControlType)
		{
			if (_ControlType != CTRL_C_EVENT && _ControlType != CTRL_BREAK_EVENT)
			{
				fg_ReportConsoleSessionEnd(_ControlType);
				return false;
			}

			fg_AddControlThread(GetCurrentThreadId());
			if (!g_bExiting.f_Load())
			{
				uint64 PendingSince = 0;
				bool bAlreadyPending = !g_ConsoleStopPendingSince.f_CompareExchangeStrong(PendingSince, GetTickCount64());

				// Let the user end a program that hangs before it has set its handler. A parent process sends Ctrl+Break, and can send it again when
				// it destroys the launch, so that does not count.
				if (_ControlType == CTRL_C_EVENT && bAlreadyPending && !g_bHasConsoleStopHandler.f_Load())
					NSys::fg_TerminateProcess(aint(STATUS_CONTROL_C_EXIT));

				fg_DeliverConsoleStop();
				fg_EndProgramWithoutConsoleStopHandler();
			}

			// The default handler would call ExitProcess on this thread, which terminates the other threads wherever they are.
			return true;
		}

		// Registered while a handler is set, besides the registration from the load of the program. Windows calls the latest registration first,
		// and forgets all of them when the program allocates, attaches to or frees a console.
		BOOL WINAPI fg_ConsoleControlHandlerForStopHandler(DWORD _ControlType)
		{
			return fg_ConsoleControlHandler(_ControlType);
		}
	}

	// Core handles Ctrl+C and Ctrl+Break from the load of a program until it exits, so that Windows never ends the program from another
	// thread. The handler set here runs on a thread of its own. A stop request that came while there was no handler reaches the next one.
	// Returns false without setting the handler if there already is one. Pass nullptr to remove the handler: once this has returned, it isn't
	// running and won't be called.
	bool fg_SetConsoleStopHandler(void (*_fHandler)() noexcept)
	{
		if (_fHandler)
		{
			if (g_fConsoleStopHandler.f_Load())
				return false;

			// Windows makes the registration wait while a control thread runs, so first stop those from waiting for a handler. Set the handler last,
			// so that it isn't called on a control thread that the registration waits for.
			g_bHasConsoleStopHandler.f_Store(true);
			g_bHadConsoleStopHandler.f_Store(true);
			SetConsoleCtrlHandler(&fg_ConsoleControlHandlerForStopHandler, true);

			void (*fExpected)() noexcept = nullptr;
			if (!g_fConsoleStopHandler.f_CompareExchangeStrong(fExpected, _fHandler))
			{
				SetConsoleCtrlHandler(&fg_ConsoleControlHandlerForStopHandler, false);
				return false;
			}

			g_bHasConsoleStopHandler.f_Store(true); // Another thread can have set and removed its handler since the first store.

			if (g_ConsoleStopPendingSince.f_Load())
				fg_StartConsoleStopDelivery();

			return true;
		}

		// Handlers that the program registered with Windows before get the events again.
		SetConsoleCtrlHandler(&fg_ConsoleControlHandlerForStopHandler, false);

		// A program that goes on without a handler ends on a later request, also if it had asked to wait for the handler that is removed now.
		auto Expected = EWithoutStopHandler::mc_WaitForHandler;
		g_WithoutStopHandler.f_CompareExchangeStrong(Expected, EWithoutStopHandler::mc_WaitDuringStartup);

		// Clear this first, since another handler can be set once there is none.
		g_bHasConsoleStopHandler.f_Store(false);
		g_fConsoleStopHandler.f_Store(nullptr);

		// A handler can remove itself.
		while (g_StopHandlerThread.f_Load() && g_StopHandlerThread.f_Load() != GetCurrentThreadId())
			Sleep(1);

		return true;
	}

	// This handler comes before any that a DLL registered while it was loaded, and Windows forgets it when the program allocates or attaches to
	// a console. No program that takes stop requests does either.
	void fg_InstallConsoleStopHandling()
	{
		g_LoadTime.f_Store(GetTickCount64());
		SetConsoleCtrlHandler(&fg_ConsoleControlHandler, true);
	}

	// The program will set a handler, so a stop request waits for it however long that takes. Another Ctrl+C ends the program.
	void fg_KeepConsoleStopForHandler()
	{
		g_WithoutStopHandler.f_Store(EWithoutStopHandler::mc_WaitForHandler);
	}

	// The program will set no handler, or can end at any time until it does, so a stop request ends it at once, also one that waits already.
	void fg_EndOnConsoleStop()
	{
		g_WithoutStopHandler.f_Store(EWithoutStopHandler::mc_End);

		if (!g_bHasConsoleStopHandler.f_Load() && g_ConsoleStopPendingSince.f_Exchange(0))
			NSys::fg_TerminateProcess(aint(STATUS_CONTROL_C_EXIT));
	}

	void fg_OnConsoleControlThreadDetached()
	{
		fg_RemoveControlThread();
	}

	// Call this right before the process exits. Stop requests no longer reach the program, and the threads that handled earlier ones have
	// left the code of the program when it returns.
	void fg_FinishConsoleStopHandling()
	{
		g_bExiting.f_Store(true);

		uint32 ThreadID = GetCurrentThreadId();
		for (auto &ControlThread : g_ControlThreads)
		{
			while (true)
			{
				uint32 ControlThreadID = ControlThread.f_Load();
				if (!ControlThreadID || ControlThreadID == ThreadID)
					break;

				Sleep(1);
			}
		}
	}
}
