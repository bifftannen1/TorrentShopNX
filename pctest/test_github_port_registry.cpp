#include "../source/installer/installed_ports.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <iostream>

int main(int argc, char** argv) {
    namespace fs = std::filesystem;
    assert(argc == 2);
    const auto fixture = fs::absolute(argv[1]);
    assert(fs::create_directory(fixture));
    fs::current_path(fixture);
    fs::create_directories("data/ports");

    const std::string first = "sdmc:/switch/gow/gow1.nro";
    const std::string second = "sdmc:/switch/gow/gow2.nro";
    const std::string obsolete = "sdmc:/switch/gow/obsolete.dksh";
    const std::string added = "sdmc:/switch/gow/new.dksh";
    std::ofstream("data/ports/test.json") <<
        R"({"version":"1.0","release_hash":"old-btih","files":["sdmc:/switch/gow/gow1.nro","sdmc:/switch/gow/gow2.nro","sdmc:/switch/gow/obsolete.dksh"]})";
    auto& registry = installer::InstalledPorts::instance();
    installer::InstalledPort original, updated;
    assert(registry.load("test", original));
    assert(!registry.recordGitHubUpdate(original,"1.1",{first,second,added},"owner/port","v1.1",first,true,{"unowned.file"},{second}));
    assert(registry.recordGitHubUpdate(original,"1.1",{first,second,added},"owner/port","v1.1",first,true,{obsolete},{second}));
    assert(registry.load("test",updated));
    assert(updated.version == "1.0");
    assert(updated.release_hash.empty());
    assert(updated.github_programs.at(first).tag == "v1.1");
    assert(updated.github_programs.at(second).tag == "v1.1");
    assert(std::find(updated.files.begin(),updated.files.end(),obsolete) == updated.files.end());
    assert(std::find(updated.files.begin(),updated.files.end(),added) != updated.files.end());
    assert(!registry.recordGitHubUpdate(original,"1.2",{first},"owner/port","v1.2",first,true));
    std::cout << "Multi-program tags, owned-file removal and stale registry rejection passed\n";
}
