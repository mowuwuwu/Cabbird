#pragma once

#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace cabbird::launcher::prelaunch {

enum class Experiment { G2, G1, V0, S1 };

inline constexpr std::array kExperiments{Experiment::G2, Experiment::G1,
    Experiment::V0, Experiment::S1};
inline constexpr std::string_view kSupportedClient{"mainlandChina"};

enum class Status {
    ready, unchanged, unsupported_client, missing_path, unsafe_path, unreadable,
    invalid_structure, unknown_build, changed_file, restore_first, not_checked,
};

struct Preview {
    Status status{Status::not_checked};
    std::string guid;
    std::string input_sha256;
    std::string output_sha256;
    std::string key;
    char before{};
    char after{};
    // Only populated for a checked, actionable one-byte difference.
    std::string output;
    std::optional<Experiment> active;
};

// These functions only inspect and transform bytes in memory. No write permission
// or evidence of engine behavior follows from a matching candidate.
[[nodiscard]] Preview MakePreview(std::string_view client_id, std::string_view bytes,
    Experiment experiment, bool restore = false);
[[nodiscard]] std::array<Preview, kExperiments.size()> MakePreviews(
    std::string_view client_id, std::string_view bytes);

}  // namespace cabbird::launcher::prelaunch
