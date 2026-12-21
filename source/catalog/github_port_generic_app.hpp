#pragma once

#include "github_port_source.hpp"
#include "homebrew_package.hpp"
#include "local_port_identity.hpp"
#include "../installer/installed_ports.h"
#include "../net/http_client.h"
#include "../utils/app_paths.h"
#include "../utils/file_ops.h"

namespace catalog {

inline constexpr char GitHubPortIndexUrl[] = "https://raw.githubusercontent.com/JohnUzoka/portzone-nx/main/store/sphaira.json";
inline constexpr char GitHubPortHomebrewUrl[] = "https://raw.githubusercontent.com/Langegen/switch-game-collection/main/homebrew.json";
inline constexpr char GitHubPortHbasUrl[] = "https://switch.cdn.fortheusers.org/repo.json";
inline constexpr char GitHubPortDailyUrl[] = "https://raw.githubusercontent.com/StarkillerVv/switch-ports-daily/main/catalogue-data.json";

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
    std::vector<std::string> candidateRepos;
    std::vector<GitHubPortCompanionFile> companions;
    bool ready = false;
    bool independentProgram = false;
};

inline std::string githubPortJsonString(const nlohmann::json& j, const char* key) {
    return j.is_object() && j.contains(key) && j[key].is_string() ? j[key].get<std::string>() : std::string{};
}

inline GitHubPortPreparation prepareGitHubPortUpdate(const installer::InstalledPort& port, const std::string& explicitRepo,
                                                      const std::string& originalPath, const std::string& replacementPath,
                                                      const std::string& verifyPath, const std::string& explicitTag = {}, const std::string& selectedProgram = {}) {
    GitHubPortPreparation plan;
    auto fail = [&](const std::string& error) { plan.error = error; return plan; };
    const auto allNros = registeredGitHubPortNros(port);
    if (allNros.empty()) return fail("No registered NRO to verify");
    std::vector<std::string> nros = allNros;
    if (!selectedProgram.empty()) {
        if (std::find(nros.begin(), nros.end(), selectedProgram) == nros.end()) return fail("Selected NRO is no longer registered");
        nros = {selectedProgram};
    }
    plan.independentProgram = allNros.size() > 1;
    if (nros.size() != 1) return fail("Select an individual executable in this bundle");
    const auto state = port.github_programs.find(nros.front());
    const auto preferred = githubPortRepoFromInput(!explicitRepo.empty() ? explicitRepo :
        (state != port.github_programs.end() ? state->second.repo : (plan.independentProgram ? std::string{} : port.github_repo)));
    if (!explicitRepo.empty() && preferred.empty()) return fail("Enter a GitHub owner/repository URL");
    net::HttpClient http;
    http.setMaxResponseBytes(8 * 1024 * 1024);
    auto index = http.httpGet(GitHubPortIndexUrl);
    auto sources = index.status_code == 200
        ? githubPortSources(nlohmann::json::parse(index.body, nullptr, false)) : std::vector<GitHubPortSource>{};
    // Prefer exact marker identity from the port-curated source; only expand
    // to the two homebrew catalogs if it cannot resolve the program.
    auto candidate = githubPortFindSource(sources, nros.front(), preferred);
    if (!candidate) {
        for (const auto& source : {std::make_pair(GitHubPortHomebrewUrl,false),std::make_pair(GitHubPortHbasUrl,true)}) {
            auto response = http.httpGet(source.first);
            if (response.status_code != 200) continue;
            auto more = githubPortHomebrewSources(nlohmann::json::parse(response.body,nullptr,false),source.second);
            sources.insert(sources.end(),more.begin(),more.end());
        }
        candidate = githubPortFindSource(sources,nros.front(),preferred);
    }
    if (!candidate && !plan.independentProgram) {
        auto daily = http.httpGet(GitHubPortDailyUrl);
        if (daily.status_code == 200) {
            auto more = githubPortDailySources(nlohmann::json::parse(daily.body,nullptr,false));
            sources.insert(sources.end(),more.begin(),more.end());
        }
        candidate = githubPortFindSourceByTitle(sources,port.title,preferred);
    }
    if (!candidate) {
        std::ifstream ledger("romfs:/ports/github-upstream-candidates.json",std::ios::binary);
#ifndef __SWITCH__
        if (!ledger) ledger.open("resources/ports/github-upstream-candidates.json",std::ios::binary);
#endif
        const auto candidates = ledger ? githubPortLedgerSources(nlohmann::json::parse(ledger,nullptr,false),port.topic_id) : std::vector<GitHubPortSource>{};
        candidate = githubPortFindSource(candidates,nros.front(),preferred);
        std::map<std::string,GitHubPortSource> unique;
        for (const auto& source : candidates) {
            if (!preferred.empty() && githubPortLower(source.repo) != githubPortLower(preferred)) continue;
            unique.emplace(githubPortLower(source.repo),source);
        }
        for (const auto& [key,source] : unique) plan.candidateRepos.push_back(source.repo);
        if (!candidate && unique.size() == 1 && (!plan.independentProgram || !preferred.empty())) candidate = unique.begin()->second;
    }
    if (!candidate && !preferred.empty()) candidate = GitHubPortSource{preferred,nros.front(),{},port.title};
    if (!candidate) return fail("No unambiguous upstream repository found. Enter the GitHub project manually.");
    plan.source = *candidate;
    plan.installedNro = nros.front();
    plan.directory = plan.installedNro.substr(0,plan.installedNro.find_last_of('/'));
    const auto nro = githubPortBasename(plan.installedNro);
    const bool sharedDirectory = githubPortLower(plan.directory) == "sdmc:/switch";
    const auto programTag = state == port.github_programs.end() ? std::string{} : state->second.tag;
    std::string installedTag = !explicitTag.empty() ? explicitTag : programTag;
    if (installedTag.empty() && !plan.independentProgram) installedTag = port.github_tag.empty() ? port.version : port.github_tag;
    if (installedTag.empty()) {
        std::ifstream in(plan.installedNro,std::ios::binary);
        installedTag = in ? localNroVersion(in, "") : std::string{};
    }
    if (installedTag.empty()) return fail("No original release tag in the port registry or NRO. Enter the upstream tag manually.");
    const auto api = "https://api.github.com/repos/" + plan.source.repo + "/releases";
    const auto latestResponse = http.httpGet(api + "/latest");
    const auto latest = nlohmann::json::parse(latestResponse.body, nullptr, false);
    plan.version = githubPortJsonString(latest, "tag_name");
    if (latestResponse.status_code != 200 || plan.version.empty()) return fail("GitHub latest release lookup failed for " + plan.source.repo);
    if (explicitTag.empty() && programTag.empty() && port.github_tag.empty() && !plan.independentProgram) {
        for (const auto& reviewed : githubPortRecipes())
            if (githubPortLower(reviewed.repo) == githubPortLower(plan.source.repo) && port.version == reviewed.version) installedTag = reviewed.tag;
    }
    if (githubPortTagMatches(installedTag, plan.version)) return fail("Recorded version matches latest release (installed executable not yet verified): " + plan.version);
    const auto ordering = comparePortVersions(plan.version, installedTag);
    if (ordering == -1 || ordering == 0) return fail("GitHub release is not newer than the installed release");
    // Match the exact recorded tag or its standard v-prefixed numeric equivalent.
    // Release dates alone do not identify the original installed program.
    nlohmann::json original;
    size_t matchesOld = 0;
    const auto tagSafe = installedTag.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.") == std::string::npos;
    if (tagSafe) {
        std::vector<std::string> tagCandidates{installedTag};
        if (explicitTag.empty() && programTag.empty() && port.github_tag.empty() && isComparablePortVersion(installedTag)) {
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
    if (sharedDirectory) {
        // A shared switch directory may only receive a single-file NRO update.
        // The entire directory contains unrelated programs and is never scanned or modified.
        if (!githubPortEndsWith(githubPortLower(oldAsset->name),".nro") || !githubPortEndsWith(githubPortLower(newAsset->name),".nro") ||
            !oldShaders.empty() || !newShaders.empty() || plan.diff.replacements != std::vector<std::string>{nro})
            return fail("Shared switch directory requires a reviewed single-executable migration");
    } else plan.externalAssets = githubPortExternalAssets(plan.directory, oldInventory, plan.error);
    for (const auto& file : port.files) {
        if ((!sharedDirectory && file.rfind(plan.directory + "/",0) == 0) || file == plan.installedNro || githubPortDocumentation(file) || githubPortEndsWith(githubPortLower(file), ".nsp")) continue;
        bool sibling = false;
        for (const auto& other : allNros) {
            if (other == plan.installedNro) continue;
            if (file == other && sharedDirectory) sibling = true;
            const auto directory = other.substr(0,other.find_last_of('/'));
            if (directory != plan.directory && directory != "sdmc:/switch" &&
                directory.rfind(plan.directory + "/",0) != 0 && plan.directory.rfind(directory + "/",0) != 0 &&
                file.rfind(directory + "/",0) == 0) sibling = true;
        }
        if (sibling) continue;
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
        [&](const auto& paths) { return installer::InstalledPorts::instance().recordGitHubUpdate(port, plan.version, paths, plan.source.repo, plan.version, plan.installedNro, plan.independentProgram); }, plan.companions);
}

} // namespace catalog




