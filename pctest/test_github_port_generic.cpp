#include "../source/catalog/github_port_source.hpp"
#include <cassert>
#include <fstream>
#include <iostream>

using namespace catalog;
int main(int argc, char** argv) {
    assert(githubPortRepoName("owner/repository"));
    assert(githubPortPublisherMatches("XDASCATX", "xdascatx/DS2_switch"));
    assert(githubPortPublisherMatches("Harbour Masters, RasulSin", "HarbourMasters/Shipwright"));
    assert(!githubPortPublisherMatches("Unknown", "Unknown/project"));
    assert(!githubPortPublisherMatches("XDASCATX-other", "XDASCATX/DS2_switch"));
    const std::vector<GitHubPortSource> ds2Sources{{"hazevauks/MajulaRecomp", {}, {}, {}}, {"XDASCATX/DS2_switch", {}, {}, {}}};
    assert(githubPortUniquePublisherRepo(ds2Sources, "XDASCATX") == "XDASCATX/DS2_switch");
    const std::vector<GitHubPortSource> movedSources{{"NewOwner/project", {}, {}, {}, "OldOwner/project"}};
    assert(githubPortUniquePublisherRepo(movedSources, "OldOwner") == "NewOwner/project");
    const std::vector<GitHubPortSource> releaseAuthors{{"DifferentOwner/project", {}, {}, {}, {}, {"ListedPublisher"}}};
    assert(githubPortUniquePublisherRepo(releaseAuthors, "ListedPublisher") == "DifferentOwner/project");
    const std::vector<GitHubPortSource> bundleSources{{"Author/game1", {}, {}, {}}, {"Author/game2", {}, {}, {}}};
    assert(githubPortUniquePublisherRepo(bundleSources, "Author").empty());
    GitHubPortSource versionA{"authorA/project", {}, {}, {}};
    GitHubPortSource versionB{"authorB/project", {}, {}, {}};
    versionA.releaseTags = {"v0.2.2"};
    versionB.releaseTags = {"v0.4", "v1.0"};
    versionA.releaseAssetTitleIds = {"0100D52000560000"};
    assert(githubPortUniqueVersionRepo({versionA, versionB}, "0.2.2") == versionA.repo);
    assert(githubPortUniqueVersionRepo({versionA, versionB}, "0.2").empty());
    assert(githubPortUniqueTitleIdRepo({versionA, versionB}, "0100d52000560000") == versionA.repo);
    versionA.verifiedCommitIds = {"59f1ba2"};
    assert(githubPortUniqueCommitRepo({versionA, versionB}, "test-1 59f1ba2") == versionA.repo);
    assert(githubPortUniqueCommitRepo({versionA, versionB}, "test-1 59f1ba20").empty());
    versionB.releaseTags.push_back("0.2.2");
    assert(githubPortUniqueVersionRepo({versionA, versionB}, "0.2.2").empty());
    assert(!githubPortRepoName("owner/../repository"));
    assert(!githubPortRepoName("https://evil/repo"));
    assert(!githubPortSafeRelative("shaders/../game_root/file"));
    assert(githubPortRuntimeShader("shaders/present.vert.dksh"));
    assert(githubPortRuntimeShader("deko3d_shaders.bin"));
    assert(githubPortRuntimeShader("lsfg/Performance/00.dksh"));
    assert(githubPortRuntimeShader("data/shaders.pk3"));
    assert(githubPortRuntimeShader("shaders/pipeline_list_release.txt"));
    assert(githubPortRuntimeShader("shaders/tw2de_variants_release.txt"));
    assert(githubPortDocumentation("outside:THIRD_PARTY_NOTICES.md"));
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
    auto removedDiff = githubPortCompare(oldRelease,newRelease);
    assert(!removedDiff.compatible());
    removedDiff.retainReviewedFiles({"game_root.nxpack"});
    assert(removedDiff.compatible());
    auto reviewedEntry = [](const char* repo,const char* tag,char hash) {
        return nlohmann::json{{"topic_id","123"},{"repo",repo},{"catalog_version","1.0"},
            {"old_tag",tag},{"new_tag","1.1"},{"old_asset","game.zip"},{"new_asset","game.zip"},
            {"old_sha256","sha256:"+std::string(64,'a')},{"new_sha256","sha256:"+std::string(64,'b')},
            {"old_nro_hashes",{{"game.nro",std::string(64,hash)}}}};
    };
    nlohmann::json reviewed = {{"entries",nlohmann::json::array({
        reviewedEntry("owner/repo","1.0-nx1",'c'),reviewedEntry("owner/repo","1.0-nx2",'d'),
        reviewedEntry("other/repo","v1.0",'e')
    })}};
    assert(!githubPortReleaseHint(reviewed,"123","owner/repo","1.0"));
    assert(githubPortReviewedRepo(reviewed,"123","1.0","game.nro",std::string(64,'d')) == "owner/repo");
    assert(githubPortReleaseHint(reviewed,"123","owner/repo","1.0","game.nro",std::string(64,'d'))->oldTag == "1.0-nx2");
    assert(githubPortReviewedRepo(reviewed,"123","1.0","game.nro",std::string(64,'e')) == "other/repo");
    assert(githubPortReviewedRepo(reviewed,"123","1.0","game.nro",std::string(64,'f')).empty());
    assert(githubPortReviewedRepo(reviewed,"another-topic","bundle-version","game.nro",std::string(64,'c')) == "owner/repo");
    assert(githubPortReleaseHint(reviewed,"another-topic","owner/repo","bundle-version","game.nro",std::string(64,'c'))->oldTag == "1.0-nx1");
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
    nlohmann::json standalone = {{"assets", nlohmann::json::array({
        {{"name","game.nro"},{"browser_download_url","https://github.com/owner/repo/releases/download/v1/game.nro"},
         {"digest","sha256:" + std::string(64,'c')},{"size",uint64_t(100)}}
    })}};
    assert(githubPortReleaseMatchesInstalledNro(standalone, source, "game.nro", std::string(64,'c')));
    assert(!githubPortReleaseMatchesInstalledNro(standalone, source, "game.nro", std::string(64,'d')));
    assert(!githubPortReleaseMatchesInstalledNro(release, source, "game.nro", std::string(64,'a')));
    standalone["assets"][0]["digest"] = nullptr;
    auto pinned = source;
    pinned.asset = "game.nro";
    assert(!githubPortReleaseAsset(standalone, pinned, "game.nro"));
    assert(githubPortReleaseAsset(standalone, pinned, "game.nro", std::string(64,'c'))->digest == std::string(64,'c'));
    assert(!githubPortReleaseAsset(standalone, source, "game.nro", std::string(64,'c')));

    auto duplicate = release["assets"][0];
    release["assets"].push_back(duplicate);
    assert(!githubPortReleaseAsset(release, source, "game.nro"));
    if (argc == 3 && std::string(argv[1]) == "hints") {
        std::ifstream input(argv[2]);
        const auto hints = nlohmann::json::parse(input);
        size_t count = 0;
        for (const auto& entry : hints.at("entries")) {
            const auto hint = githubPortReleaseHint(hints,entry.at("topic_id"),entry.at("repo"),entry.at("catalog_version"),{},{},entry.at("old_tag"));
            assert(hint && hint->oldDigest.size() == 64 && hint->newDigest.size() == 64);
            assert(hint->oldTag == entry.at("old_tag").get<std::string>());
            assert(!githubPortReleaseHint(hints,entry.at("topic_id"),entry.at("repo"),"unrelated-version"));
            ++count;
        }
        assert(count > 0);
        std::cout << "Validated " << count << " reviewed release-pair hints\n";
    } else if (argc == 3 && std::string(argv[1]) == "ledger") {
        std::ifstream in(argv[2]);
        const auto ledger = nlohmann::json::parse(in);
        std::set<std::string> topics;
        size_t matched = 0, publisherMatched = 0;
        for (const auto& entry : ledger.at("entries")) {
            const auto topic = entry.at("topic_id").get<std::string>();
            assert(topics.insert(topic).second);
            const auto candidates = githubPortLedgerSources(ledger, topic);
            assert(candidates.size() == entry.at("candidates").size());
            for (const auto& candidate : candidates) assert(githubPortRepoName(candidate.repo));
            if (!candidates.empty()) ++matched;
            const auto publisher = githubPortLedgerPublisher(ledger, topic);
            assert(publisher == githubPortSourceString(entry, "publisher"));
            const auto preferred = githubPortUniquePublisherRepo(candidates, publisher);
            if (!preferred.empty()) ++publisherMatched;
            if (topic == "6928209") assert(preferred == "XDASCATX/DS2_switch");
            if (topic == "6919329") assert(preferred == "antoxa2584x/nfsc-sw");
            if (topic == "6918569") assert(preferred == "fildicio/jak-project-nx");
            if (topic == "6926954") assert(githubPortUniqueVersionRepo(candidates, "0.2.2") == "tuancapoo/mgr-nx-deko");
            if (topic == "6939455") {
                assert(githubPortUniqueVersionRepo(candidates, "Beta 3.4") == "HDErick/BO2-Requiem-NX");
                assert(githubPortExactCatalogTag(candidates, "HDErick/BO2-Requiem-NX", "Beta 3.4") == "0.3.4");
            }
            if (topic == "5989714") assert(githubPortUniqueCatalogProject(candidates) == "usineur/rvm_soniccd");
            if (topic == "5770653") assert(githubPortUniqueCatalogProject(candidates) == "KranKRival/OpenJazzNX");
            if (topic == "6928209") assert(githubPortUniqueTitleIdRepo(candidates, githubPortLedgerTitleId(ledger, topic)) == "XDASCATX/DS2_switch");
            if (topic == "6919698") assert(githubPortUniqueCommitRepo(candidates, "test-1 59f1ba2") == "r4dius/outrun2-decomp");
            if (topic == "6367428") assert(githubPortUniqueCommitRepo(candidates, "f989773") == "snesrev/smw");
        }
        assert(topics.size() == ledger.at("catalog_entries").get<size_t>());
        std::cout << "Ledger: " << topics.size() << " unique topics, " << matched << " with candidates, " << publisherMatched << " unique publisher-selected repositories\n";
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
        std::cout << "Standalone NRO and separate shader asset transaction passed\n";    } else if (argc >= 7) {
        std::string oldHash, newHash, error;
        assert(util::hashFile(argv[1], &oldHash, nullptr));
        assert(util::hashFile(argv[2], &newHash, nullptr));
        GitHubPortInventory a,b;
        const bool rootProbe = std::string(argv[6]) == "root-probe" || std::string(argv[6]) == "root-preserve";
        const bool preserveProbe = std::string(argv[6]) == "root-preserve";
        const bool configProbe = std::string(argv[6]) == "probe-config";
        std::vector<std::string> reviewedConfigs;
        if (configProbe) for (int i = 8; i < argc; ++i) reviewedConfigs.emplace_back(argv[i]);
        const std::string rootNro = rootProbe && argc >= 10 ? argv[8] : "";
        const std::string rootPrefix = rootProbe && argc >= 10 ? argv[9] : "";
        assert(githubPortInventory(argv[1], argv[3], argv[5], oldHash, a, error,rootNro,rootPrefix));
        assert(githubPortInventory(argv[2], argv[4], argv[5], newHash, b, error,rootNro,rootPrefix));
        auto changes = githubPortCompare(a,b);
        std::vector<std::string> preserved;
        if (preserveProbe) for (int i = 10; i < argc; ++i) {
            assert(githubPortConfigFile(argv[i]));
            preserved.emplace_back(argv[i]);
            changes.replacements.erase(std::remove(changes.replacements.begin(),changes.replacements.end(),argv[i]),changes.replacements.end());
            changes.configurations.erase(std::remove(changes.configurations.begin(),changes.configurations.end(),argv[i]),changes.configurations.end());
        }
        if (std::string(argv[6]) == "reviewed") {
            std::vector<std::string> retained;
            for (int i = 8; i < argc; ++i) retained.emplace_back(argv[i]);
            changes.retainReviewedFiles(retained);
        }
        if ((std::string(argv[6]) == "probe-delete" || rootProbe || configProbe) &&
            githubPortEndsWith(githubPortLower(argv[3]),".zip") && githubPortEndsWith(githubPortLower(argv[4]),".zip")) {
            for (const auto& path : changes.removed)
                if (githubPortSafePackageRemoval(path,reviewedConfigs)) changes.deletions.push_back(path);
            changes.retainReviewedFiles(changes.deletions);
        }
        std::cout << argv[5] << " executable/shader replacements=" << changes.replacements.size()
                  << " shaders=" << changes.shaders.size() << " assets=" << changes.assets.size()
                  << " configs=" << changes.configurations.size() << " removed=" << changes.removed.size() << '\n';
        if (std::string(argv[6]) != "probe" && std::string(argv[6]) != "probe-delete" && !rootProbe && !configProbe) assert(changes.compatible() == (std::string(argv[6]) == "ready" || std::string(argv[6]) == "reviewed"));
        std::cout << (changes.compatible() ? "Compatible release layout" : "Incompatible release layout") << '\n';
        if (argc >= 8 && changes.compatible()) {
            namespace fs = std::filesystem;
            const fs::path directory(argv[7]);
            fs::create_directories(directory);
            util::ZipReader original;
            const bool standaloneOld = githubPortEndsWith(githubPortLower(argv[3]), ".nro");
            const bool standaloneNew = githubPortEndsWith(githubPortLower(argv[4]), ".nro");
            if (standaloneOld) fs::copy_file(argv[1], directory / a.nro, fs::copy_options::overwrite_existing);
            else {
                assert(original.open(argv[1], error));
                for (const auto& member : original.entries()) {
                    if (member.is_dir || member.name.rfind(a.prefix,0) != 0) continue;
                    const auto relative = member.name.substr(a.prefix.size());
                    assert(githubPortSafeRelative(relative));
                    const auto destination = directory / relative;
                    fs::create_directories(destination.parent_path());
                    assert(original.extract(member, destination.string(), nullptr, {}, error));
                }
            }
            const auto installed = directory / a.nro;
            const auto scratch = directory.parent_path() / "verify-original.nro";
            assert(githubPortVerifyInstalledNro(a, argv[1], installed.string(), scratch.string(), error));
            for (const auto& [key,member] : a.members) {
                if (member.path == a.nro || !githubPortSafeRelative(member.path) ||
                    !githubPortEndsWith(githubPortLower(member.path),".nro")) continue;
                auto sibling = a;
                sibling.nro = member.path;
                assert(githubPortVerifyInstalledNro(sibling,argv[1],(directory/member.path).string(),scratch.string(),error));
            }
            std::map<std::string,std::string> preservedHashes;
            for (const auto& path : preserved) {
                std::ofstream(directory/path,std::ios::app) << "user setting";
                assert(util::hashFile((directory/path).string(),&preservedHashes[path],nullptr));
            }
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
            GitHubPortRecipe recipe{"owner/repository", "old", "new", "new", argv[4], newHash.c_str(), b.nro.c_str(), b.prefix.c_str(),
                                    standaloneNew ? std::vector<std::string>{} : changes.replacements};
            std::vector<GitHubPortRemoval> removals;
            for (const auto& relative : changes.deletions) {
                std::string digest;
                assert(githubPortVerifyRemoval(a,argv[1],directory.string(),relative,scratch.string(),error,digest,&original,reviewedConfigs));
                removals.push_back({relative,digest});
            }
            if (!removals.empty()) {
                const auto& sample = removals.front();
                std::ofstream(directory / sample.relative,std::ios::app) << "modified locally";
                std::string digest;
                assert(!githubPortVerifyRemoval(a,argv[1],directory.string(),sample.relative,scratch.string(),error,digest,&original,reviewedConfigs));
                const auto oldEntry = original.find(a.prefix + sample.relative);
                assert(oldEntry && original.extract(*oldEntry,(directory / sample.relative).string(),nullptr,{},error));
                std::vector<std::string> rolledBack;
                assert(!applyGitHubPortAsset(recipe,argv[2],directory.string(),rolledBack,error,[](const auto&) { return false; },{},removals));
                for (const auto& removal : removals) {
                    assert(util::hashFile((directory / removal.relative).string(),&digest,nullptr));
                    assert(digest == removal.digest);
                }
            }
            std::vector<std::string> written;
            assert(applyGitHubPortAsset(recipe, argv[2], directory.string(), written, error, {}, {}, removals));
            assert(written.size() == changes.replacements.size());
            for (const auto& removal : removals) assert(!fs::exists(directory / removal.relative));
            for (const auto& [path,expected] : preservedHashes) {
                std::string hash;
                assert(util::hashFile((directory/path).string(),&hash,nullptr) && hash==expected);
            }
            if (!removals.empty()) std::cout << "Removed " << removals.size() << " verified obsolete files; rollback tested\n";
            std::cout << "Applied " << written.size() << " files from authenticated package comparison\n";
        }
    } else std::cout << "Generic source and migration tests passed\n";
}
