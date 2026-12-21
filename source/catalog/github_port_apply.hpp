#pragma once
#include "github_port_recipe.hpp"
#include "../utils/zip_reader.h"
#include "../utils/hash_utils.h"
#include <filesystem>
#include <set>
#include <functional>

namespace catalog {
struct GitHubPortCompanionFile { std::string relative, download, digest; };
struct GitHubPortRemoval { std::string relative, digest; };
// All changes are staged beside the installed files. A review recipe only
// permits program/config/shader paths, never player data or extracted assets.
inline bool applyGitHubPortAsset(const GitHubPortRecipe& recipe, const std::string& download,
                                const std::string& targetDirectory, std::vector<std::string>& written,
                                std::string& error, const std::function<bool(const std::vector<std::string>&)>& commit = {},
                                const std::vector<GitHubPortCompanionFile>& companions = {},
                                const std::vector<GitHubPortRemoval>& removals = {}) {
    namespace fs = std::filesystem;
    struct Change { fs::path live, stage, backup; bool old = false, placed = false, deletion = false; };
    written.clear();
    std::vector<Change> changes;
    std::error_code ec;
    std::string digest;
    if (!util::hashFile(download, &digest, nullptr) || digest != recipe.digest) {
        error = "GitHub asset checksum mismatch"; return false;
    }
    auto rollback = [&] {
        for (auto it = changes.rbegin(); it != changes.rend(); ++it) {
            if (it->placed) fs::remove(it->live, ec);
            if (it->old) fs::rename(it->backup, it->live, ec);
            fs::remove(it->stage, ec);
        }
        return false;
    };
    auto stage = [&](const std::string& relative, auto writer) {
        if (!githubPortSafeRelative(relative)) { error = "Unsafe update path: " + relative; return false; }
        fs::path target = fs::path(targetDirectory) / relative;
        Change c{target, target.string()+".github-new", target.string()+".github-old"};
        if (fs::exists(c.stage, ec) || fs::exists(c.backup, ec) || ec) {
            error = "Previous update needs recovery: " + target.string(); return false;
        }
        fs::create_directories(target.parent_path(), ec);
        if (ec) { error = ec.message(); return false; }
        changes.push_back(c);
        return writer(c.stage.string());
    };
    if (recipe.files.empty()) {
        if (!stage(recipe.nro, [&](const std::string& out) {
            fs::copy_file(download, out, ec);
            if (ec) error = ec.message();
            return !ec;
        })) return rollback();
    } else {
        util::ZipReader zip;
        if (!zip.open(download, error)) return false;
        std::set<std::string> seen;
        for (const auto& entry : zip.entries()) {
            const std::string prefix = recipe.archivePrefix;
            if (entry.is_dir || entry.name.rfind(prefix,0) != 0) continue;
            const std::string relative = entry.name.substr(prefix.size());
            if (!githubPortSelectFile(recipe, relative)) continue;
            if (!seen.insert(githubPortLower(relative)).second) {
                error = "Duplicate update path: " + relative; return rollback();
            }
            if (!stage(relative, [&](const std::string& out) {
                return zip.extract(entry, out, nullptr, {}, error);
            })) return rollback();
        }
        for (const auto& required : recipe.files) {
            if (!seen.count(githubPortLower(required))) { error = "Missing update file: " + required; return rollback(); }
        }
        if (recipe.shaderDirectory && std::none_of(seen.begin(), seen.end(), githubPortShaderPath)) {
            error = "Missing precompiled shaders"; return rollback();
        }
    }
    for (const auto& companion : companions) {
        std::string hash;
        if (!util::hashFile(companion.download, &hash, nullptr) || hash != companion.digest) {
            error = "Companion asset checksum mismatch: " + companion.relative; return rollback();
        }
        if (!stage(companion.relative, [&](const std::string& out) {
            fs::copy_file(companion.download, out, ec);
            if (ec) error = ec.message();
            return !ec;
        })) return rollback();
    }
    for (const auto& removal : removals) {
        const auto& relative = removal.relative;
        if (!githubPortSafeRelative(relative)) { error = "Unsafe deletion path: " + relative; return rollback(); }
        fs::path live = fs::path(targetDirectory) / relative;
        if (std::any_of(changes.begin(), changes.end(), [&](const auto& c) {
                return githubPortLower(c.live.generic_string()) == githubPortLower(live.generic_string());
            })) { error = "Conflicting deletion path: " + relative; return rollback(); }
        Change c{live, live.string()+".github-new", live.string()+".github-old", false, false, true};
        if (!fs::is_regular_file(c.live, ec) || ec || fs::exists(c.stage, ec) || ec || fs::exists(c.backup, ec) || ec) {
            error = "Verified deletion path is missing or needs recovery: " + relative; return rollback();
        }
        std::string liveDigest;
        if (!util::hashFile(c.live.string(), &liveDigest, nullptr) || liveDigest != removal.digest) {
            error = "Verified deletion path changed: " + relative; return rollback();
        }
        changes.push_back(c);
    }
    for (auto& c : changes) {
        if (fs::exists(c.live, ec)) {
            fs::rename(c.live, c.backup, ec);
            if (ec) { error = ec.message(); return rollback(); }
            c.old = true;
        }
        if (c.deletion) {
            if (!c.old) { error = "Verified deletion path disappeared"; return rollback(); }
            continue;
        }
        fs::rename(c.stage, c.live, ec);
        if (ec) { error = ec.message(); return rollback(); }
        c.placed = true;
    }
    for (const auto& c : changes) if (!c.deletion) written.push_back(c.live.string());
    if (commit && !commit(written)) {
        error = "Could not commit installed-port registry";
        written.clear();
        return rollback();
    }
    for (auto& c : changes) {
        if (!c.old) continue;
        const auto extension = githubPortLower(c.live.extension().string());
        if (extension == ".toml" || extension == ".ini" || extension == ".cfg") {
            std::string prior = c.live.string() + ".github-previous";
            for (unsigned i = 1; fs::exists(prior, ec) && !ec; ++i)
                prior = c.live.string() + "." + std::to_string(i) + ".github-previous";
            if (!ec) fs::rename(c.backup, prior, ec);
        } else fs::remove(c.backup, ec);
    }
    return true;
}
}
