#pragma once

#include "github_port_generic.hpp"
#include "port_version.hpp"
#include <borealis/extern/nlohmann/json.hpp>

namespace catalog {

struct GitHubPortSource {
    std::string repo;
    std::string marker;
    std::string asset;
    std::string title;
};

inline std::string githubPortRepoFromInput(std::string value) {
    const std::string prefix = "https://github.com/";
    if (githubPortLower(value).rfind(prefix,0) == 0) value = value.substr(prefix.size());
    if (githubPortEndsWith(value, "/")) value.pop_back();
    return githubPortRepoName(value) ? value : std::string{};
}

inline std::string githubPortProjectRepo(const std::string& value) {
    constexpr std::string_view prefix = "https://github.com/";
    if (githubPortLower(value).rfind(prefix,0) != 0) return {};
    const auto rest = value.substr(prefix.size());
    const auto first = rest.find('/');
    if (first == std::string::npos) return {};
    const auto second = rest.find_first_of("/?#", first + 1);
    auto repo = rest.substr(0, second);
    if (githubPortEndsWith(repo,".git")) repo.resize(repo.size()-4);
    return githubPortRepoName(repo) ? repo : std::string{};
}

inline std::string githubPortSourceString(const nlohmann::json& item, const char* key) {
    return item.is_object() && item.contains(key) && item[key].is_string() ? item[key].get<std::string>() : std::string{};
}

// The HBAS and TorrentShopNX homebrew indexes publish explicit NRO paths and
// project URLs. They are additional discovery sources, with the same installed
// executable verification as PortZone, never an update authorization.
inline std::vector<GitHubPortSource> githubPortHomebrewSources(const nlohmann::json& root, bool fortheusers) {
    std::vector<GitHubPortSource> result;
    if (!root.is_object() || !root.contains("packages") || !root["packages"].is_array()) return result;
    for (const auto& item : root["packages"]) {
        std::string repo = githubPortRepoFromInput(githubPortSourceString(item,"repo"));
        if (repo.empty()) repo = githubPortProjectRepo(githubPortSourceString(item,"url"));
        if (repo.empty()) continue;
        const auto title = githubPortSourceString(item,"title");
        if (fortheusers) {
            auto binary = githubPortSourceString(item,"binary");
            if (binary.rfind("/",0) == 0) binary.erase(0,1);
            if (githubPortSafeRelative(binary) && githubPortEndsWith(githubPortLower(binary),".nro"))
                result.push_back({repo,"sdmc:/"+binary,{},title});
        } else if (item.contains("files") && item["files"].is_array()) {
            const auto url = githubPortSourceString(item,"download_url");
            const auto asset = githubPortProjectRepo(url) == repo ? githubPortBasename(url) : std::string{};
            for (const auto& file : item["files"]) {
                if (!file.is_string()) continue;
                auto path = file.get<std::string>();
                if (path.rfind("U: ",0) != 0 && path.rfind("E: ",0) != 0) continue;
                path.erase(0,3);
                if (githubPortSafeRelative(path) && githubPortEndsWith(githubPortLower(path),".nro"))
                    result.push_back({repo,"sdmc:/"+path,asset,title});
            }
        }
    }
    return result;
}
// The daily ports catalogue publishes game titles and explicit project/release
// links. It does not publish installed paths; these records are title-only
// discovery candidates and must pass the same original executable hash check.
inline std::vector<GitHubPortSource> githubPortDailySources(const nlohmann::json& root) {
    std::vector<GitHubPortSource> result;
    if (!root.is_object() || !root.contains("games") || !root["games"].is_array()) return result;
    for (const auto& game : root["games"]) {
        if (!game.is_object() || !game.contains("ports") || !game["ports"].is_array()) continue;
        const auto title = githubPortSourceString(game,"title");
        if (title.empty()) continue;
        for (const auto& port : game["ports"]) {
            if (githubPortSourceString(port,"host") != "github") continue;
            const auto repo = githubPortProjectRepo(githubPortSourceString(port,"url"));
            if (repo.empty() || githubPortSourceString(port,"version").empty()) continue;
            auto asset = githubPortSourceString(port,"asset_hint");
            if (!githubPortSafeRelative(asset) || asset.find('/') != std::string::npos ||
                (!githubPortEndsWith(githubPortLower(asset),".nro") && !githubPortEndsWith(githubPortLower(asset),".zip"))) asset.clear();
            result.push_back({repo,{},asset,title});
        }
    }
    return result;
}
inline std::vector<GitHubPortSource> githubPortSources(const nlohmann::json& root) {
    std::vector<GitHubPortSource> out;
    if (!root.is_object() || !root.contains("packages") || !root["packages"].is_array()) return out;
    for (const auto& item : root["packages"]) {
        if (!item.is_object() || !item.contains("url") || !item["url"].is_string() ||
            !item.contains("marker") || !item["marker"].is_string() || !item.contains("asset") || !item["asset"].is_string()) continue;
        GitHubPortSource source{githubPortRepoFromInput(item["url"].get<std::string>()), item["marker"].get<std::string>(), item["asset"].get<std::string>(), githubPortSourceString(item,"title")};
        if (source.repo.empty() || source.marker.rfind("sdmc:/",0) != 0 || !githubPortSafeRelative(source.marker.substr(6)) ||
            !githubPortEndsWith(githubPortLower(source.marker), ".nro") || source.asset.empty() || source.asset.find_first_of("/\\:") != std::string::npos) continue;
        out.push_back(std::move(source));
    }
    return out;
}

// The checked-in coverage ledger is generated from public catalog metadata.
// A topic can have multiple upstream candidates; never promote the title or
// topic match to an installed identity without comparing the original NRO.
inline std::vector<GitHubPortSource> githubPortLedgerSources(const nlohmann::json& root, const std::string& topic) {
    std::vector<GitHubPortSource> result;
    if (!root.is_object() || !root.contains("entries") || !root["entries"].is_array()) return result;
    for (const auto& entry : root["entries"]) {
        if (githubPortSourceString(entry,"topic_id") != topic || !entry.contains("candidates") || !entry["candidates"].is_array()) continue;
        for (const auto& item : entry["candidates"]) {
            GitHubPortSource source{githubPortRepoFromInput(githubPortSourceString(item,"repo")),
                githubPortSourceString(item,"marker"),githubPortSourceString(item,"asset"),githubPortSourceString(item,"title")};
            if (source.repo.empty()) continue;
            if (!source.marker.empty() && source.marker.front() == '/') source.marker = "sdmc:" + source.marker;
            if (source.marker.rfind("sdmc:/",0) != 0 || !githubPortSafeRelative(source.marker.substr(6))) source.marker.clear();
            if (!githubPortSafeRelative(source.asset) || source.asset.find('/') != std::string::npos) source.asset.clear();
            result.push_back(std::move(source));
        }
        break;
    }
    return result;
}
// Marker paths are supplied by the upstream index. A basename match is merely
// a discovery candidate, never proof of project identity; old NRO bytes must match.
inline std::optional<GitHubPortSource> githubPortFindSource(const std::vector<GitHubPortSource>& sources,
                                                           const std::string& path, const std::string& preferredRepo) {
    std::vector<GitHubPortSource> exact, candidates;
    const auto key = githubPortLower(path);
    for (const auto& source : sources) {
        if (!preferredRepo.empty() && githubPortLower(source.repo) != githubPortLower(preferredRepo)) continue;
        if (source.marker.empty()) continue;
        if (githubPortLower(source.marker) == key) exact.push_back(source);
        if (githubPortLower(githubPortBasename(source.marker)) == githubPortLower(githubPortBasename(path))) candidates.push_back(source);
    }
    auto unique = [](const std::vector<GitHubPortSource>& entries) -> std::optional<GitHubPortSource> {
        if (entries.empty()) return std::nullopt;
        auto first = entries.front();
        for (const auto& entry : entries) {
            if (githubPortLower(entry.repo) != githubPortLower(first.repo)) return std::nullopt;
            if (first.asset.empty()) first.asset = entry.asset;
            else if (!entry.asset.empty() && entry.asset != first.asset) return std::nullopt;
        }
        return first;
    };
    return exact.empty() ? unique(candidates) : unique(exact);
}

// Exact normalized names only supplement marker discovery. This is a candidate
// lookup, not title-based authorization; the original NRO hash is mandatory.
inline std::string githubPortTitleKey(std::string title) {
    title = githubPortLower(title);
    const auto bracket = title.find('[');
    if (bracket != std::string::npos) title.resize(bracket);
    for (const char* suffix : {"(homebrew", "(port", "(native port", "(native unofficial port", "(unofficial native"}) {
        const auto pos = title.find(suffix);
        if (pos != std::string::npos) title.resize(pos);
    }
    std::string key;
    for (unsigned char c : title) if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) key += static_cast<char>(c);
    return key;
}

inline std::optional<GitHubPortSource> githubPortFindSourceByTitle(const std::vector<GitHubPortSource>& sources,
                                                                  const std::string& title,
                                                                  const std::string& preferredRepo) {
    const auto key = githubPortTitleKey(title);
    if (key.empty()) return std::nullopt;
    std::optional<GitHubPortSource> result;
    for (const auto& source : sources) {
        if (!preferredRepo.empty() && githubPortLower(source.repo) != githubPortLower(preferredRepo)) continue;
        if (githubPortTitleKey(source.title) != key) continue;
        if (!result) result = source;
        else if (githubPortLower(result->repo) != githubPortLower(source.repo) ||
                 (!result->asset.empty() && !source.asset.empty() && result->asset != source.asset)) return std::nullopt;
        else if (result->asset.empty()) result->asset = source.asset;
    }
    return result;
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




