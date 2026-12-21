#pragma once
#include "github_port_recipe.hpp"
#include "../utils/zip_reader.h"
#include "../utils/hash_utils.h"
#include <filesystem>
#include <set>
#include <functional>

namespace catalog {
// All changes are staged beside the installed files. A review recipe only
// permits program/config/shader paths, never player data or extracted assets.
inline bool applyGitHubPortAsset(const GitHubPortRecipe& recipe, const std::string& download,
                                const std::string& targetDirectory, std::vector<std::string>& written,
                                std::string& error, const std::function<bool(const std::vector<std::string>&)>& commit = {}) {
    namespace fs = std::filesystem;
    struct Change { fs::path live, stage, backup; bool old = false, placed = false; };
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
    for (auto& c : changes) {
        if (fs::exists(c.live, ec)) {
            fs::rename(c.live, c.backup, ec);
            if (ec) { error = ec.message(); return rollback(); }
            c.old = true;
        }
        fs::rename(c.stage, c.live, ec);
        if (ec) { error = ec.message(); return rollback(); }
        c.placed = true;
    }
    for (const auto& c : changes) written.push_back(c.live.string());
    if (commit && !commit(written)) {
        error = "Could not commit installed-port registry";
        written.clear();
        return rollback();
    }
    for (auto& c : changes) {
        if (!c.old) continue;
        if (c.live.extension() == ".toml") {
            const auto prior = c.live.string() + ".github-previous";
            if (!fs::exists(prior, ec)) fs::rename(c.backup, prior, ec);
        } else fs::remove(c.backup, ec);
    }
    return true;
}
}
