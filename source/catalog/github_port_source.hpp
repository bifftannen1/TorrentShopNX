#pragma once

#include "github_port_generic.hpp"
#include "port_version.hpp"
#include <borealis/extern/nlohmann/json.hpp>

namespace catalog {

struct GitHubPortSource {
    std::string repo;
    std::string marker;
    std::string asset;
};

inline std::string githubPortRepoFromInput(std::string value) {
    const std::string prefix = "https://github.com/";
    if (githubPortLower(value).rfind(prefix,0) == 0) value = value.substr(prefix.size());
    if (githubPortEndsWith(value, "/")) value.pop_back();
    return githubPortRepoName(value) ? value : std::string{};
}

inline std::vector<GitHubPortSource> githubPortSources(const nlohmann::json& root) {
    std::vector<GitHubPortSource> out;
    if (!root.is_object() || !root.contains("packages") || !root["packages"].is_array()) return out;
    for (const auto& item : root["packages"]) {
        if (!item.is_object() || !item.contains("url") || !item["url"].is_string() ||
            !item.contains("marker") || !item["marker"].is_string() || !item.contains("asset") || !item["asset"].is_string()) continue;
        GitHubPortSource source{githubPortRepoFromInput(item["url"].get<std::string>()), item["marker"].get<std::string>(), item["asset"].get<std::string>()};
        if (source.repo.empty() || source.marker.rfind("sdmc:/",0) != 0 || !githubPortSafeRelative(source.marker.substr(6)) ||
            !githubPortEndsWith(githubPortLower(source.marker), ".nro") || source.asset.empty() || source.asset.find_first_of("/\\:") != std::string::npos) continue;
        out.push_back(std::move(source));
    }
    return out;
}

// Marker paths are supplied by the upstream index. A basename match is merely
// a discovery candidate, never proof of project identity; old NRO bytes must match.
inline std::optional<GitHubPortSource> githubPortFindSource(const std::vector<GitHubPortSource>& sources,
                                                           const std::string& path, const std::string& preferredRepo) {
    std::vector<GitHubPortSource> exact, candidates;
    const auto key = githubPortLower(path);
    for (const auto& source : sources) {
        if (!preferredRepo.empty() && githubPortLower(source.repo) != githubPortLower(preferredRepo)) continue;
        if (githubPortLower(source.marker) == key) exact.push_back(source);
        if (githubPortLower(githubPortBasename(source.marker)) == githubPortLower(githubPortBasename(path))) candidates.push_back(source);
    }
    auto unique = [](const std::vector<GitHubPortSource>& entries) -> std::optional<GitHubPortSource> {
        if (entries.empty()) return std::nullopt;
        const auto& first = entries.front();
        for (const auto& entry : entries)
            if (githubPortLower(entry.repo) != githubPortLower(first.repo) || entry.asset != first.asset) return std::nullopt;
        return first;
    };
    return exact.empty() ? unique(candidates) : unique(exact);
}

struct GitHubPortReleaseAsset {
    std::string name, url, digest;
    uint64_t size = 0;
};

inline std::optional<GitHubPortReleaseAsset> githubPortReleaseAsset(const nlohmann::json& release,
                                                                     const GitHubPortSource& source,
                                                                     const std::string& nro) {
    if (!release.is_object() || !release.contains("assets") || !release["assets"].is_array()) return std::nullopt;
    std::vector<GitHubPortReleaseAsset> exact, direct, archives;
    const std::string prefix = "https://github.com/" + githubPortLower(source.repo) + "/releases/download/";
    for (const auto& item : release["assets"]) {
        if (!item.is_object() || !item.contains("name") || !item["name"].is_string() ||
            !item.contains("browser_download_url") || !item["browser_download_url"].is_string() ||
            !item.contains("digest") || !item["digest"].is_string() || !item.contains("size") || !item["size"].is_number_unsigned()) continue;
        GitHubPortReleaseAsset asset{item["name"].get<std::string>(), item["browser_download_url"].get<std::string>(), item["digest"].get<std::string>(), item["size"].get<uint64_t>()};
        if (asset.digest.rfind("sha256:",0) != 0 || asset.digest.size() != 71 ||
            asset.digest.substr(7).find_first_not_of("0123456789abcdef") != std::string::npos ||
            !githubPortSafeRelative(asset.name) || asset.name.find('/') != std::string::npos || asset.size == 0 ||
            githubPortLower(asset.url).rfind(prefix,0) != 0) continue;
        asset.digest = asset.digest.substr(7);
        const auto name = githubPortLower(asset.name);
        const bool zip = githubPortEndsWith(name, ".zip");
        const bool executable = name == githubPortLower(nro);
        if (!zip && !executable) continue;
        if (name == githubPortLower(source.asset) || (!source.asset.empty() && source.asset[0] == '-' && githubPortEndsWith(name, githubPortLower(source.asset)))) exact.push_back(asset);
        if (executable) direct.push_back(asset);
        if (zip) archives.push_back(asset);
    }
    if (!exact.empty()) return exact.size() == 1 ? std::optional<GitHubPortReleaseAsset>(exact.front()) : std::nullopt;
    // The catalog's filename can be version-specific. Fall back only to a
    // single unambiguous supported asset, and later verify the installed NRO.
    if (!direct.empty()) return direct.size() == 1 ? std::optional<GitHubPortReleaseAsset>(direct.front()) : std::nullopt;
    return archives.size() == 1 ? std::optional<GitHubPortReleaseAsset>(archives.front()) : std::nullopt;
}

// A release may supply shader binaries alongside an NRO or archive. Only
// explicit known runtime filenames have a proven destination; other companion
// layouts still need a reviewed recipe.
inline bool githubPortShaderAssets(const nlohmann::json& release, const GitHubPortSource& source,
                                   std::map<std::string, GitHubPortReleaseAsset>& shaders, std::string& error) {
    shaders.clear();
    if (!release.is_object() || !release.contains("assets") || !release["assets"].is_array()) return true;
    const auto prefix = "https://github.com/" + githubPortLower(source.repo) + "/releases/download/";
    for (const auto& item : release["assets"]) {
        if (!item.is_object() || !item.contains("name") || !item["name"].is_string()) continue;
        const auto name = item["name"].get<std::string>();
        if (!githubPortRuntimeShader(name)) continue;
        if (name.find('/') != std::string::npos || !githubPortSafeRelative(name) || !item.contains("browser_download_url") || !item["browser_download_url"].is_string() ||
            !item.contains("digest") || !item["digest"].is_string() || !item.contains("size") || !item["size"].is_number_unsigned()) {
            error = "Shader release asset is missing a verifiable manifest: " + name; return false;
        }
        GitHubPortReleaseAsset asset{name, item["browser_download_url"].get<std::string>(), item["digest"].get<std::string>(), item["size"].get<uint64_t>()};
        if (asset.digest.rfind("sha256:",0) != 0 || asset.digest.size() != 71 ||
            asset.digest.substr(7).find_first_not_of("0123456789abcdef") != std::string::npos || asset.size == 0 ||
            githubPortLower(asset.url).rfind(prefix,0) != 0) { error = "Unverified shader asset: " + name; return false; }
        asset.digest = asset.digest.substr(7);
        if (!shaders.emplace(githubPortLower(name), asset).second) { error = "Ambiguous shader asset: " + name; return false; }
    }
    return true;
}

inline bool githubPortMergeShaderAssets(GitHubPortInventory& inventory,
                                        const std::map<std::string, GitHubPortReleaseAsset>& shaders,
                                        std::string& error) {
    for (const auto& [key, asset] : shaders) {
        if (!inventory.members.emplace(key, GitHubPortInventoryEntry{asset.name, asset.size, 0, asset.digest}).second) {
            error = "Archive and separate asset both supply " + asset.name; return false;
        }
    }
    return true;
}
inline bool githubPortTagMatches(const std::string& installed, const std::string& tag) {
    return !installed.empty() && (installed == tag ||
        (isComparablePortVersion(installed) && isComparablePortVersion(tag) && trimVersion(installed) == trimVersion(tag)));
}

} // namespace catalog
