# Unix permissions on Windows

Malterlib enforces Unix modes by default on Windows. Pass `EFileAttrib_UnixAttributesValid` with the nine read,
write and execute bits. The flag alone requests mode `0000`. There is no `umask`, set-user-ID, set-group-ID or
sticky bit.

When creating a file, supply the mode on the initial open. Malterlib passes the DACL to `CreateFileW` so the file
never has to inherit broader access before you set its mode. Opening an existing file with the flag can change its
permissions too. Without the flag, Windows normally gives new files inherited permissions and existing files keep
their DACL.

- SYSTEM and Administrators retain full access even at `0000`. The owner can manage attributes,
  change the DACL and delete the file regardless of the user bits.
- The group bits apply to the primary group. On a share, the server can assign a different group at creation
  and refuse a DACL update. The grant can then remain with the creating token's primary group. A server that
  cannot resolve an account may reject creation.
- The immediate parent's traverse grants limit who receives the group and other permissions. For example, a file
  created with `0644` under a directory with `0700` can report `0644` without granting Everyone read access.
  Without a separate grant to Everyone, up to 16 named accounts or groups can receive the other permissions.
  If Malterlib cannot read the parent DACL or finds a traverse denial, it withholds grants from those mode bits.

**A reported mode does not establish a user's access.** Windows can combine rights from multiple entries.
At `0604`, for example, the group denial can block file data reads through Everyone while still allowing
reads of extended attributes. Explorer may flag the order of the entries as noncanonical.

`CFile::fs_GetAttributes` reads the mode from the DACL and ignores old mode bits in the attribute stream.
For an unfamiliar DACL it estimates the mode. The user bits can include grants to other accounts. If the primary
group is the owner, SYSTEM, Administrators or TrustedInstaller, the estimated group bits equal the other bits.
An unreadable DACL can look like mode `0000`. Volumes without persistent ACLs, such as FAT, cannot enforce modes.
If the security descriptor is unavailable there, Malterlib can report `0777` and empty account names.

## Directories and recursive changes

With the property disabled, emulated attributes can still store Unix bits, but those bits do not control access.
Enabling the property adds `Malterlib_Core_Platform_Windows_UnixPermissionsEnable.cpp` to the executable.
It defines `NMib::NPlatform::g_bUnixPermissions` as true. Otherwise the linker uses the library's false definition.

## How a mode controls access

Malterlib protects the DACL from inheritance and writes entries in this order.

1. SYSTEM and Administrators get full access, even for mode `0000`.
2. The owner gets the user bits and rights to manage attributes, change the DACL and delete the file. On a remote
   drive, `OWNER RIGHTS` refers to the owner selected by the server.
3. The group entry uses the token's primary group at creation and the file's primary group on later mode changes.
   The parent's traverse entries limit which rights the group bits grant.
4. The other bits apply to Everyone or to selected accounts from the parent directory.

On a share, the server can assign a different primary group to the file. If the server denies `WRITE_DAC`,
Malterlib can accept an existing protected DACL that differs only in the group SID. The group grant can
therefore remain with the token's primary group.

## Directories and inheritance

Malterlib checks the immediate parent's traverse entries when it builds the child's DACL. When setting
the mode of a volume mount point itself, it checks the directory containing the mount point.

For example, a file with mode `0644` in a directory with mode `0700` can still report `0644` even though its DACL
has no read grant for Everyone. When Malterlib cannot use a separate Everyone entry, it records the requested mode
in the low nine bits of a noninheritable entry for the NULL SID. This entry grants access to no one.

Directory grants and denials are inheritable. Changing the directory can affect children that inherit its DACL.
**A child with a protected DACL keeps its own grants** when you restrict the parent or move the child into a
private directory on the same volume. Set directory modes first, then reapply the child modes.

With Unix permissions enabled on Windows, `CFile::fs_SetUnixAttributesRecursive` processes parents first and
reapplies unchanged modes to ordinary files and directories. By default it skips unchanged modes on entries
reported as links, including Unix sockets.
### Directory sync

Windows can let the sender list a directory without reading its DACL. If an owner or group lookup raises
`CExceptionFile` and the sender confirms the entry exists, it leaves that field empty. If the entry has the
directory flag but no link flag or permission bits, the manifest then records `0700`.

With attribute sync enabled, the receiver requests this mode to avoid leaving broader inherited permissions
in place. On Windows, enforcing the mode requires Unix permissions to be enabled. Directory sync can apply
a child's mode before its parent's, so check the resulting access when order matters.

With attribute sync off, a Windows receiver that finds the destination file before opening it for update
requests no mode and disallows creation. Syncing the owner or group can still replace the DACL.

## Reading permissions

When Malterlib recognizes the DACL layout, it reads the mode from the entries or the NULL SID marker.
It ignores old mode bits in the attribute stream, which still holds emulated flags such as `EFileAttrib_Executable`.

For other DACLs, Malterlib estimates the mode using only `ACCESS_ALLOWED_ACE_TYPE` and `ACCESS_DENIED_ACE_TYPE`
entries. It skips inherit-only entries. These estimates do not establish a particular user's access.

- The user bits combine grants to all SIDs except the NULL SID and ignore denials.
- For the other bits, Malterlib evaluates entries for Everyone, Users and Authenticated Users in DACL order.
- For the group bits, Malterlib normally includes the file's primary group as well. If the group SID matches
  the owner, SYSTEM, Administrators or TrustedInstaller, the estimated group bits equal the other bits.

## Owner and group

On Windows, Malterlib returns empty owner and group names and ignores requests to change either account.
It still reads the owner and group from the security descriptor when building a DACL for an existing file.

Directory sync skips empty owner and group fields independently. Recursive ownership changes can still reapply
recorded modes to eligible children of directories the File module treats as changed. This skips entries reported
as links, including Unix sockets, and entries with no reported mode bits or owner name.

An emulated link stores a path in a file. Permission and ownership changes apply to that file without resolving
the stored path. `fs_GetAttributes` normally reports `0777` for a recognized emulated link. Use
`fs_GetAttributesOnLink` to read its own mode and `fs_SetAttributesOnLink` to set it without replacing the link
flags. Changing link flags alone may leave the old permissions in place.

- Native Windows symbolic links report `0777`. `CFile::fs_SetAttributesOnLink` ignores the mode, while
  `CFile::fs_SetAttributes` applies it to the target.
- Malterlib stores an emulated link's target path in an ordinary file. `CFile::fs_GetAttributes` reports
  `0777` when it recognizes the emulated link. `CFile::fs_SetAttributes` changes permissions on the file
  that stores the path. Neither function follows the stored path.
- Malterlib ignores traverse grants to SYSTEM, Administrators and the NULL SID when evaluating the group bits.
  SYSTEM and Administrators already have separate full-access entries.
- Traverse grants to the selected group, Users, Authenticated Users or Everyone can enable the group bits.
  When Everyone lacks a grant, Malterlib can grant the other bits directly to up to 16 distinct named accounts
  or groups. Additional accounts can still receive access through group membership.
- If Malterlib finds a traverse denial or cannot resolve the path or read the parent DACL, it grants no rights
  from the group or other mode bits. The group entry still grants `READ_CONTROL`, `SYNCHRONIZE` and
  `FILE_READ_ATTRIBUTES`. Denying directory listing alone does not suppress the mode bits.
- On a share that lets a user change files but not their permissions, only new files can be given permissions. When the
  server isn't in the domain of the user, creating a file that gives the group or everyone something can fail there.
- File systems without access control lists, such as FAT, ignore permissions and report all of them.
- A directory sync sets the permissions of files and directories in no particular order, so a file can get the access
  that its directory gave before.
- Copying a file, or moving it to another volume, doesn't bring its permissions along.
- The database module doesn't give its files permissions on Windows.
- There is no `umask`, set-user-ID or sticky bit.
- The attributes that Windows doesn't have, such as `EFileAttrib_Executable`, are still stored in a stream of the file.
  Permissions that older versions stored there are ignored.
