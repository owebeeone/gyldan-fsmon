// Windows backend: one overlapped ReadDirectoryChangesW request kept
// outstanding on a dedicated directory handle, waited on with a stop event.
#include <windows.h>
#include "completion.h"
#include "native_watch.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>

namespace gyldan::fsmon::detail {
namespace {
constexpr DWORD shares = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

// The largest buffer a network share accepts. The system keeps a change
// buffer of this size for the handle between requests.
constexpr DWORD buffer_bytes = 64 * 1024;

// ReadDirectoryChangesW reports changes inside the directory, not a rename or
// replacement of the directory itself, so a wait also checks the directory's
// identity by path at least this often.
constexpr auto identity_probe = std::chrono::milliseconds(500);

[[noreturn]] void fail(files::IoFault fault, const std::filesystem::path &path, DWORD code) {
    throw files::IoError(fault, std::error_code(static_cast<int>(code), std::system_category()),
                         files::IoSubject::folder(path));
}

class Handle {
  public:
    Handle() noexcept = default;

    explicit Handle(HANDLE value) noexcept : value_(value) {}

    Handle(Handle &&other) noexcept : value_(other.value_) {
        other.value_ = INVALID_HANDLE_VALUE;
    }

    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;

    ~Handle() {
        if (is_open()) {
            ::CloseHandle(value_);
        }
    }

    Handle &operator=(Handle &&other) noexcept {
        std::swap(value_, other.value_);
        return *this;
    }

    bool is_open() const noexcept {
        return value_ != INVALID_HANDLE_VALUE && value_ != nullptr;
    }

    HANDLE get() const noexcept {
        return value_;
    }

  private:
    HANDLE value_ = INVALID_HANDLE_VALUE;
};

std::filesystem::path extended_path(const std::filesystem::path &path) {
    std::error_code error;
    auto absolute = std::filesystem::absolute(path, error);
    if (error) {
        throw files::IoError(files::IoFault::open_folder, error, files::IoSubject::folder(path));
    }
    auto text = absolute.lexically_normal().make_preferred().native();
    if (text.starts_with(L"\\\\?\\") || text.starts_with(L"\\\\.\\")) {
        return std::filesystem::path(text);
    }
    if (text.starts_with(L"\\\\")) {
        return std::filesystem::path(L"\\\\?\\UNC\\" + text.substr(2));
    }
    return std::filesystem::path(L"\\\\?\\" + text);
}

// The same encoding gyldan-files gives a PhysicalFile on Windows.
std::optional<files::PhysicalFile> identity_of(HANDLE handle) {
    FILE_ID_INFO info{};
    if (!::GetFileInformationByHandleEx(handle, FileIdInfo, &info, sizeof(info))) {
        return std::nullopt;
    }
    std::array<std::uint64_t, 4> words{2, info.VolumeSerialNumber, 0, 0};
    std::memcpy(&words[2], info.FileId.Identifier, sizeof(info.FileId.Identifier));
    return files::detail::IdentityAccess::physical(words);
}

bool is_directory(HANDLE handle) {
    FILE_ATTRIBUTE_TAG_INFO attributes{};
    if (!::GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &attributes,
                                        sizeof(attributes))) {
        return false;
    }
    return (attributes.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) == FILE_ATTRIBUTE_DIRECTORY;
}

// Opens the directory at `path`, refusing anything else. `shown` is the path
// the caller gave, used in errors.
Handle open_directory(const std::filesystem::path &path, const std::filesystem::path &shown,
                      DWORD access, DWORD flags) {
    Handle handle(
        ::CreateFileW(path.c_str(), access, shares, nullptr, OPEN_EXISTING, flags, nullptr));
    if (!handle.is_open()) {
        const auto code = ::GetLastError();
        if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND) {
            throw files::NotFound(files::IoSubject::folder(shown));
        }
        fail(files::IoFault::open_folder, shown, code);
    }
    if (!is_directory(handle.get())) {
        fail(files::IoFault::open_folder, shown, ERROR_DIRECTORY);
    }
    return handle;
}

files::PhysicalFile identify_open(HANDLE handle, const std::filesystem::path &shown) {
    auto identity = identity_of(handle);
    if (!identity) {
        fail(files::IoFault::open_folder, shown, ::GetLastError());
    }
    return *identity;
}

Handle make_event(const std::filesystem::path &shown) {
    Handle event(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!event.is_open()) {
        fail(files::IoFault::open_folder, shown, ::GetLastError());
    }
    return event;
}

enum class Issue { issued, directory_gone, failed };
} // namespace

struct NativeWatch {
    std::filesystem::path shown;
    std::filesystem::path path;
    files::PhysicalFile identity;
    // Declared before the handles so it is released after them; teardown
    // drains the request before either goes.
    std::unique_ptr<DWORD[]> buffer;
    OVERLAPPED overlapped{};
    Handle directory;
    Handle io_event;
    Handle stop_event;
    bool in_flight = false;
    std::atomic<bool> stopping{false};
    Pending pending;
};

namespace {
Issue issue(NativeWatch &watch, DWORD &error) {
    ::ResetEvent(watch.io_event.get());
    watch.overlapped = OVERLAPPED{};
    watch.overlapped.hEvent = watch.io_event.get();
    if (::ReadDirectoryChangesW(watch.directory.get(), watch.buffer.get(), buffer_bytes, FALSE,
                                notify_filter, nullptr, &watch.overlapped, nullptr)) {
        watch.in_flight = true;
        return Issue::issued;
    }
    error = ::GetLastError();
    return directory_gone(error) ? Issue::directory_gone : Issue::failed;
}

void reissue(NativeWatch &watch) {
    DWORD error = ERROR_SUCCESS;
    switch (issue(watch, error)) {
    case Issue::issued:
        return;
    case Issue::directory_gone:
        watch.pending.note(Observation::watch_lost);
        return;
    case Issue::failed:
        fail(files::IoFault::list, watch.shown, error);
    }
}

void complete(NativeWatch &watch) {
    DWORD bytes = 0;
    const BOOL done =
        ::GetOverlappedResult(watch.directory.get(), &watch.overlapped, &bytes, FALSE);
    const DWORD error = done ? ERROR_SUCCESS : ::GetLastError();
    if (!done && error == ERROR_IO_INCOMPLETE) {
        return;
    }
    watch.in_flight = false;
    const auto status = done ? CompletionStatus::succeeded : CompletionStatus::failed;
    switch (classify_completion(status, bytes, error)) {
    case CompletionKind::activity:
        watch.pending.note(Observation::activity);
        break;
    case CompletionKind::rescan:
        watch.pending.note(Observation::rescan);
        break;
    case CompletionKind::watch_lost:
        watch.pending.note(Observation::watch_lost);
        return;
    case CompletionKind::failed:
        fail(files::IoFault::list, watch.shown, error);
    }
    reissue(watch);
}

// Notes watch_lost when the path no longer names the armed directory.
void verify(NativeWatch &watch) {
    if (watch.pending.is_lost()) {
        return;
    }
    Handle handle(::CreateFileW(watch.path.c_str(), FILE_READ_ATTRIBUTES, shares, nullptr,
                                OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    if (!handle.is_open()) {
        const auto code = ::GetLastError();
        if (directory_gone(code)) {
            watch.pending.note(Observation::watch_lost);
            return;
        }
        fail(files::IoFault::list, watch.shown, code);
    }
    const auto identity = identity_of(handle.get());
    if (!identity) {
        fail(files::IoFault::list, watch.shown, ::GetLastError());
    }
    if (*identity != watch.identity) {
        watch.pending.note(Observation::watch_lost);
    }
}

DWORD slice(std::chrono::steady_clock::time_point now,
            std::chrono::steady_clock::time_point deadline) {
    if (now >= deadline) {
        return DWORD{};
    }
    const auto remaining =
        std::min<std::chrono::steady_clock::duration>(deadline - now, identity_probe);
    return static_cast<DWORD>(std::chrono::ceil<std::chrono::milliseconds>(remaining).count());
}
} // namespace

void NativeRelease::operator()(NativeWatch *watch) const noexcept {
    if (watch->in_flight) {
        // Cancel, then wait for the cancelled request to complete, so the
        // system no longer writes to the buffer or the OVERLAPPED.
        ::CancelIoEx(watch->directory.get(), &watch->overlapped);
        DWORD bytes = 0;
        ::GetOverlappedResult(watch->directory.get(), &watch->overlapped, &bytes, TRUE);
        watch->in_flight = false;
    }
    delete watch;
}

NativeWatchPtr arm(const files::FolderPath &folder) {
    NativeWatchPtr watch(new NativeWatch);
    watch->shown = folder.native();
    watch->path = extended_path(folder.native());
    watch->directory =
        open_directory(watch->path, watch->shown, FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES,
                       FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED);
    watch->identity = identify_open(watch->directory.get(), watch->shown);
    watch->io_event = make_event(watch->shown);
    watch->stop_event = make_event(watch->shown);
    watch->buffer = std::make_unique<DWORD[]>(buffer_bytes / sizeof(DWORD));
    DWORD error = ERROR_SUCCESS;
    if (issue(*watch, error) != Issue::issued) {
        fail(files::IoFault::open_folder, watch->shown, error);
    }
    return watch;
}

files::PhysicalFile armed_identity(const NativeWatch &watch) noexcept {
    return watch.identity;
}

Ownership ownership(const NativeWatch &) noexcept {
    return Ownership::armed_here;
}

WaitResult wait(NativeWatch &watch, std::chrono::steady_clock::time_point deadline) {
    const std::array<HANDLE, 2> handles{watch.stop_event.get(), watch.io_event.get()};
    for (;;) {
        if (watch.stopping.load()) {
            return WaitResult::stopped;
        }
        if (const auto report = watch.pending.take()) {
            return *report;
        }
        const auto outcome =
            ::WaitForMultipleObjects(static_cast<DWORD>(handles.size()), handles.data(), FALSE,
                                     slice(std::chrono::steady_clock::now(), deadline));
        if (outcome == WAIT_OBJECT_0) {
            continue;
        }
        if (outcome == WAIT_OBJECT_0 + 1) {
            complete(watch);
            verify(watch);
            continue;
        }
        if (outcome == WAIT_TIMEOUT) {
            verify(watch);
            if (watch.pending.is_empty() && std::chrono::steady_clock::now() >= deadline) {
                return WaitResult::timeout;
            }
            continue;
        }
        fail(files::IoFault::list, watch.shown, ::GetLastError());
    }
}

void stop(NativeWatch &watch) noexcept {
    if (!watch.stopping.exchange(true)) {
        ::SetEvent(watch.stop_event.get());
    }
}

files::PhysicalFile identify(const files::FolderPath &folder) {
    const auto handle = open_directory(extended_path(folder.native()), folder.native(),
                                       FILE_READ_ATTRIBUTES, FILE_FLAG_BACKUP_SEMANTICS);
    return identify_open(handle.get(), folder.native());
}
} // namespace gyldan::fsmon::detail
