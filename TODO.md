# VovaCommander TODO

## Work we can implement on Linux

### Network shares

- [ ] On Linux, check Connect to server against a real Windows PC and a NAS, including a domain login, a guest share and a server that goes offline while a share is open. Check a share mounted through `cifs`.
- [ ] On Windows, add File > Connect to server and a button for each server with a connected share. Linux already has both.

### SSH servers

- [ ] Connect to SSH servers and browse, copy, move, rename and delete remote files over SFTP in either pane, as WinSCP and Midnight Commander do. Support password, key and agent logins, and ask before trusting an unknown host key. Extend Connect to server with its saved connections, server buttons and keyring passwords. On Linux, GVfs already mounts `sftp://` addresses, so evaluate it first. Windows needs an SFTP library with a compatible license.

## Linux and shared desktop checks

- [ ] On a real two-volume SD card, verify both drive bars and Alt+F1/Alt+F2 show root and both volumes without Snap mounts. Unmount one via its context menu. It should remain visible and clickable for remounting while the other stays accessible. Check remount, busy errors and removal.
- [ ] Verify the cursor follows renamed files and folders across sort changes and stays on the same screen row when possible. Check name conflicts and cancellation. Verify Ctrl+Enter insertion and Delete versus F8 in both panes. Verify Shift+Delete separately and check editing focus.
- [ ] On Linux check marked file drags to a native file manager, cancellation, internal copies and moves, and incoming drops. Repeat clipboard and drag checks on Wayland. Record desktop, session and target applications if problems persist.
- [ ] Check mount navigation, default applications, F9 terminal launch and trash behavior across Linux desktops and distributions.

## Windows implementation and tests

- [ ] Use the sizes, dates and attributes that Windows returns with each folder listing in pane listings, folder size counts, searches, transfer and deletion plans and the Ctrl+I map, instead of reading them again for each file. Measure a network share and a local drive before and after. `FolderReader` already does this for Linux shares and serves all of these except pane listings, so extend it for Windows.
- [ ] Detect active SMB connections with or without mapped drive letters. Compare results with `Get-SmbConnection`. Verify server buttons and per-share free space on UNC paths and mapped drives, including two panes on different shares of one server.

### Windows desktop acceptance

- [ ] Verify that a failed Explorer launch leaves the command editable.
- [ ] Exchange clipboard files with Explorer both ways and drag files to Explorer and an editor. Check cancellation and source retention.
