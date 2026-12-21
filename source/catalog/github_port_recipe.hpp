#pragma once
#include <string>
#include <vector>
#include <optional>
#include <algorithm>
#include <cctype>

namespace catalog {
inline bool githubPortSafeRelative(const std::string& path) {
    if (path.empty() || path.front() == '/' || path.find_first_of("\\:\r\n") != std::string::npos) return false;
    if (std::any_of(path.begin(), path.end(), [](unsigned char c) { return c < 32 || c == 127; })) return false;
    size_t start = 0;
    while (start < path.size()) {
        const auto end = path.find('/', start);
        const auto part = path.substr(start, end == std::string::npos ? end : end - start);
        if (part.empty() || part == "." || part == ".." || part.back() == '.' || part.back() == ' ') return false;
        if (end == std::string::npos) return true;
        start = end + 1;
    }
    return false;
}

struct GitHubPortRecipe {
    const char* repo;
    const char* from;
    const char* version;
    const char* tag;
    const char* asset;
    const char* digest;
    const char* nro;
    const char* archivePrefix;
    std::vector<std::string> files;
    bool shaderDirectory = false;
    const char* oldNroDigest = "";
};
// Reviewed release assets and migration boundaries, December 21, 2026.
// A different upstream tag needs a reviewed recipe before it can be installed.
inline const std::vector<GitHubPortRecipe>& githubPortRecipes() {
    static const std::vector<GitHubPortRecipe> recipes{
        {"digdat0/ACGC-Switch-Port","1.0.0","1.0.2","v1.0.2","AnimalCrossing-gcNX.nro","6f36215dd499b8745c32fd732f69913dadeb99988217b932faf7c0f7e4be141c","AnimalCrossing-gcNX.nro","",{}},
        {"antoxa2584x/burnout3-sw","0.2","0.2.4","v0.2.4","b3x.zip","6c14458f107ddbeeaab20408a23146f7b4681f0e11a23d66c50614bb6daeedf0","b3x.nro","",{"b3x.nro"},false,"42d1439ccdba23566790857644f6b42174b3318d203dc133d754666cc6483b02"},
        {"FurryLilManChild/MP2-nx","0.5.0","0.5.1","MP2-nx-0.5.1","mp2-nx-v0.5.1-switch.zip","28652c13e679b95bf96b77049af41a49b720f9a426a2f8301f5fe881b1736f5a","mp2-nx.nro","switch/mp2-nx/",{"mp2-nx.nro"}},
        {"FurryLilManChild/S4ep2-XBLA-nx","0.2","0.5.1","S4ep2-XBLA-nx-0.5.1","S4ep2-XBLA-nx-0.5.1.zip","188b38d6aaf19255832ca5505d574b6d33ea9e5d29951d56c4109c48c7e7aa72","s4ep2.nro","switch/s4ep2-xbla-nx/",{"s4ep2.nro","renut.toml","deko3d_shaders.bin","deko3d_variants.txt"}},
        {"ChanseyIsTheBest/blur-nx","1.0.0","1.0.2","v1.0.2","blur-nx.nro","d8f7595d53e6df2a07670a5ffa94ffd65741f14ffed8adf9a71619e866939554","blur-nx.nro","",{},false,"6fc1b87a028084d24474d6bbc516e06ea0ed43cd464de042f1e10d91d5b4d7c6"},
        {"BanhMi93P/deadpool-nx","1.0.0","1.0.3","v1.0.3","deadpool-nx-v1.0.3.zip","68871d2a72ce97270d2831a16ecdf94ec9169089e447c6147d64c94b2f7f07ee","deadpool.nro","switch/deadpool-nx/",{"deadpool.nro","deadpool.toml"}},
        {"nebadasSwifty/masseffect-nx","0.2.0","0.3.0","v0.3.0","masseffect-nx-starter.zip","553666becb5fbdd2cbd2a860d1579fe3729694eccdeeefc3924892f696c41508","masseffect-nx.nro","switch/masseffect-nx/",{"masseffect-nx.nro","masseffect.toml","masseffect_prewarm_list.bin"},false,"ea4010f5b1f28d94c015e70878f4cb0a20b513b6cf5c932e10f8c7bb6b792c29"},
        {"rashevskyv/cvhd-recomp","0.311","0.316","v0.316.7794b47","cvhd-0.316.7794b47-switch.zip","54041c8bb6c473fffee69fcf40769b9e2c47cbdacf3f59db2a8a2b5b5b23ff52","cvhd.nro","switch/cvhd/",{"cvhd.nro"},true,"8a70c1c62db53e8d2fbb9ba9144b612d17e0211b17a9b90ffedf5ce4b36190e0"},
        {"rashevskyv/hard-corps-uprising-recompiled","0.310","0.431","switch-0.431.bd9f83f","hcu-0.431.bd9f83f-switch.zip","884da96688e9849279a74bd10586a05b83706a26863f1ff7ebe83a5fd0ece11a","hcu.nro","switch/hcu/",{"hcu.nro"},true,"c3fecfd936be4d18b542ebc97301c7510737e6552cc11c1dd4c6e0eaac596c39"},
        {"NaGaa95/abc_nx","1.0.0","1.0.2","1.0.2","abc_nx.nro","26560740d955f263b5cdbca271c42b8b1cf160c44d49c8bb3a5cd1978ee73a83","abc_nx.nro","",{},false,"45eac1a8c12346e1b4b8672bfaabca4667f958dfb75f72c66f6a737649449717"},
        {"ChanseyIsTheBest/bejeweled3-nx","1.0.1","1.0.2","v1.0.2","bejeweled3.nro","da6c0e84a60b4d1a5ab4abbbd69a863c1bc1cc82735e81bfa091e2f3067079fc","bejeweled3.nro","",{},false,"6d1ae5bc6e73fd19c298dd197bf5ecf2b509b502e7695af8a9e13b2322584b67"},
        {"NaGaa95/coi_nx","1.0.1","1.0.3","1.0.3","coi_nx.nro","22dfbae37e9ee6c64de4880e315c68395adcf376f9f4dd97e11a300de58f9eed","coi_nx.nro","",{},false,"37c62dc0bea9f168b8f53220fa09c01abb84a32e01988026c3fe038a70fa8131"}
    };
    return recipes;
}
inline std::string githubPortLower(std::string value) {
    for (char& c : value) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return value;
}
inline const GitHubPortRecipe* githubPortRecipe(const std::string& path, const std::string& version) {
    const auto slash = path.find_last_of('/');
    const auto filename = githubPortLower(path.substr(slash == std::string::npos ? 0 : slash + 1));
    for (const auto& recipe : githubPortRecipes())
        if (filename == githubPortLower(recipe.nro) && version == recipe.from) return &recipe;
    return nullptr;
}
inline bool githubPortShaderPath(const std::string& path) {
    if (path.rfind("shaders/", 0) != 0 || path.size() < 14 || path.substr(path.size()-5) != ".dksh") return false;
    const auto name = path.substr(8);
    return !name.empty() && name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") == std::string::npos;
}
inline bool githubPortSelectFile(const GitHubPortRecipe& recipe, const std::string& path) {
    return std::find(recipe.files.begin(), recipe.files.end(), path) != recipe.files.end() ||
           (recipe.shaderDirectory && githubPortShaderPath(path));
}
}
