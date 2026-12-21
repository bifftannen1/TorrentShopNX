#pragma once

#include "github_port_generic.hpp"
#include "port_version.hpp"
#include <borealis/extern/nlohmann/json.hpp>
#include <cctype>

namespace catalog {

struct GitHubPortCatalogAlias {
    std::string version, tag;
    bool exact = false;
};

struct GitHubPortSource {
    std::string repo;
    std::string marker;
    std::string asset;
    std::string title;
    std::string formerRepo{}; // Authoritative GitHub redirect, if the repository moved.
    std::vector<std::string> releaseAuthors{};
    std::string publisherAlias{}; // Independently verified GitHub display name.
    std::vector<std::string> releaseTags{};
    std::vector<std::string> releaseAssetTitleIds{};
    std::vector<std::string> verifiedCommitIds{};
    std::vector<GitHubPortCatalogAlias> catalogAliases{};
    bool catalogProjectMatch = false;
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

// Catalog publisher names identify the port author. Match whole handles or
// organization names only, and keep multiple repositories by the same author
// available for file verification rather than choosing an unrelated project.
inline std::string githubPortPublisherKey(std::string value) {
    value = githubPortLower(value);
    value.erase(std::remove_if(value.begin(), value.end(), [](unsigned char c) { return std::isspace(c); }), value.end());
    if (!value.empty() && value.front() == '@') value.erase(0, 1);
    return value;
}

inline bool githubPortPublisherMatchesName(const std::string& publisher, const std::string& name) {
    const auto identity = githubPortPublisherKey(name);
    if (identity.empty() || identity == "unknown") return false;
    size_t pos = 0;
    while (pos < publisher.size()) {
        const auto end = publisher.find_first_of(",;", pos);
        if (githubPortPublisherKey(publisher.substr(pos, end == std::string::npos ? end : end - pos)) == identity) return true;
        if (end == std::string::npos) break;
        pos = end + 1;
    }
    return false;
}

inline bool githubPortPublisherMatches(const std::string& publisher, const std::string& repo) {
    return githubPortRepoName(repo) && (githubPortPublisherMatchesName(publisher, repo.substr(0, repo.find('/'))) ||
                                       githubPortPublisherMatchesName(publisher, repo));
}

inline std::string githubPortCanonicalRepo(const nlohmann::json& root, const std::string& repo) {
    if (!root.is_object() || !root.contains("repository_redirects") || !root["repository_redirects"].is_object()) return repo;
    const auto canonical = githubPortSourceString(root["repository_redirects"], githubPortLower(repo).c_str());
    return githubPortRepoName(canonical) ? canonical : repo;
}

inline std::string githubPortLedgerPublisher(const nlohmann::json& root, const std::string& topic) {
    if (!root.is_object() || !root.contains("entries") || !root["entries"].is_array()) return {};
    for (const auto& entry : root["entries"])
        if (githubPortSourceString(entry, "topic_id") == topic) return githubPortSourceString(entry, "publisher");
    return {};
}

inline std::vector<GitHubPortSource> githubPortPublisherSources(const std::vector<GitHubPortSource>& sources,
                                                                 const std::string& publisher) {
    std::vector<GitHubPortSource> result;
    for (const auto& source : sources) {
        const bool authored = std::any_of(source.releaseAuthors.begin(), source.releaseAuthors.end(), [&](const std::string& author) {
            return githubPortPublisherMatchesName(publisher, author);
        });
        if (authored || githubPortPublisherMatches(publisher, source.repo) ||
            githubPortPublisherMatches(publisher, source.formerRepo) || githubPortPublisherMatchesName(publisher, source.publisherAlias))
            result.push_back(source);
    }
    return result;
}

inline std::string githubPortUniquePublisherRepo(const std::vector<GitHubPortSource>& sources,
                                                 const std::string& publisher) {
    std::string repo;
    for (const auto& source : githubPortPublisherSources(sources, publisher)) {
        if (!repo.empty() && githubPortLower(repo) != githubPortLower(source.repo)) return {};
        repo = source.repo;
    }
    return repo;
}

struct GitHubPortReleaseHint {
    std::string oldTag, oldAsset, newTag, newAsset, oldDigest, newDigest;
    std::string compatibilitySource;
    bool rebuildOnLaunch = false;
    std::vector<std::string> retainedRemoved;
    std::string packageRemovalSource;
    std::string rootNro, rootAssetPrefix;
    std::vector<std::string> removableConfigurations;
    std::string archiveMember, oldMemberDigest, newMemberDigest;
    uint64_t oldMemberSize = 0, newMemberSize = 0;
    std::string blockedReason, blockerSource;
    std::vector<std::string> externalAllowedPaths;
    bool rootParentSwitch = false;
    std::vector<std::string> rootExtraNros, preservedConfigs;
};

inline std::string githubPortReviewedRepo(const nlohmann::json& root, const std::string& topic,
                                          const std::string& catalogVersion, const std::string& nro,
                                          const std::string& installedHash) {
    if (installedHash.size() != 64 || !root.is_object() || !root.contains("entries") || !root["entries"].is_array()) return {};
    std::string repo;
    int best = 0;
    bool ambiguous = false;
    for (const auto& entry : root["entries"]) {
        if (!entry.contains("old_nro_hashes") || !entry["old_nro_hashes"].is_object() ||
            githubPortSourceString(entry["old_nro_hashes"],githubPortLower(nro).c_str()) != installedHash) continue;
        const auto candidate = githubPortSourceString(entry,"repo");
        if (!githubPortRepoName(candidate)) continue;
        const int score = githubPortSourceString(entry,"topic_id") == topic &&
            githubPortSourceString(entry,"catalog_version") == catalogVersion ? 2 : 1;
        if (score < best) continue;
        if (score > best) { repo.clear(); ambiguous = false; best = score; }
        if (!repo.empty() && githubPortLower(repo) != githubPortLower(candidate)) ambiguous = true;
        repo = candidate;
    }
    return ambiguous ? std::string{} : repo;
}

inline std::optional<GitHubPortReleaseHint> githubPortReleaseHint(const nlohmann::json& root,
                                                                 const std::string& topic,
                                                                 const std::string& repo,
                                                                 const std::string& catalogVersion,
                                                                 const std::string& nro = {},
                                                                 const std::string& installedHash = {},
                                                                 const std::string& exactTag = {}) {
    if (!root.is_object() || !root.contains("entries") || !root["entries"].is_array()) return std::nullopt;
    std::optional<GitHubPortReleaseHint> result;
    int best = 0;
    bool ambiguous = false;
    for (const auto& entry : root["entries"]) {
        if (githubPortLower(githubPortSourceString(entry,"repo")) != githubPortLower(repo)) continue;
        const bool topicMatch = githubPortSourceString(entry,"topic_id") == topic &&
            githubPortSourceString(entry,"catalog_version") == catalogVersion;
        const auto reviewedHash = entry.contains("old_nro_hashes") && entry["old_nro_hashes"].is_object()
            ? githubPortSourceString(entry["old_nro_hashes"],githubPortLower(nro).c_str()) : std::string{};
        const bool identityMatch = !installedHash.empty() && !reviewedHash.empty() && reviewedHash == installedHash;
        if (!topicMatch && !identityMatch) continue;
        if (!installedHash.empty() && !reviewedHash.empty() && !identityMatch) continue;
        const int score = topicMatch ? 2 : 1;
        if (score < best) continue;
        const auto candidateTag = githubPortSourceString(entry,"old_tag");
        if (!exactTag.empty() && candidateTag != exactTag &&
            !(isComparablePortVersion(exactTag) && isComparablePortVersion(candidateTag) &&
              trimVersion(exactTag) == trimVersion(candidateTag))) continue;
        GitHubPortReleaseHint hint;
        hint.oldTag = candidateTag;
        hint.oldAsset = githubPortSourceString(entry,"old_asset");
        hint.newTag = githubPortSourceString(entry,"new_tag");
        hint.newAsset = githubPortSourceString(entry,"new_asset");
        hint.oldDigest = githubPortSourceString(entry,"old_sha256");
        hint.newDigest = githubPortSourceString(entry,"new_sha256");
        hint.compatibilitySource = githubPortSourceString(entry,"external_compatibility_source");
        hint.packageRemovalSource = githubPortSourceString(entry,"package_removal_source");
        hint.rootNro = githubPortSourceString(entry,"root_nro");
        hint.rootAssetPrefix = githubPortSourceString(entry,"root_asset_prefix");
        hint.archiveMember = githubPortSourceString(entry,"archive_member");
        hint.oldMemberDigest = githubPortSourceString(entry,"old_member_sha256");
        hint.newMemberDigest = githubPortSourceString(entry,"new_member_sha256");
        hint.blockedReason = githubPortSourceString(entry,"blocked_reason");
        hint.blockerSource = githubPortSourceString(entry,"blocker_source");
        auto flag = [&](const char* key) { return entry.contains(key) && entry[key].is_boolean() && entry[key].get<bool>(); };
        auto size = [&](const char* key) -> uint64_t {
            return entry.contains(key) && entry[key].is_number_unsigned() ? entry[key].get<uint64_t>() : 0;
        };
        hint.rebuildOnLaunch = flag("shader_regeneration_on_launch");
        hint.rootParentSwitch = flag("root_parent_switch");
        hint.oldMemberSize = size("old_member_size");
        hint.newMemberSize = size("new_member_size");
        auto paths = [&](const char* key,std::vector<std::string>& values,bool allowPrefix=false) {
            if (!entry.contains(key)) return true;
            if (!entry[key].is_array()) return false;
            for (const auto& path : entry[key]) {
                if (!path.is_string()) return false;
                const auto value = path.get<std::string>();
                const bool prefix = allowPrefix && githubPortEndsWith(value,"/");
                if (!githubPortSafeRelative(prefix ? value.substr(0,value.size()-1) : value)) return false;
                values.push_back(value);
            }
            return true;
        };
        if (!paths("root_extra_nros",hint.rootExtraNros) ||
            !paths("preserved_configs",hint.preservedConfigs) ||
            !paths("external_allowed_paths",hint.externalAllowedPaths,true) ||
            !paths("removable_configuration_paths",hint.removableConfigurations) ||
            !paths("retained_removed_paths",hint.retainedRemoved)) return std::nullopt;
        if (hint.oldTag.empty() || hint.newTag.empty() ||
            !githubPortSafeRelative(hint.oldAsset) || hint.oldAsset.find('/') != std::string::npos ||
            !githubPortSafeRelative(hint.newAsset) || hint.newAsset.find('/') != std::string::npos ||
            hint.oldDigest.size() != 71 || hint.newDigest.size() != 71 ||
            hint.oldDigest.rfind("sha256:",0) != 0 || hint.newDigest.rfind("sha256:",0) != 0)
            return std::nullopt;
        hint.oldDigest.erase(0,7);
        hint.newDigest.erase(0,7);
        if (score > best) { result.reset(); ambiguous = false; best = score; }
        if (result && (result->oldTag != hint.oldTag || result->newTag != hint.newTag ||
            result->oldDigest != hint.oldDigest || result->newDigest != hint.newDigest)) ambiguous = true;
        result = hint;
    }
    return ambiguous ? std::nullopt : result;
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
                githubPortSourceString(item,"marker"),githubPortSourceString(item,"asset"),githubPortSourceString(item,"title"),
                githubPortSourceString(item,"former_repo")};
            if (source.repo.empty()) continue;
            source.publisherAlias = githubPortSourceString(item, "publisher_alias");
            if (item.contains("release_authors") && item["release_authors"].is_array())
                for (const auto& author : item["release_authors"])
                    if (author.is_string()) source.releaseAuthors.push_back(author.get<std::string>());
            if (item.contains("release_tags") && item["release_tags"].is_array())
                for (const auto& tag : item["release_tags"])
                    if (tag.is_string()) source.releaseTags.push_back(tag.get<std::string>());
            if (item.contains("release_asset_title_ids") && item["release_asset_title_ids"].is_array())
                for (const auto& id : item["release_asset_title_ids"])
                    if (id.is_string()) source.releaseAssetTitleIds.push_back(id.get<std::string>());
            if (item.contains("catalog_commit_matches") && item["catalog_commit_matches"].is_array())
                for (const auto& commit : item["catalog_commit_matches"]) {
                    const auto id = githubPortSourceString(commit, "identifier");
                    if (id.size() >= 7 && id.size() <= 40 && id.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos)
                        source.verifiedCommitIds.push_back(id);
                }
            if (item.contains("catalog_release_aliases") && item["catalog_release_aliases"].is_array())
                for (const auto& alias : item["catalog_release_aliases"]) {
                    const auto version = githubPortSourceString(alias, "version");
                    const auto tag = githubPortSourceString(alias, "tag");
                    if (!version.empty() && !tag.empty()) source.catalogAliases.push_back({version, tag, alias.value("exact", false)});
                }
            source.catalogProjectMatch = item.value("catalog_project_match", false);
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
                                                                     const std::string& nro,
                                                                      const std::string& reviewedDigest = {}) {
    if (!release.is_object() || !release.contains("assets") || !release["assets"].is_array()) return std::nullopt;
    std::vector<GitHubPortReleaseAsset> exact, direct, archives;
    const std::string prefix = "https://github.com/" + githubPortLower(source.repo) + "/releases/download/";
    for (const auto& item : release["assets"]) {
        if (!item.is_object() || !item.contains("name") || !item["name"].is_string() ||
            !item.contains("browser_download_url") || !item["browser_download_url"].is_string() ||
            !item.contains("size") || !item["size"].is_number_unsigned()) continue;
        auto digest = githubPortSourceString(item,"digest");
        // Older GitHub releases may predate published asset digests. Accept an
        // exact reviewed filename and locally measured official asset SHA-256
        // only when the caller has matched the reviewed repository and tag.
        if (digest.empty() && !reviewedDigest.empty() &&
            githubPortLower(item["name"].get<std::string>()) == githubPortLower(source.asset))
            digest = "sha256:" + reviewedDigest;
        GitHubPortReleaseAsset asset{item["name"].get<std::string>(), item["browser_download_url"].get<std::string>(), digest, item["size"].get<uint64_t>()};
        if (asset.digest.rfind("sha256:",0) != 0 || asset.digest.size() != 71 ||
            asset.digest.substr(7).find_first_not_of("0123456789abcdef") != std::string::npos ||
            !githubPortSafeRelative(asset.name) || asset.name.find('/') != std::string::npos || asset.size == 0 ||
            githubPortLower(asset.url).rfind(prefix,0) != 0) continue;
        asset.digest = asset.digest.substr(7);
        const auto name = githubPortLower(asset.name);
        const bool zip = githubPortEndsWith(name, ".zip");
        const bool reviewed7z = !reviewedDigest.empty() && name == githubPortLower(source.asset) && githubPortEndsWith(name,".7z");
        const bool executable = name == githubPortLower(nro);
        if (!zip && !executable && !reviewed7z) continue;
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
// A published standalone NRO digest authenticates the installed executable even
// when a torrent catalog version is absent or has a different tag spelling.
inline bool githubPortReleaseMatchesInstalledNro(const nlohmann::json& release,
                                                 const GitHubPortSource& source,
                                                 const std::string& nro,
                                                 const std::string& installedHash) {
    const auto asset = githubPortReleaseAsset(release, source, nro);
    return asset && githubPortLower(asset->name) == githubPortLower(nro) &&
           githubPortEndsWith(githubPortLower(asset->name), ".nro") &&
           asset->digest == installedHash;
}

inline bool githubPortTagMatches(const std::string& installed, const std::string& tag) {
    return !installed.empty() && (installed == tag ||
        (isComparablePortVersion(installed) && isComparablePortVersion(tag) && trimVersion(installed) == trimVersion(tag)));
}

// A published tag matching the catalog's exact version is additional project
// identity evidence. Never compare unrelated numeric version prefixes.
inline std::string githubPortUniqueVersionRepo(const std::vector<GitHubPortSource>& sources,
                                               const std::string& version) {
    if (version.empty()) return {};
    std::string repo;
    for (const auto& source : sources) {
        const bool matches = std::any_of(source.releaseTags.begin(), source.releaseTags.end(), [&](const std::string& tag) {
            return githubPortTagMatches(version, tag);
        });
        const bool alias = std::any_of(source.catalogAliases.begin(), source.catalogAliases.end(), [&](const GitHubPortCatalogAlias& item) {
            return item.version == version;
        });
        if (!matches && !alias) continue;
        if (!repo.empty() && githubPortLower(repo) != githubPortLower(source.repo)) return {};
        repo = source.repo;
    }
    return repo;
}

// Audited, source-backed aliases only. A version family is repository evidence
// but never substituted for an exact release tag during archive verification.
inline std::string githubPortExactCatalogTag(const std::vector<GitHubPortSource>& sources,
                                             const std::string& repo, const std::string& version) {
    std::string tag;
    for (const auto& source : sources) {
        if (githubPortLower(source.repo) != githubPortLower(repo)) continue;
        for (const auto& alias : source.catalogAliases) {
            if (!alias.exact || alias.version != version) continue;
            if (!tag.empty() && tag != alias.tag) return {};
            tag = alias.tag;
        }
    }
    return tag;
}

inline std::string githubPortUniqueCatalogProject(const std::vector<GitHubPortSource>& sources) {
    std::string repo;
    for (const auto& source : sources) {
        if (!source.catalogProjectMatch) continue;
        if (!repo.empty() && githubPortLower(repo) != githubPortLower(source.repo)) return {};
        repo = source.repo;
    }
    return repo;
}

inline std::string githubPortUniqueTitleIdRepo(const std::vector<GitHubPortSource>& sources,
                                               const std::string& titleId) {
    if (titleId.size() != 16 || titleId.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) return {};
    const auto key = githubPortLower(titleId);
    std::string repo;
    for (const auto& source : sources) {
        const bool matches = std::any_of(source.releaseAssetTitleIds.begin(), source.releaseAssetTitleIds.end(), [&](const std::string& id) {
            return githubPortLower(id) == key;
        });
        if (!matches) continue;
        if (!repo.empty() && githubPortLower(repo) != githubPortLower(source.repo)) return {};
        repo = source.repo;
    }
    return repo;
}

inline std::string githubPortUniqueCommitRepo(const std::vector<GitHubPortSource>& sources,
                                              const std::string& catalogIdentifierText) {
    const auto text = githubPortLower(catalogIdentifierText);
    std::string repo;
    for (const auto& source : sources) {
        bool matches = false;
        for (const auto& id : source.verifiedCommitIds) {
            auto pos = text.find(githubPortLower(id));
            if (pos == std::string::npos) continue;
            const auto end = pos + id.size();
            if (pos && std::isalnum(static_cast<unsigned char>(text[pos - 1]))) continue;
            if (end < text.size() && std::isalnum(static_cast<unsigned char>(text[end]))) continue;
            matches = true;
            break;
        }
        if (!matches) continue;
        if (!repo.empty() && githubPortLower(repo) != githubPortLower(source.repo)) return {};
        repo = source.repo;
    }
    return repo;
}

inline bool githubPortLedgerBundle(const nlohmann::json& root, const std::string& topic) {
    if (!root.is_object() || !root.contains("entries") || !root["entries"].is_array()) return false;
    for (const auto& entry : root["entries"])
        if (githubPortSourceString(entry, "topic_id") == topic) return entry.value("publisher_bundle", false);
    return false;
}

inline std::string githubPortLedgerTitleId(const nlohmann::json& root, const std::string& topic) {
    if (!root.is_object() || !root.contains("entries") || !root["entries"].is_array()) return {};
    for (const auto& entry : root["entries"])
        if (githubPortSourceString(entry, "topic_id") == topic) return githubPortSourceString(entry, "title_id");
    return {};
}

} // namespace catalog




