// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#if defined(DPlatformFamily_macOS) || defined(DPlatformFamily_Linux)

#include "../Source/Malterlib_Core_IoLoop_Internal.h"

#include <sys/socket.h>
#include <unistd.h>

#ifdef DPlatformFamily_macOS
#	include <mach/mach.h>
#endif

namespace
{
	using namespace NMib;
	using namespace NMib::NMemory;

	struct CCloseOnlyEventCounts
	{
		umint m_nReadClosed = 0; // Half-close reports without a hangup
		umint m_nClosed = 0;     // Hangup or write side closed
		umint m_nOther = 0;
	};

	void fg_CountCloseOnlyEvents(void *_pToken, NSys::EIoLoopEvent _Events, int _Error)
	{
		auto &Counts = *(CCloseOnlyEventCounts *)_pToken;
		if (fg_IsSet(_Events, NSys::EIoLoopEvent::mc_Hup) || fg_IsSet(_Events, NSys::EIoLoopEvent::mc_WriteClosed))
			++Counts.m_nClosed;
		else if (fg_IsSet(_Events, NSys::EIoLoopEvent::mc_ReadClosed))
			++Counts.m_nReadClosed;
		else
			++Counts.m_nOther;
	}

	struct CReadEventCounts
	{
		NAtomic::TCAtomic<umint> m_nRead{0};
		umint m_nOther = 0;
	};

	void fg_CountReadEvents(void *_pToken, NSys::EIoLoopEvent _Events, int _Error)
	{
		auto &Counts = *(CReadEventCounts *)_pToken;
		if (_Events == NSys::EIoLoopEvent::mc_Read)
			Counts.m_nRead.f_FetchAdd(1);
		else
			++Counts.m_nOther;
	}

	struct CIoLoop_Tests : NMib::NTest::CTest
	{
		void f_DoTests();
	};

	void CIoLoop_Tests::f_DoTests()
	{
		// Every registration hears the peer half-close and the later full close whatever readiness it
		// asked for, and one without readiness interest hears nothing else
		DMibTestSuite("CloseNotifications")
		{
			NSys::ICIoLoop *pLoop = fg_CreatePlatformIoLoop();
			auto DeleteLoop = g_OnScopeExit / [&]
				{
					fg_DeleteObject(CAllocator_NonTrackedHeap(), pLoop);
				}
			;
			pLoop->f_SetOwnerThreadToCurrent();

			auto fDispatchFor = [&](umint _nPasses)
				{
					for (umint iPass = 0; iPass < _nPasses; ++iPass)
					{
						pLoop->f_PollAndDispatch();
						NSys::fg_Thread_Sleep(0.002);
					}
				}
			;

			struct CMaskCase
			{
				char const *m_pName;
				NSys::EIoLoopEvent m_Mask;
			};

			constexpr CMaskCase c_Cases[] =
				{
					{"None", NSys::EIoLoopEvent::mc_None}
					, {"Read", NSys::EIoLoopEvent::mc_Read}
					, {"Write", NSys::EIoLoopEvent::mc_Write}
				}
			;

			for (auto const &Case : c_Cases)
			{
				DMibTestPath(Case.m_pName);

				int Sockets[2];
				DMibTest(DMibExpr(socketpair(AF_UNIX, SOCK_STREAM, 0, Sockets)) == DMibExpr(0))(NTest::ETest_FailAndStop);
				auto CloseSockets = g_OnScopeExit / [&]
					{
						close(Sockets[0]);
						close(Sockets[1]);
					}
				;

				CCloseOnlyEventCounts Counts;
				auto *pRegistration = pLoop->f_Register(Sockets[0], &Counts, Case.m_Mask, &fg_CountCloseOnlyEvents, false, NSys::CIoLoopRegisterOptions());
				fDispatchFor(5);

				// A backend may report the half-close through both its readiness and its close watch,
				// but a rearmed watch would report it on every pass
				shutdown(Sockets[1], SHUT_WR);
				fDispatchFor(50);
				umint nReadClosedAfterPeerHalfClose = Counts.m_nReadClosed;
				DMibExpect(nReadClosedAfterPeerHalfClose, >=, umint(1));
				DMibExpect(nReadClosedAfterPeerHalfClose, <=, umint(2));
				umint nClosedAfterPeerHalfClose = Counts.m_nClosed;
				DMibExpect(nClosedAfterPeerHalfClose, ==, umint(0));

				shutdown(Sockets[0], SHUT_WR);
				fDispatchFor(50);
				umint nClosedAfterLocalShutdown = Counts.m_nClosed;
				DMibExpect(nClosedAfterLocalShutdown, ==, umint(1));
				umint nReadClosedAfterLocalShutdown = Counts.m_nReadClosed;
				DMibExpect(nReadClosedAfterLocalShutdown, ==, nReadClosedAfterPeerHalfClose);

				if (Case.m_Mask == NSys::EIoLoopEvent::mc_None)
				{
					umint nOther = Counts.m_nOther;
					DMibExpect(nOther, ==, umint(0));
				}

				pLoop->f_Deregister(pRegistration);
			}
		};

#ifdef DPlatformFamily_macOS
		// A Mach port reports read when messages arrive, or with level readiness on each request until its messages are received,
		// and a loop waiting for events gets an arrival from another thread
		DMibTestSuite("MachPort")
		{
			NSys::ICIoLoop *pLoop = fg_CreatePlatformIoLoop();
			auto *pPreviousLoop = NSys::fg_GetOwnedIoLoop();
			auto DeleteLoop = g_OnScopeExit / [&]
				{
					NSys::fg_SetOwnedIoLoop(pPreviousLoop);
					fg_DeleteObject(CAllocator_NonTrackedHeap(), pLoop);
				}
			;
			pLoop->f_SetOwnerThreadToCurrent();

			auto fDispatchFor = [&](umint _nPasses)
				{
					for (umint iPass = 0; iPass < _nPasses; ++iPass)
					{
						pLoop->f_PollAndDispatch();
						NSys::fg_Thread_Sleep(0.002);
					}
				}
			;

			mach_port_t Port = MACH_PORT_NULL;
			DMibTest(DMibExpr(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &Port)) == DMibExpr(KERN_SUCCESS))(NTest::ETest_FailAndStop);
			auto DestroyPort = g_OnScopeExit / [&]
				{
					mach_port_mod_refs(mach_task_self(), Port, MACH_PORT_RIGHT_RECEIVE, -1);
				}
			;

			auto fSend = [&]
				{
					mach_msg_header_t Message;
					fg_MemClear(&Message, sizeof(Message));
					Message.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MAKE_SEND, 0);
					Message.msgh_size = sizeof(Message);
					Message.msgh_remote_port = Port;
					return mach_msg(&Message, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof(Message), 0, MACH_PORT_NULL, 0, MACH_PORT_NULL);
				}
			;

			auto fReceiveAll = [&]
				{
					umint nReceived = 0;
					struct
					{
						mach_msg_header_t m_Header;
						mach_msg_trailer_t m_Trailer;
					} Message{};

					while (mach_msg(&Message.m_Header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof(Message), Port, 0, MACH_PORT_NULL) == MACH_MSG_SUCCESS)
						++nReceived;

					return nReceived;
				}
			;

			// Each step checks the reads so far, after sending or receiving what it names
			auto fStep = [&](char const *_pStep, CReadEventCounts const &_Counts, umint _nSends, umint _nExpectedReceived, umint _nExpectedReads)
				{
					DMibTestPath(_pStep);
					for (umint iSend = 0; iSend < _nSends; ++iSend)
						DMibExpect(fSend(), ==, MACH_MSG_SUCCESS);
					fDispatchFor(5);
					DMibExpect(_Counts.m_nRead.f_Load(), ==, _nExpectedReads);
					if (_nExpectedReceived != TCLimitsInt<umint>::mc_Max)
						DMibExpect(fReceiveAll(), ==, _nExpectedReceived);
				}
			;
			constexpr umint c_nKeep = TCLimitsInt<umint>::mc_Max;

			{
				DMibTestPath("Arrivals");

				CReadEventCounts Counts;
				auto *pRegistration = pLoop->f_Register
					(
						NSys::CIoLoopHandle(Port)
						, &Counts
						, NSys::EIoLoopEvent::mc_Read
						, &fg_CountReadEvents
						, false
						, NSys::CIoLoopRegisterOptions{.m_bMachPort = true}
					)
				;
				DMibAssertTrue(pRegistration != nullptr);

				fStep("Idle", Counts, 0, c_nKeep, 0);
				fStep("FirstArrival", Counts, 1, c_nKeep, 1);
				fStep("Received", Counts, 0, 1, 1);
				fStep("SecondArrival", Counts, 1, 1, 2);

				auto pSender = NThread::CThreadObject::fs_StartThread
					(
						[&](NThread::CThreadObject *_pThread) -> aint
						{
							NSys::fg_Thread_Sleep(0.05);
							fSend();

							return 0;
						}
						, "Mach port io loop test"
					)
				;
				NTime::CStopwatch Stopwatch(true);
				while (Counts.m_nRead.f_Load() < 3 && Stopwatch.f_GetTime() < 10.0)
					pLoop->f_WaitAndDispatchTimeout(10.0);
				fp64 ArrivalTime = Stopwatch.f_GetTime();
				pSender->f_Stop(true);
				{
					DMibTestPath("ArrivalFromAnotherThread");
					DMibExpect(Counts.m_nRead.f_Load(), ==, umint(3)); // Before any poll could deliver it
					DMibExpect(ArrivalTime, <, 5.0); // By the waiting loop, not after its timeout
				}

				fStep("ReceivedAfterWake", Counts, 0, 1, 3);
				DMibExpect(Counts.m_nOther, ==, umint(0));

				pLoop->f_Deregister(pRegistration);
				fStep("Deregistered", Counts, 1, 1, 3);
			}

			{
				DMibTestPath("LevelReadiness");

				CReadEventCounts Counts;
				auto *pRegistration = pLoop->f_Register
					(
						NSys::CIoLoopHandle(Port)
						, &Counts
						, NSys::EIoLoopEvent::mc_Read
						, &fg_CountReadEvents
						, false
						, NSys::CIoLoopRegisterOptions{.m_bLevelReadiness = true, .m_bMachPort = true}
					)
				;
				DMibAssertTrue(pRegistration != nullptr);

				fStep("Arrival", Counts, 1, c_nKeep, 1);

				// The message is still queued, but nothing reports it again until requested
				fStep("NotRequested", Counts, 0, c_nKeep, 1);

				pLoop->f_RequestReadiness(pRegistration, NSys::EIoLoopEvent::mc_Read);
				fStep("RequestedWhileQueued", Counts, 0, 1, 2);

				pLoop->f_RequestReadiness(pRegistration, NSys::EIoLoopEvent::mc_Read);
				fStep("RequestedWhenEmpty", Counts, 0, c_nKeep, 2);

				// The request stays armed until a message arrives
				fStep("ArrivalAfterRequest", Counts, 1, 1, 3);

				// Having reported, the watch waits for the next request
				fStep("ArrivalWithoutRequest", Counts, 1, 1, 3);
				DMibExpect(Counts.m_nOther, ==, umint(0));

				pLoop->f_Deregister(pRegistration);
			}
		};
#else
		DMibTestSuite("MachPortRefused")
		{
			NSys::ICIoLoop *pLoop = fg_CreatePlatformIoLoop();
			auto DeleteLoop = g_OnScopeExit / [&]
				{
					fg_DeleteObject(CAllocator_NonTrackedHeap(), pLoop);
				}
			;

			CReadEventCounts Counts;
			auto *pRegistration = pLoop->f_Register(0, &Counts, NSys::EIoLoopEvent::mc_Read, &fg_CountReadEvents, false, NSys::CIoLoopRegisterOptions{.m_bMachPort = true});
			DMibExpectTrue(pRegistration == nullptr);
		};
#endif
	}
}

DMibTestRegister(CIoLoop_Tests, Malterlib::Core);

#endif
