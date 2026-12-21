#include "../source/catalog/github_port_generic_app.hpp"
#include <cassert>
#include <iostream>

std::atomic<bool> g_appExiting{false};

int main(int argc, char** argv) {
    assert(argc == 7);
    catalog::GitHubPortPreparation plan;
    std::string output;
    const auto memberSize = std::stoull(argv[6]);
    assert(!catalog::githubPortUnwrapReviewed7z(argv[1], argv[2], argv[3],
                                              std::string(64, '0'), argv[5], memberSize, plan, output));
    assert(plan.temporaryFiles.empty());
    plan.error.clear();
    if (!catalog::githubPortUnwrapReviewed7z(argv[1], argv[2], argv[3], argv[4], argv[5],
                                            memberSize, plan, output)) {
        std::cerr << plan.error << '\n';
        return 1;
    }
    std::string actual;
    assert(util::hashFile(output, &actual, nullptr));
    assert(actual == argv[5]);
    std::cout << "Reviewed 7z executable extracted and verified: " << output << '\n';
}
