// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include <Mib/Core/Core>
#include <CoreServices/CoreServices.h>
#include <Mib/Concurrency/ThreadSafeQueue>

#include <sys/stat.h>

namespace NMib
{
	namespace NMacOSRuntime
	{
		using namespace NFile;
		struct CFileChangeNoticationContext
		{
			struct CNotification
			{
				struct CChange
				{
					auto operator <=> (CChange const &_Right) const noexcept = default;

					NFile::EFileChangeNotification m_Notification = NFile::EFileChangeNotification_Undefined;
					NMib::NStr::CStr m_Path;
					NMib::NStr::CStr m_PathFrom;
				};

				struct CFileKey
				{
					CFileKey(struct stat const &_Init);

					auto operator <=> (CFileKey const &_Right) const noexcept = default;

					decltype(stat::st_dev) m_Device;
					decltype(stat::st_ino) m_Inode;
				};

				struct CFindChangesContext
				{
					NContainer::TCLinkedList<CChange> m_ChangesFileNameRename;
					NContainer::TCLinkedList<CChange> m_ChangesFileNameRemove;
					NContainer::TCLinkedList<CChange> m_ChangesFileNameAdd;
					NContainer::TCLinkedList<CChange> m_Changes;
					NContainer::TCSet<CChange> m_ChangesSet;
					NContainer::TCSet<CFileKey> m_UsedOld;
					NContainer::TCSet<CFileKey> m_PotentialOld;
				};

				struct CFileSnapshot
				{
					struct CCompare
					{
						inline_small NMib::NStr::CStr const &operator () (DMibReturnsPart() CFileSnapshot const &_Node) const;
					};

					CFileSnapshot(CFileSnapshot *_pParent);

					CFileKey f_GetKey() const;
					void f_PotentiallyRemoved(CFindChangesContext &o_Context) const;

					//
					struct stat m_Stats;

					NMib::NStr::CStr m_FileName;
					NMib::NStr::CStr m_FullFileName;

					CFileSnapshot *m_pParent;
					uint64 m_UpdateSequence = 0;
					bool m_bDelete = false;

					NMib::NIntrusive::TCAVLLink<> m_Link;
					DMibListLinkDS_Link(CFileSnapshot, m_LinkNode);

					NContainer::TCLinkedList<CFileSnapshot> m_Children;
					NMib::NIntrusive::TCAVLTree<&CFileSnapshot::m_Link, CCompare> m_ChildrenByName;

					// NOLINTNEXTLINE(malterlib-member-order): its parameter type uses the link translator that DMibListLinkDS_Link(CFileSnapshot, m_LinkNode) declares
					CFileSnapshot(CFileSnapshot const &_Other, CFileSnapshot *_pParent, NContainer::TCMap<CFileKey, DMibListLinkDS_List(CFileSnapshot, m_LinkNode)> &_SnapshotsByNode);
					// NOLINTNEXTLINE(malterlib-member-order): its parameter type uses the link translator that DMibListLinkDS_Link(CFileSnapshot, m_LinkNode) declares
					void f_Clear(NContainer::TCMap<CFileKey, DMibListLinkDS_List(CFileSnapshot, m_LinkNode)> &_SnapshotsByNode);
					// NOLINTNEXTLINE(malterlib-member-order): its parameter type uses the link translator that DMibListLinkDS_Link(CFileSnapshot, m_LinkNode) declares
					void f_RemoveFromNodeMap(NContainer::TCMap<CFileKey, DMibListLinkDS_List(CFileSnapshot, m_LinkNode)> &_Map);
				};

				using CSnapshotsByNode = NContainer::TCMap<CFileKey, DMibListLinkDS_List(CFileSnapshot, m_LinkNode)>;

				struct CNotificationPath
				{
					NStr::CStr m_UserPath;
					NStr::CStr m_ResolvedPath;
					NStr::CStr m_SyntheticPath;
				};

				struct CUpdateSnapshotContext
				{
					CUpdateSnapshotContext
						(
							CSnapshotsByNode &_SnapshotsByNode
							, CSnapshotsByNode &_OldSnapshotsByNode
							, uint64 _UpdateSequence
							, DMibKeepsArgument CNotificationPath const &_NotificationPath
						)
					;

					CSnapshotsByNode &m_SnapshotsByNode;
					CSnapshotsByNode &m_OldSnapshotsByNode;
					uint64 m_UpdateSequence;
					CNotificationPath const &m_NotificationPath;

					NContainer::TCMap<NStr::CStr, zbool> m_DirsToUpdate;
					NContainer::TCMap<NStr::CStr, zbool> m_ChangedPaths;
				};

				CNotification(CFileChangeNoticationContext *_pContext);
				~CNotification();

				void f_Clear();
				void f_AddNotification(CFindChangesContext &o_Context, EFileChangeNotification _Type, NStr::CStr const &_RelativePath, NStr::CStr const &_RenameFrom = {});
				void f_FindChanges(CFindChangesContext &o_Context, CFileSnapshot const &_NewSnapshot, bool _bRecursive, bool _bPotentianllyRecursive, bool _bFirstRecursive);
				void f_ScanDir(NStr::CStr const &_Path, bool _bInitial, bool _bNeedSubDirs, CUpdateSnapshotContext &_UpdateContext, DMibUnlinksEntry CFileSnapshot &o_NewSnapshot);
				void f_InitialScan();
				void f_FullRescan();
				void f_ProcessChanges(umint _nEvents, ch8 const **_pPaths, FSEventStreamEventFlags const _Flags[], FSEventStreamEventId const _IDs[], bool _bInitialScan);
				void f_ProcessChangesPerFile(umint _nEvents, ch8 const **_pPaths, FSEventStreamEventFlags const _Flags[], FSEventStreamEventId const _IDs[]);
				void f_ProcessChangesHints(umint _nEvents, ch8 const **_pPaths, FSEventStreamEventFlags const _Flags[], FSEventStreamEventId const _IDs[]);

				NStorage::CIntrusiveRefCount m_RefCount;

				CFileSnapshot m_RootSnapshot;
				CSnapshotsByNode m_SnapshotsByNode;

				DMibListLinkDS_Link(CNotification, m_Link);

				FSEventStreamRef m_pEventStream;
				CFileChangeNoticationContext *m_pContext;
				NMib::NFile::EFileChange m_Flags;
				CNotificationPath m_NotificationPath;
				CNotificationPath m_NotificationPathCompare;
				NContainer::TCLinkedList<CChange> m_Changes;
				NThread::CMutual m_ChangesLock;

				NContainer::TCLinkedList<NStorage::TCTuple<NStr::CStr, bool>> m_RenamedFromQueue;

				DIfRefCountDebugging(NStorage::CRefCountDebugReference m_DebugSelfRef);

				NMib::NThread::CSemaphoreAggregate *m_pReportTo;
				uint64 m_UpdateSequence = 0;
				bool m_bAddedToRunLoop = false;
				bool m_bStreamStarted = false;
				bool m_bPerFileEvents = false;
				bool m_bPathHintsOnly = false;
			};

			using CNotificationIter = DMibListLinkDS_Iter(CNotification, m_Link);

			struct CInternal;

			CFileChangeNoticationContext();
			~CFileChangeNoticationContext();

			static void fs_EventCallback
				(
					ConstFSEventStreamRef _pStream
					, void *_pClientCallBackInfo
					, size_t _nEvents
					, void *_pEventPaths
					, FSEventStreamEventFlags const _EventFlags[]
					, FSEventStreamEventId const _EventIDs[]
				)
			;

			void f_DispatchOnThread(NMib::NFunction::TCFunctionMovable<void ()> &&_fDispatch);
			void f_StartThread();
			void *f_Open(NMib::NStr::CStr const &_FileName, NMib::NFile::EFileChange _OpenFlags, NMib::NThread::CSemaphoreAggregate *_pReportTo);

			void f_Close(void *_pNotification);
			bool f_Changed(void *_pNotification);
			bool f_GetNotification(void *_pNotification, NMib::NStr::CStr &_Path, NFile::EFileChangeNotification &_Notification, NMib::NStr::CStr &_PathFrom);

			NThread::CMutual m_Lock;

			DMibListLinkDS_List(CNotification, m_Link) m_OpenNotifications;

			NMib::NStorage::TCUniquePointer<NMib::NThread::CThreadObject> m_pProcessThread;
			NMib::NAtomic::TCAtomic<bool> m_bProcessThreadStarted = false;

			NStorage::TCUniquePointer<CInternal> m_pInternal;

			NMib::NThread::CMutual m_RunLoopLock;
			bool m_bDestroying = false;

			NMib::NContainer::TCThreadSafeQueue<NMib::NFunction::TCFunctionMovable<void ()>> m_DispatchQueue;
			NMib::NContainer::TCMap<NStr::CStr, NStr::CStr> m_SyntheticPaths;
		};
	}
} // Namespace NMib

#include "Malterlib_Core_PlatformImp_MacOS_ObjCPP.hpp"
