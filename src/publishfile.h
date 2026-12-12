#include <string>
#pragma once
// Publish only a closed, private staging file. Never replace a directory entry.
#include <filesystem>
#include <system_error>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__)
#include <cerrno>
#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace ASEPublish {
namespace fs = std::filesystem;
inline std::error_code noReplace(const fs::path& staged, const fs::path& target)
{
#ifdef _WIN32
    if (::MoveFileExW(staged.c_str(), target.c_str(), 0)) return {};
    const auto code = ::GetLastError();
    if (code == ERROR_ALREADY_EXISTS || code == ERROR_FILE_EXISTS)
        return std::make_error_code(std::errc::file_exists);
    return {static_cast<int>(code), std::system_category()};
#else
#if defined(__linux__) && defined(SYS_renameat2)
    if (::syscall(SYS_renameat2, AT_FDCWD, staged.c_str(), AT_FDCWD,
                  target.c_str(), 1u /* RENAME_NOREPLACE */) == 0) return {};
    const int error = errno;
    if (error != ENOSYS && error != EINVAL && error != EOPNOTSUPP)
        return {error, std::generic_category()};
#endif
    // Same filesystem: linking is atomic and refuses even a dangling symlink.
    // The staging directory owner removes its private name afterward.
    std::error_code ec;
    fs::create_hard_link(staged, target, ec);
    return ec;
#endif
}

inline fs::path candidate(const fs::path& requested, unsigned attempt)
{
    if (!attempt) return requested;
    auto name = requested.stem();
    name += "_ASE";
    if (attempt > 1) name += " (" + std::to_string(attempt - 1) + ")";
    name += requested.extension();
    return requested.parent_path() / name;
}

struct Result {
    fs::path path;
    std::error_code error;
};

inline Result publish(const fs::path& staged, const fs::path& requested)
{
    for (unsigned attempt = 0; attempt < 10000; ++attempt) {
        const auto target = candidate(requested, attempt);
        // Pre-check includes directories and dangling symlinks. The OS operation,
        // not this check, guarantees no replacement during a concurrent publish.
        std::error_code statusError;
        const auto status = fs::symlink_status(target, statusError);
        if (fs::exists(status)) continue;
        if (statusError && statusError != std::errc::no_such_file_or_directory)
            return {{}, statusError};
        const auto ec = noReplace(staged, target);
        if (!ec) return {target, {}};
        if (ec != std::errc::file_exists) return {{}, ec};
    }
    return {{}, std::make_error_code(std::errc::file_exists)};
}
}
