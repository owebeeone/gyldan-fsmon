# gyldan-fsmon: requirements

Status: 22 November 2026. Requirements, with the interface, taken from the
"Filesystem monitor" section of the
[change notifications proposal](../../dev-docs/CHANGE_NOTIFICATIONS_PROPOSAL.md).

## Purpose

gyldan-fsmon tells one consumer when the contents of one directory may have
changed, so it can check sooner than its periodic timer would. It is a hint,
not a record: the consumer always reconciles by reading the directory.

## Where it sits

- **Uses:** [gyldan-files](../../gyldan-files/dev-docs/REQUIREMENTS.md) for
  `FolderPath`, `PhysicalFile` and the error types; the standard library;
  native OS APIs. Tests use gyldan-testing and GoogleTest.
- **Used by:** the Shared change monitor (planned).
- **Rules for the code:**
  [C++ coding standards](../../dev-docs/CPP_CODING_STANDARDS.md) and the
  [environments and layout standard](../../dev-docs/CPP_ENVIRONMENTS_AND_REPO_LAYOUT_STANDARD.md).

Change notification is not durable I/O, so it stays out of gyldan-files.
Fsmon is the second member that may contain native OS calls and platform
selection.

## Requirements

- **FSMON-1.** A move-only `gyldan::fsmon::DirectoryWatch` watches one
  directory. `open(FolderPath)` returns it armed: a change made after `open`
  returns is reported.
- **FSMON-2.** One consumer calls `wait_until(steady_clock::time_point)`, which
  returns `activity`, `rescan`, `watch_lost`, `timeout` or `stopped`.
- **FSMON-3.** `activity` reports that an entry of the directory may have been
  created, removed, renamed or written. Reports may be coalesced or spurious.
- **FSMON-4.** `rescan` reports that the directory is still usable and the
  event history is incomplete (overflow, coalescing, dropped events).
- **FSMON-5.** `watch_lost` reports that the watch must be rearmed against a
  verified directory: the directory was deleted, moved, replaced or unmounted.
- **FSMON-6.** `request_stop()` is safe concurrently with a wait, idempotent,
  and wakes a blocked wait, which returns `stopped`.
- **FSMON-7.** Teardown drains pending I/O or callbacks before freeing the
  resources they reference.
- **FSMON-8.** Fsmon reports activity only. It never interprets file names,
  contents or database identities.
- **FSMON-9.** Other failures carry the native error through the gyldan-files
  error types.
- **FSMON-10.** Windows uses overlapped `ReadDirectoryChangesW` on a dedicated
  directory handle with file-name, size and last-write filters. A zero-byte
  completion or `ERROR_NOTIFY_ENUM_DIR` is `rescan`. Teardown uses
  `CancelIoEx` and drains the completion before releasing the buffer and
  `OVERLAPPED`.
- **FSMON-11.** Linux uses inotify with `IN_MODIFY` and create, delete and
  move events. `IN_Q_OVERFLOW` is `rescan`. `IN_DELETE_SELF`, `IN_MOVE_SELF`,
  `IN_IGNORED` and unmount are `watch_lost`. A wait waits on the inotify
  descriptor and a stop descriptor.
- **FSMON-12.** macOS uses FSEvents with `WatchRoot` on a serial dispatch
  queue. A dropped or coalesced batch is `rescan`, a changed root is
  `watch_lost`, and callback state stays alive through stream teardown.
- **FSMON-13.** Each backend is qualified against plain directories on its
  platform: overflow, directory replacement, unrelated writes, stop during a
  blocked wait, repeated open and close, and inherited watch disposal.

## Interface

Namespace `gyldan::fsmon`, header `gyldan/fsmon/directory_watch.h`.

```cpp
enum class WaitResult { activity, rescan, watch_lost, timeout, stopped };

class DirectoryWatch {
  public:
    using clock = std::chrono::steady_clock;
    static DirectoryWatch open(const files::FolderPath &folder);
    DirectoryWatch(DirectoryWatch &&) noexcept;
    DirectoryWatch &operator=(DirectoryWatch &&) noexcept;
    ~DirectoryWatch();
    WaitResult wait_until(clock::time_point deadline);
    void request_stop() noexcept;
    const files::FolderPath &folder() const noexcept;
    files::PhysicalFile identity() const noexcept;
};

files::PhysicalFile directory_identity(const files::FolderPath &folder);

enum class WatchUseFault { concurrent_wait, inherited };   // errors.h
using InvalidWatchUse = files::Refused<WatchUseFault>;
```

| Failure | Type |
| --- | --- |
| The folder does not exist | `files::NotFound` (folder subject) |
| Any other native failure to arm, including a path that is not a directory | `files::IoError`, `IoFault::open_folder` |
| A native failure while waiting | `files::IoError`, `IoFault::list` |
| A second concurrent `wait_until` | `InvalidWatchUse`, `concurrent_wait` |
| `wait_until` in a process that inherited the watch through fork | `InvalidWatchUse`, `inherited` |

## Not in scope

Network and user-space filesystems (NFS, SMB, FUSE) may not deliver
notifications for writes from other hosts; the caller's periodic check covers
them. Watching a tree, reporting which entry changed, and any durable record
of changes are out of scope.
