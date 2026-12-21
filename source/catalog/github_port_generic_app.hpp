#pragma once

#include "github_port_source.hpp"
#include "homebrew_package.hpp"
#include "local_port_identity.hpp"
#include "../installer/installed_ports.h"
#include "../net/http_client.h"
#include "../utils/app_paths.h"
#include "../utils/file_ops.h"
#include "../utils/sevenzip_utils.h"
#include "../utils/extraction_journal.h"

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
    GitHubPortInventory newInventory, originalInventory;
    GitHubPortDiff diff;
    std::string version, originalVersion, installedNro, installedDigest, directory, download, error;
    std::vector<std::string> externalAssets;
    std::vector<std::string> candidateRepos;
    std::vector<std::string> retainedRemoved, preservedConfigs;
    std::vector<std::string> updatedPrograms;
    std::vector<GitHubPortCompanionFile> companions;
    std::vector<GitHubPortRemoval> removals;
    std::vector<std::string> temporaryFiles, temporaryDirectories;
    bool ready = false;
    bool latestTagMatches = false;
    bool independentProgram = false;
    bool externalAssetsCompatible = false;
    bool rebuildShadersOnLaunch = false;
    std::string compatibilitySource;
};

// The exact reviewed 7z asset contains one NRO. Authenticate the archive
// before invoking the existing 7-Zip decoder, and independently authenticate
// the extracted executable before reusing the normal NRO transaction.
inline bool githubPortUnwrapReviewed7z(const std::string& archive, const std::string& directory,
                                       const std::string& member, const std::string& archiveDigest,
                                       const std::string& memberDigest, uint64_t memberSize,
                                       GitHubPortPreparation& plan, std::string& output) {
    std::string hash;
    if (!githubPortSafeRelative(member) || member.find('/') != std::string::npos ||
        !githubPortEndsWith(githubPortLower(member),".nro") || memberSize == 0 ||
        !util::hashFile(archive,&hash,nullptr) || hash != archiveDigest) {
        plan.error = "Reviewed 7z archive checksum or member metadata mismatch"; return false;
    }
    size_t files = 0;
    bool valid = true;
    if (!util::iterate7zArchiveEntries(archive,[&](const std::string& name,bool isDir) {
        if (isDir || name != member || ++files != 1) valid = false;
        return valid;
    }) || !valid || files != 1) {
        plan.error = "Reviewed 7z does not contain exactly the expected executable"; return false;
    }
    std::error_code ec;
    if (!std::filesystem::create_directory(directory,ec) || ec) {
        plan.error = "Temporary member directory already exists or could not be created"; return false;
    }
    output = directory + "/" + member;
    plan.temporaryDirectories.push_back(directory);
    plan.temporaryFiles.push_back(output);
    util::ExtractionJournal journal;
    if (!util::extract7zArchive(archive,directory,{},std::make_shared<std::atomic<bool>>(false),plan.error,
                               nullptr,nullptr,{},&journal)) {
        journal.rollback(); return false;
    }
    if (std::filesystem::file_size(output,ec) != memberSize || ec ||
        !util::hashFile(output,&hash,nullptr) || hash != memberDigest) {
        plan.error = "Extracted 7z executable checksum mismatch"; return false;
    }
    return true;
}

inline std::string githubPortJsonString(const nlohmann::json& j, const char* key) {
    return j.is_object() && j.contains(key) && j[key].is_string() ? j[key].get<std::string>() : std::string{};
}

inline GitHubPortPreparation prepareGitHubPortUpdate(const installer::InstalledPort& port, const std::string& explicitRepo,
                                                      const std::string& originalPath, const std::string& replacementPath,
                                                      const std::string& verifyPath, const std::string& explicitTag = {}, const std::string& selectedProgram = {},
                                                      const std::function<void(const std::string&)>& progress = {},
                                                      const std::atomic<bool>* cancelFlag = nullptr, const std::string& publisher = {}, const std::string& titleId = {}) {
    GitHubPortPreparation plan;
    auto fail = [&](const std::string& error) { plan.error = error; return plan; };
    auto stage = [&](const std::string& text) { if (progress) progress(text); };
    stage("Identifying installed executable and upstream repository");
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
    std::string installedHash;
    if (!util::hashFile(nros.front(), &installedHash, nullptr)) return fail("Cannot hash installed NRO");
    plan.installedDigest = installedHash;
    std::ifstream hints("romfs:/ports/github-upstream-release-pairs.json",std::ios::binary);
#ifndef __SWITCH__
    if (!hints) hints.open("resources/ports/github-upstream-release-pairs.json",std::ios::binary);
#endif
    const auto hintData = hints ? nlohmann::json::parse(hints,nullptr,false) : nlohmann::json{};
    auto preferred = githubPortRepoFromInput(!explicitRepo.empty() ? explicitRepo :
        (state != port.github_programs.end() ? state->second.repo : (plan.independentProgram ? std::string{} : port.github_repo)));
    if (!explicitRepo.empty() && preferred.empty()) return fail("Enter a GitHub owner/repository URL");
    if (preferred.empty()) preferred = githubPortReviewedRepo(hintData,port.topic_id,port.version,
                                                               githubPortBasename(nros.front()),installedHash);
    std::ifstream ledger("romfs:/ports/github-upstream-candidates.json",std::ios::binary);
#ifndef __SWITCH__
    if (!ledger) ledger.open("resources/ports/github-upstream-candidates.json",std::ios::binary);
#endif
    const auto ledgerData = ledger ? nlohmann::json::parse(ledger,nullptr,false) : nlohmann::json{};
    const auto ledgerSources = githubPortLedgerSources(ledgerData,port.topic_id);
    const auto actualPublisher = publisher.empty() ? githubPortLedgerPublisher(ledgerData,port.topic_id) : publisher;
    preferred = githubPortCanonicalRepo(ledgerData, preferred);
    const auto publisherSources = githubPortPublisherSources(ledgerSources,actualPublisher);
    const auto& scopedSources = publisherSources.empty() ? ledgerSources : publisherSources;
    if (preferred.empty()) {
        if (!plan.independentProgram) preferred = githubPortUniquePublisherRepo(ledgerSources,actualPublisher);
        if (preferred.empty() && !plan.independentProgram && !githubPortLedgerBundle(ledgerData, port.topic_id)) {
            preferred = githubPortUniqueTitleIdRepo(scopedSources, titleId.empty() ? githubPortLedgerTitleId(ledgerData,port.topic_id) : titleId);
            if (preferred.empty()) preferred = githubPortUniqueCommitRepo(scopedSources,port.version + " " + port.title);
            if (preferred.empty()) preferred = githubPortUniqueCatalogProject(scopedSources);
            if (preferred.empty()) preferred = githubPortUniqueVersionRepo(scopedSources,port.version);
        }
        if (preferred.empty()) {
            const auto marker = githubPortFindSource(scopedSources,nros.front(),{});
            if (marker) preferred = marker->repo;
        }
    }
    net::HttpClient http;
    http.setCancelFlag(cancelFlag);
    http.setMaxResponseBytes(8 * 1024 * 1024);
    auto download = [&](const std::string& url, const std::string& path, const std::string& label) {
        stage(label);
        int lastPercent = -5;
        http.setProgressCallback([&](int64_t total, int64_t done) {
            if (total <= 0 || done < 0) return;
            const int percent = static_cast<int>(std::min(100.0, 100.0 * static_cast<double>(done) / static_cast<double>(total)));
            if (percent >= lastPercent + 5 || percent == 100) {
                if (percent == lastPercent) return;
                lastPercent = percent;
                stage(label + " (" + std::to_string(percent) + "%)");
            }
        });
        const bool ok = http.downloadToFile(url, path, cancelFlag, 1800);
        http.setProgressCallback(nullptr);
        return ok;
    };
    auto index = http.httpGet(GitHubPortIndexUrl);
    auto sources = index.status_code == 200
        ? githubPortSources(nlohmann::json::parse(index.body, nullptr, false)) : std::vector<GitHubPortSource>{};
    for (auto& source : sources) source.repo = githubPortCanonicalRepo(ledgerData, source.repo);
    // Prefer exact marker identity from the port-curated source; only expand
    // to the two homebrew catalogs if it cannot resolve the program.
    auto candidate = githubPortFindSource(sources, nros.front(), preferred);
    if (!candidate) {
        for (const auto& source : {std::make_pair(GitHubPortHomebrewUrl,false),std::make_pair(GitHubPortHbasUrl,true)}) {
            auto response = http.httpGet(source.first);
            if (response.status_code != 200) continue;
            auto more = githubPortHomebrewSources(nlohmann::json::parse(response.body,nullptr,false),source.second);
            for (auto& item : more) item.repo = githubPortCanonicalRepo(ledgerData, item.repo);
            sources.insert(sources.end(),more.begin(),more.end());
        }
        candidate = githubPortFindSource(sources,nros.front(),preferred);
    }
    if (!candidate && !plan.independentProgram) {
        auto daily = http.httpGet(GitHubPortDailyUrl);
        if (daily.status_code == 200) {
            auto more = githubPortDailySources(nlohmann::json::parse(daily.body,nullptr,false));
            for (auto& item : more) item.repo = githubPortCanonicalRepo(ledgerData, item.repo);
            sources.insert(sources.end(),more.begin(),more.end());
        }
        candidate = githubPortFindSourceByTitle(sources,port.title,preferred);
    }
    if (!candidate) {
        const auto& candidates = ledgerSources;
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
    if (explicitTag.empty() && programTag.empty() && port.github_tag.empty() && !plan.independentProgram) {
        const auto alias = githubPortExactCatalogTag(ledgerSources, plan.source.repo, port.version);
        if (!alias.empty()) installedTag = alias;
    }
    std::string embeddedTag;
    if (explicitTag.empty()) {
        std::ifstream in(plan.installedNro,std::ios::binary);
        embeddedTag = in ? localNroVersion(in, "") : std::string{};
        if (installedTag.empty()) installedTag = embeddedTag;
    }
    const auto hint = githubPortReleaseHint(hintData,port.topic_id,plan.source.repo,port.version,nro,installedHash,
                                             !explicitTag.empty() ? explicitTag : programTag);
    if (hint && explicitTag.empty() && programTag.empty() && port.github_tag.empty())
        installedTag = hint->oldTag;
    const auto api = "https://api.github.com/repos/" + plan.source.repo + "/releases";
    stage("Checking GitHub release history");
    const auto latestResponse = http.httpGet(api + "/latest");
    const auto latest = nlohmann::json::parse(latestResponse.body, nullptr, false);
    plan.version = githubPortJsonString(latest, "tag_name");
    if (latestResponse.status_code != 200 || plan.version.empty()) return fail("GitHub latest release lookup failed for " + plan.source.repo);
    if (explicitTag.empty() && programTag.empty() && port.github_tag.empty() && !plan.independentProgram) {
        for (const auto& reviewed : githubPortRecipes())
            if (githubPortLower(reviewed.repo) == githubPortLower(plan.source.repo) && port.version == reviewed.version) installedTag = reviewed.tag;
    }
    // Match the exact recorded tag or its standard v-prefixed numeric equivalent.
    // Release dates alone do not identify the original installed program.
    nlohmann::json original;
    size_t matchesOld = 0;
    const auto tagSafe = installedTag.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.") == std::string::npos;
    if (tagSafe && !installedTag.empty()) {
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
        std::vector<nlohmann::json> digestMatches, embeddedMatches;
        for (int page = 1; page <= 3; ++page) {
            const auto response = http.httpGet(api + "?per_page=30&page=" + std::to_string(page));
            const auto history = nlohmann::json::parse(response.body, nullptr, false);
            if (response.status_code != 200 || !history.is_array()) return fail("GitHub release history lookup failed");
            for (const auto& release : history) {
                const auto releaseTag = githubPortJsonString(release,"tag_name");
                if (explicitTag.empty() && githubPortReleaseMatchesInstalledNro(release, plan.source, nro, installedHash))
                    digestMatches.push_back(release);
                if (!embeddedTag.empty() && githubPortTagMatches(embeddedTag,releaseTag)) embeddedMatches.push_back(release);
                if (githubPortTagMatches(installedTag, releaseTag)) {
                    original = release;
                    ++matchesOld;
                }
            }
            if (history.size() < 30) break;
        }
        if (matchesOld == 0 && digestMatches.size() == 1) {
            original = digestMatches.front();
            matchesOld = 1;
            installedTag = githubPortJsonString(original,"tag_name");
        } else if (matchesOld == 0 && digestMatches.empty() && embeddedMatches.size() == 1) {
            original = embeddedMatches.front();
            matchesOld = 1;
            installedTag = githubPortJsonString(original,"tag_name");
        }
    }
    if (matchesOld != 1) return fail("Cannot identify exactly one original GitHub release for " + installedTag);
    plan.originalVersion = githubPortJsonString(original,"tag_name");
    if (plan.originalVersion == plan.version) {
        plan.latestTagMatches = true;
        if (githubPortReleaseMatchesInstalledNro(latest, plan.source, nro, installedHash))
            return fail("Installed NRO matches latest published release: " + plan.version + ". Companion files have not been compared.");
        return fail("Recorded tag matches latest release: " + plan.version + ". Installed archive identity has not been verified.");
    }
    const auto oldDate = githubPortJsonString(original,"published_at"), newDate = githubPortJsonString(latest,"published_at");
    if (oldDate.empty() || newDate.empty() || newDate <= oldDate) return fail("Release chronology is unresolved or older; recorded tag: " + installedTag);
    auto oldSource = plan.source, newSource = plan.source;
    const bool reviewedOld = hint && githubPortJsonString(original,"tag_name") == hint->oldTag;
    const bool reviewedNew = hint && plan.version == hint->newTag;
    if (reviewedOld) oldSource.asset = hint->oldAsset;
    if (reviewedNew) newSource.asset = hint->newAsset;
    if (reviewedOld && reviewedNew && !hint->blockedReason.empty())
        return fail(hint->blockedReason + "\n" + hint->blockerSource);
    auto oldAsset = githubPortReleaseAsset(original, oldSource, nro, reviewedOld ? hint->oldDigest : std::string{});
    auto newAsset = githubPortReleaseAsset(latest, newSource, nro, reviewedNew ? hint->newDigest : std::string{});
    if (!oldAsset || !newAsset) return fail("Release has missing, ambiguous or unauthenticated Switch assets");
    if ((reviewedOld && (oldAsset->name != hint->oldAsset || oldAsset->digest != hint->oldDigest)) ||
        (reviewedNew && (newAsset->name != hint->newAsset || newAsset->digest != hint->newDigest)))
        return fail("Reviewed upstream release asset changed; review is required");
    uint64_t freeBytes = 0, totalBytes = 0;
    if (!util::getStorageSpace(TSNX_SD_ROOT, freeBytes, totalBytes) ||
        oldAsset->size > freeBytes || newAsset->size > freeBytes - oldAsset->size)
        return fail("Insufficient or unknown SD storage for release comparison");
    plan.newAsset = *newAsset;
    plan.download = replacementPath;
    if (!download(oldAsset->url, originalPath, "Downloading original release")) return fail("Cannot download original GitHub release");
    if (!download(newAsset->url, replacementPath, "Downloading latest release")) return fail("Cannot download latest GitHub release");
    stage("Comparing executable, shaders and bundled assets");
    std::string oldPayload = originalPath, newPayload = replacementPath;
    const bool old7z = githubPortEndsWith(githubPortLower(oldAsset->name),".7z");
    const bool new7z = githubPortEndsWith(githubPortLower(newAsset->name),".7z");
    if (old7z || new7z) {
        if (!old7z || !new7z || !reviewedOld || !reviewedNew || hint->archiveMember != nro ||
            hint->oldMemberDigest.size() != 64 || hint->newMemberDigest.size() != 64)
            return fail("7z migration requires an exact reviewed single-executable pair");
        if (!util::getStorageSpace(TSNX_SD_ROOT,freeBytes,totalBytes) ||
            hint->oldMemberSize > freeBytes || hint->newMemberSize > freeBytes - hint->oldMemberSize)
            return fail("Insufficient SD storage for reviewed 7z members");
        if (!githubPortUnwrapReviewed7z(originalPath,originalPath+".member",nro,oldAsset->digest,
                                       hint->oldMemberDigest,hint->oldMemberSize,plan,oldPayload) ||
            !githubPortUnwrapReviewed7z(replacementPath,replacementPath+".member",nro,newAsset->digest,
                                       hint->newMemberDigest,hint->newMemberSize,plan,newPayload)) return plan;
        oldAsset->name = newAsset->name = nro;
        oldAsset->digest = hint->oldMemberDigest;
        newAsset->digest = hint->newMemberDigest;
        oldAsset->size = hint->oldMemberSize;
        newAsset->size = hint->newMemberSize;
        plan.newAsset = *newAsset;
        plan.download = newPayload;
    }
    std::string rootNro, rootPrefix, rootBase;
    std::vector<std::string> rootFiles;
    if (reviewedOld && reviewedNew && !hint->rootNro.empty() && !hint->rootAssetPrefix.empty()) {
        rootFiles = hint->rootExtraNros;
        rootFiles.push_back(hint->rootNro);
        for (const auto& path : rootFiles) {
            const auto suffix = "/" + path;
            if (!githubPortEndsWith(plan.installedNro,suffix)) continue;
            const auto base = plan.installedNro.substr(0,plan.installedNro.size()-suffix.size());
            const bool validBase = hint->rootParentSwitch
                ? (base == "sdmc:/switch" || base.rfind("sdmc:/switch/",0) == 0)
                : (!plan.independentProgram && base == "sdmc:");
            if (!validBase) continue;
            rootNro = path;
            rootBase = base;
            rootPrefix = hint->rootAssetPrefix;
            break;
        }
    }
    const bool rootLayout = !rootNro.empty();
    if (rootLayout) plan.directory = rootBase;
    GitHubPortInventory oldInventory;
    if (!githubPortInventory(oldPayload, oldAsset->name, nro, oldAsset->digest, oldInventory, plan.error, rootNro, rootPrefix, rootFiles) ||
        !githubPortInventory(newPayload, newAsset->name, nro, newAsset->digest, plan.newInventory, plan.error, rootNro, rootPrefix, rootFiles) ||
        !githubPortVerifyInstalledNro(oldInventory, oldPayload, plan.installedNro, verifyPath, plan.error)) return plan;
    std::map<std::string, GitHubPortReleaseAsset> oldShaders, newShaders;
    if (!githubPortShaderAssets(original, plan.source, oldShaders, plan.error) ||
        !githubPortShaderAssets(latest, plan.source, newShaders, plan.error) ||
        !githubPortMergeShaderAssets(oldInventory, oldShaders, plan.error) ||
        !githubPortMergeShaderAssets(plan.newInventory, newShaders, plan.error)) return plan;
    plan.diff = githubPortCompare(oldInventory, plan.newInventory);
    if (rootLayout) {
        if (!oldShaders.empty() || !newShaders.empty()) return fail("Reviewed SD root layout cannot map separate shader assets");
        plan.externalAssets = githubPortExternalAssets(plan.directory + "/" + rootPrefix, oldInventory, plan.error, rootPrefix);
    } else if (sharedDirectory) {
        // A shared switch directory may only receive a single-file NRO update.
        // The entire directory contains unrelated programs and is never scanned or modified.
        if (!githubPortEndsWith(githubPortLower(oldAsset->name),".nro") || !githubPortEndsWith(githubPortLower(newAsset->name),".nro") ||
            !oldShaders.empty() || !newShaders.empty() || plan.diff.replacements != std::vector<std::string>{nro})
            return fail("Shared switch directory requires a reviewed single-executable migration");
    } else plan.externalAssets = githubPortExternalAssets(plan.directory, oldInventory, plan.error);
    for (const auto& file : port.files) {
        if (rootLayout && (file.rfind(plan.directory + "/" + rootPrefix,0) == 0 ||
            oldInventory.members.count(githubPortLower(file.rfind(plan.directory+"/",0) == 0 ?
                file.substr(plan.directory.size()+1) : std::string{})))) continue;
        if ((!sharedDirectory && !rootLayout && file.rfind(plan.directory + "/",0) == 0) || file == plan.installedNro || githubPortDocumentation(file) || githubPortEndsWith(githubPortLower(file), ".nsp")) continue;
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
    // A maintainer's explicit update instructions for the exact release pair
    // may establish that already-installed original game data remains usable.
    // The verified archive still controls every path written by this updater.
    if (reviewedOld && reviewedNew && !hint->compatibilitySource.empty()) {
        plan.externalAssetsCompatible = hint->externalAllowedPaths.empty() ||
            std::all_of(plan.externalAssets.begin(),plan.externalAssets.end(),[&](const std::string& path) {
                const auto prefix = plan.directory + "/";
                const auto relative = path.rfind(prefix,0) == 0 ? path.substr(prefix.size()) : path;
                return std::any_of(hint->externalAllowedPaths.begin(),hint->externalAllowedPaths.end(),[&](const auto& allowed) {
                    return relative == allowed || (githubPortEndsWith(allowed,"/") && relative.rfind(allowed,0) == 0);
                });
            });
        plan.rebuildShadersOnLaunch = hint->rebuildOnLaunch;
        plan.compatibilitySource = hint->compatibilitySource;
        for (const auto& path : plan.diff.removed)
            if (std::find(hint->retainedRemoved.begin(), hint->retainedRemoved.end(), path) != hint->retainedRemoved.end())
                plan.retainedRemoved.push_back(path);
        plan.diff.retainReviewedFiles(plan.retainedRemoved);
        for (const auto& path : hint->preservedConfigs) {
            if (!githubPortConfigFile(path) || !oldInventory.members.count(githubPortLower(path)) ||
                !plan.newInventory.members.count(githubPortLower(path))) continue;
            const auto replacement = std::find(plan.diff.replacements.begin(),plan.diff.replacements.end(),path);
            if (replacement == plan.diff.replacements.end()) continue;
            plan.diff.replacements.erase(replacement);
            auto& configs = plan.diff.configurations;
            configs.erase(std::remove(configs.begin(),configs.end(),path),configs.end());
            plan.preservedConfigs.push_back(path);
        }
    }
    // Only delete members owned by this installation. The complete old
    // package and every candidate deletion are verified before staging.
    // Shared directories and multi-program bundles never allow automatic deletion.
    const bool fullReplacementArchives = reviewedOld && reviewedNew && !hint->packageRemovalSource.empty() &&
        githubPortEndsWith(githubPortLower(oldAsset->name),".zip") &&
        githubPortEndsWith(githubPortLower(newAsset->name),".zip");
    if (fullReplacementArchives && (!sharedDirectory || rootLayout) && !plan.independentProgram) {
        util::ZipReader removalArchive;
        if (!plan.diff.removed.empty() && !removalArchive.open(originalPath,plan.error)) return plan;
        for (const auto& relative : plan.diff.removed) {
            const auto path = plan.directory + "/" + relative;
            if (!githubPortSafePackageRemoval(relative,hint->removableConfigurations) ||
                std::find(port.files.begin(),port.files.end(),path) == port.files.end() ||
                homebrew::checkInstallPath(path.substr(6)).verdict != homebrew::PathVerdict::Allowed) continue;
            std::string digest;
            if (!githubPortVerifyRemoval(oldInventory, originalPath, plan.directory, relative, verifyPath, plan.error, digest, &removalArchive, hint->removableConfigurations))
                return plan;
            plan.diff.deletions.push_back(relative);
            plan.removals.push_back({relative,digest});
        }
        plan.diff.retainReviewedFiles(plan.diff.deletions);
    }
    if (!plan.diff.compatible() || (!plan.externalAssets.empty() && !plan.externalAssetsCompatible))
        return fail("Release needs review before updating. See the detected file changes.");
    for (const auto& path : plan.diff.replacements)
        if (homebrew::checkInstallPath(rootLayout && plan.directory == "sdmc:" ? path : plan.directory.substr(6) + "/" + path).verdict != homebrew::PathVerdict::Allowed)
            return fail("Update path is outside the normal homebrew area: " + path);
    if (!githubPortVerifyPackFiles(plan.directory, oldInventory, plan.diff, plan.error)) return plan;
    // Several ports ship companion executables in one authenticated ZIP.
    // Verify each installed sibling against the exact old package and record
    // the same new release for every program in that package, even when a
    // particular executable is byte-identical across the two releases.
    if (plan.independentProgram) {
        for (const auto& sibling : allNros) {
            if (sibling == plan.installedNro || sibling.rfind(plan.directory + "/",0) != 0) continue;
            const auto relative = sibling.substr(plan.directory.size()+1);
            if (!oldInventory.members.count(githubPortLower(relative)) ||
                !plan.newInventory.members.count(githubPortLower(relative))) continue;
            auto siblingInventory = oldInventory;
            siblingInventory.nro = relative;
            if (!githubPortVerifyInstalledNro(siblingInventory,oldPayload,sibling,verifyPath,plan.error)) return plan;
            plan.updatedPrograms.push_back(sibling);
        }
    }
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
        if (!download(asset->second.url, temporary, "Downloading shader companion")) return fail("Shader companion download failed: " + path);
    }
    if (cancelFlag && cancelFlag->load()) return fail("GitHub update check cancelled");
    plan.originalInventory = std::move(oldInventory);
    stage("Compatibility checks complete");
    plan.ready = true;
    return plan;
}

inline bool applyPreparedGitHubPortUpdate(const GitHubPortPreparation& plan, const installer::InstalledPort& port,
                                          std::vector<std::string>& written, std::string& error) {
    if (!plan.ready) { error = "Update has not passed compatibility checks"; return false; }
    // The user may leave the review dialog open before choosing to install.
    // Revalidate the live package before applying the prepared transaction.
    std::string liveDigest;
    if (!util::hashFile(plan.installedNro, &liveDigest, nullptr) || liveDigest != plan.installedDigest) {
        error = "Installed executable changed after checking the update"; return false;
    }
    if (!githubPortVerifyPackFiles(plan.directory, plan.originalInventory, plan.diff, error)) return false;
    const bool standalone = githubPortEndsWith(githubPortLower(plan.newAsset.name), ".nro");
    std::vector<std::string> archiveFiles;
    for (const auto& path : plan.diff.replacements)
        if (std::none_of(plan.companions.begin(), plan.companions.end(), [&](const auto& file) { return file.relative == path; })) archiveFiles.push_back(path);
    GitHubPortRecipe recipe{plan.source.repo.c_str(), port.version.c_str(), plan.version.c_str(), plan.version.c_str(),
        plan.newAsset.name.c_str(), plan.newAsset.digest.c_str(), plan.newInventory.nro.c_str(), plan.newInventory.prefix.c_str(),
        standalone ? std::vector<std::string>{} : archiveFiles};
    std::vector<std::string> removed;
    for (const auto& relative : plan.diff.deletions) removed.push_back(plan.directory + "/" + relative);
    return applyGitHubPortAsset(recipe, plan.download, plan.directory, written, error,
        [&](const auto& paths) { return installer::InstalledPorts::instance().recordGitHubUpdate(port, plan.version, paths, plan.source.repo, plan.version, plan.installedNro, plan.independentProgram, removed, plan.updatedPrograms); }, plan.companions, plan.removals);
}

} // namespace catalog




