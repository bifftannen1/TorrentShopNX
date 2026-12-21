#pragma once

#include "github_port_apply.hpp"
#include <map>
#include <fstream>
#include <zlib.h>

namespace catalog {

inline bool githubPortRepoName(const std::string& repo) {
    const auto slash = repo.find('/');
    if (slash == std::string::npos || slash == 0 || slash + 1 == repo.size() || repo.find('/', slash + 1) != std::string::npos)
        return false;
    return githubPortSafeRelative(repo) && repo.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_./") == std::string::npos &&
           repo.find(' ') == std::string::npos;
}

inline std::string githubPortBasename(const std::string& path) {
    const auto slash = path.find_last_of('/');
    return path.substr(slash == std::string::npos ? 0 : slash + 1);
}

inline bool githubPortEndsWith(const std::string& path, const std::string& suffix) {
    return path.size() >= suffix.size() && path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0;
}

inline bool githubPortRuntimeShader(const std::string& relative) {
    const auto path = githubPortLower(relative);
    if (githubPortShaderPath(path)) return true;
    return path == "deko3d_glsl.bin" || path == "deko3d_shaders.bin" || path == "deko3d_variants.txt" ||
           path == "pipeline_list.bin" ||
           (path.find('/') == std::string::npos && githubPortEndsWith(path, "_prewarm_list.bin"));
}

inline bool githubPortDocumentation(const std::string& path) {
    auto normalized = githubPortLower(path);
    if (normalized.rfind("outside:",0) == 0) normalized.erase(0,8);
    const auto name = githubPortBasename(normalized);
    if (normalized.rfind("licenses/",0) == 0 && githubPortEndsWith(name, ".txt")) return true;
    return name == "readme.md" || name == "readme.txt" || name == "install.txt" || name == "version" ||
           name == "license" || name == "license.txt" || name == "licenses.txt" || name == "sha256sums";
}

inline bool githubPortUserFile(const std::string& relative) {
    const auto path = githubPortLower(relative);
    if (path.rfind("save/", 0) == 0 || path.rfind("saves/", 0) == 0 || path.rfind("logs/", 0) == 0 ||
        path.rfind("captures/", 0) == 0) return true;
    return githubPortEndsWith(path, ".sav") || githubPortEndsWith(path, ".log") ||
           githubPortEndsWith(path, ".github-previous");
}

inline bool githubPortConfigFile(const std::string& relative) {
    const auto path = githubPortLower(relative);
    return githubPortEndsWith(path, ".toml") || githubPortEndsWith(path, ".ini") || githubPortEndsWith(path, ".cfg");
}

struct GitHubPortInventoryEntry {
    std::string path;
    uint64_t size = 0;
    uint32_t crc = 0;
    std::string sha256; // a standalone NRO, or empty for a verified ZIP member
    bool operator==(const GitHubPortInventoryEntry& other) const {
        return size == other.size && crc == other.crc && sha256 == other.sha256;
    }
};

struct GitHubPortInventory {
    std::string prefix;
    std::string nro;
    std::map<std::string, GitHubPortInventoryEntry> members;
};

// The ZIP itself is authenticated before this function. Ignore directories,
// but account for every file, including files outside the executable's folder.
inline bool githubPortInventory(const std::string& download, const std::string& assetName,
                                 const std::string& nro, const std::string& digest,
                                 GitHubPortInventory& inventory, std::string& error) {
    inventory = {};
    std::string hash;
    if (!util::hashFile(download, &hash, nullptr) || hash != digest) {
        error = "Release asset checksum mismatch"; return false;
    }
    inventory.nro = nro;
    if (githubPortEndsWith(githubPortLower(assetName), ".nro")) {
        if (githubPortLower(assetName) != githubPortLower(nro)) { error = "Standalone release NRO does not match installed name"; return false; }
        std::error_code ec;
        const auto size = std::filesystem::file_size(download, ec);
        if (ec) { error = ec.message(); return false; }
        inventory.members.emplace(githubPortLower(nro), GitHubPortInventoryEntry{nro, size, 0, hash});
        return true;
    }
    util::ZipReader zip;
    if (!zip.open(download, error)) return false;
    const util::ZipEntry* anchor = nullptr;
    for (const auto& entry : zip.entries()) {
        if (entry.is_dir) continue;
        if (!githubPortSafeRelative(entry.name)) { error = "Unsafe archive member: " + entry.name; return false; }
        if (githubPortLower(githubPortBasename(entry.name)) == githubPortLower(nro)) {
            if (anchor) { error = "Multiple copies of the installed NRO in release"; return false; }
            anchor = &entry;
        }
    }
    if (!anchor) { error = "Installed NRO not in release archive"; return false; }
    // Preserve the installed spelling, and fail if the exact archive member
    // cannot be mapped to it by the existing extraction path.
    if (githubPortBasename(anchor->name) != nro) { error = "NRO filename spelling differs"; return false; }
    inventory.prefix = anchor->name.substr(0, anchor->name.size() - nro.size());
    for (const auto& entry : zip.entries()) {
        if (entry.is_dir) continue;
        const bool inside = entry.name.rfind(inventory.prefix, 0) == 0;
        const auto relative = inside ? entry.name.substr(inventory.prefix.size()) : "outside:" + entry.name;
        const auto key = githubPortLower(relative);
        if (!inventory.members.emplace(key, GitHubPortInventoryEntry{relative, entry.usize, entry.crc, {}}).second) {
            error = "Duplicate archive member: " + relative; return false;
        }
    }
    return true;
}

inline bool githubPortVerifyInstalledNro(const GitHubPortInventory& inventory, const std::string& download,
                                         const std::string& installed, const std::string& scratch,
                                         std::string& error) {
    std::string live, original;
    if (!util::hashFile(installed, &live, nullptr)) { error = "Cannot hash installed NRO"; return false; }
    const auto it = inventory.members.find(githubPortLower(inventory.nro));
    if (it == inventory.members.end()) { error = "Missing original NRO"; return false; }
    if (!it->second.sha256.empty()) original = it->second.sha256;
    else {
        util::ZipReader zip;
        if (!zip.open(download, error)) return false;
        const auto entry = zip.find(inventory.prefix + inventory.nro);
        if (!entry || !zip.extract(*entry, scratch, nullptr, {}, error)) return false;
        const bool hashed = util::hashFile(scratch, &original, nullptr);
        std::error_code ec;
        std::filesystem::remove(scratch, ec);
        if (!hashed) { error = "Cannot hash upstream NRO"; return false; }
    }
    if (original != live) { error = "Installed executable differs from the original upstream release"; return false; }
    return true;
}

struct GitHubPortDiff {
    std::vector<std::string> replacements;
    std::vector<std::string> shaders;
    std::vector<std::string> assets;
    std::vector<std::string> configurations;
    std::vector<std::string> removed;
    std::vector<std::string> unmapped;
    bool compatible() const { return unmapped.empty() && removed.empty() && !replacements.empty(); }
};

inline GitHubPortDiff githubPortCompare(const GitHubPortInventory& oldRelease, const GitHubPortInventory& newRelease) {
    GitHubPortDiff diff;
    for (const auto& [key, file] : newRelease.members) {
        const auto previous = oldRelease.members.find(key);
        if (previous != oldRelease.members.end() && previous->second == file) continue;
        if (githubPortDocumentation(file.path)) continue;
        if (key == githubPortLower(newRelease.nro)) diff.replacements.push_back(file.path);
        else if (githubPortRuntimeShader(file.path)) {
            diff.shaders.push_back(file.path);
            diff.replacements.push_back(file.path);
        } else {
            if (githubPortConfigFile(file.path)) diff.configurations.push_back(file.path);
            else diff.assets.push_back(file.path);
            if (!githubPortSafeRelative(file.path) || githubPortUserFile(file.path)) diff.unmapped.push_back(file.path);
            else diff.replacements.push_back(file.path);
        }
    }
    for (const auto& [key, file] : oldRelease.members) {
        if (newRelease.members.count(key) == 0 && !githubPortDocumentation(file.path)) diff.removed.push_back(file.path);
    }
    // The existing installer requires an explicit NRO in every ZIP update;
    // including it when only shaders changed is safe after the same hash check.
    if (!diff.replacements.empty() && std::find(diff.replacements.begin(), diff.replacements.end(), newRelease.nro) == diff.replacements.end())
        diff.replacements.push_back(newRelease.nro);
    return diff;
}

// A generic migration may replace package-owned assets/configs only if the
// installed copies agree with the authenticated original package. This also
// prevents overwriting local mods or a generated data file with a new asset.
inline bool githubPortVerifyPackFiles(const std::string& target, const GitHubPortInventory& original,
                                      const GitHubPortDiff& diff, std::string& error) {
    namespace fs = std::filesystem;
    auto verify = [&](const GitHubPortInventoryEntry& entry) {
        const auto path = fs::path(target) / entry.path;
        std::error_code ec;
        if (fs::file_size(path, ec) != entry.size || ec) return false;
        if (!entry.sha256.empty()) {
            std::string hash;
            return util::hashFile(path.string(), &hash, nullptr) && hash == entry.sha256;
        }
        std::ifstream in(path, std::ios::binary);
        if (!in) return false;
        std::vector<unsigned char> buffer(256 * 1024);
        uLong crc = crc32(0L, Z_NULL, 0);
        while (in.read(reinterpret_cast<char*>(buffer.data()), buffer.size()) || in.gcount() > 0)
            crc = crc32(crc, buffer.data(), static_cast<uInt>(in.gcount()));
        return in.eof() && crc == entry.crc;
    };
    auto changed = [&](const std::string& path) {
        return std::find(diff.replacements.begin(), diff.replacements.end(), path) != diff.replacements.end();
    };
    for (const auto& [key, file] : original.members) {
        if (key == githubPortLower(original.nro) || githubPortDocumentation(file.path) || githubPortUserFile(file.path)) continue;
        if (!githubPortSafeRelative(file.path)) {
            // A forwarder outside the runtime directory is optional, and the
            // diff already blocks any change to it. Other external files need review.
            if (githubPortEndsWith(key, ".nsp")) continue;
            error = "Original release contains external file: " + file.path; return false;
        }
        if (githubPortConfigFile(file.path) && !changed(file.path)) continue;
        if (!verify(file)) { error = "Installed package file differs or is missing: " + file.path; return false; }
    }
    for (const auto& path : diff.replacements) {
        if (original.members.count(githubPortLower(path))) continue;
        std::error_code ec;
        if (fs::exists(fs::path(target) / path, ec) || ec) { error = "New release file would overwrite untracked data: " + path; return false; }
    }
    return true;
}
// Files that were not in the original upstream release may be generated game
// packs or user-provided assets. An archive comparison cannot establish that a
// new runtime still understands them. Report them, and require a reviewed migration.
inline std::vector<std::string> githubPortExternalAssets(const std::string& target,
                                                          const GitHubPortInventory& original,
                                                          std::string& error) {
    std::vector<std::string> assets;
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path directory(target);
    fs::recursive_directory_iterator it(directory, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const auto relative = it->path().lexically_relative(directory).generic_string();
        const auto key = githubPortLower(relative);
        if (original.members.count(key) || githubPortDocumentation(relative) || githubPortUserFile(relative) || githubPortConfigFile(relative)) continue;
        // An external shader pack is also a compatibility dependency.
        assets.push_back(relative);
    }
    if (ec) error = "Cannot inspect installed asset paths: " + ec.message();
    return assets;
}

} // namespace catalog
