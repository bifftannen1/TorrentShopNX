#pragma once

#include "github_port_source.hpp"
#include "../net/http_client.h"
#include <chrono>
#include <mutex>

namespace catalog {

struct GitHubPortPreview {
    enum class State { Unknown, Unavailable, NoRelease, BuildRequired, Prerelease, Review, MultipleProjects, Published, CachedRelease, Same, Older, Newer, ReviewedUpdate };
    State state = State::Unknown;
    std::string repo, latest, explanation;
};

inline nlohmann::json githubPortPreviewLedger(const char* resource) {
    std::ifstream input(std::string("romfs:/ports/") + resource, std::ios::binary);
#ifndef __SWITCH__
    if (!input) input.open(std::string("resources/ports/") + resource, std::ios::binary);
#endif
    return input ? nlohmann::json::parse(input, nullptr, false) : nlohmann::json{};
}

// Cache successful metadata requests while browsing pages. Only public release
// metadata is fetched; the executable and its contents are verified on install.
inline nlohmann::json githubPortPreviewRequest(const std::string& url) {
    using Clock = std::chrono::steady_clock;
    struct Entry { Clock::time_point checked; nlohmann::json body; };
    static std::mutex mutex;
    static std::map<std::string, Entry> cache;
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto it = cache.find(url);
        if (it != cache.end() && Clock::now() - it->second.checked < std::chrono::minutes(10)) return it->second.body;
    }
    net::HttpClient http;
    http.setTimeout(20);
    http.setMaxResponseBytes(8 * 1024 * 1024);
    const auto response = http.httpGet(url);
    auto body = response.status_code == 200 ? nlohmann::json::parse(response.body, nullptr, false) : nlohmann::json{};
    if (body.is_discarded()) body = nlohmann::json{};
    // Briefly cache errors as well to avoid hammering the GitHub rate limit.
    std::lock_guard<std::mutex> lock(mutex);
    cache[url] = {Clock::now(), body};
    return body;
}

inline GitHubPortPreview checkGitHubPortPreview(const std::string& topic, const std::string& title,
                                                const std::string& storeVersion,
                                                const std::string& installedVersion = {},
                                                const std::string& installedRepo = {},
                                                const std::string& publisher = {},
                                                const std::string& titleId = {}) {
    using State = GitHubPortPreview::State;
    GitHubPortPreview result;
    static const auto hints = githubPortPreviewLedger("github-upstream-release-pairs.json");
    static const auto ledger = githubPortPreviewLedger("github-upstream-candidates.json");
    const auto ledgerSources = githubPortLedgerSources(ledger, topic);
    const auto actualPublisher = publisher.empty() ? githubPortLedgerPublisher(ledger, topic) : publisher;
    const auto publisherSources = githubPortPublisherSources(ledgerSources, actualPublisher);
    const auto publisherRepo = githubPortUniquePublisherRepo(ledgerSources, actualPublisher);
    const auto& scopedSources = publisherSources.empty() ? ledgerSources : publisherSources;
    std::map<std::string, GitHubPortSource> candidates;
    for (const auto& source : scopedSources)
        candidates.emplace(githubPortLower(source.repo), source);
    std::map<std::string, std::string> reviewedRepos;
    if (hints.is_object() && hints.contains("entries") && hints["entries"].is_array()) {
        for (const auto& entry : hints["entries"]) {
            if (githubPortSourceString(entry, "topic_id") != topic ||
                githubPortSourceString(entry, "catalog_version") != storeVersion) continue;
            const auto repo = githubPortSourceString(entry, "repo");
            if (githubPortRepoName(repo) && (publisherSources.empty() || candidates.count(githubPortLower(repo))))
                reviewedRepos.emplace(githubPortLower(repo), repo);
        }
    }
    const bool publisherBundle = githubPortLedgerBundle(ledger, topic);
    const auto exactTitleId = githubPortUniqueTitleIdRepo(scopedSources, titleId.empty() ? githubPortLedgerTitleId(ledger, topic) : titleId);
    const auto versionRepo = githubPortUniqueVersionRepo(scopedSources, storeVersion);
    const auto commitRepo = githubPortUniqueCommitRepo(scopedSources, storeVersion + " " + title);
    const auto projectRepo = githubPortUniqueCatalogProject(scopedSources);
    GitHubPortSource source;
    if (githubPortRepoName(installedRepo)) source.repo = githubPortCanonicalRepo(ledger, installedRepo);
    else if (!publisherRepo.empty()) source.repo = publisherRepo;
    else if (!exactTitleId.empty() && !publisherBundle) source.repo = exactTitleId;
    else if (!commitRepo.empty() && !publisherBundle) source.repo = commitRepo;
    else if (!projectRepo.empty() && !publisherBundle) source.repo = projectRepo;
    else if (reviewedRepos.size() == 1 && !publisherBundle) source.repo = reviewedRepos.begin()->second;
    else if (!versionRepo.empty() && !publisherBundle) source.repo = versionRepo;
    else if (candidates.size() == 1) source = candidates.begin()->second;
    else if (candidates.empty() && reviewedRepos.empty()) {
        const auto daily = githubPortPreviewRequest("https://raw.githubusercontent.com/StarkillerVv/switch-ports-daily/main/catalogue-data.json");
        auto dailySources = githubPortDailySources(daily);
        const auto matchingPublisher = githubPortPublisherSources(dailySources, actualPublisher);
        const auto preferredMatch = githubPortFindSourceByTitle(matchingPublisher, title, {});
        const auto match = preferredMatch ? preferredMatch : githubPortFindSourceByTitle(dailySources, title, {});
        if (match) source = *match;
    }
    if (source.repo.empty()) {
        if (candidates.size() > 1 || reviewedRepos.size() > 1) {
            result.state = State::MultipleProjects;
            result.explanation = publisherBundle ? "Projects in this bundle: " :
                (!publisherSources.empty() ? "Repositories matching the listed publisher: " : "Multiple upstream repositories: ");
            bool first = true;
            for (const auto& candidate : candidates) {
                if (!first) result.explanation += ", ";
                result.explanation += candidate.second.repo;
                first = false;
            }
            for (const auto& candidate : reviewedRepos) {
                if (candidates.count(candidate.first)) continue;
                if (!first) result.explanation += ", ";
                result.explanation += candidate.second;
                first = false;
            }
            if (publisherBundle && !versionRepo.empty()) result.explanation += ". Matching store version: " + versionRepo + ".";
            else result.explanation += ". Updates are checked per installed executable.";
        } else result.explanation = "No matching upstream GitHub project has been identified yet.";
        return result;
    }
    auto known = candidates.find(githubPortLower(source.repo));
    if (known != candidates.end()) source = known->second;
    result.repo = source.repo;
    const auto api = "https://api.github.com/repos/" + source.repo;
    auto release = githubPortPreviewRequest(api + "/releases/latest");
    const auto history = githubPortPreviewRequest(api + "/releases?per_page=30");
    nlohmann::json prerelease;
    if (history.is_array()) {
        for (const auto& entry : history) {
            if (!entry.is_object() || entry.value("draft", false) || !entry.value("prerelease", false)) continue;
            if (githubPortSourceString(entry, "tag_name").empty()) continue;
            if (prerelease.is_null() || githubPortSourceString(entry, "published_at") > githubPortSourceString(prerelease, "published_at")) prerelease = entry;
        }
        if (release.is_null()) {
            for (const auto& entry : history) {
                if (!entry.is_object() || entry.value("draft", false) || githubPortSourceString(entry, "tag_name").empty()) continue;
                if (release.is_null() || githubPortSourceString(entry, "published_at") > githubPortSourceString(release, "published_at")) release = entry;
            }
        }
        else if (!prerelease.is_null() && githubPortSourceString(prerelease, "published_at") > githubPortSourceString(release, "published_at")) release = prerelease;
    }
    result.latest = githubPortSourceString(release, "tag_name");
    if (result.latest.empty()) {
        result.state = history.is_array() && history.empty() ? State::NoRelease : State::Unavailable;
        std::string checkedDate;
        if (result.state == State::Unavailable && ledger.is_object() && ledger.contains("switchports_release_snapshot")) {
            const auto& snapshot = ledger["switchports_release_snapshot"];
            const auto key = githubPortLower(source.repo);
            if (snapshot.is_object() && snapshot.contains(key)) {
                const auto& entry = snapshot[key];
                const auto status = githubPortSourceString(entry, "status");
                const auto date = githubPortSourceString(entry, "checked_date");
                if (status == "no published releases") { result.state = State::NoRelease; checkedDate = date; }
                else if (status == "published release history") {
                    result.state = State::CachedRelease;
                    result.latest = githubPortSourceString(entry, "tag");
                    result.explanation = "Last recorded release on " + date + ". Live GitHub check unavailable; retry later.";
                    return result;
                }
            }
        }
        result.explanation = result.state == State::NoRelease
            ? "Repository identified. No downloadable GitHub release is published."
            : "GitHub release metadata could not be retrieved. Try again later.";
        if (result.state == State::NoRelease && ledger.is_object() && ledger.contains("entries")) {
            for (const auto& item : ledger["entries"]) {
                if (githubPortSourceString(item, "topic_id") != topic || !item.contains("candidates")) continue;
                for (const auto& candidate : item["candidates"]) {
                    if (githubPortLower(githubPortSourceString(candidate, "repo")) != githubPortLower(source.repo) || !candidate.contains("switchports")) continue;
                    for (const auto& reference : candidate["switchports"]) {
                        const auto version = githubPortSourceString(reference, "version");
                        if (!version.empty()) result.explanation = "SwitchPorts lists " + version + ". No downloadable GitHub release is published.";
                    }
                }
            }
        }
        if (result.state == State::NoRelease && ledger.contains("switchports_release_snapshot")) {
            const auto& snapshot = ledger["switchports_release_snapshot"];
            const auto key = githubPortLower(source.repo);
            if (snapshot.is_object() && snapshot.contains(key) && snapshot[key].value("source_build_required", false)) {
                result.state = State::BuildRequired;
                result.explanation = "Upstream requires building the NRO and shaders from your own game files.";
            }
        }
        if (!checkedDate.empty()) result.explanation += " Checked " + checkedDate + " (cached).";
        return result;
    }
    const std::string baseline = installedVersion.empty() ? storeVersion : installedVersion;
    const auto exactCatalogTag = installedVersion.empty() ? githubPortExactCatalogTag(ledgerSources, source.repo, storeVersion) : std::string{};
    const auto& comparisonBaseline = exactCatalogTag.empty() ? baseline : exactCatalogTag;
    if (baseline.empty()) {
        result.state = State::Published;
        result.explanation = "Store version is not recorded. Installed version will be checked against upstream releases.";
        return result;
    }
    if (githubPortTagMatches(comparisonBaseline, result.latest) || (comparePortVersions(result.latest, comparisonBaseline) == 0)) {
        result.state = State::Same;
        result.explanation = installedVersion.empty() ? "The store version matches the published GitHub tag." : "The installed version matches the published GitHub tag.";
        return result;
    }
    if (release.is_object() && release.value("prerelease", false)) {
        result.state = State::Prerelease;
        result.explanation = "A GitHub prerelease is published. Confirm its Switch files and version before using it.";
        return result;
    }
    // Reviewed archives can establish a release relationship for nonnumeric tags.
    const auto hint = githubPortReleaseHint(hints, topic, source.repo, storeVersion);
    const bool reviewedPair = hint && hint->newTag == result.latest &&
        (installedVersion.empty() || githubPortTagMatches(installedVersion, hint->oldTag));
    if (reviewedPair && !hint->blockedReason.empty()) {
        result.state = State::Review;
        result.explanation = hint->blockedReason;
        return result;
    }
    if (reviewedPair) {
        result.state = State::ReviewedUpdate;
        result.explanation = "This release pair has been reviewed. The installer will check the actual installed files before applying it.";
        return result;
    }
    int comparison = comparePortVersions(result.latest, comparisonBaseline);
    if (comparison == 2 && !exactCatalogTag.empty() && history.is_array()) {
        const auto latestDate = githubPortSourceString(release, "published_at");
        for (const auto& entry : history) {
            if (githubPortSourceString(entry, "tag_name") != exactCatalogTag) continue;
            const auto priorDate = githubPortSourceString(entry, "published_at");
            if (!priorDate.empty() && !latestDate.empty() && latestDate > priorDate) comparison = 1;
        }
    }
    if (comparison == 1) {
        result.state = State::Newer;
        result.explanation = "A newer GitHub tag is published. Switch package and asset compatibility still need verification.";
    } else if (comparison == -1) {
        result.state = State::Older;
        result.explanation = "The published GitHub tag is older than " + std::string(installedVersion.empty() ? "the store version." : "the installed version.");
    } else {
        result.state = State::Published;
        result.explanation = "Store version " + baseline + "; release tags use different version formats. Installed files will be checked.";
    }
    return result;
}

} // namespace catalog
