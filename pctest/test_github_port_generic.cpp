#include "../source/catalog/github_port_source.hpp"
#include <cassert>
#include <fstream>
#include <iostream>

using namespace catalog;
int main(int argc, char** argv) {
    assert(githubPortRepoName("owner/repository"));
    assert(!githubPortRepoName("owner/../repository"));
    assert(!githubPortRepoName("https://evil/repo"));
    assert(!githubPortSafeRelative("shaders/../game_root/file"));
    assert(githubPortRuntimeShader("shaders/present.vert.dksh"));
    assert(githubPortRuntimeShader("deko3d_shaders.bin"));
    assert(!githubPortRuntimeShader("game_root/shaders.bin"));
    GitHubPortInventory oldRelease, newRelease;
    oldRelease.nro = newRelease.nro = "game.nro";
    oldRelease.members = {{"game.nro", {"game.nro",1,1,{}}}, {"game_root.nxpack", {"game_root.nxpack",100,7,{}}}};
    newRelease.members = oldRelease.members;
    newRelease.members["game.nro"].crc = 2;
    newRelease.members["shaders/new.dksh"] = {"shaders/new.dksh",8,9,{}};
    auto diff = githubPortCompare(oldRelease,newRelease);
    assert(diff.compatible() && diff.replacements.size() == 2 && diff.shaders.size() == 1);
    newRelease.members["game_root.nxpack"].crc++;
    diff = githubPortCompare(oldRelease,newRelease);
    assert(diff.compatible() && diff.assets.size() == 1);
    std::string missingError;
    assert(!githubPortVerifyPackFiles("/nonexistent-port-test-directory", oldRelease, diff, missingError));
    newRelease.members["game_root.nxpack"].crc--;
    newRelease.members["settings.toml"] = {"settings.toml",2,4,{}};
    assert(githubPortCompare(oldRelease,newRelease).configurations.size() == 1);
    newRelease.members["outside:game.bin"] = {"outside:game.bin",4,4,{}};
    assert(!githubPortCompare(oldRelease,newRelease).compatible());
    newRelease.members.erase("outside:game.bin");
    newRelease.members.erase("settings.toml");
    newRelease.members.erase("game_root.nxpack");
    assert(!githubPortCompare(oldRelease,newRelease).compatible());
    assert(githubPortTagMatches("1.0.1", "v1.0.1"));
    assert(!githubPortTagMatches("1.0.1", "v1.0.10"));
    const GitHubPortSource source{"owner/repo", "sdmc:/switch/game/game.nro", "-switch.zip", {}};
    nlohmann::json release = {{"assets", nlohmann::json::array({
        {{"name","game-switch.zip"},{"browser_download_url","https://github.com/owner/repo/releases/download/v2/game-switch.zip"},
         {"digest","sha256:" + std::string(64,'a')},{"size",uint64_t(100)}},
        {{"name","game-windows.zip"},{"browser_download_url","https://github.com/owner/repo/releases/download/v2/game-windows.zip"},
         {"digest","sha256:" + std::string(64,'b')},{"size",uint64_t(100)}}
    })}};
    assert(githubPortReleaseAsset(release, source, "game.nro")->name == "game-switch.zip");
    auto duplicate = release["assets"][0];
    release["assets"].push_back(duplicate);
    assert(!githubPortReleaseAsset(release, source, "game.nro"));
    if (argc == 3 && std::string(argv[1]) == "ledger") {
        std::ifstream in(argv[2]);
        const auto ledger = nlohmann::json::parse(in);
        std::set<std::string> topics;
        size_t matched = 0;
        for (const auto& entry : ledger.at("entries")) {
            const auto topic = entry.at("topic_id").get<std::string>();
            assert(topics.insert(topic).second);
            const auto candidates = githubPortLedgerSources(ledger, topic);
            assert(candidates.size() == entry.at("candidates").size());
            for (const auto& candidate : candidates) assert(githubPortRepoName(candidate.repo));
            if (!candidates.empty()) ++matched;
        }
        assert(topics.size() == ledger.at("catalog_entries").get<size_t>());
        std::cout << "Ledger: " << topics.size() << " unique topics, " << matched << " with candidates\n";
    } else if (argc == 2) {
        std::ifstream in(argv[1]);
        const auto sources = githubPortSources(nlohmann::json::parse(in));
        size_t unique = 0;
        for (const auto& source : sources) {
            if (githubPortFindSource(sources, source.marker, {})) ++unique;
        }
        assert(!sources.empty());
        std::cout << "Catalog: " << sources.size() << " valid sources, " << unique << " unambiguous exact markers\n";
    } else if (argc == 3 && std::string(argv[1]) == "companion") {
        namespace fs = std::filesystem;
        const fs::path directory(argv[2]);
        fs::create_directories(directory / "installed");
        const auto old = directory / "original.nro", incoming = directory / "incoming.nro", shader = directory / "new-shaders.bin";
        const auto target = directory / "installed";
        std::ofstream(old) << "old nro";
        std::ofstream(incoming) << "new nro";
        std::ofstream(shader) << "new shader pack";
        fs::copy_file(old, target / "game.nro", fs::copy_options::overwrite_existing);
        std::ofstream(target / "deko3d_shaders.bin") << "old shader pack";
        std::string oldHash, newHash, oldShaderHash, newShaderHash, error;
        assert(util::hashFile(old.string(), &oldHash, nullptr));
        assert(util::hashFile(incoming.string(), &newHash, nullptr));
        assert(util::hashFile((target / "deko3d_shaders.bin").string(), &oldShaderHash, nullptr));
        assert(util::hashFile(shader.string(), &newShaderHash, nullptr));
        GitHubPortInventory a,b;
        assert(githubPortInventory(old.string(), "game.nro", "game.nro", oldHash, a, error));
        assert(githubPortInventory(incoming.string(), "game.nro", "game.nro", newHash, b, error));
        const auto shaderName = "deko3d_shaders.bin";
        std::map<std::string, GitHubPortReleaseAsset> oldAssets{{shaderName,{shaderName,"",oldShaderHash,fs::file_size(target / shaderName)}}};
        std::map<std::string, GitHubPortReleaseAsset> newAssets{{shaderName,{shaderName,"",newShaderHash,fs::file_size(shader)}}};
        assert(githubPortMergeShaderAssets(a, oldAssets, error));
        assert(githubPortMergeShaderAssets(b, newAssets, error));
        const auto changes = githubPortCompare(a,b);
        assert(changes.compatible() && changes.shaders.size() == 1 && changes.replacements.size() == 2);
        assert(githubPortVerifyPackFiles(target.string(), a, changes, error));
        assert(githubPortExternalAssets(target.string(), a, error).empty());
        GitHubPortRecipe recipe{"owner/repository", "old", "new", "new", "game.nro", newHash.c_str(), "game.nro", "", {}};
        std::vector<std::string> written;
        const std::vector<GitHubPortCompanionFile> companions{{shaderName,shader.string(),newShaderHash}};
        assert(!applyGitHubPortAsset(recipe,incoming.string(),target.string(),written,error,[](const auto&) { return false; }, companions));
        std::string hash;
        assert(util::hashFile((target / shaderName).string(), &hash, nullptr) && hash == oldShaderHash);
        assert(applyGitHubPortAsset(recipe,incoming.string(),target.string(),written,error,{}, companions));
        assert(written.size() == 2);
        assert(util::hashFile((target / shaderName).string(), &hash, nullptr) && hash == newShaderHash);
        std::cout << "Standalone NRO and separate shader asset transaction passed\n";    } else if (argc == 7 || argc == 8) {
        std::string oldHash, newHash, error;
        assert(util::hashFile(argv[1], &oldHash, nullptr));
        assert(util::hashFile(argv[2], &newHash, nullptr));
        GitHubPortInventory a,b;
        assert(githubPortInventory(argv[1], argv[3], argv[5], oldHash, a, error));
        assert(githubPortInventory(argv[2], argv[4], argv[5], newHash, b, error));
        auto changes = githubPortCompare(a,b);
        std::cout << argv[5] << " executable/shader replacements=" << changes.replacements.size()
                  << " shaders=" << changes.shaders.size() << " assets=" << changes.assets.size()
                  << " configs=" << changes.configurations.size() << " removed=" << changes.removed.size() << '\n';
        assert(changes.compatible() == (std::string(argv[6]) == "ready"));
        if (argc == 8 && changes.compatible()) {
            namespace fs = std::filesystem;
            const fs::path directory(argv[7]);
            fs::create_directories(directory);
            util::ZipReader original;
            assert(original.open(argv[1], error));
            for (const auto& member : original.entries()) {
                if (member.is_dir || member.name.rfind(a.prefix,0) != 0) continue;
                const auto relative = member.name.substr(a.prefix.size());
                assert(githubPortSafeRelative(relative));
                const auto destination = directory / relative;
                fs::create_directories(destination.parent_path());
                assert(original.extract(member, destination.string(), nullptr, {}, error));
            }
            const auto installed = directory / a.nro;
            const auto scratch = directory.parent_path() / "verify-original.nro";
            assert(githubPortVerifyInstalledNro(a, argv[1], installed.string(), scratch.string(), error));
            assert(githubPortVerifyPackFiles(directory.string(), a, changes, error));
            for (const auto& relative : changes.assets) {
                if (!a.members.count(githubPortLower(relative))) continue;
                const auto asset = directory / relative;
                auto oldEntry = original.find(a.prefix + relative);
                assert(oldEntry);
                std::ofstream(asset, std::ios::app) << "modified locally";
                assert(!githubPortVerifyPackFiles(directory.string(), a, changes, error));
                assert(original.extract(*oldEntry, asset.string(), nullptr, {}, error));
                break;
            }
            assert(githubPortExternalAssets(directory.string(), a, error).empty());
            const auto external = directory / "external-game.nxpack";
            std::ofstream(external) << "external pack";
            assert(githubPortExternalAssets(directory.string(), a, error).size() == 1);
            fs::remove(external);
            GitHubPortRecipe recipe{"owner/repository", "old", "new", "new", argv[4], newHash.c_str(), b.nro.c_str(), b.prefix.c_str(), changes.replacements};
            std::vector<std::string> written;
            assert(applyGitHubPortAsset(recipe, argv[2], directory.string(), written, error));
            assert(written.size() == changes.replacements.size());
            std::cout << "Applied " << written.size() << " files from authenticated package comparison\n";
        }
    } else std::cout << "Generic source and migration tests passed\n";
}
