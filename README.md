# gyldan-fsmon

One type, `gyldan::fsmon::DirectoryWatch`: a wakeup hint when something in one
directory may have changed, from the native change-notification API on
Windows, Linux and macOS. It reports activity only; it never reads names or
contents, and the caller reconciles by reading the directory itself. See
[the requirements](dev-docs/REQUIREMENTS.md), [the design](dev-docs/DESIGN.md)
and [the validation record](dev-docs/VALIDATION.md). The specification is the
"Filesystem monitor" section of the workspace
[change notifications proposal](../dev-docs/CHANGE_NOTIFICATIONS_PROPOSAL.md).

```cpp
#include <gyldan/fsmon/directory_watch.h>

using gyldan::fsmon::DirectoryWatch;
using gyldan::fsmon::WaitResult;

const auto folder = gyldan::files::FolderPath::from_native(".gyldan");
auto watch = DirectoryWatch::open(folder);       // armed when it returns

for (;;) {
    const auto deadline = DirectoryWatch::clock::now() + std::chrono::seconds(1);
    switch (watch.wait_until(deadline)) {
    case WaitResult::activity:   // something in the directory changed
    case WaitResult::rescan:     // notifications were lost; still watching
    case WaitResult::timeout:    // periodic check
        reconcile();
        break;
    case WaitResult::watch_lost: // the directory went away or was replaced
        watch = DirectoryWatch::open(verified_folder());
        break;
    case WaitResult::stopped:    // request_stop() from another thread
        return;
    }
}
```

| Call | Result |
| --- | --- |
| `DirectoryWatch::open(folder)` | An armed watch on one directory, not its subdirectories. Throws `files::NotFound`, or `files::IoError` with `IoFault::open_folder`. |
| `wait_until(steady_clock::time_point)` | `activity`, `rescan`, `watch_lost`, `timeout` or `stopped`. One consumer at a time. |
| `request_stop()` | Wakes a blocked wait. Any thread; idempotent. |
| `identity()` | The `files::PhysicalFile` of the directory the watch was armed on. |
| `directory_identity(folder)` | The identity of the directory now at that path, to verify before rearming. |
| `folder()` | The folder the watch was opened with. |

Reports coalesce: a burst may be one `activity`, and a report may be
spurious. `watch_lost` outranks `rescan`, which outranks `activity`. Stopped
and lost are final. Native failures are `files::IoError`; misuse is
`InvalidWatchUse` (`concurrent_wait`, `inherited`). The move-only watch can be
destroyed while its consumer is blocked: destruction stops the wait, waits for
it to return, then drains native I/O or callbacks before freeing them.

Platform differences a caller sees:

| | Windows | Linux | macOS |
| --- | --- | --- | --- |
| Backend | Overlapped `ReadDirectoryChangesW` | `inotify` | FSEvents with `WatchRoot` |
| Write through a handle that stays open | Reported once synced; an unsynced write may wait for the handle to close | Reported at once | Reported when the handle closes, even if synced |
| Directory renamed or replaced | Found by an identity check at least every 500 ms while waiting | `IN_MOVE_SELF` | `RootChanged` |
| Changes in subdirectories | Not reported | Not reported | May be reported (FSEvents is recursive) |

A periodic check remains necessary everywhere, as the proposal requires.
On macOS, a forked child cannot arm a watch until it execs.
`DirectoryWatch::open` reports `IoFault::open_folder` with `ENOTSUP`.

## Layout

| Path | What it holds |
| --- | --- |
| `include/gyldan/fsmon/directory_watch.h` | The public type. Include this. |
| `include/gyldan/fsmon/errors.h` | `WatchUseFault` and `InvalidWatchUse`. |
| `src/` | The portable part of the watch, the report accumulator and the native boundary. Not an interface. |
| `platform/windows`, `platform/linux`, `platform/macos` | One backend each, with its event mapping in a header tests can use. |
| `platform/posix` | Helpers the Linux and macOS backends share. |
| `tests/` | GoogleTest suites, per-platform suites selected by CMake, and the source, header and consumer checks. |
| `tests/consumer/` | A minimal consumer built against the installed package and through `add_subdirectory`. |

The build selects the backend in CMake. No source has a preprocessor
conditional, which `SourceRules` checks for `include/` and `tests/` and
`SourceRules.Native` checks for `src/` and every backend, including the ones a
build does not compile.

## Build and test

CMake 3.25 or later and a C++23 compiler. Dependencies are `gyldan-files`
(and through it `gyldan-base` and `gyldan-log`), found as installed packages or
as siblings under `GYLDAN_DEPENDENCY_ROOT` (default: the parent directory).
Tests also use `gyldan-testing` and GoogleTest.

```sh
cmake --workflow --preset debug
cmake --workflow --preset release
cmake --workflow --preset sanitize      # Linux and macOS: Debug with ASan and UBSan
```

The presets turn on `GYLDAN_TESTING_FETCH_GOOGLETEST`, which downloads the
pinned GoogleTest v1.17.0 on first configure. To build offline, point CMake at
an existing copy:

```sh
cmake --preset debug -DFETCHCONTENT_SOURCE_DIR_GOOGLETEST=/path/to/googletest-src \
      -DFETCHCONTENT_FULLY_DISCONNECTED=ON
```

Build directories are `build/<preset>-<host system>`. On WSL, keep the build
directory and the test's temporary directories on the Linux filesystem:
inotify does not see changes made through a Windows drive. The tests use the
system temporary directory, `/tmp` by default.

## Use from another CMake project

```cmake
find_package(gyldan-fsmon 0.1 CONFIG REQUIRED)    # or add_subdirectory(gyldan-fsmon)
target_link_libraries(your_target PRIVATE gyldan::fsmon)
```

`gyldan::fsmon` is a static library. On macOS it links the CoreServices
framework.
