#include "prelaunch_plan.hpp"

#include "cabbird/artifact_crypto.hpp"

#include <algorithm>
#include <span>
#include <utility>

namespace cabbird::launcher::prelaunch {
namespace {

constexpr std::string_view kGuid{"5c81305e51254abaa6f06085c46e86aa"};
constexpr std::string_view kGuidKey{"build-guid"};
constexpr std::string_view kBaseSha{
    "6800bdb8fde15260fee42cafc26d94eb28380ec33e4566683b219c563e76b057"};
constexpr std::size_t kKnownSize = 854;

struct Rule {
    Experiment experiment;
    std::string_view key;
    char base;
    char changed;
    std::string_view sha;
};

// Independently measured fingerprints for this build, not compatibility claims.
constexpr std::array kRules{
    Rule{Experiment::G2, "gc-max-time-slice", '3', '2',
        "50a346da5236c0fdb4ad620b16a3575ddcf3b964950c9d530e007d977e1adfde"},
    Rule{Experiment::G1, "gc-max-time-slice", '3', '1',
        "4efda57e91dda62a9d9bafb101b68c066f698ee14c7bb0ba9b1d488a65e126bd"},
    Rule{Experiment::V0, "manjuu-enable-shader-variant-recording", '1', '0',
        "909505a02759a7935a19fcf65adc7885d3b5c183b230f80ab195f990395f5e10"},
    Rule{Experiment::S1, "d3d11-runtime-async-shader", '0', '1',
        "144e91cd804331712ecf935eed31a474428839e495a21f0fbf6eb64e87f3b3e6"},
};

struct Source {
    Preview metadata;
    std::array<std::size_t, kRules.size()> offsets{
        std::string_view::npos, std::string_view::npos,
        std::string_view::npos, std::string_view::npos};
};

bool IsAscii(const char c) {
    return c == '\n' || (c >= ' ' && c <= '~');
}

bool IsDigit(const char c) {
    return c >= '0' && c <= '9';
}

bool IsHex(const char c) {
    return IsDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

std::string Sha(const std::string_view value) {
    return cabbird::Sha256Hex(std::as_bytes(std::span{value.data(), value.size()}));
}

Source Inspect(const std::string_view client_id, const std::string_view bytes) {
    Source source;
    auto& result = source.metadata;
    if (client_id != kSupportedClient) {
        result.status = Status::unsupported_client;
        return source;
    }
    result.status = Status::invalid_structure;
    if (bytes.empty() || !bytes.ends_with('\n') || !std::ranges::all_of(bytes, IsAscii)) {
        return source;
    }

    for (std::size_t pos = 0; pos < bytes.size();) {
        const auto end = bytes.find('\n', pos);
        const auto line = bytes.substr(pos, end - pos);
        const auto equals = line.find('=');
        if (equals == 0 || equals == std::string_view::npos) return source;
        const auto key = line.substr(0, equals);
        const auto value = line.substr(equals + 1);
        if (key == kGuidKey) {
            if (!result.guid.empty() || value.size() != kGuid.size() ||
                !std::ranges::all_of(value, IsHex)) {
                return source;
            }
            result.guid = value;
        }
        for (std::size_t i = 0; i < kRules.size(); ++i) {
            if (key != kRules[i].key) continue;
            if (source.offsets[i] != std::string_view::npos || value.size() != 1 ||
                !IsDigit(value.front())) {
                return source;
            }
            source.offsets[i] = pos + equals + 1;
        }
        pos = end + 1;
    }

    if (result.guid.empty() || std::ranges::find(source.offsets, std::string_view::npos)
            != source.offsets.end()) {
        return source;
    }
    if (result.guid != kGuid) {
        result.status = Status::unknown_build;
        return source;
    }
    if (bytes.size() != kKnownSize) {
        result.status = Status::changed_file;
        return source;
    }
    result.input_sha256 = Sha(bytes);
    if (result.input_sha256.empty()) {
        result.status = Status::unreadable;
        return source;
    }
    if (result.input_sha256 == kBaseSha) {
        result.status = Status::ready;
        return source;
    }
    for (const auto& rule : kRules) {
        if (result.input_sha256 != rule.sha) continue;
        result.active = rule.experiment;
        result.status = Status::ready;
        return source;
    }
    result.status = Status::changed_file;
    return source;
}

Preview BuildPreview(const Source& source, const std::string_view bytes, const Experiment experiment,
    const bool restore) {
    auto result = source.metadata;
    if (result.status != Status::ready) return result;
    const auto rule = std::ranges::find(kRules, experiment, &Rule::experiment);
    if (rule == kRules.end()) {
        result.status = Status::invalid_structure;
        return result;
    }
    const auto offset = source.offsets[static_cast<std::size_t>(rule - kRules.begin())];
    result.key = rule->key;
    result.before = bytes[offset];
    result.after = restore ? rule->base : rule->changed;
    if (result.active && *result.active != experiment) {
        result.status = Status::restore_first;
        return result;
    }
    if ((restore && !result.active) || (!restore && result.active)) {
        result.status = Status::unchanged;
        // A known B can still show the original candidate difference in the UI.
        if (!restore) result.before = rule->base;
        result.output_sha256 = result.input_sha256;
        return result;
    }
    if (result.before != (restore ? rule->changed : rule->base)) {
        result.status = Status::changed_file;
        return result;
    }
    auto output = std::string{bytes};
    output[offset] = result.after;
    const auto sha = Sha(output);
    if (sha.empty()) {
        result.status = Status::unreadable;
        return result;
    }
    if (sha != (restore ? kBaseSha : rule->sha)) {
        result.status = Status::changed_file;
        return result;
    }
    result.output_sha256 = sha;
    result.output = std::move(output);
    return result;
}

}  // namespace

Preview MakePreview(const std::string_view client_id, const std::string_view bytes,
    const Experiment experiment, const bool restore) {
    return BuildPreview(Inspect(client_id, bytes), bytes, experiment, restore);
}

std::array<Preview, kExperiments.size()> MakePreviews(
    const std::string_view client_id, const std::string_view bytes) {
    const auto source = Inspect(client_id, bytes);
    std::array<Preview, kExperiments.size()> result;
    for (std::size_t i = 0; i < result.size(); ++i) {
        result[i] = BuildPreview(source, bytes, kExperiments[i], false);
    }
    return result;
}

}  // namespace cabbird::launcher::prelaunch
