#pragma once

#include "github_port_source.hpp"
#include "../net/http_client.h"
#include <chrono>
#include <mutex>

namespace catalog {

struct GitHubPortPreview {
    enum class State { Unknown, Unavailable, Review, Same, Older, Newer, ReviewedUpdate };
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
                                                const std::string& installedRepo = {}) {
    using State = GitHubPortPreview::State;
    GitHubPortPreview result;
    static const auto hints = githubPortPreviewLedger("github-upstream-release-pairs.json");
    static const auto ledger = githubPortPreviewLedger("github-upstream-candidates.json");
    std::map<std::string, GitHubPortSource> candidates;
    for (const auto& source : githubPortLedgerSources(ledger, topic))
        candidates.emplace(githubPortLower(source.repo), source);
    std::map<std::string, std::string> reviewedRepos;
    if (hints.is_object() && hints.contains("entries") && hints["entries"].is_array()) {
        for (const auto& entry : hints["entries"]) {
            if (githubPortSourceString(entry, "topic_id") != topic ||
                githubPortSourceString(entry, "catalog_version") != storeVersion) continue;
            const auto repo = githubPortSourceString(entry, "repo");
            if (githubPortRepoName(repo)) reviewedRepos.emplace(githubPortLower(repo), repo);
        }
    }
    GitHubPortSource source;
    if (githubPortRepoName(installedRepo)) source.repo = installedRepo;
    else if (reviewedRepos.size() == 1) source.repo = reviewedRepos.begin()->second;
    else if (candidates.size() == 1) source = candidates.begin()->second;
    else if (candidates.empty() && reviewedRepos.empty()) {
        const auto daily = githubPortPreviewRequest("https://raw.githubusercontent.com/StarkillerVv/switch-ports-daily/main/catalogue-data.json");
        const auto match = githubPortFindSourceByTitle(githubPortDailySources(daily), title, {});
        if (match) source = *match;
    }
    if (source.repo.empty()) {
        result.explanation = candidates.size() > 1 || reviewedRepos.size() > 1
            ? "Several upstream projects match this port. Choose the correct repository after installation."
            : "No matching upstream GitHub project has been identified yet.";
        return result;
    }
    auto known = candidates.find(githubPortLower(source.repo));
    if (known != candidates.end()) source = known->second;
    result.repo = source.repo;
    const auto release = githubPortPreviewRequest("https://api.github.com/repos/" + source.repo + "/releases/latest");
    result.latest = githubPortSourceString(release, "tag_name");
    if (result.latest.empty()) {
        result.state = State::Unavailable;
        result.explanation = "GitHub did not return a published release. Try checking again later.";
        return result;
    }
    const std::string& baseline = installedVersion.empty() ? storeVersion : installedVersion;
    if (baseline == result.latest || (comparePortVersions(result.latest, baseline) == 0)) {
        result.state = State::Same;
        result.explanation = installedVersion.empty() ? "The store version matches the published GitHub tag." : "The installed version matches the published GitHub tag.";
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
    const int comparison = comparePortVersions(result.latest, baseline);
    if (comparison == 1) {
        result.state = State::Newer;
        result.explanation = "A newer GitHub tag is published. Switch package and asset compatibility still need verification.";
    } else if (comparison == -1) {
        result.state = State::Older;
        result.explanation = "The published GitHub tag is older than " + std::string(installedVersion.empty() ? "the store version." : "the installed version.");
    } else {
        result.state = State::Review;
        result.explanation = "The release tags cannot be ordered reliably. Compare releases after installation.";
    }
    return result;
}

} // namespace catalog
