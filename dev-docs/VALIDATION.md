# gyldan-fsmon validation

## First build, 22 November 2026

Debug and Release passed on all three platforms, and the sanitize preset
(AddressSanitizer and UndefinedBehaviorSanitizer) passed on Linux and macOS.
Each run includes the GoogleTest suite, `SourceRules`, `SourceRules.Native`,
`Consumer.subdirectory` and `Consumer.package`. GoogleTest v1.17.0 came from an
existing local copy through `FETCHCONTENT_SOURCE_DIR_GOOGLETEST` with
`FETCHCONTENT_FULLY_DISCONNECTED=ON`; nothing was downloaded.

| Host | OS, architecture | Compiler | CMake | Presets | Checks |
| --- | --- | --- | --- | --- | --- |
| Windows | Windows 11 build 26200, x86-64, NTFS temp | MSVC 19.44.35228 (VS 2022 Build Tools) | 3.31.6 | debug, release | 38 of 38 each |
| WSL | Ubuntu 26.04, x86-64, tmpfs `/tmp` | GCC 15.2.0 | 4.2.3 | debug, release, sanitize | 38 of 38 each |
| `zt-macbook` | macOS 26.6.2, arm64, APFS | Apple clang 21.0.0 (CLT 27) | 4.3.3 | debug, release, sanitize | 35 of 35 each |

The debug suites also passed five repetitions with eight tests in parallel on
each host (`ctest -j 8 --repeat until-fail:5`, consumer and source checks
excluded).

WSL built from the Windows checkout through `/mnt/e` into a build directory
on the Linux filesystem, and the tests' temporary directories were in `/tmp`.
The Mac built a copy of this repository outside its workspace against the
workspace's own gyldan-files, gyldan-base, gyldan-log and gyldan-testing
through `GYLDAN_DEPENDENCY_ROOT`.

## What the tests cover

| Behavior | Windows | Linux | macOS |
| --- | --- | --- | --- |
| Create, rename and delete inside the directory report activity | yes | yes | yes |
| Synced appends through a long-lived gyldan-files handle report activity | yes | yes | reported on close |
| Unsynced writes through a long-lived handle report activity | not reported (platform limit) | yes | not reported (platform limit) |
| Changes in a sibling directory are quiet | yes | yes | yes |
| Timeout, past deadline, pending report returned without blocking | yes | yes | yes |
| Stop from another thread wakes a blocked wait; stop is idempotent and concurrent | yes | yes | yes |
| A second concurrent wait is refused | yes | yes | yes |
| 200 opens and closes; destruction with unread changes and pending I/O | yes | yes | yes |
| Destruction while a wait is blocked | yes | yes | yes |
| Moves; a watch opened on a thread that then exits | yes | yes | yes |
| Directory deleted, renamed, replaced: watch_lost, final, rearm works | yes | yes | yes |
| Missing folder and non-directory errors; identity | yes | yes | yes |
| Overflow provoked for real: rescan | yes (64 KiB buffer) | yes (`max_queued_events`) | mapping only |
| Native event mapping | yes | yes | yes |
| A forked child disposes of an inherited watch; the parent's keeps working | n/a | yes | yes |

FSEvents drops or coalesces events only under conditions a test cannot cause
on demand, so macOS `rescan` is checked through the flag mapping, not
provoked. Unmount was not exercised on any platform; it is covered by the
mapping tests.

Not yet done: hosted CI, `zt-rpi`, Clang on WSL, network and user-space
filesystems, ReFS, notification latency and idle probe cost.
