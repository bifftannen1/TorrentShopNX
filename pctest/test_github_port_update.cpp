#include "../source/catalog/github_port_apply.hpp"
#include <cassert>
#include <fstream>
#include <map>
#include <iostream>
int main(int argc, char** argv) {
    const auto& recipes = catalog::githubPortRecipes();
    assert(recipes.size() == 12);
    for (const auto& recipe : recipes) {
        assert(catalog::githubPortRecipe(recipe.nro, recipe.from) == &recipe);
        assert(catalog::githubPortRecipe(recipe.nro, recipe.version) == nullptr);
        assert(!catalog::githubPortSelectFile(recipe, "game_root/default.xex"));
        assert(!catalog::githubPortSelectFile(recipe, "shaders/../config.toml"));
        assert(!catalog::githubPortSelectFile(recipe, "save/player.dat"));
        assert(std::string(recipe.digest).size() == 64);
    }
    if (argc == 4 || argc == 5) {
        const auto it = std::find_if(recipes.begin(), recipes.end(), [&](const auto& r) { return r.repo == std::string(argv[1]); });
        if (it == recipes.end()) return 2;
        const auto* recipe = &*it;
        namespace fs = std::filesystem;
        fs::create_directories(argv[3]);
        const auto game = fs::path(argv[3]) / "game_root";
        fs::create_directories(game);
        const auto sentinel = game / "asset.bin";
        std::ofstream(sentinel) << "unchanged player asset";
        const auto current = fs::path(argv[3]) / recipe->nro;
        std::map<std::string,std::string> originalFiles;
        if (argc == 5) {
            util::ZipReader oldZip;
            std::string err;
            if (oldZip.open(argv[4], err)) {
                auto entry = oldZip.find(std::string(recipe->archivePrefix) + recipe->nro);
                if (!entry) return 3;
                const std::string prefix = recipe->archivePrefix;
                for (const auto& source : oldZip.entries()) {
                    if (source.is_dir || source.name.rfind(prefix,0) != 0) continue;
                    const auto relative = source.name.substr(prefix.size());
                    if (!catalog::githubPortSelectFile(*recipe, relative)) continue;
                    const auto path = fs::path(argv[3]) / relative;
                    fs::create_directories(path.parent_path());
                    if (!oldZip.extract(source, path.string(), nullptr, {}, err)) return 3;
                    std::string hash;
                    assert(util::hashFile(path.string(), &hash, nullptr));
                    originalFiles.emplace(path.string(), hash);
                }
            } else fs::copy_file(argv[4], current, fs::copy_options::overwrite_existing);
        } else std::ofstream(current) << "old executable";
        std::string originalHash;
        assert(util::hashFile(current.string(), &originalHash, nullptr));
        if (argc == 5 && *recipe->oldNroDigest) assert(originalHash == recipe->oldNroDigest);
        std::vector<std::string> written;
        std::string error;
        assert(!catalog::applyGitHubPortAsset(*recipe, argv[2], argv[3], written, error,
                                              [](const auto&) { return false; }));
        std::string rolledBackHash;
        assert(util::hashFile(current.string(), &rolledBackHash, nullptr));
        assert(rolledBackHash == originalHash);
        for (const auto& [path, expected] : originalFiles) {
            std::string hash;
            assert(util::hashFile(path, &hash, nullptr) && hash == expected);
        }
        assert(!fs::exists(current.string() + ".github-old"));
        assert(!fs::exists(current.string() + ".github-new"));
        if (!catalog::applyGitHubPortAsset(*recipe, argv[2], argv[3], written, error)) {
            std::cerr << error << '\n'; return 1;
        }
        std::string originalAsset;
        std::getline(std::ifstream(sentinel), originalAsset);
        assert(originalAsset == "unchanged player asset");
        std::cout << recipe->repo << ": " << written.size() << " files updated\n";
    } else std::cout << "12 recipes checked\n";
}
