# Unix permissions on Windows

Malterlib enforces Unix modes by default on Windows. Pass `EFileAttrib_UnixAttributesValid` with the nine read,
write and execute bits. The flag alone requests mode `0000`. There is no `umask`, set-user-ID, set-group-ID or
sticky bit.

**Supply the mode when you create the file.** Without it, a new file normally inherits the directory's permissions.
Passing a mode to `CFile::f_Open` can also change an existing file's permissions. Setting a mode replaces the
Windows discretionary access control list (DACL), including custom entries, and protects it from inheritance.

Check the owner when sharing files between elevated and unelevated processes. An elevated process can create a
file owned by Administrators. The same user running without elevation may then be unable to read it at mode `0600`.

To opt out, set `Property.MalterlibWindowsUnixPermissions false` on the executable target. Stored mode bits then
have no effect on access. The file APIs return empty owner and group names and ignore requests to set them.

## Who gets access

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

`CFile::fs_CreateDirectory` can take a mode for the new directory and one for its missing parents. Without them, new
directories inherit the permissions of their parent.

Changing a directory's permissions can affect children that inherit them. **Children with a protected DACL keep
their own grants**, even after a move into a private directory on the same volume. Set directory modes first,
then reapply child modes.

With Unix permissions enabled, `CFile::fs_SetUnixAttributesRecursive` reapplies modes even when the bits match.
It can change access and still return `false`. Links get the file mode, including links to directories.
With `_bFollowLinks` set, the function also tries to set the mode of native link targets.

## Changing the owner or group

`CFile::fs_SetOwner` and `CFile::fs_SetGroup` rebuild the DACL from the current mode when the account changes.
This can remove custom entries and make inherited permissions explicit. A former owner can retain access through
other entries. Another spelling of the same SID leaves the DACL alone.

Use a SID string or an account name. Malterlib tries unqualified names locally first. Getters normally omit
the computer prefix for local accounts and can return a SID if lookup fails. Windows decides which accounts
you can assign. There is no special mapping for `root` or `wheel`.

A group change can reapply the mode to obtain `WRITE_OWNER`, replacing custom entries even if the change fails.
Malterlib can refuse a local mode or group change that would cost the caller the right to change the DACL.

### Recursive ownership changes

`CFile::fs_SetOwnerRecursive`, `CFile::fs_SetGroupRecursive` and `CFile::fs_SetOwnerAndGroupRecursive` record
modes before changing ownership. Below each directory whose owner or group changes, they try to restore those modes.

- The functions skip restoring the mode of an entry with no reported mode bits and no readable owner.
- If a directory's ownership change throws, the walk stops before restoring modes below it.
- A failed restore can go unreported when the saved mode still matches. Old grants can remain in effect.

For native links, `_bFollowLinks` selects whether to change the link itself (the default) or its target. Any saved
link mode applies to the link itself. The ownership functions never descend through a directory link, though
children can still inherit permission changes. To change their ownership, start at the target directory.

## Links

A link's permissions do not protect its target. For a native link, `fs_GetAttributes` and `fs_SetAttributes`
normally use the target's mode. Directory listings report the link's mode. Use the `OnLink` permission and
ownership functions to operate on the link itself.

**When taking over a directory, take ownership of its links and set their modes.** A user who owns a link or
has write access to it may be able to replace it even without write access to the directory. Malterlib records
all nine mode bits on a link but omits write access from the group and other grants, even at `0777`.

An emulated link stores a path in a file. Permission and ownership changes apply to that file without resolving
the stored path. `fs_GetAttributes` normally reports `0777` for a recognized emulated link. Use
`fs_GetAttributesOnLink` to read its own mode and `fs_SetAttributesOnLink` to set it without replacing the link
flags. Changing link flags alone may leave the old permissions in place.

On Linux, ordinary symbolic links report `0777`. `fs_SetAttributesOnLink` ignores requests to change their mode.

## Replacing files and writing attributes

Give replacement files their intended mode at creation. On the same volume, `CFile::fs_AtomicReplaceFile` keeps
the replacement's permissions and streams. Copies and cross-volume moves may lose permissions.

If direct replacement fails, the destination may briefly be absent between moves. The replacement can overwrite
a file created in that interval. If the second move fails, Malterlib tries to restore the old name without
overwriting another file.

Writing emulated attributes can temporarily grant the owner read and write access. If the write fails under
temporary permissions, Malterlib tries to restore the previous mode, or `0600` if it could not read the mode.
This can replace custom DACL entries.

## Directory sync

Account names resolve on the receiver, where a local name may identify a different account. The receiver skips
empty owner and group fields independently. When a Windows sender encounters a file error reading either name
but confirms the entry exists, it leaves that field empty. If such a directory also has no reported permission
bits, the sender supplies mode `0700`.

With attribute sync enabled, the receiver treats an owner name without permission bits as mode `0000`. If neither
a mode nor an owner is supplied, a new Windows file can inherit permissions. A child's mode can be applied
before its parent's, so recheck access after syncing.

With attribute sync disabled, a Windows receiver that finds the destination file before opening it for update
requests no mode and disallows creation. Syncing ownership can still replace the DACL.

## Unix sockets

Stream and datagram listeners apply nonzero address modes to the socket path. `UNIX(0000):` leaves the mode
unspecified. With Unix permissions disabled, only the bits for others can change access. A connecting client
ignores the mode in its local bind address.

Use the socket's own path to change its mode or ownership. If Windows cannot open a socket through a native
link, the change can fail even when `fs_GetAttributes` returns a mode. That mode can belong to the link.
