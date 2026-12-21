#pragma once

#include "github_port_source.hpp"
#include "homebrew_package.hpp"
#include "../installer/installed_ports.h"
#include "../net/http_client.h"
#include "../utils/app_paths.h"
#include "../utils/file_ops.h"

namespace catalog {

inline constexpr char GitHubPortIndexUrl[] = "https://raw.githubusercontent.com/JohnUzoka/portzone-nx/main/store/sphaira.json";

inline std::vector<std::string> registeredGitHubPortNros(const installer::InstalledPort& port) {
    std::vector<std::string> nros;
    for (const auto& file : port.files) {
        std::error_code ec;
        if (file.rfind("sdmc:/",0) != 0 || !githubPortSafeRelative(file.substr(6)) ||
            homebrew::checkInstallPath(file.substr(6)).verdict != homebrew::PathVerdict::Allowed ||
            githubPortLower(file).rfind("sdmc:/atmosphere/",0) == 0 ||
            githubPortLower(file).rfind("sdmc:/config/",0) == 0 ||
            !githubPortEndsWith(githubPortLower(file), ".nro") || !std::filesystem::is_regular_file(file, ec)) continue;
        nros.push_back(file);
    }
    return nros;
}

struct GitHubPortPreparation {
    GitHubPortSource source;
    GitHubPortReleaseAsset newAsset;
    GitHubPortInventory newInventory;
    GitHubPortDiff diff;
    std::string version, installedNro, directory, download, error;
    std::vector<std::string> externalAssets;
    std::vector<GitHubPortCompanionFile> companions;
    bool ready = false;
};

inline std::string githubPortJsonString(const nlohmann::json& j, const char* key) {
    return j.is_object() && j.contains(key) && j[key].is_string() ? j[key].get<std::string>() : std::string{};
}

inline GitHubPortPreparation prepareGitHubPortUpdate(const installer::InstalledPort& port, const std::string& explicitRepo,
                                                      const std::string& originalPath, const std::string& replacementPath,
                                                      const std::string& verifyPath, const std::string& explicitTag = {}) {
    GitHubPortPreparation plan;
    auto fail = [&](const std::string& error) { plan.error = error; return plan; };
    const auto nros = registeredGitHubPortNros(port);
    if (nros.empty() || (port.version.empty() && port.github_tag.empty() && explicitTag.empty())) return fail("No registered NRO and installed release tag to verify");
    const auto preferred = githubPortRepoFromInput(explicitRepo.empty() ? port.github_repo : explicitRepo);
    if (!explicitRepo.empty() && preferred.empty()) return fail("Enter a GitHub owner/repository URL");
    net::HttpClient http;
    http.setMaxResponseBytes(8 * 1024 * 1024);
    auto index = http.httpGet(GitHubPortIndexUrl);
    const auto sources = index.status_code == 200
        ? githubPortSources(nlohmann::json::parse(index.body, nullptr, false)) : std::vector<GitHubPortSource>{};
    std::vector<std::pair<GitHubPortSource, std::string>> matches;
    for (const auto& file : nros) {
        const auto candidate = githubPortFindSource(sources, file, preferred);
        if (candidate) matches.emplace_back(*candidate, file);
    }
    if (matches.empty() && !preferred.empty() && nros.size() == 1) matches.emplace_back(GitHubPortSource{preferred, nros.front(), {}}, nros.front());
    if (matches.size() != 1) return fail(matches.empty()
        ? "No unambiguous upstream repository found. Enter the GitHub project manually."
        : "Multiple registered programs or repositories match. A reviewed migration is needed.");
    plan.source = matches.front().first;
    plan.installedNro = matches.front().second;
    plan.directory = plan.installedNro.substr(0,plan.installedNro.find_last_of('/'));
    const auto nro = githubPortBasename(plan.installedNro);
    if (githubPortLower(plan.directory) == "sdmc:/switch") return fail("Shared switch directory needs a reviewed single-file migration");
    const auto api = "https://api.github.com/repos/" + plan.source.repo + "/releases";
    const auto latestResponse = http.httpGet(api + "/latest");
    const auto latest = nlohmann::json::parse(latestResponse.body, nullptr, false);
    plan.version = githubPortJsonString(latest, "tag_name");
    if (latestResponse.status_code != 200 || plan.version.empty()) return fail("GitHub latest release lookup failed for " + plan.source.repo);
    std::string installedTag = !explicitTag.empty() ? explicitTag : (port.github_tag.empty() ? port.version : port.github_tag);
    if (explicitTag.empty() && port.github_tag.empty()) {
        for (const auto& reviewed : githubPortRecipes())
            if (githubPortLower(reviewed.repo) == githubPortLower(plan.source.repo) && port.version == reviewed.version) installedTag = reviewed.tag;
    }
    if (githubPortTagMatches(installedTag, plan.version)) return fail("The installed release is already current: " + plan.version);
    const auto ordering = comparePortVersions(plan.version, installedTag);
    if (ordering == -1 || ordering == 0) return fail("GitHub release is not newer than the installed release");
    // Match the exact recorded tag or its standard v-prefixed numeric equivalent.
    // Release dates alone do not identify the original installed program.
    nlohmann::json original;
    size_t matchesOld = 0;
    const auto tagSafe = installedTag.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.") == std::string::npos;
    if (tagSafe) {
        std::vector<std::string> tagCandidates{installedTag};
        if (explicitTag.empty() && port.github_tag.empty() && isComparablePortVersion(installedTag)) {
            const auto alias = installedTag.front() == 'v' ? installedTag.substr(1) : "v" + installedTag;
            if (alias != installedTag) tagCandidates.push_back(alias);
        }
        for (const auto& tag : tagCandidates) {
            const auto response = http.httpGet(api + "/tags/" + tag);
            if (response.status_code == 404) continue;
            const auto release = nlohmann::json::parse(response.body, nullptr, false);
            if (response.status_code != 200 || githubPortJsonString(release,"tag_name") != tag)
                return fail("GitHub original release lookup failed");
            original = release;
            ++matchesOld;
        }
    }
    // Fall back to the recent history for nonstandard tags or numeric aliasing.
    if (matchesOld == 0) {
        for (int page = 1; page <= 3; ++page) {
            const auto response = http.httpGet(api + "?per_page=30&page=" + std::to_string(page));
            const auto history = nlohmann::json::parse(response.body, nullptr, false);
            if (response.status_code != 200 || !history.is_array()) return fail("GitHub release history lookup failed");
            for (const auto& release : history) {
                if (githubPortTagMatches(installedTag, githubPortJsonString(release,"tag_name"))) {
                    original = release;
                    ++matchesOld;
                }
            }
            if (history.size() < 30) break;
        }
    }
    if (matchesOld != 1) return fail("Cannot identify exactly one original GitHub release for " + installedTag);
    const auto oldDate = githubPortJsonString(original,"published_at"), newDate = githubPortJsonString(latest,"published_at");
    if (oldDate.empty() || newDate.empty() || newDate <= oldDate) return fail("Release chronology is unresolved or older");
    const auto oldAsset = githubPortReleaseAsset(original, plan.source, nro);
    const auto newAsset = githubPortReleaseAsset(latest, plan.source, nro);
    if (!oldAsset || !newAsset) return fail("Release has missing, ambiguous or unauthenticated Switch assets");
    uint64_t freeBytes = 0, totalBytes = 0;
    if (!util::getStorageSpace(TSNX_SD_ROOT, freeBytes, totalBytes) ||
        oldAsset->size > freeBytes || newAsset->size > freeBytes - oldAsset->size)
        return fail("Insufficient or unknown SD storage for release comparison");
    plan.newAsset = *newAsset;
    plan.download = replacementPath;
    if (!http.downloadToFile(oldAsset->url, originalPath, nullptr, 1800) ||
        !http.downloadToFile(newAsset->url, replacementPath, nullptr, 1800)) return fail("Cannot download both upstream release assets");
    GitHubPortInventory oldInventory;
    if (!githubPortInventory(originalPath, oldAsset->name, nro, oldAsset->digest, oldInventory, plan.error) ||
        !githubPortInventory(replacementPath, newAsset->name, nro, newAsset->digest, plan.newInventory, plan.error) ||
        !githubPortVerifyInstalledNro(oldInventory, originalPath, plan.installedNro, verifyPath, plan.error)) return plan;
    std::map<std::string, GitHubPortReleaseAsset> oldShaders, newShaders;
    if (!githubPortShaderAssets(original, plan.source, oldShaders, plan.error) ||
        !githubPortShaderAssets(latest, plan.source, newShaders, plan.error) ||
        !githubPortMergeShaderAssets(oldInventory, oldShaders, plan.error) ||
        !githubPortMergeShaderAssets(plan.newInventory, newShaders, plan.error)) return plan;
    plan.diff = githubPortCompare(oldInventory, plan.newInventory);
    plan.externalAssets = githubPortExternalAssets(plan.directory, oldInventory, plan.error);
    for (const auto& file : port.files) {
        if (file.rfind(plan.directory + "/",0) == 0 || githubPortDocumentation(file) || githubPortEndsWith(githubPortLower(file), ".nsp")) continue;
        plan.externalAssets.push_back(file);
    }
    if (!plan.error.empty()) return plan;
    if (!plan.diff.compatible() || !plan.externalAssets.empty()) return fail("Release needs review before updating. See the detected file changes.");
    for (const auto& path : plan.diff.replacements)
        if (homebrew::checkInstallPath(plan.directory.substr(6) + "/" + path).verdict != homebrew::PathVerdict::Allowed)
            return fail("Update path is outside the normal homebrew area: " + path);
    if (!githubPortVerifyPackFiles(plan.directory, oldInventory, plan.diff, plan.error)) return plan;
    // Staging must fit while the download and existing installation coexist.
    uint64_t stageBytes = 0;
    for (const auto& path : plan.diff.replacements) {
        const auto entry = plan.newInventory.members.find(githubPortLower(path));
        if (entry == plan.newInventory.members.end() || entry->second.size > UINT64_MAX - stageBytes)
            return fail("Cannot establish update staging size");
        stageBytes += entry->second.size;
    }
    for (const auto& path : plan.diff.replacements) {
        const auto asset = newShaders.find(githubPortLower(path));
        if (asset == newShaders.end()) continue;
        if (asset->second.size > UINT64_MAX - stageBytes) return fail("Cannot establish companion download size");
        stageBytes += asset->second.size;
    }
    if (!util::getStorageSpace(TSNX_SD_ROOT, freeBytes, totalBytes) || stageBytes > freeBytes)
        return fail("Insufficient or unknown SD storage for update staging");
    for (const auto& path : plan.diff.replacements) {
        const auto asset = newShaders.find(githubPortLower(path));
        if (asset == newShaders.end()) continue;
        const auto temporary = replacementPath + ".shader-" + std::to_string(plan.companions.size());
        plan.companions.push_back({path, temporary, asset->second.digest});
        if (!http.downloadToFile(asset->second.url, temporary, nullptr, 1800)) return fail("Shader companion download failed: " + path);
    }
    plan.ready = true;
    return plan;
}

inline bool applyPreparedGitHubPortUpdate(const GitHubPortPreparation& plan, const installer::InstalledPort& port,
                                          std::vector<std::string>& written, std::string& error) {
    if (!plan.ready) { error = "Update has not passed compatibility checks"; return false; }
    const bool standalone = githubPortEndsWith(githubPortLower(plan.newAsset.name), ".nro");
    std::vector<std::string> archiveFiles;
    for (const auto& path : plan.diff.replacements)
        if (std::none_of(plan.companions.begin(), plan.companions.end(), [&](const auto& file) { return file.relative == path; })) archiveFiles.push_back(path);
    GitHubPortRecipe recipe{plan.source.repo.c_str(), port.version.c_str(), plan.version.c_str(), plan.version.c_str(),
        plan.newAsset.name.c_str(), plan.newAsset.digest.c_str(), plan.newInventory.nro.c_str(), plan.newInventory.prefix.c_str(),
        standalone ? std::vector<std::string>{} : archiveFiles};
    return applyGitHubPortAsset(recipe, plan.download, plan.directory, written, error,
        [&](const auto& paths) { return installer::InstalledPorts::instance().recordGitHubUpdate(port, plan.version, paths, plan.source.repo, plan.version); }, plan.companions);
}

} // namespace catalog
