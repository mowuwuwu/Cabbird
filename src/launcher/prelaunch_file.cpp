#include "prelaunch_file.hpp"

#include <Windows.h>

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

namespace cabbird::launcher::prelaunch {
namespace {

constexpr std::wstring_view kDataDir{L"AzurPromilia_Data"};
constexpr std::wstring_view kBootFile{L"boot.config"};
constexpr DWORD kMaxBootBytes = 4096;

struct CloseWinHandle {
    void operator()(HANDLE handle) const noexcept { CloseHandle(handle); }
};
using UniqueHandle = std::unique_ptr<void, CloseWinHandle>;

bool IsDriveRoot(const std::wstring_view name) {
    return name.size() == 2 && name[1] == L':' &&
        ((name[0] >= L'A' && name[0] <= L'Z') || (name[0] >= L'a' && name[0] <= L'z'));
}

bool IsOrdinaryComponent(const std::wstring_view component) {
    if (component.empty() || component.back() == L'.' || component.back() == L' ' ||
        component.find_first_of(L"<>:\"|?*\\/") != std::wstring_view::npos) {
        return false;
    }
    return std::ranges::none_of(component, [](wchar_t c) { return c < L' '; });
}

Status OpenPath(const std::filesystem::path& path, const bool directory,
    UniqueHandle& handle, BY_HANDLE_FILE_INFORMATION& info) {
    // Attribute-only opens do not establish the share restriction. Request
    // directory-list access to pin the parent, but do not enumerate anything.
    const auto access = directory ? (FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES) : GENERIC_READ;
    const auto opened = CreateFileW(path.c_str(), access,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT | (directory ? FILE_FLAG_BACKUP_SEMANTICS : 0), nullptr);
    if (opened == INVALID_HANDLE_VALUE) {
        const auto error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND
            ? Status::missing_path : Status::unreadable;
    }
    handle.reset(opened);
    if (!GetFileInformationByHandle(handle.get(), &info)) return Status::unreadable;
    if (GetFileType(handle.get()) != FILE_TYPE_DISK ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) != directory ||
        (!directory && info.nNumberOfLinks != 1)) {
        return Status::unsafe_path;
    }
    return Status::ready;
}

std::wstring FinalPath(HANDLE handle) {
    constexpr DWORD flags = FILE_NAME_NORMALIZED | VOLUME_NAME_DOS;
    const auto size = GetFinalPathNameByHandleW(handle, nullptr, 0, flags);
    if (!size) return {};
    std::wstring path(size, L'\0');
    const auto actual = GetFinalPathNameByHandleW(handle, path.data(), size, flags);
    if (!actual || actual >= size) return {};
    path.resize(actual);
    return path;
}

Status ReadBytes(const std::filesystem::path& game_directory,
    std::filesystem::path& target, std::string& bytes) {
    if (game_directory.empty()) return Status::missing_path;
    if (!game_directory.is_absolute() || !IsDriveRoot(game_directory.root_name().native())) {
        return Status::unsafe_path;
    }
    auto dir = std::filesystem::path{game_directory.root_name().native() + L"\\"};
    const auto drive_type = GetDriveTypeW(dir.c_str());
    if (drive_type != DRIVE_FIXED && drive_type != DRIVE_REMOVABLE) return Status::unsafe_path;

    const auto relative = game_directory.relative_path();
    for (const auto& component : relative) {
        if (component.empty()) continue;  // Optional trailing directory separator.
        if (!IsOrdinaryComponent(component.native())) return Status::unsafe_path;
    }

    // Open every component without following links. Keep the chain open without
    // write/delete sharing until the one read ends, so a path cannot be swapped
    // between validating a parent and opening its child.
    auto checked_dir = std::filesystem::path{L"\\\\?\\" + dir.native()};
    std::vector<UniqueHandle> parents;
    BY_HANDLE_FILE_INFORMATION info{};
    auto enter_directory = [&]() {
        UniqueHandle handle;
        const auto status = OpenPath(checked_dir, true, handle, info);
        if (status == Status::ready) parents.push_back(std::move(handle));
        return status;
    };
    if (const auto status = enter_directory(); status != Status::ready) return status;
    for (const auto& component : relative) {
        if (component.empty()) continue;
        checked_dir /= component;
        dir /= component;
        if (const auto status = enter_directory(); status != Status::ready) return status;
    }

    target = dir / kDataDir / kBootFile;
    checked_dir /= kDataDir;
    if (const auto status = enter_directory(); status != Status::ready) return status;
    const auto canonical_dir = FinalPath(parents.back().get());
    if (canonical_dir.empty()) return Status::unreadable;

    UniqueHandle file;
    if (const auto status = OpenPath(checked_dir / kBootFile, false, file, info);
        status != Status::ready) return status;
    const auto canonical_file = FinalPath(file.get());
    if (canonical_file.empty()) return Status::unreadable;
    const auto expected = (std::filesystem::path{canonical_dir} / kBootFile).native();
    if (CompareStringOrdinal(expected.c_str(), -1, canonical_file.c_str(), -1, TRUE) !=
        CSTR_EQUAL) return Status::unsafe_path;

    if (info.nFileSizeHigh || !info.nFileSizeLow || info.nFileSizeLow > kMaxBootBytes) {
        return Status::invalid_structure;
    }
    bytes.resize(info.nFileSizeLow);
    DWORD read = 0;
    if (!ReadFile(file.get(), bytes.data(), info.nFileSizeLow, &read, nullptr) ||
        read != info.nFileSizeLow) return Status::unreadable;
    return Status::ready;
}

}  // namespace

FilePreviews ReadPreviews(const std::string_view client_id,
    const std::filesystem::path& game_directory) {
    FilePreviews result;
    std::string bytes;
    const auto status = client_id != kSupportedClient ? Status::unsupported_client
        : ReadBytes(game_directory, result.target, bytes);
    if (status == Status::ready) {
        result.previews = MakePreviews(client_id, bytes);
    } else {
        for (auto& item : result.previews) item.status = status;
    }
    return result;
}

}  // namespace cabbird::launcher::prelaunch
