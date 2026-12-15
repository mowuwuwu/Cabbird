#pragma once

#include "prelaunch_plan.hpp"

#include <filesystem>

namespace cabbird::launcher::prelaunch {

struct FilePreviews {
    std::array<Preview, kExperiments.size()> previews;
    std::filesystem::path target;
};

// One read of the fixed config path, for initial expansion or explicit recheck.
// Selecting an experiment uses the cached array, never another filesystem read.
[[nodiscard]] FilePreviews ReadPreviews(
    std::string_view client_id, const std::filesystem::path& game_directory);

}  // namespace cabbird::launcher::prelaunch
