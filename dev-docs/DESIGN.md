# gyldan-fsmon design

Status: 22 November 2026. Implementation design for
[REQUIREMENTS.md](REQUIREMENTS.md). The choices below fill the room the
specification leaves.

## Structure

`DirectoryWatch` holds a `WatchState` on the heap: a wait guard and the native
watch. The portable part, in `src/directory_watch.cpp`, owns the
single-consumer guard, teardown order and moved-from behavior. It calls the
backend through the private boundary in `src/native_watch.h`: `arm`, `wait`,
`stop`, `ownership`, `identify` and a releasing deleter. CMake compiles exactly
one of `platform/{windows,linux,macos}/directory_watch.cpp`; Linux and macOS
share `platform/posix/support.h`. There is no preprocessor conditional, as in
gyldan-files.

Each backend reduces native events to `Observation` values (`activity`,
`rescan`, `watch_lost`), accumulated in `Pending` (`src/pending.h`). The
strongest wins and a returned report is cleared, except `watch_lost`, which is
final because the native watch cannot recover. Stop is checked before pending
reports, so `stopped` is also final. The mapping from native events to
observations is in a small header per backend (`completion.h`,
`event_mask.h`, `event_flags.h`) so tests check it directly.

## Concurrency and teardown

- The wait guard is a mutex held for the whole of `wait_until`. A second
  concurrent wait fails `try_lock` and is refused with `concurrent_wait`.
- Destruction calls `stop`, then takes the wait guard, which waits for a
  blocked `wait_until` on another thread to return, then releases the native
  watch. The specification allows destroying the watch while it is in use only
  in this form; starting a wait concurrently with destruction or a move is
  not allowed.
- A moved-from watch returns `stopped` and ignores `request_stop`.
- In a process that inherited the watch through fork, `wait_until` is refused
  (`inherited`), `request_stop` does nothing (on Linux the eventfd is shared
  and would wake the parent), and destruction disposes of the copy without
  touching the wait guard, which a parent thread may have held at fork. Linux
  closes its inherited descriptors; macOS abandons the copy, because FSEvents
  and dispatch cannot be used in a forked child. All native descriptors are
  close-on-exec, and Windows handles are not inheritable.

## Windows

- The directory is opened with `FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES`,
  all share modes and `FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED`, by
  its extended-length path. One `ReadDirectoryChangesW` request, with a 64 KiB
  buffer and the file-name, size and last-write filter, is kept outstanding
  from `open` onwards. The system buffers changes between requests in a buffer
  of the same size.
- A wait is `WaitForMultipleObjects` on a stop event and the request's event.
  Records returned are `activity`. Zero bytes or `ERROR_NOTIFY_ENUM_DIR` is
  `rescan`. Errors that mean the directory or its volume or share is gone
  (`ERROR_ACCESS_DENIED`, `ERROR_DELETE_PENDING`, not found, `ERROR_NETNAME_DELETED`,
  not ready, device gone) are `watch_lost`. Any other error is an `IoError`.
  The records are never parsed.
- Windows cancels a thread's I/O when the thread exits. A request issued in
  `open` on a thread that then exits completes with `ERROR_OPERATION_ABORTED`;
  the wait reissues it and reports `rescan`, because changes in between may be
  missing.
- `ReadDirectoryChangesW` reports changes inside the directory, not a rename
  or replacement of the directory itself. While waiting, the backend therefore
  opens the path at least every 500 ms, and after every completion, and
  compares its identity with the armed one; a mismatch or a missing directory
  is `watch_lost`. This is the one place the backend polls. It costs one
  `CreateFileW` and one `GetFileInformationByHandleEx` per check.
- Teardown calls `CancelIoEx` for the outstanding request and waits for it
  with `GetOverlappedResult(..., TRUE)` before closing the handles and freeing
  the buffer and `OVERLAPPED`.
- Windows defers size and last-write notifications for a file that stays open
  until its metadata is flushed. A synced append is reported at once; an
  unsynced write may not be reported until the handle closes.

## Linux

- `inotify_init1(IN_NONBLOCK | IN_CLOEXEC)` and an eventfd
  (`EFD_NONBLOCK | EFD_CLOEXEC`) for stop. The watch mask is `IN_MODIFY`,
  `IN_CREATE`, `IN_DELETE`, `IN_MOVED_FROM`, `IN_MOVED_TO`, `IN_DELETE_SELF`,
  `IN_MOVE_SELF` and `IN_ONLYDIR`; `IN_IGNORED`, `IN_UNMOUNT` and
  `IN_Q_OVERFLOW` always arrive.
- A wait drains the queue without blocking, returns any pending report, and
  otherwise polls the inotify descriptor and the eventfd until the deadline.
  Draining before blocking means a report already queued never waits.
- `IN_Q_OVERFLOW` is `rescan`. `IN_DELETE_SELF`, `IN_MOVE_SELF`, `IN_IGNORED`
  and `IN_UNMOUNT` are `watch_lost`. Everything else is `activity`.
- inotify resolves the path again in `inotify_add_watch`. The backend
  identifies the directory before and after adding the watch; if they differ,
  the watch is reported lost on the first wait.

## macOS

- An FSEvents stream on the canonical path, `kFSEventStreamEventIdSinceNow`,
  50 ms latency, `WatchRoot | NoDefer`, on a private serial dispatch queue. The
  callback notes observations in state shared with the consumer and signals a
  condition variable; a wait is `condition_variable::wait_until`.
- `RootChanged` and `Unmount` are `watch_lost`. `MustScanSubDirs`,
  `UserDropped` and `KernelDropped` are `rescan`. Everything else is
  `activity`.
- The stream's context info is a heap-allocated `shared_ptr` to the shared
  state, freed by the context's release callback when FSEvents deallocates the
  stream. Teardown stops and invalidates the stream, drains the queue with
  `dispatch_sync_f`, then releases the stream and the queue.
- FSEvents is recursive, so changes in subdirectories may be reported as
  `activity`. They are hints, and filtering by path would mean interpreting
  names.
- The kernel posts a content change to FSEvents when a written file is
  closed, not when it is written or synced (also with
  `kFSEventStreamCreateFlagFileEvents`, which was tried). Appends through a
  handle that stays open, as a journal writer's does, are reported only when
  the handle closes, so on macOS the periodic check finds them.

## Use of gyldan-files types

| Need | gyldan-files type | Fit |
| --- | --- | --- |
| The folder to watch | `FolderPath` | Fits. |
| Directory identity | `PhysicalFile` | The value type fits, but Files has no way to obtain a folder's identity, and a `PhysicalFile` can be made only through `files::detail::IdentityAccess`. Fsmon uses that detail and reproduces Files' encoding (POSIX: tag 1, `st_dev`, `st_ino`; Windows: tag 2, volume serial number, 128-bit file ID), so its identities compare equal with Files' for the same object. A folder-identity call in Files would remove the duplication. |
| A missing folder | `NotFound` with `IoSubject::folder` | Fits. |
| Native failures | `IoError` with an `IoFault` and `std::error_code` | The error type fits, but `IoFault` has no watch value. Arming uses `open_folder` and waiting uses `list`, the nearest existing faults. |
| Misuse | `Refused<Reason>` | Fits, with fsmon's own `WatchUseFault`. |

## Open points

- The Mapped README still names gyldan-files as the only member with native
  OS calls and platform selection; the proposal asks for that rule to be
  updated. That change belongs to gyldan-mapped and was not made here.
- Shared does not link `gyldan::fsmon` yet.
- Notification latency and idle probe cost have not been measured.
