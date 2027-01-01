// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include "../Source/Malterlib_Core_IoLoop_Internal.h"

#include <Mib/Core/IoStream>

#ifdef DPlatformFamily_Windows
#	include <winsock2.h>
#else
#	include <sys/socket.h>
#	include <unistd.h>
#endif

namespace
{
	using namespace NMib;
	using namespace NMib::NMemory;

#ifdef DPlatformFamily_Windows
	using CTestSocket = SOCKET;
	constexpr CTestSocket gc_InvalidTestSocket = INVALID_SOCKET;
#else
	using CTestSocket = int;
	constexpr CTestSocket gc_InvalidTestSocket = -1;
#endif

	void fg_CloseTestSocket(CTestSocket _Socket)
	{
		if (_Socket == gc_InvalidTestSocket)
			return;

#ifdef DPlatformFamily_Windows
		closesocket(_Socket);
#else
		close(_Socket);
#endif
	}

	struct CConnectedSockets
	{
		CConnectedSockets();
		~CConnectedSockets();

		bool f_IsValid() const;

		CTestSocket m_Sockets[2] = {gc_InvalidTestSocket, gc_InvalidTestSocket};
		bool m_bStarted = false; // Winsock, on Windows.
	};

	CConnectedSockets::CConnectedSockets()
	{
#ifdef DPlatformFamily_Windows
		WSADATA Data;
		m_bStarted = WSAStartup(MAKEWORD(2, 2), &Data) == 0;
		if (!m_bStarted)
			return;

		SOCKET Listener = socket(AF_INET, SOCK_STREAM, 0);
		sockaddr_in Address{};
		Address.sin_family = AF_INET;
		Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		int nAddress = sizeof(Address);
		if (bind(Listener, (sockaddr *)&Address, sizeof(Address)) == 0 && listen(Listener, 1) == 0 && getsockname(Listener, (sockaddr *)&Address, &nAddress) == 0)
		{
			m_Sockets[1] = socket(AF_INET, SOCK_STREAM, 0);
			if (connect(m_Sockets[1], (sockaddr *)&Address, sizeof(Address)) == 0)
				m_Sockets[0] = accept(Listener, nullptr, nullptr);
		}
		closesocket(Listener);
#else
		if (socketpair(AF_UNIX, SOCK_STREAM, 0, m_Sockets) != 0)
			m_Sockets[0] = m_Sockets[1] = gc_InvalidTestSocket;
#endif
	}

	CConnectedSockets::~CConnectedSockets()
	{
		fg_CloseTestSocket(m_Sockets[0]);
		fg_CloseTestSocket(m_Sockets[1]);

#ifdef DPlatformFamily_Windows
		if (m_bStarted)
			WSACleanup();
#endif
	}

	bool CConnectedSockets::f_IsValid() const
	{
		return m_Sockets[0] != gc_InvalidTestSocket && m_Sockets[1] != gc_InvalidTestSocket;
	}

	struct CStreamState
	{
		NSys::ICIoLoop *m_pLoop = nullptr;
		NSys::CIoLoopRegistration *m_pRegistration = nullptr;
		CTestSocket m_Socket = gc_InvalidTestSocket;
		NStr::CStr m_Received;
		bool m_bStarted = false;
		bool m_bCancelled = false;
	};

	void fg_IgnoreEvents(void *_pToken, NSys::EIoLoopEvent _Events, int _Error)
	{
	}

	// The loop calls this while it processes the registrations that it has taken, so that it finds the stream before the new registration.
	void fg_RegisterAndStartStream(void *_pToken, NSys::EIoLoopEvent _Events, int _Error)
	{
		auto &State = *(CStreamState *)_pToken;
		if (State.m_pRegistration)
			return;

		State.m_pRegistration = State.m_pLoop->f_Register(NSys::CIoLoopHandle(State.m_Socket), &State, NSys::EIoLoopEvent::mc_Read, &fg_IgnoreEvents, false);
		State.m_bStarted = State.m_pLoop->f_StartReceiveStream
			(
				State.m_pRegistration
				, 4096
				, {}
				, [&State](NSys::CIoStreamSegment &&_Segment)
				{
					if (_Segment.m_Status == NSys::EIoCompletionStatus::mc_Cancelled)
						State.m_bCancelled = true;
					else if (_Segment.m_nBytes)
						State.m_Received += NStr::CStr((ch8 const *)_Segment.m_pData, _Segment.m_nBytes);
				}
			)
		;
	}

	struct CIoLoopRegistration_Tests : NMib::NTest::CTest
	{
		void f_DoTests();
	};

	void CIoLoopRegistration_Tests::f_DoTests()
	{
		DMibTestSuite("StreamStartedBeforeRegistrationIsProcessed")
		{
			NSys::ICIoLoop *pLoop = fg_CreatePlatformIoLoop();
			DMibAssertTrue(pLoop != nullptr);

			auto *pPreviousLoop = NSys::fg_GetOwnedIoLoop();
			auto DeleteLoop = g_OnScopeExit / [&]
				{
					NSys::fg_SetOwnedIoLoop(pPreviousLoop);
					fg_DeleteObject(CAllocator_NonTrackedHeap(), pLoop);
				}
			;
			pLoop->f_SetOwnerThreadToCurrent();

			if (!pLoop->f_SupportsReceiveStream())
				return;

			CConnectedSockets First;
			CConnectedSockets Second;
			DMibAssertTrue(First.f_IsValid() && Second.f_IsValid());

			CStreamState State;
			State.m_pLoop = pLoop;
			State.m_Socket = Second.m_Sockets[0];

			auto *pFirstRegistration = pLoop->f_Register(NSys::CIoLoopHandle(First.m_Sockets[0]), &State, NSys::EIoLoopEvent::mc_Read, &fg_RegisterAndStartStream, true);

			DMibExpect(send(Second.m_Sockets[1], "last", 4, 0), ==, 4);

			NTime::CStopwatch Stopwatch(true);
			while (State.m_Received != "last" && !State.m_bCancelled && Stopwatch.f_GetTime() < 10.0)
				pLoop->f_WaitAndDispatchTimeout(0.1);

			DMibExpectTrue(State.m_bStarted);
			DMibExpectFalse(State.m_bCancelled);
			DMibExpect(State.m_Received, ==, "last");

			if (State.m_pRegistration)
				pLoop->f_Deregister(State.m_pRegistration);
			pLoop->f_Deregister(pFirstRegistration);
		};
	}
}

DMibTestRegister(CIoLoopRegistration_Tests, Malterlib::Core);
