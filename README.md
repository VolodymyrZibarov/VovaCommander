# VovaCommander

**[Download for Windows x64](https://github.com/VolodymyrZibarov/VovaCommander/releases/latest)**

Under **Assets**, choose `VovaCommander-<version>-windows-x64.zip`. Extract the entire ZIP to a folder and run `VovaCommander.exe`. Keep the DLLs and plugins together. Starting with 0.3.2, ZIP browsing is built into the application. The builds are unsigned and Windows may show a SmartScreen warning.

To verify a download, run `Get-FileHash .\VovaCommander-0.6.3-windows-x64.zip` in PowerShell with the downloaded filename and compare the result with `SHA256SUMS.txt` on the release page.

VovaCommander is an open-source, classic two-pane file manager built with Qt Widgets. Version 0.6.3 targets Windows x64 and can also be built locally on Linux.

The window title follows the active pane. A Windows drive root appears as `D:\ - VC 0.6.3`. It keeps the full path through two folder levels, as in `D:\Projects\2026 - VC 0.6.3` or `/home/gogan - VC 0.6.3`. Deeper folders show just the parent and current folder, as in `2026\VovaCommander - VC 0.6.3` or `gogan/SB - VC 0.6.3`.

### ZIP archives

Press Enter or double-click a ZIP to browse it in the current pane. The reader checks that the archive is seekable and reads the directory without unpacking the files. Enter opens a subfolder. To open a file, extract it with F5 first. Backspace or the parent row goes up one level. Escape leaves the archive. Startup always restores the containing filesystem folder.

F5 extracts selected files and folders directly on the destination drive. Press F2 in the destination prompt to queue the job before extraction starts. The copy dialog shows current-file and overall progress, file counts, uncompressed bytes and speed in MB/s. Cancel removes the unfinished file and keeps completed files and folders.

Opening or editing an archived file, Ctrl+C and Ctrl+V show a reminder to use F5. Browsing never extracts files into temporary storage. ZIP panes are read-only. Creating, renaming, deleting, moving and pasting into them are disabled. Unsafe paths are skipped. Encrypted or unsupported compression methods may prevent extraction.

### Quick View

The Size and Date Modified columns use the same fixed-width font as Quick View and Compare. On Windows, they use Cascadia Mono Medium at the system fixed-font size. If unavailable, they use Consolas or the system fixed font. Controls and the other columns keep the Windows UI font, with semibold file and folder rows.

Ctrl+Q shows running subfolder, file and byte totals in the opposite pane while Quick View scans a folder. The counting message disappears when the scan finishes. The scan skips symbolic links and junctions, including broken links. Unreadable folders appear below the totals with one path per line. Scroll horizontally to see long paths. Moving the cursor cancels the previous preview.

### Search results

Alt+F7 shows filename and folder path in separate columns. A plain filename fragment such as `zip` matches anywhere in the filename, ignoring case. Explicit wildcard patterns such as `*.zip` still match the whole filename. Alt+F7 remembers the last submitted filename and text across both panes for this session. Check **Contains** to search inside files. Check **Case sensitive** to match capitalization. Both checkboxes start unchecked each time you open the dialog.

The search type defaults to **All** each time you open Alt+F7. Choose **Folders only** or **Files only** to narrow the results. All three modes search subfolders. **Folders only** disables text and byte filters. With **All**, entering a byte limit or searching file contents restricts matches to files. Folders appear in brackets. Press **Ctrl+.** in the results pane to calculate their sizes.

New searches use the first tab, **Results**. Name, size and date searches show the number of items checked in a single pass. Text searches count matching candidates and show processed / total while reading them. **Previous Results** appears when a previous search has hits and shows the last nonempty list. Both tabs support **Go to file** and **Files to listbox**.

**Files to listbox** opens the selected tab in the active pane. The full path follows the cursor below the selection totals. Enter in the dialog or results pane reveals the file in its folder without marking it. Escape or Backspace restores the original folder and its marks. Alt+Left returns to the list and restores the cursor by full path. Alt+Right goes forward again.

- Mark and sort hits as usual. F4 edits one file, Ctrl+Q previews the current hit and **Compare files** accepts two to five marked files. Ctrl+N copies paths and Ctrl+Enter inserts the current name.
- F5 copies, Shift+F5 duplicates one hit in its own folder and Ctrl+C copies files to the clipboard. Ctrl+X cuts for a later paste into a regular folder. Drag to the other pane to copy or hold Shift to move. A selected folder already includes its descendants for recursive transfers and deletion.
- Shift+F6 renames one hit inline, including a single mark away from the cursor. Ctrl+M previews a batch with its original folders. Names must be unique within each folder. Renamed hits stay in the list with their marks, even if they no longer match the original filter. The pane history and Alt+F7 **Previous Results** follow the new paths.
- **File > Change attributes** (Ctrl+T) edits the marked items or the current item across folders. Linux offers owner, group and other permissions. Windows offers read-only, archive, hidden and system flags.
- F6 moves to the opposite folder. F8 or Delete sends files to the trash where supported. Shift+Delete removes them permanently. These commands affect the actual files. Completed moves and deletions remove matching paths from the list and its history.
- The results pane cannot accept transfers, drops or paste. Creating files or folders and inspecting used space with Ctrl+I are unavailable. Enter reveals the file for those operations. Alt+F7 and F9 use the pane’s underlying folder. Ctrl+R does not rerun the search.

### Inspect used space

Press **Ctrl+I** or choose **Commands > Inspect used space** in a filesystem pane. You can resize or maximize the window. The map sizes rectangles by allocated disk space. **Total** shows the allocated space counted across the mapped files. Files with no allocated blocks, including fully sparse files, have no rectangle and contribute zero to the total. The scan skips linked subfolders, including junctions. At a drive root, **Free space** and **Unknown** complete the map. Unknown is reported used space left over after counting files. Shared blocks can be counted more than once, for example through hard links. When counted allocations exceed reported usage, the map scales them to fit the used region and shows the excess above it.

Scan progress stays at the top of the dialog, just below the selected path. It shows the current folder, file and subfolder counts, allocated bytes found, elapsed time and average files per second. **Cancel** or **Esc** closes the dialog and stops the scan without replacing the previous totals.

After a completed scan, VovaCommander saves the file count, subfolder count and allocated size in QSettings only for folders that took **more than two seconds** to scan. This applies independently to the selected folder and every subfolder, including time spent scanning descendants. Faster scans leave earlier totals intact.

When saved totals are available, the dialog shows them and estimates progress by comparing the number of files and folders found with the saved count. Without a saved count, folder scans show a busy bar and drive scans compare bytes found with reported used space. Estimates stay below 100% until scanning finishes. Every scan reads the directory tree again.

Roll the wheel to zoom around the pointer. Drag with the left or middle mouse button to pan, even completely past the map. The workspace is four times the map’s width and height. Zooming all the way out centers the map with its longer side at 200 pixels. Press **0** to reset zoom and pan. The map stays grouped by folder. File colors use the same age cutoffs and palette as the Date Modified column, measured at scan time. Each file has its own diagonal shading. As blocks shrink, shading and borders fade. Files smaller than a pixel contribute to its color in proportion to the area they cover.

Clear **Show labels** in the toolbar above the map to hide all map labels without changing the selection, zoom or pan. Each inspection opens with labels enabled.

Map labels show `name - size`, for example `Photos - 1.5 GB`. The size is the allocated space represented by the block, rounded to at most one decimal place using 1,024 bytes per KB. File labels are centered with white text on translucent red. Folder labels appear at the upper left with black text on translucent yellow. Nested folders that share a corner stack their names. Long names shorten in the middle with an ellipsis if at least eight characters of the name remain visible. Shorter names appear in full when they fit. Labels never overlap. Zoom in to read smaller blocks.

Hover over a file to see its full path, size and local modification time in the file list’s `yyyy-MM-dd HH:mm:ss` format. Tooltips show both **Size** and **Allocated** when the difference reaches both 5% of the logical size and one filesystem allocation block. For folders, the difference must also be at least 1 MiB. Otherwise, only the logical size appears. Click once to select the outermost block. Repeated clicks descend one folder at a time until the file is selected. **Alt+click** selects the file directly with the same parent outlines. A dashed yellow outline identifies a selected folder and a dashed white outline identifies a file. Darker gold outlines stay on the parent boundaries. The bottom field shows the selected path.

Right-click inside the selection and choose **Reveal in active pane** to focus that file or folder in its containing directory. Elsewhere the command targets the file under the pointer. The analyzer stays open. Removed files, Free space and Unknown have no reveal action.

Move among visible siblings with the arrows. Shift+arrows toggle the current mark and move. Insert toggles and advances in size order. Space and Ctrl+click toggle a mark. Marks are limited to one containing folder. Selecting an item with a different parent clears the previous marks.

**F8** or **Delete** moves the marked items to the trash. With no marks it acts on the deepest selected folder or file. **Shift+Delete** permanently deletes. To act on just one file, right-click it and choose **Move file to trash** or **Permanently delete file**, even when a folder is selected. Before confirmation the map fits all targets into view, highlights them in orange and dims everything else. Check the highlighted area and path before confirming. Deleting a folder includes all of its current contents.

The map retains its layout after deletion. Successful removals appear in red stripes. The total excludes those bytes. Drive figures reflect the initial scan. Reopen the analyzer to include external changes or refresh drive space.

### Compare files

Mark two to five UTF-8 text files in the active pane and choose **Commands > Compare files**. Each column shows one file with its original line numbers. Scroll all columns together or use **Previous** and **Next** to step through changed lines. A shaded cell without a number marks a missing line. Drag a column boundary to adjust its width or hover over a line to see its full text.

Comparison is read-only. LF and CRLF are equivalent, but a missing final newline is shown. Each file can contain up to 100,000 lines and 8 MiB. Very different inputs may exceed the alignment limit.

### Multi-rename

Choose **Commands > Multi-rename** or Ctrl+M for the selection. Preview name and extension patterns using [N] for the name, [N1-3] for a character range, [E] for the extension and [C] for a padded counter with adjustable start and step. Literal find and replace and case conversion apply to the resulting names. Duplicate and occupied names are protected. Swaps use temporary names and a failed or canceled batch attempts to restore the originals.

### Symbolic links and file errors

On Linux, symbolic links have an orange curved-arrow icon and show the link’s own size followed by the target size in parentheses, for example `34 (23 234 234)`. Library symlinks display only their own size. Directory targets show `<DIR>` until measured and unavailable targets show `?`. The first symbolic link in a copy prompts for the whole operation. **Copy as links** preserves the original link text, including relative and broken links. **Follow links** copies the target files and folders under the link names, even outside the selected tree. **Abort** stops the copy. Moves and deletions act on links themselves.

If a copy, move or deletion fails, **Skip** continues with the next item, **Skip all** skips further errors in this operation and **Abort** stops it. You can select and copy text directly from the complete report.

On Linux, **Overwrite** replaces an existing symbolic link itself, even if it points to a folder or its target is missing. **Rename destination** moves the link aside. Neither action writes through the link. Distinct links can replace each other even when they share a target. Copying a link onto itself or over its own target is blocked.

Copies, cross-volume moves and F5 extractions write directly to their final paths. **Overwrite removes the old destination file before writing.** Cancellation or failure removes the unfinished file and keeps completed files and folders. It cannot restore the overwritten file.

### File attributes

Both panes and search results show the sortable **Attr** column when the window is maximized or at least 1600 pixels wide. In smaller, unmaximized windows the column is hidden.

On Linux, the first character identifies the file type, followed by read, write and execute permissions for the owner, group and others. For example, `drwxrwxrwx` is a directory with all permissions set and `-rw-r--r--` is a regular file only its owner can write. Symbolic links start with `l` and show the link’s own permissions.

On Windows, **Attr** shows read-only (`r`), archive (`a`), hidden (`h`) and system (`s`) in fixed positions. A dash means the flag is off. For example, `ra--` means read-only and archive. Backup tools use the archive bit to track changes. `????` means Windows could not read the attributes.

Choose **File > Change attributes...** or press Ctrl+T to edit marked files and folders or the current item if nothing is marked. A mixed check mark keeps each item's existing value. Changing a folder leaves its contents alone. On Linux, selections containing symbolic links are rejected to avoid changing the targets.

### Transfer selection and deletion

Ctrl+C followed by Ctrl+V in the same folder creates a numbered copy, such as `report (2).txt`, using the next available number. In a different folder, a matching filename opens the standard overwrite dialog with options to rename the incoming or existing file.

On Windows, after you approve an overwrite, Copy asks separately if the destination file is read-only. Choose **Overwrite**, **Overwrite all**, **Skip** or **Skip all**. For a read-only file being deleted or sent to the trash, choose **Remove**, **Remove all**, **Skip** or **Skip all**. The prompt identifies the file and the requested action. Each bulk choice applies only to read-only files in this operation. Skipped items appear in the final report.

On Windows, when a move is blocked by a read-only file, choose **Move**, **Move all**, **Skip** or **Skip all**. The choice applies only to read-only conflicts in this operation. A moved read-only file keeps its flag. A successful direct rename needs no extra prompt.

When a copy, move or deletion is blocked, **Retry** (R) repeats the failed step after you fix the problem. Files that change after the operation has counted them are copied, moved or deleted as they are at that moment, and files that have gone are reported as errors. For a move that already copied the file, Retry attempts source removal again. If the copy is missing or its size or modification time has changed, the source stays in place.

On Windows, **Show process** (P) is available on access and sharing errors. A read-only prompt offers the override first. If access is still denied after the override, **Show process** opens a separate dialog listing applications and process IDs that Windows Restart Manager finds using the file. For transfers it checks both paths when applicable. Close the result to return to the original prompt. If Windows cannot identify a process, the dialog says so. Access can also be denied because of file permissions or a read-only flag.

After a copy, move, move to trash or permanent deletion, one scrollable dialog lists all skipped items and failures. Each line starts with the reason followed by the full source path. Both **Skip** and **Skip all** are included. Overwrite conflicts, read-only conflicts and errors have independent **Skip all** choices. The read-only report accepts a text cursor. Use the arrow keys, Home, End, Page Up or Page Down to navigate. Hold Shift with those keys to select text and press Ctrl+C to copy it.

During copy, move and ZIP extraction, each source mark clears as its item finishes. Skipped, failed and unfinished items stay marked, including folders with skipped files. The destination pane updates during ZIP extraction. Foreground copies and moves keep both folder listings steady until progress closes. Pressing F2 to continue in the background resumes live updates.

Deleting one nonempty folder asks for a second confirmation before sending it to the trash or deleting it permanently. Yes is the default on both prompts. Escape cancels, including after choosing F2 Queue.

### File operation queue

Choose **F2 Queue** in a copy, move or delete confirmation to run in the background, or press F2 during progress. The **Operations queue** opens at the top left of the main window’s screen at about 600 × 300 pixels. Keyboard focus stays in the main window. Queuing immediately clears the source marks for that job, even when another job is running. You can mark the same files again without the earlier transfer clearing your new marks.

The queue lists the running and waiting jobs in order, with their status, operation, source and destination. Below the list, the running job shows the current file and its progress, completed and total file counts, overall byte progress and speed in MB/s.

Use **Pause**, **Resume** or **Cancel current** for the running job. Pausing takes effect at the next checkpoint after the current system call. **Clear waiting** removes only jobs that have yet to start. Closing the queue window leaves jobs running. Reopen it from **Commands > Operations queue**. The window hides when the last job finishes. Finish or cancel all jobs before exiting the app.

### Desktop integration

In a file pane, Ctrl+X puts the selected files and folders on the clipboard for moving. The originals stay in place until you paste into another folder. A same-folder cut and paste does nothing. Vova Commander keeps skipped items available to retry and leaves newer clipboard content alone. Ctrl+C still copies.

Windows uses the Shell file list and Preferred DropEffect for moves. Linux publishes file URLs, GNOME copied-files data and the KDE cut flag. Vova Commander treats a Linux clipboard without the cut flag as a copy.

Each pane highlights its current drive button with the application icon’s orange background (`#C5590B`) and white text.

On Linux, click `~` to open your home folder in that pane. Both drive bars and the Alt+F1 and Alt+F2 menus show `/` followed by volumes in system partition order, including unmounted data partitions. Select an unmounted volume to mount it and open it in the chosen pane. Linux may ask for authorization. Right-click a mounted removable volume and choose **Unmount** to unmount just that volume. Click it again to remount it. The lists refresh automatically using `lsblk`. Mounting and unmounting use `udisksctl` (UDisks2).

On Windows, open `..` or press Backspace at a UNC share root to list that PC's visible disk shares. Go up again to **Network** for PCs remembered from successful visits and connections reported by Windows. Enter opens a PC or share. Ctrl+R refreshes the list. You can also enter `\\server` directly. Hidden shares ending in `$` remain accessible by full path.

Each pane queries available space for your account and total capacity on its own share in the background. The path row clears when leaving a share and shows **Space unavailable** if the query fails.

On Windows, drive buttons and the Alt+F1 and Alt+F2 menus show the letter and volume name. Unlabeled mapped drives use the share name when available. Labels load in the background. Narrow buttons shorten long names and keep the full label in the tooltip and menu. Ctrl+\ opens the active drive or share root. Each path row shows available and total space in decimal units, and the active pane's entire path row and marked names and extensions use the application's icon orange (`#C5590B`). The active path and capacity labels use white text, with the same font weight as the inactive pane. The path row has the same frame as the file list, and text selections and focused input borders use the same icon orange. Compact margins and a slim, draggable divider leave more room for the file lists. Startup restores the last normal window size. Position, maximization, splitter widths and sorting reset each launch. Each pane auto-fits its columns when a listing opens or changes, including after ZIP extraction and folder-size calculations, until a header boundary is dragged. Automatic fitting accounts for the vertical scrollbar when returning to a long listing so file sizes stay visible. Manual column widths are retained for that pane for the session and scale proportionally when the pane is resized.

Right-click a row or empty space for the classic Windows Explorer menu. Installed shell extensions determine the available verbs. Drag files between panes or into applications that accept file URLs, such as VzLogView. Dropping into a pane copies into its current folder. Holding Shift during an internal drop requests a move. External drops use copy.

### Network shares on Linux

On Linux, choose **File > Connect to server...** to open Windows (SMB) shares in the active pane. Enter `server`, `server/share` or an `smb://` address with an optional user name, domain and password. A server address lists its shares. Successful connections appear in **Previous connections** the next time. Select one and choose Connect, or press Delete or **Remove** to take it off the list. Removing an entry leaves any password already saved in the keyring.

Both drive bars and the Alt+F1 and Alt+F2 menus show each server that has at least one mounted share, including shares mounted by the desktop file manager. Click a server to list its shares. Enter opens a share and mounts it first if needed, using the login that worked for the server. If that login is missing or rejected, a prompt asks for another one and applies it to that share. Check **Save user name and password** to store the login in the desktop keyring. Otherwise VovaCommander keeps the password in memory until it closes. It never writes passwords to its own settings.

Open `..` at a share root to return to the server's shares, and again for **Network**, which lists the servers with mounted shares. Ctrl+R refreshes either list. Hidden shares ending in `$` open by address. Shares mounted by the system through `cifs` also add their server, but `..` at their root opens the parent folder on disk. Changing the login of a share that is already mounted requires unmounting it first, for example in the desktop file manager.

Share folders load in the background and do not update on their own. Folder sizes, searches, the Ctrl+I map and preparation for copying, moving or deleting request whole folders at a time to stay fast on slow connections. Copying and deleting ask GVfs directly instead of going through the mounted folder. Press Ctrl+R to see changes made elsewhere. Reopening a share that was disconnected mounts it again. VovaCommander asks for no passwords at startup and opens the home folder if a remembered share needs one.

## First milestone

- Local Windows folders open with generic file and folder icons. Windows icons load in the background for visible rows, so you can browse while they appear.
- Each pane watches its open local folder. Files appear as they are added, and sizes and byte totals update during downloads and extraction. The cursor and marks stay with matching names. If you move or remove the item under the cursor, the next item takes its place. If you removed the last item, the cursor moves to the new last row.
- If the open folder disappears, the pane clears its files and shows `<folder is missing>` below `..`. On Linux this also happens when a parent folder is renamed, moved or sent to the trash. Press Enter on `..` or Backspace to go straight to the nearest existing parent. If the folder returns within three seconds, the pane reconnects and restores the cursor and marks by name. Otherwise it opens the nearest existing parent automatically, skipping all missing levels in one step.
- Browse independent directories with drive buttons, demi-bold list items and sortable columns. Date Modified uses the local time in `yyyy-MM-dd HH:mm:ss` format. Click the current path to edit or copy it in a borderless field with the same theme background and icon-orange selection as the inline rename editor. Only the space indicator stays orange during editing. When the field loses focus, it returns to its path label. Alt+F1 opens the left drive menu and Alt+F2 opens the right drive menu. Press a drive letter to select it immediately. Drive changes remember the last folder and reuse the other pane's folder when it is on the chosen drive.
- Switch the active pane with Tab. Use Enter to open a folder, browse a ZIP or launch another file with its default application, and Backspace to go up. On Linux, Enter or double-click runs an extensionless file directly if you have execute permission. The program starts in the active folder. Without execute permission, the file opens with its default application.
- The pane stays blank until its full folder listing is ready. If loading takes a second, a progress dialog offers Cancel.
- If a folder cannot be read, its pane displays `..` when a parent exists and `<read failed>`. Press Enter on the failure row or Ctrl+R to retry. Suppressed warnings can be re-enabled in **Options → Settings**.
- Open the pinned `..` row to go up. Alt plus a character opens a search field between the file list and the pane totals. The list stays in place as the cursor jumps to the first name starting with what you type, ignoring case. The field rejects characters that would leave no matches. On Linux, the current match has a translucent orange background. Click outside the field to close it without clearing marks. Escape closes it and returns focus to the list. Insert and Shift+Down toggle the current mark and advance to the next match. Shift+Up toggles and moves to the previous match. Keep typing with or without Alt, use Up and Down to move between matches, or press Enter to open the highlighted match. Hidden and system entries are included.
- Folder names appear in brackets and the Size column shows `<DIR>` until a folder size is measured with Space or **Ctrl+.**. The columns are Name, Ext, Size and Date Modified, followed by Attr when visible. File extensions appear in Ext and are omitted from the displayed name. Folder names and extensionless files appear in full. Executable files use green text in Name and Ext only, adapted to light and dark themes, based on Windows executable extensions or Linux filesystem execute permissions. Each pane starts sorted by extension and remembers its file sort until the app closes. Folders stay alphabetical. Shared-library names such as `libfoo.so.6.73` display `so.6.73` in Ext. Extension sorting groups these libraries by name and then numeric version.
- Date Modified changes color as files and folders age. The nine shades progress from green through yellow to gray and finally red. Dates from a week to just under 10 years old stay close to gray. Red starts at 10 years. The cutoffs are 1 minute, 10 minutes, 1 hour, 1 day, 1 week, 1 month, 1 year and 10 years. Dates keep their colors when marked and update automatically.
- Exact byte counts use color to show the scale. In `1 234 567 890`, `1` is muted gold (billions and above), `234` is soft red (millions), `567` is lighter gray (thousands) and `890` is gray (bytes). These colors adapt to the theme and apply to executable files too. Marking a row turns only Name and Ext orange. Byte colors also appear in pane totals, Ctrl+Q folder summaries and operation progress dialogs.
- Copy or move files and folders to the opposite pane. After one second, copies and moves offer Cancel on every drive. Completed moves stay in the destination. Unfinished files stay in the source. Copies and moves that require copying show the current file, overall progress, completed file and byte totals, and speed in MB/s. Rename a file or folder, create a folder, and send selected items to the Recycle Bin.
- Confirm transfers and deletion. On file conflicts, Enter defaults to Overwrite for one file or Overwrite all for a batch. Use the arrow keys or the shortcut letters shown on the buttons. Matching folders merge automatically. Deletion shows the current item, overall progress, and file and byte totals.
- Start typing in a file list to enter a shell command. Enter launches it separately in the active folder, and Escape returns to the list. Enter `.` alone to open the active folder in Windows Explorer or the default Linux file manager. Type `cmd` for a new Command Prompt window or a drive letter such as `U:` to change drives. `cd` completes folder paths and navigates the active pane. On Windows the space after `cd` is optional for paths beginning with a separator, such as `cd\\server\share`, or a drive prefix.
- In the command line, press Tab to complete the current name. The first word matches executable files, arguments match files and folders, and `cd ` matches folders only. Windows ignores case and Linux respects case. Typing and Backspace alone never open the list. Tab shows even a single match without changing the command. Keep typing to filter the list, use the arrow keys to highlight a match, then press Tab to insert it for editing or Enter to run it.
- Ctrl+Down offers up to 20 matching recent commands from a history of up to 10,000. The first match is highlighted immediately without changing or running your command. Escape closes the list and keeps the command ready to edit. Press Escape again to return to the file pane. With an empty command and no list open, Up or Down also returns to the file pane. In the history list, use the arrow keys to highlight a suggestion, Enter to run it immediately, or Tab or a mouse click to insert it for editing. The app also restores the last opened folder in each pane at startup.
- Use Insert, Space, Shift+Up/Down, Shift+click, or Ctrl+click to select rows. Shift+Down works like Insert. Both toggle the row under the cursor and move down. Shift+Up toggles it and moves up. At either end, the cursor stays in place when there is no next row. A plain click, Home, End and Page Up/Down move the cursor without changing the selection. Each pane shows selected/total counts, for example `Files 1/25    Folders 0/3    Bytes 120 / 1 500`. With nothing marked, all three selected values stay at zero. Totals exclude the parent row and include folder sizes measured with Space or **Ctrl+.**.

Shift+F5 and Shift+F6 use the single marked file or folder. With no marks they use the item under the cursor. Both shortcuts are inactive with multiple marks.

In any single-line text field, Left clears the selection and places the cursor at its start. Right clears it and places the cursor at its end. When Shift+F6 selects the base name of a file, press Right to type just before the extension.

F7 and Shift+F4 preselect the full name of the file or folder under the cursor, including any extension. Start typing to replace it. The field opens empty on `..` or when there is no current item.

Press **Ctrl+.** or choose **Commands > Scan folder sizes** to measure every folder in the active pane. The scan starts at the folder under the cursor, continues down the list and wraps to the top. On a file or the parent row, it starts at the first folder. The cursor and marks stay in place.

Space on a folder toggles its selection. Selecting starts a background size scan without a progress dialog. The Size column shows `?` until the count finishes. Press Space again to cancel. If a link leads outside the folder, choose Yes or No to include or exclude its target size. Check **Don't ask again** to remember that choice for both panes. Change it under **Options > Settings > External links in folder sizes (Space)**. Choose **Ask each time** to restore the prompt. Folder transfers reject overlapping trees. A same-volume move to a new folder name renames the whole folder without scanning its contents.

| Key | Command |
| --- | --- |
| Ctrl+. | Scan folder sizes from the cursor, wrapping to the top |
| Ctrl+I | Inspect used space in the active folder or drive |
| Alt+click | Select a file directly in the space map |
| Ctrl+M | Multi-rename selected items |
| Ctrl+T | Change attributes of the current or marked items |
| Ctrl+R | Refresh the active pane, keeping the cursor and selection by name |
| Ctrl+A | Select all files and folders |
| Num + / Num - | Select / deselect files and folders by wildcard, such as *.txt |
| Num * | Invert file selection |
| Alt+F7 | Find files by name, UTF-8 text, byte range or date. Optionally include folders for name and date searches. |
| Ctrl+C / Ctrl+X / Ctrl+V | Copy, cut or paste files and folders in the active pane |
| F1 | Show keyboard shortcuts |
| Ctrl+F3 / Ctrl+F4 | Sort files by name / extension. Press the same shortcut again to reverse. |
| F4 | Open the selected file in the editor |
| Shift+F4 | Create or edit a named file in the active folder |
| F5 | Copy files or folders to an editable destination. A bare name makes a copy in the active folder. |
| Shift+F5 | Duplicate one file or folder in the same directory. Type a new name. The file extension stays in place. |
| Ctrl+F5 / Ctrl+F6 | Sort by Date Modified (newest first) / Size (largest first). Clicking the column header works the same way. Repeat to reverse. |
| F6 | Move selected files and folders to the opposite pane |
| Shift+F6 | Rename in place across the Name and Ext columns when the cursor is on the target. In a regular folder, if the single marked item is elsewhere, Move opens with its name ready to edit. Enter saves and Escape cancels. The cursor follows the renamed item in sort order and stays on the same screen row when possible. |
| F7 | Create a folder in the active pane and put the cursor on it |
| F8 / Delete | Move selected items to the trash after confirmation. Delete applies in the file list. |
| Shift+Delete | Permanently delete selected items after confirmation |
| F9 | Open Git Bash, or Command Prompt when Git Bash is unavailable |
| Ctrl+Enter | Insert the current file or folder name at the command caret, including the extension and quoting names with spaces |
| Ctrl+N | Copy selected full paths to the clipboard |
| Ctrl+Q | Toggle Quick View in the opposite pane |
| Ctrl+Left / Ctrl+Right | Open the opposite pane's current or highlighted folder on the left / right while keeping the current pane active. On `..`, open the same folder in both panes. |
| Ctrl+U | Swap the two pane folders |
| Alt+Left / Alt+Right | Go back or forward in the active pane's folder history |

Use **Options → Settings** to choose programs for F4 and F9. On Windows, leave the editor blank to prefer Notepad++. VovaCommander checks Program Files, Program Files (x86) and `PATH` in order. If it cannot find or start Notepad++, it uses the default app for `.txt` files. On Linux, it prefers Sublime Text (`subl` on PATH) when installed and otherwise uses the file’s default application. An empty terminal field keeps automatic terminal detection.

## Build on Linux

Run this build on Linux only. Use the Qt 6.10.3 desktop kit, a C++17 compiler, CMake 3.22+, Ninja, pkg-config and the GIO development files (`libglib2.0-dev` on Ubuntu). Adjust the Qt path for your installation. It produces a Linux application; use the Windows instructions on a Windows host for a Windows build.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$HOME/Qt/6.10.3/gcc_64"
cmake --build build
./install/VovaCommander
```

The default Release build recreates the repository's `install/` directory. Keep personal files outside it. Copy the entire directory with `cp -a` to preserve symbolic links and executable permissions. Run `VovaCommander` at the top of the copy. The package includes Qt libraries and plugins. The destination needs a compatible Linux system with the same architecture, system runtime and desktop libraries. Connecting to network shares needs GVfs with its SMB and FUSE support (`gvfs-backends` and `gvfs-fuse` on Ubuntu).

### Ubuntu application launcher and dock icon

After extracting the portable ZIP or copying the install directory to its final location, open a terminal in that directory and run:

```sh
./install-desktop.sh
```

The script registers VovaCommander in your user account's applications menu and installs its icon. No sudo is needed. Launch it from **Show Apps** and pin it to the dock if desired. Running the script again from a new release folder updates the same launcher, so an existing dock favorite can point to the new version. If you move the folder, run the script again from its new location. You can still launch the executable directly.

To remove the launcher and icon, delete `VovaCommander.desktop` from `~/.local/share/applications/` and `vovacommander.png` from `~/.local/share/icons/hicolor/256x256/apps/`. If you set `XDG_DATA_HOME`, the script uses that directory in place of `~/.local/share`.

## Build on Windows

Run this build on Windows only. It produces the Windows x64 application; use the Linux instructions on a Linux host for a Linux build.

CMake downloads and verifies the [miniz 3.1.2 release](https://github.com/richgel999/miniz/releases/tag/3.1.2) on first configuration. For an offline build, extract the release ZIP and pass `-DFETCHCONTENT_SOURCE_DIR_MINIZ=<absolute path to the folder containing miniz.c>`. The MIT-licensed reader links statically into the app and tests. No separate ZIP utility or .NET runtime is required.

Install Qt 6.10.3 for MSVC 2022 64-bit, the Visual Studio **Desktop development with C++** workload with an x64 MSVC toolset, CMake 3.22 or newer, and Ninja. Run these commands from an **x64 Native Tools Command Prompt**. Change the Qt path if your kit is installed elsewhere. [Qt command-line build guide](https://doc.qt.io/qt-6.10/cmake-build-on-cmdline.html)

```bat
set "QT_DIR=C:\Qt\6.10.3\msvc2022_64"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="%QT_DIR%"
cmake --build build
install\VovaCommander.exe
```

The Release build clears the repository's `install` folder and runs CMake install. Copy the entire folder to another Windows x64 computer and run `VovaCommander.exe` inside it. It contains the Qt libraries, plugins, and MSVC runtime DLLs needed by the app. Close any running copy from `install` before rebuilding.

The build uses precompiled Qt headers. With Ninja, CMake uses [ccache](https://ccache.dev/download) when it is on `PATH` or in `build/tools/ccache`. MSVC caching is configured for precompiled headers and uses embedded debug information on CMake 3.25 and later. The build works without ccache. Pass `-DVOVACOMMANDER_USE_CCACHE=OFF` to disable its automatic detection.

## Windows tests

Use the **x64 Native Tools Command Prompt** from the Windows build steps, in the repository root. Close the portable app before rebuilding. Keep the desktop unlocked and let the tests control focus. Run one suite at a time without typing or clicking in other windows.

During development, run only the affected cases. For example, after setting up the build and test environment below and entering `build`, run `start "" /wait CommanderTests.exe deleteShortcut -o qt-tests.txt,txt`. Check the exit code and log. Reserve the full Qt Test and CTest runs below for release preparation.

```bat
set "PATH=%QT_DIR%\bin;%PATH%"
cmake -S . -B build -DVOVACOMMANDER_TESTS=ON
cmake --build build
set "QT_SCALE_FACTOR=0.8"
set "QTEST_KEYEVENT_DELAY=25"
cd build
start "" /wait CommanderTests.exe -o qt-tests.txt,txt
echo Qt Test exit code %ERRORLEVEL%
type qt-tests.txt
cd ..
ctest --test-dir build --output-on-failure --no-tests=error
echo CTest exit code %ERRORLEVEL%
```

Both exit codes must be zero. The first run writes per-test results because CTest can omit Qt assertions on Windows. The second run checks CTest registration and timeout handling. The hosted Windows release workflow uses a scale factor of 0.6 so the 1600-pixel attribute test fits a 1024-pixel desktop. Both environments use a 25 ms key delay to let focus changes complete. Close this prompt after testing so those settings stay out of normal app launches.

If a run fails, save `build\qt-tests.txt` and `build\Testing\Temporary\LastTest.log` from their respective runs before repeating them. From `build` in the same prompt, isolate a case with `start "" /wait CommanderTests.exe deleteShortcut -o deleteShortcut.txt,txt`, substituting the failing test name. Check the exit code and log, then rerun the affected tests during development or the full suite before a release. Record any failure that only occurs intermittently.

### Portable startup check

In a fresh **Command Prompt** at the repository root, run the following commands. The system-only PATH checks that the portable folder supplies its own Qt runtime.

```bat
set "PATH=%SystemRoot%\System32;%SystemRoot%"
cd install
start "" /wait VovaCommander.exe
echo Application exit code %ERRORLEVEL%
```

Wait for the visible main window, verify the version in its title and close it normally. Expect exit code zero. For automated checks, launch visibly and poll the refreshed process for a nonzero `MainWindowHandle` with a timeout. A hidden window can give a false startup failure.

## Publishing a Windows release

Each requested version increment includes a local release tag. Push commits and tags only when the user explicitly requests a push. Update the version in CMake and the documentation, build, test and commit the changes. Create an annotated tag on that commit matching the CMake version. For example, for version 0.6.3 run `git tag -a v0.6.3 -m "VovaCommander 0.6.3"` and, when explicitly requested, `git push origin main v0.6.3` to push main and the tag together.

If `AGENTS.local.md` restricts pushing on Linux, create the commit and tag locally. The agent provides the exact push command for the user to run.

The [Windows release workflow](https://github.com/VolodymyrZibarov/VovaCommander/actions/workflows/release.yml) builds the tag, runs CTest and checks the extracted ZIP before publishing. To publish an existing tag without moving it, select **Run workflow** on main and enter the tag. An alternative for SSH users is a standalone `Publish-tag: v0.6.3` line in the commit message pushed to main. Both paths build the tagged source with the workflow's packaging scripts. Published releases are never overwritten.

To check packaging locally after building with `VOVACOMMANDER_TESTS=ON`, run `python scripts/package.py v0.6.3` with the matching tag, Python 3.10+ and Windows curl. The script downloads and verifies Qt sources, bundles notices, opens and closes the extracted app, and checks ZIP reading. Find the ZIP, checksums and corresponding Qt source archives in `build/release/`. Update source hashes and notices when changing Qt versions or deployed modules.

## Development

See the [product specification](docs/spec.md) for behavior and acceptance checks and [AGENTS.md](AGENTS.md) for the development workflow.

## License

VovaCommander is distributed under the [MIT License](LICENSE).
