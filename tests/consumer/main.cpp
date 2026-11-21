#include <filesystem>
#include <gyldan/fsmon/directory_watch.h>

int main() {
    using gyldan::fsmon::DirectoryWatch;
    const auto folder =
        gyldan::files::FolderPath::from_native(std::filesystem::temp_directory_path());
    auto watch = DirectoryWatch::open(folder);
    if (watch.identity() != gyldan::fsmon::directory_identity(folder)) {
        return 1;
    }
    watch.request_stop();
    return watch.wait_until(DirectoryWatch::clock::now()) == gyldan::fsmon::WaitResult::stopped ? 0
                                                                                                : 1;
}
