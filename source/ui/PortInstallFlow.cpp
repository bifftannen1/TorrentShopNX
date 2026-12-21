#include "PortInstallFlow.hpp"
#include "../catalog/github_port_apply.hpp"
#include "../catalog/github_port_generic_app.hpp"
#include "VirtualKeyboard.hpp"
#include "../net/http_client.h"
#include "../utils/app_paths.h"

#include <borealis.hpp>
#include <borealis/extern/nlohmann/json.hpp>

#include <map>
#include <memory>
#include <set>
#include <sstream>

#include "DownloadUiManager.hpp"
#include "DownloadsView.hpp"
#include "ThemeManager.hpp"
#include "../config/config.h"
#include "../installer/PortInstallPlanner.hpp"
#include "../installer/installed_ports.h"
#include "../utils/log.h"
#include "../utils/switch_utils.h"
#include "../utils/thread_utils.h"
#include "../datasource/custom_engine_client.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <chrono>
#include <mutex>
#include <thread>

using namespace brls::literals;

namespace ui {

namespace {

std::string formatSize(unsigned long long bytes) {
    char buf[32];
    if (bytes >= 1024ULL * 1024 * 1024) {
        std::snprintf(buf, sizeof(buf), "%.2f GB", static_cast<double>(bytes) / (1024.0 * 1024 * 1024));
    } else if (bytes >= 1024ULL * 1024) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024));
    } else {
        std::snprintf(buf, sizeof(buf), "%llu KB", bytes / 1024);
    }
    return buf;
}

// "sdmc:/switch/codmw/game/a.pak" -> "sdmc:/switch/codmw/"
std::string topFolder(const std::string& dest) {
    if (dest.rfind("sdmc:/", 0) != 0) return "";
    std::string rest = dest.substr(6);
    size_t a = rest.find('/');
    if (a == std::string::npos) return "sdmc:/";
    if (rest.compare(0, a, "switch") == 0 || rest.compare(0, a, "atmosphere") == 0) {
        size_t b = rest.find('/', a + 1);
        if (b == std::string::npos) return "sdmc:/" + rest.substr(0, a + 1);
        return "sdmc:/" + rest.substr(0, b + 1);
    }
    return "sdmc:/" + rest.substr(0, a + 1);
}

std::string variantTitle(const installer::PortVariant& v) {
    if (v.title_key.empty()) return v.title;
    return v.title_arg.empty() ? brls::getStr(v.title_key) : brls::getStr(v.title_key, v.title_arg);
}

// Width of brls::Dialog (fixed in borealis dialog.cpp). Content boxes use the
// full width; a narrower box sits at the left edge and looks off-center.
constexpr float kDialogWidth = 720.0f;

// Dialog body: one wrapping label per line. brls::Dialog(text) draws a
// multi-line text as one line that runs past the dialog edges.
struct TextLine {
    std::string text;
    float size = 20.0f;
    bool accent = false;
};

brls::Box* makeTextBox(const std::vector<TextLine>& lines) {
    auto* box = new brls::Box(brls::Axis::COLUMN);
    box->setWidth(kDialogWidth);
    box->setPadding(30, 36, 24, 36);
    for (const auto& l : lines) {
        auto* label = new brls::Label();
        label->setAutoAnimate(false);
        label->setSingleLine(false);
        label->setIsWrapping(true);
        label->setFontSize(l.size);
        label->setText(l.text);
        label->setMarginBottom(l.size > 20.0f ? 14.0f : 6.0f);
        if (l.accent) label->setTextColor(brls::Application::getTheme()["brls/accent"]);
        box->addView(label);
    }
    return box;
}

void showPreview(const Game& game, std::shared_ptr<installer::PortInstallPlan> plan, int variant,
                 const std::string& installedVariant = "", bool previousVariantMissing = false) {
    const auto& v = plan->variants[static_cast<size_t>(variant)];

    std::set<std::string> folders;
    for (int idx : plan->getFilesForVariant(variant)) {
        auto it = plan->file_destinations.find(idx);
        if (it == plan->file_destinations.end()) continue;
        if (it->second.rfind("sdmc:/", 0) != 0) continue;   // temporary NSP
        bool isArchive = false;
        for (const auto& a : plan->archives_to_extract) {
            if (a.file_index == idx) isArchive = true;
        }
        folders.insert(isArchive ? it->second : topFolder(it->second));
    }
    std::vector<TextLine> lines;
    lines.push_back({cleanTitle(game.title), 24.0f});
    lines.push_back({brls::getStr("app/ports/release_version", game.version.empty() ? "—" : game.version)});
    lines.push_back({brls::getStr("app/ports/preview_variant", variantTitle(v))});
    if (previousVariantMissing) {
        lines.push_back({brls::getStr("app/ports/variant_missing_hint", installedVariant), 17.0f, true});
    }
    lines.push_back({brls::getStr("app/ports/preview_download", formatSize(static_cast<unsigned long long>(v.total_size)))});
    int64_t sdFree = -1;
    util::getStorageFreeSpace(1, sdFree);
    if (sdFree >= 0) {
        lines.push_back({brls::getStr("app/ports/preview_free", formatSize(static_cast<unsigned long long>(sdFree)))});
    }
    // Archives: their unpacked size is known only from the listing read at install time.
    if (!plan->getArchivesForVariant(variant).empty()) lines.push_back({"app/ports/preview_space_note"_i18n, 17.0f});
    lines.push_back({"app/ports/preview_data_note"_i18n, 16.0f, true});
    if (!folders.empty()) {
        lines.push_back({"app/ports/preview_folders"_i18n});
        size_t shown = 0;
        for (const auto& f : folders) {
            if (f.empty()) continue;
            if (shown++ == 5) {
                lines.push_back({"   …", 17.0f});
                break;
            }
            lines.push_back({"   " + f, 17.0f});
        }
    }
    const size_t forwarders = plan->forwardersForVariant(variant).size();
    lines.push_back({forwarders == 0 ? "app/ports/preview_no_forwarder"_i18n
                     : forwarders == 1 ? "app/ports/preview_forwarder"_i18n
                                       : brls::getStr("app/ports/preview_forwarders", std::to_string(forwarders))});
    const bool hasExtras = !plan->optional_file_indices.empty();
    if (hasExtras) {
        lines.push_back({brls::getStr("app/ports/preview_extras",
                                      formatSize(static_cast<unsigned long long>(plan->optional_size))), 18.0f});
    }
    if (!plan->recipe_id.empty()) lines.push_back({"app/ports/preview_recipe"_i18n, 17.0f, true});

    auto* dialog = new brls::Dialog(makeTextBox(lines));
    dialog->setCancelable(true);
    Game gameCopy = game;
    dialog->addButton("app/ports/install_btn"_i18n, [gameCopy, plan, variant]() {
        ui::DownloadManager::instance().addPortInstall(gameCopy, plan, variant, false);
        brls::sync([]() { brls::Application::pushActivity(new ui::DownloadsView()); });
    });
    if (hasExtras) {
        dialog->addButton(brls::getStr("app/ports/install_with_extras_btn",
                                       formatSize(static_cast<unsigned long long>(plan->optional_size))),
                          [gameCopy, plan, variant]() {
            ui::DownloadManager::instance().addPortInstall(gameCopy, plan, variant, true);
            brls::sync([]() { brls::Application::pushActivity(new ui::DownloadsView()); });
        });
    }
    // The whole release as files in downloads/, nothing installed.
    dialog->addButton("app/ports/download_files_btn"_i18n, [gameCopy]() {
        ui::DownloadManager::instance().addDownload(gameCopy, {}, -1, "");
        brls::sync([]() { brls::Application::pushActivity(new ui::DownloadsView()); });
    });
    dialog->addButton("app/common/cancel"_i18n, []() {});
    dialog->open();
}

void chooseVariant(const Game& game, std::shared_ptr<installer::PortInstallPlan> plan) {
    // Reordering a recipe or changing the UI language must not change the
    // installed language/mod/engine variant on an update.
    installer::InstalledPort installed;
    installer::InstalledPorts::instance().load(
        installer::InstalledPorts::keyFor(game.topic_id, game.title), installed);
    int preferred = plan->default_variant_index;
    if (preferred < 0 || preferred >= static_cast<int>(plan->variants.size())) preferred = 0;
    const int installedIndex = plan->variantIndexForId(installed.variant_id);
    const bool previousVariantMissing = !installed.variant_id.empty() && installedIndex < 0;
    if (installedIndex >= 0) preferred = installedIndex;
    const std::string installedLabel = installed.variant_title.empty() ? installed.variant_id : installed.variant_title;
    if (plan->variants.size() <= 1) {
        // The preview explicitly explains a missing variant, even when there
        // is only one replacement. Nothing is installed without confirmation.
        showPreview(game, plan, 0, installedLabel, previousVariantMissing);
        return;
    }
    std::vector<std::string> labels;
    for (size_t i = 0; i < plan->variants.size(); ++i) {
        const auto& v = plan->variants[i];
        std::string label = variantTitle(v) + "  •  " + formatSize(static_cast<unsigned long long>(v.total_size));
        if (static_cast<int>(i) == preferred) label = "★ " + label;
        labels.push_back(label);
    }
    auto chosen = std::make_shared<int>(-1);
    Game gameCopy = game;
    // Dropdown calls dismissCb on B as well, so the pick comes from the selection callback.
    auto* dropdown = new brls::Dropdown(
        "app/detail/choose_version_title"_i18n, labels,
        [chosen](int sel) { *chosen = sel; },
        preferred,
        [gameCopy, plan, chosen, installedVariant = installedLabel, previousVariantMissing](int) {
            if (*chosen < 0 || *chosen >= static_cast<int>(plan->variants.size())) return;
            const int v = *chosen;
            brls::sync([gameCopy, plan, v, installedVariant, previousVariantMissing]() {
                showPreview(gameCopy, plan, v, installedVariant, previousVariantMissing);
            });
        });
    brls::Application::pushActivity(new brls::Activity(dropdown));
}

} // namespace

namespace {

// One analysis at a time: a second press while the list is being fetched does nothing.
std::atomic<bool> g_probeRunning{false};
std::atomic<bool> g_uninstallRunning{false};

struct ProbeUi {
    std::atomic<bool> running{true};
    std::atomic<bool> cancelled{false};
    brls::Dialog* dialog = nullptr;   // valid while running && !cancelled
    brls::Label* status = nullptr;
};

void showMessage(const std::string& text, const std::string& actionLabel = "",
                 std::function<void()> action = nullptr) {
    std::vector<TextLine> lines;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t nl = text.find('\n', pos);
        std::string part = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        if (!part.empty()) lines.push_back({part});
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    auto* d = new brls::Dialog(makeTextBox(lines));
    d->setCancelable(true);
    if (action) {
        d->addButton(actionLabel, action);
        d->addButton("app/common/cancel"_i18n, []() {});
    } else {
        d->addButton("app/common/ok"_i18n, []() {});
    }
    d->open();
}

} // namespace

namespace {
std::atomic<bool> githubUpdateRunning{false};
const catalog::GitHubPortRecipe* findGitHubPort(const Game& game, installer::InstalledPort& port,
                                                std::string& target) {
    auto& registry = installer::InstalledPorts::instance();
    if (!registry.load(registry.keyFor(game.topic_id, game.title), port)) return nullptr;
    const catalog::GitHubPortRecipe* selected = nullptr;
    for (const auto& file : port.files) {
        auto recipe = catalog::githubPortRecipe(file, port.version);
        if (!recipe) continue;
        std::error_code ec;
        if (file.rfind("sdmc:/switch/", 0) != 0 || file.find("/../") != std::string::npos ||
            file.find(static_cast<char>(92)) != std::string::npos || !std::filesystem::is_regular_file(file, ec)) continue;
        if (selected) return nullptr;
        selected = recipe;
        target = file.substr(0, file.find_last_of('/'));
    }
    return selected;
}
}

namespace {
std::string githubPortReport(const catalog::GitHubPortPreparation& plan) {
    std::string result;
    if (!plan.source.repo.empty()) result += "GitHub: " + plan.source.repo + "\n";
    if (!plan.originalVersion.empty()) result += "Installed: " + plan.originalVersion + "\n";
    if (!plan.version.empty()) result += "Latest: " + plan.version + "\n";
    if (!plan.error.empty()) result += plan.error + "\n";
    auto append = [&](const char* label, const std::vector<std::string>& paths) {
        if (paths.empty()) return;
        result += std::string(label) + " (" + std::to_string(paths.size()) + ")\n";
        for (const auto& path : paths) result += path + "\n";
    };
    append("Files to install", plan.diff.replacements);
    append("Shader packs, binaries and manifests", plan.diff.shaders);
    append("Bundled assets", plan.diff.assets);
    append("Configuration changes", plan.diff.configurations);
    append("Configurations preserved", plan.preservedConfigs);
    append("Removed release files needing review", plan.diff.removed);
    append("Verified obsolete files to remove", plan.diff.deletions);
    append("Optional files retained", plan.retainedRemoved);
    append("Files requiring separate migration", plan.diff.unmapped);
    append(plan.externalAssetsCompatible ? "Existing assets preserved" : "External assets needing compatibility review", plan.externalAssets);
    if (plan.rebuildShadersOnLaunch) result += "The port regenerates its shader cache on next launch.\n";
    if (!plan.compatibilitySource.empty()) result += plan.compatibilitySource + "\n";
    append("Upstream discovery candidates", plan.candidateRepos);
    return result;
}

struct GitHubProgressUi {
    brls::Dialog* dialog = nullptr;
    brls::Label* stage = nullptr;
    std::atomic<bool> cancelled{false};
};

std::shared_ptr<GitHubProgressUi> showGitHubProgress(const std::string& heading, const std::string& stage, bool cancelable = false) {
    auto ui = std::make_shared<GitHubProgressUi>();
    auto* box = new brls::Box(brls::Axis::COLUMN);
    box->setWidth(kDialogWidth);
    box->setPadding(32, 36, 32, 36);
    box->setAlignItems(brls::AlignItems::CENTER);
    auto* spinner = new brls::ProgressSpinner(brls::ProgressSpinnerSize::LARGE);
    spinner->setWidth(56);
    spinner->setHeight(56);
    spinner->setMarginBottom(18);
    box->addView(spinner);
    auto* title = new brls::Label();
    title->setText(heading);
    title->setFontSize(24);
    title->setMarginBottom(12);
    box->addView(title);
    ui->stage = new brls::Label();
    ui->stage->setWidth(kDialogWidth - 80);
    ui->stage->setSingleLine(false);
    ui->stage->setIsWrapping(true);
    ui->stage->setHorizontalAlign(brls::HorizontalAlign::CENTER);
    ui->stage->setFontSize(18);
    ui->stage->setText(stage);
    box->addView(ui->stage);
    brls::Button* cancel = nullptr;
    if (cancelable) {
        cancel = new brls::Button();
        cancel->setText("Cancel check");
        cancel->setWidth(300);
        cancel->setHeight(42);
        cancel->setMarginTop(22);
        cancel->registerClickAction([weak = std::weak_ptr<GitHubProgressUi>(ui)](brls::View*) {
            if (auto state = weak.lock()) {
                state->cancelled.store(true);
                if (state->stage) state->stage->setText("Cancelling check and cleaning up temporary files...");
            }
            return true;
        });
        box->addView(cancel);
    }
    ui->dialog = new brls::Dialog(box);
    if (cancel) ui->dialog->setLastFocusedView(cancel);
    ui->dialog->setCancelable(false);
    ui->dialog->open();
    return ui;
}

void cleanGitHubUpdate(const catalog::GitHubPortPreparation& plan) {
    std::error_code ec;
    for (const auto& companion : plan.companions) std::filesystem::remove(companion.download, ec);
    for (const auto& file : plan.temporaryFiles) std::filesystem::remove(file, ec);
    for (const auto& directory : plan.temporaryDirectories) std::filesystem::remove(directory, ec);
    for (const auto* file : {"github-port-original.bin", "github-port-update.bin", "github-port-verify.nro"})
        std::filesystem::remove(std::string(TSNX_CACHE_TMP) + "/" + file, ec);
    githubUpdateRunning = false;
}

void showGitHubReport(const std::string& heading, const std::string& text,
                      const std::string& actionLabel = "", std::function<void()> action = nullptr) {
    std::vector<TextLine> lines{{heading, 24.0f, true}};
    std::istringstream input(text);
    std::string line;
    while (std::getline(input, line)) if (!line.empty()) lines.push_back({line, 17.0f});
    auto* scroll = new brls::ScrollingFrame();
    scroll->setWidth(kDialogWidth);
    scroll->setHeight(330);
    scroll->setContentView(makeTextBox(lines));
    auto* dialog = new brls::Dialog(scroll);
    dialog->setCancelable(!action);
    if (action) dialog->addButton(actionLabel, action);
    else dialog->addButton("OK", []() {});
    dialog->open();
}

void showPreparedGitHubUpdate(const installer::InstalledPort& port, const std::shared_ptr<catalog::GitHubPortPreparation>& plan);

void showPreparedGitHubUpdate(const installer::InstalledPort& port, const std::shared_ptr<catalog::GitHubPortPreparation>& plan) {
    const auto& diff = plan->diff;
    std::vector<TextLine> lines{
        {"Update ready", 25.0f, true},
        {cleanTitle(port.title), 20.0f},
        {plan->originalVersion + "  →  " + plan->version, 23.0f},
        {plan->source.repo, 15.0f},
        {std::to_string(diff.replacements.size()) + " files to install  ·  " + std::to_string(diff.shaders.size()) + " shader files  ·  " + std::to_string(diff.assets.size()) + " bundled assets", 17.0f},
    };
    if (!diff.deletions.empty()) lines.push_back({std::to_string(diff.deletions.size()) + " verified obsolete files to remove", 16.0f});
    if (!diff.configurations.empty()) lines.push_back({std::to_string(diff.configurations.size()) + " configuration files to update", 16.0f});
    if (plan->rebuildShadersOnLaunch) lines.push_back({"Shader cache will regenerate when the port launches.", 16.0f});
    lines.push_back({"Release contents and installed files passed the compatibility checks.", 16.0f});
    auto* dialog = new brls::Dialog(makeTextBox(lines));
    dialog->setCancelable(false);
    dialog->addButton("Install update", [port, plan]() {
        auto progress = showGitHubProgress("Installing GitHub update", "Staging files, preserving existing data and recording the release");
        brls::async([port, plan, progress]() {
            std::vector<std::string> written;
            std::string error;
            const bool ok = catalog::applyPreparedGitHubPortUpdate(*plan, port, written, error);
            cleanGitHubUpdate(*plan);
            brls::sync([plan, progress, ok, written, error]() {
                progress->stage = nullptr;
                progress->dialog->close([plan, ok, written, error]() {
                    if (ok) {
                        showMessage("Update installed successfully\n" + plan->source.repo + "\n" + plan->originalVersion + "  →  " + plan->version + "\n" + std::to_string(written.size()) + " files installed. You can return to your library.");
                    } else {
                        showGitHubReport("Update installation failed", error);
                    }
                });
            });
        });
    });
    dialog->addButton("View changed files", [port, plan]() {
        showGitHubReport("Release comparison", githubPortReport(*plan), "Back to update", [port, plan]() { showPreparedGitHubUpdate(port, plan); });
    });
    dialog->addButton("Cancel", [plan]() { cleanGitHubUpdate(*plan); });
    dialog->open();
}

void startGenericGitHubPortUpdate(const Game& game, const std::string& repo, const std::string& tag, const std::string& program) {
    installer::InstalledPort port;
    auto& registry = installer::InstalledPorts::instance();
    if (!registry.load(registry.keyFor(game.topic_id, game.title), port)) {
        showMessage("This port is no longer registered as installed.");
        return;
    }
    if (ui::DownloadManager::instance().hasActiveDownload(game.topic_id, game.magnet, -1) || g_uninstallRunning.load() || g_probeRunning.load() || githubUpdateRunning.exchange(true)) {
        brls::Application::notify("Another port operation is in progress. Try again when it finishes.");
        return;
    }
    auto progress = showGitHubProgress("Checking GitHub releases", "Finding the upstream repository. Large release archives can take several minutes.", true);
    brls::async([game, port, repo, tag, program, progress]() {
        std::error_code ec;
        std::filesystem::create_directories(TSNX_CACHE_TMP, ec);
        const auto oldAsset = std::string(TSNX_CACHE_TMP) + "/github-port-original.bin";
        const auto newAsset = std::string(TSNX_CACHE_TMP) + "/github-port-update.bin";
        const auto scratch = std::string(TSNX_CACHE_TMP) + "/github-port-verify.nro";
        auto plan = std::make_shared<catalog::GitHubPortPreparation>();
        if (ec) plan->error = "Cannot create temporary download directory";
        else *plan = catalog::prepareGitHubPortUpdate(port, repo, oldAsset, newAsset, scratch, tag, program,
            [progress](const std::string& stage) {
                brls::sync([progress, stage]() { if (progress->stage && !progress->cancelled.load()) progress->stage->setText(stage); });
            }, &progress->cancelled, game.publisher, game.title_id);
        if (progress->cancelled.load()) plan->ready = false;
        if (!plan->ready) cleanGitHubUpdate(*plan);
        brls::sync([plan, port, game, program, progress]() {
            progress->stage = nullptr;
            progress->dialog->close([plan, port, game, program, progress]() {
                if (progress->cancelled.load()) {
                    if (plan->ready) cleanGitHubUpdate(*plan);
                    brls::Application::notify("GitHub update check cancelled");
                    return;
                }
                if (plan->ready) { showPreparedGitHubUpdate(port, plan); return; }
                const auto candidates = plan->candidateRepos;
                const std::string heading = plan->latestTagMatches ? "No newer GitHub release" : "Update needs review";
                if (candidates.size() < 2) { showGitHubReport(heading, githubPortReport(*plan)); return; }
                showMessage(heading + "\n" + plan->error, "Choose upstream", [game,program,candidates]() {
                    auto chosen = std::make_shared<int>(-1);
                    auto* dropdown = new brls::Dropdown("Choose GitHub project", candidates,
                        [chosen](int selected) { *chosen = selected; },0,
                        [game,program,candidates,chosen](int) {
                            if (*chosen < 0 || static_cast<size_t>(*chosen) >= candidates.size()) return;
                            const auto repo = candidates[*chosen];
                            brls::sync([game,program,repo]() { startGenericGitHubPortUpdate(game,repo,{},program); });
                        });
                    brls::Application::pushActivity(new brls::Activity(dropdown));
                });
            });
        });
    });
}

void showGenericGitHubPortProgram(const Game& game, const std::string& program) {
    auto* dialog = new brls::Dialog(makeTextBox({{"GitHub updater", 25.0f, true}, {cleanTitle(game.title), 20.0f}, {"Check the upstream project for a newer release. The updater compares the executable, shader packs and bundled assets before you choose to install.", 18.0f}}));
    dialog->setCancelable(true);
    dialog->addButton("Check for update", [game, program]() { startGenericGitHubPortUpdate(game, {}, {}, program); });
    dialog->addButton("Choose repository manually", [game, program]() {
        installer::InstalledPort port;
        installer::InstalledPorts::instance().load(installer::InstalledPorts::keyFor(game.topic_id, game.title), port);
        const auto state = port.github_programs.find(program);
        std::string initialTag = state == port.github_programs.end() ? std::string{} : state->second.tag;
        if (initialTag.empty() && catalog::registeredGitHubPortNros(port).size() == 1) initialTag = port.github_tag.empty() ? port.version : port.github_tag;
        if (initialTag.empty()) { std::ifstream in(program,std::ios::binary); if (in) initialTag = catalog::localNroVersion(in, ""); }
        openTextInput([game, initialTag, program](std::string repo) {
            openTextInput([game, repo, program](std::string tag) { startGenericGitHubPortUpdate(game, repo, tag, program); },
                "Installed GitHub release tag", "Exact original tag, or leave unchanged to use the registered version", 100, initialTag);
        }, "GitHub repository", "owner/repository or https://github.com/owner/repository", 180);
    });
    dialog->addButton("Cancel", []() {});
    dialog->open();
}
}
namespace {
void showGenericGitHubPortOptions(const Game& game) {
    installer::InstalledPort port;
    if (!installer::InstalledPorts::instance().load(installer::InstalledPorts::keyFor(game.topic_id, game.title),port)) return;
    const auto nros = catalog::registeredGitHubPortNros(port);
    if (nros.empty()) { showMessage("No registered native executable"); return; }
    if (nros.size() == 1) { showGenericGitHubPortProgram(game,nros.front()); return; }
    auto chosen = std::make_shared<int>(-1);
    auto* dropdown = new brls::Dropdown("Choose installed executable",nros,
        [chosen](int selected) { *chosen = selected; },0,
        [chosen,game,nros](int) {
            if (*chosen < 0 || static_cast<size_t>(*chosen) >= nros.size()) return;
            const auto program = nros[*chosen];
            brls::sync([game,program]() { showGenericGitHubPortProgram(game,program); });
        });
    brls::Application::pushActivity(new brls::Activity(dropdown));
}
}
bool hasGitHubPortUpdate(const Game& game) {
    installer::InstalledPort port;
    auto& registry = installer::InstalledPorts::instance();
    return registry.load(registry.keyFor(game.topic_id, game.title), port) &&
           !catalog::registeredGitHubPortNros(port).empty();
}

void startGitHubPortUpdate(const Game& game) {
    installer::InstalledPort port;
    std::string target;
    const auto* recipe = findGitHubPort(game, port, target);
    if (githubUpdateRunning.load() || ui::DownloadManager::instance().hasActiveDownload(game.topic_id, game.magnet, -1)) {
        brls::Application::notify("Another port operation is in progress.");
        return;
    }
    if (!recipe || catalog::registeredGitHubPortNros(port).size() != 1) { showGenericGitHubPortOptions(game); return; }
    auto* dialog = new brls::Dialog(makeTextBox({{"GitHub updater", 25.0f, true},
        {cleanTitle(game.title), 20.0f},
        {"Reviewed package: " + std::string(recipe->version), 18.0f},
        {"Compare the original and latest release to review all detected changes, or install the reviewed package.", 17.0f}}));
    dialog->setCancelable(true);
    dialog->addButton("Compare releases", [game]() { showGenericGitHubPortOptions(game); });
    dialog->addButton("Install reviewed package", [port, target, recipe]() {
        if (g_uninstallRunning.load() || g_probeRunning.load() || githubUpdateRunning.exchange(true)) return;
        auto progress = showGitHubProgress("Installing reviewed package", "Checking GitHub and downloading the reviewed update");
        brls::async([port, target, recipe, progress]() {
            std::string error;
            const std::string root = "https://github.com/" + std::string(recipe->repo) + "/releases/";
            const std::string url = root + "download/" + recipe->tag + "/" + recipe->asset;
            std::error_code ec;
            std::filesystem::create_directories(TSNX_CACHE_TMP, ec);
            const std::string download = std::string(TSNX_CACHE_TMP) + "/github-port-update.bin";
            net::HttpClient http;
            http.setMaxResponseBytes(2 * 1024 * 1024);
            const auto response = http.httpGet("https://api.github.com/repos/" + std::string(recipe->repo) + "/releases/latest");
            const auto release = nlohmann::json::parse(response.body, nullptr, false);
            bool ok = response.status_code == 200 && release.is_object() && release.value("tag_name", "") == recipe->tag;
            if (!ok) error = "Latest GitHub release has no reviewed update recipe or the release check failed";
            if (ok && *recipe->oldNroDigest) {
                std::string installedHash;
                if (!util::hashFile(target + "/" + recipe->nro, &installedHash, nullptr) || installedHash != recipe->oldNroDigest) {
                    ok = false;
                    error = "Installed NRO differs from the reviewed upstream build";
                }
            }
            if (ok && (ec || !http.downloadToFile(url, download, nullptr, 1800))) {
                ok = false;
                error = "GitHub download failed";
            }
            std::vector<std::string> written;
            if (ok) ok = catalog::applyGitHubPortAsset(*recipe, download, target, written, error,
                [&](const auto& paths) { return installer::InstalledPorts::instance().recordGitHubUpdate(port, recipe->version, paths, recipe->repo, recipe->tag); });
            std::filesystem::remove(download, ec);
            githubUpdateRunning = false;
            brls::sync([progress, ok, error]() {
                progress->stage = nullptr;
                progress->dialog->close([ok, error]() {
                    if (ok) showMessage("GitHub update installed successfully");
                    else showGitHubReport("Update installation failed", error);
                });
            });
        });
    });
    dialog->addButton("Cancel", []() {});
    dialog->open();
}
void startPortInstallFlow(const Game& game) {
    if (githubUpdateRunning.load()) { brls::Application::notify("GitHub port update in progress"); return; }
    if (ui::DownloadManager::instance().hasActiveDownload(game.topic_id, game.magnet, -1)) {
        brls::Application::notify("app/downloads/already_in_queue"_i18n);
        return;
    }
    if (g_probeRunning.exchange(true)) return;

    // Modal "analyzing" window: spinner, live swarm status, Cancel.
    auto ui = std::make_shared<ProbeUi>();
    auto* box = new brls::Box(brls::Axis::COLUMN);
    box->setAlignItems(brls::AlignItems::CENTER);
    box->setWidth(kDialogWidth);
    box->setPadding(40, 40, 30, 40);
    const float textWidth = kDialogWidth - 80.0f;
    auto* spinner = new brls::ProgressSpinner(brls::ProgressSpinnerSize::LARGE);
    spinner->setWidth(64);
    spinner->setHeight(64);
    spinner->setMarginBottom(24);
    box->addView(spinner);
    auto* title = new brls::Label();
    title->setText("app/ports/probe_title"_i18n);
    title->setFontSize(24);
    title->setMarginBottom(12);
    box->addView(title);
    auto* hint = new brls::Label();
    hint->setAutoAnimate(false);
    hint->setSingleLine(false);
    hint->setIsWrapping(true);
    hint->setText("app/ports/probe_wait"_i18n);
    hint->setFontSize(18);
    hint->setWidth(textWidth);
    hint->setHorizontalAlign(brls::HorizontalAlign::CENTER);
    hint->setMarginBottom(12);
    box->addView(hint);
    ui->status = new brls::Label();
    ui->status->setText("app/fileselect/probing"_i18n);
    ui->status->setFontSize(16);
    ui->status->setWidth(textWidth);
    ui->status->setHorizontalAlign(brls::HorizontalAlign::CENTER);
    box->addView(ui->status);

    ui->dialog = new brls::Dialog(box);
    ui->dialog->setCancelable(false);
    ui->dialog->addButton("app/common/cancel"_i18n, [ui]() {
        ui->cancelled.store(true);
        auto& dm = ui::DownloadManager::instance().getImpl();
        dm.cancelProbe();
        if (dm.dataSourceManager().mode() != datasource::DataSourceMode::Remote) {
            datasource::CustomEngineClient::instance().releaseProbeTorrent();
        }
        util::logLine("PortInstallFlow: analysis cancelled by the user");
    });
    ui->dialog->open();

    // Live status of the metadata search (same text as the file-select screen).
    const bool is_remote =
        (ui::DownloadManager::instance().getImpl().dataSourceManager().mode() == datasource::DataSourceMode::Remote);
    if (!is_remote) {
        brls::async([ui]() {
            while (ui->running.load() && !ui->cancelled.load() && !g_appExiting.load()) {
                for (int i = 0; i < 10 && ui->running.load() && !ui->cancelled.load(); ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
                if (!ui->running.load() || ui->cancelled.load()) break;
                auto s = datasource::CustomEngineClient::instance().probeStatus();
                brls::sync([ui, s]() {
                    if (!ui->running.load() || ui->cancelled.load() || !ui->status) return;
                    std::string text;
                    if (s.active && s.meta_peers_total > 0) {
                        text = brls::getStr("app/fileselect/meta_peers", std::to_string(s.meta_peers_tried),
                                            std::to_string(s.meta_peers_total));
                    } else if (s.active) {
                        text = brls::getStr("app/fileselect/peer_search", s.phase);
                    } else {
                        text = brls::getStr("app/fileselect/swarm_stats", std::to_string(s.seeds),
                                            std::to_string(s.peers), std::to_string(s.dht_nodes));
                    }
                    ui->status->setText(text);
                });
            }
        });
    }

    Game gameCopy = game;
    brls::async([gameCopy, ui]() {
        std::vector<torrent::TorrentFileInfo> files;
        std::string err;
        bool ok = false;
        if (!ui->cancelled.load()) {
            ok = ui::DownloadManager::instance().getImpl().probeTorrentFiles(gameCopy.magnet, files, &err);
        } else {
            err = "metadata fetch cancelled";
        }
        std::shared_ptr<installer::PortInstallPlan> plan;
        if (ok && !files.empty() && !ui->cancelled.load()) {
            // "auto" in settings means the system language the UI runs in.
            std::string lang = config::ConfigManager::instance().getLanguage();
            if (lang.empty() || lang == "auto") lang = brls::Application::getLocale();
            plan = std::make_shared<installer::PortInstallPlan>(
                installer::PortInstallPlanner::instance().plan(gameCopy.topic_id, gameCopy.title, files, lang));
            util::logLine("PortInstallFlow: " + plan->describe(files, 40));
        } else if (!ui->cancelled.load()) {
            util::logLine("PortInstallFlow: probe failed for " + gameCopy.title + ": " + err);
        }
        brls::sync([gameCopy, ok, plan, ui]() {
            ui->running.store(false);
            g_probeRunning.store(false);
            if (ui->cancelled.load()) return;   // the dialog is already closed
            ui->status = nullptr;
            // Next step only after the waiting window is gone.
            ui->dialog->close([gameCopy, ok, plan]() {
                if (!ok || !plan) {
                    showMessage("app/detail/auto_install_probe_failed"_i18n + "\n\n" + "app/ports/probe_failed_hint"_i18n,
                                "app/ports/retry_btn"_i18n, [gameCopy]() {
                        brls::sync([gameCopy]() { startPortInstallFlow(gameCopy); });
                    });
                    return;
                }
                if (!plan->is_port || plan->variants.empty()) {
                    // Not something the installer understands: offer the plain download.
                    showMessage("app/detail/auto_install_not_port"_i18n, "app/ports/download_files_btn"_i18n, [gameCopy]() {
                        ui::DownloadManager::instance().addDownload(gameCopy, {}, -1, "");
                        brls::sync([]() { brls::Application::pushActivity(new ui::DownloadsView()); });
                    });
                    return;
                }
                chooseVariant(gameCopy, plan);
            });
        });
    });
}

bool isPortInstalled(const Game& game) {
    return installer::InstalledPorts::instance().isInstalled(game.topic_id, game.title);
}

std::string portUpdateStatusText(catalog::PortUpdateStatus status) {
    switch (status) {
        case catalog::PortUpdateStatus::CatalogUnavailable: return "app/library/badge_catalog_unavailable"_i18n;
        case catalog::PortUpdateStatus::NotInCatalog: return "app/library/badge_not_in_catalog"_i18n;
        case catalog::PortUpdateStatus::VersionUnavailable: return "app/library/badge_version_unavailable"_i18n;
        case catalog::PortUpdateStatus::UpToDate: return "app/ports/store_matches_badge"_i18n;
        case catalog::PortUpdateStatus::UpdateAvailable: return "app/library/badge_update"_i18n;
        case catalog::PortUpdateStatus::ReleaseChanged: return "app/ports/release_changed_badge"_i18n;
        case catalog::PortUpdateStatus::Older: return "app/ports/catalog_older_badge"_i18n;
        case catalog::PortUpdateStatus::NoDownload: return "app/library/badge_no_update_download"_i18n;
    }
    return "app/library/badge_version_unavailable"_i18n;
}

std::string portUpdateStatusHint(catalog::PortUpdateStatus status) {
    switch (status) {
        case catalog::PortUpdateStatus::ReleaseChanged: return "app/ports/release_changed_hint"_i18n;
        case catalog::PortUpdateStatus::VersionUnavailable: return "app/ports/version_unavailable_hint"_i18n;
        case catalog::PortUpdateStatus::Older: return "app/ports/catalog_older_hint"_i18n;
        default: return "";
    }
}

bool portUpdateNeedsReview(catalog::PortUpdateStatus status) {
    return status == catalog::PortUpdateStatus::UpdateAvailable ||
           status == catalog::PortUpdateStatus::ReleaseChanged;
}

namespace {



std::string formatUninstallStage(const installer::UninstallProgress& p) {
    switch (p.stage) {
        case installer::UninstallStage::Preparing:
            return "app/ports/uninstall_stage_preparing"_i18n;
        case installer::UninstallStage::DeletingFiles:
            return brls::getStr("app/ports/uninstall_stage_files",
                                std::to_string(p.done), std::to_string(p.total));
        case installer::UninstallStage::CleaningDirs:
            return brls::getStr("app/ports/uninstall_stage_dirs",
                                std::to_string(p.done), std::to_string(p.total));
        case installer::UninstallStage::DeletingForwarders:
            return "app/ports/uninstall_stage_forwarders"_i18n;
    }
    return "app/ports/uninstall_stage_preparing"_i18n;
}

struct UninstallUiState {
    std::atomic<bool> closed{false};
    std::mutex mtx;
    installer::UninstallProgress latest;
    bool updateQueued = false;
    brls::Dialog* dialog = nullptr;
    brls::Label* stageLabel = nullptr;
    brls::Label* itemLabel = nullptr;
    brls::Box* progressFill = nullptr;
    brls::Label* percentLabel = nullptr;
};

} // namespace

void uninstallPortWithProgress(
    const std::string& key,
    const std::string& displayName,
    std::function<void(bool ok, size_t removedFiles, const std::string& error)> onComplete) {
    if (githubUpdateRunning.load() || g_uninstallRunning.exchange(true)) {
        brls::Application::notify("app/ports/uninstall_busy"_i18n);
        if (onComplete) onComplete(false, 0, "app/ports/uninstall_busy"_i18n);
        return;
    }

    constexpr float kDialogBoxWidth = 520.0f;
    constexpr float kBarWidth = 472.0f;
    const bool isLight = ui::ThemeManager::instance().isCurrentThemeLight();

    auto* content = new brls::Box(brls::Axis::COLUMN);
    content->setWidth(kDialogBoxWidth);
    content->setPadding(24.0f, 24.0f, 24.0f, 24.0f);
    content->setAlignItems(brls::AlignItems::STRETCH);

    auto* titleLabel = new brls::Label();
    titleLabel->setAutoAnimate(false);
    titleLabel->setSingleLine(true);
    titleLabel->setText(brls::getStr("app/ports/uninstall_progress_title", displayName));
    titleLabel->setFontSize(20.0f);
    titleLabel->setTextColor(ui::ThemeManager::instance().getTextPrimaryColor());
    titleLabel->setMarginBottom(10.0f);
    content->addView(titleLabel);

    auto ui = std::make_shared<UninstallUiState>();

    ui->stageLabel = new brls::Label();
    ui->stageLabel->setAutoAnimate(false);
    ui->stageLabel->setSingleLine(true);
    ui->stageLabel->setText("app/ports/uninstall_stage_preparing"_i18n);
    ui->stageLabel->setFontSize(16.0f);
    ui->stageLabel->setTextColor(ui::ThemeManager::instance().getTextPrimaryColor());
    ui->stageLabel->setMarginBottom(4.0f);
    content->addView(ui->stageLabel);

    ui->itemLabel = new brls::Label();
    ui->itemLabel->setAutoAnimate(false);
    ui->itemLabel->setSingleLine(true);
    ui->itemLabel->setText("");
    ui->itemLabel->setFontSize(13.5f);
    ui->itemLabel->setTextColor(ui::ThemeManager::instance().getTextSecondaryColor());
    ui->itemLabel->setMarginBottom(14.0f);
    content->addView(ui->itemLabel);

    auto* progressBg = new brls::Box(brls::Axis::ROW);
    progressBg->setWidth(kBarWidth);
    progressBg->setHeight(10.0f);
    progressBg->setCornerRadius(5.0f);
    progressBg->setBackgroundColor(isLight ? nvgRGBA(0, 0, 0, 25) : nvgRGBA(42, 45, 52, 255));
    progressBg->setMarginBottom(8.0f);

    ui->progressFill = new brls::Box();
    ui->progressFill->setWidth(0.0f);
    ui->progressFill->setHeight(10.0f);
    ui->progressFill->setCornerRadius(5.0f);
    ui->progressFill->setBackgroundColor(ui::ThemeManager::instance().getAccentColor());
    progressBg->addView(ui->progressFill);
    content->addView(progressBg);

    ui->percentLabel = new brls::Label();
    ui->percentLabel->setAutoAnimate(false);
    ui->percentLabel->setText("0%");
    ui->percentLabel->setFontSize(13.0f);
    ui->percentLabel->setTextColor(ui::ThemeManager::instance().getTextSecondaryColor());
    ui->percentLabel->setHorizontalAlign(brls::HorizontalAlign::RIGHT);
    content->addView(ui->percentLabel);

    ui->dialog = new brls::Dialog(content);
    ui->dialog->setCancelable(false);
    if (auto* applet = ui->dialog->getAppletFrame()) {
        applet->setWidth(540.0f);
        applet->setCornerRadius(14.0f);
        applet->setBackgroundColor(isLight ? nvgRGBA(255, 255, 255, 252) : nvgRGBA(24, 26, 32, 252));
    }
    ui->dialog->open();

    const bool started = util::runInBackground([key, ui, onComplete]() {
        struct RunningGuard {
            ~RunningGuard() { g_uninstallRunning.store(false); }
        } guard;

        size_t removed = 0;
        std::string err;
        bool ok = false;
        try {
            ok = installer::InstalledPorts::instance().uninstall(
                key, removed, err,
                [ui](const installer::UninstallProgress& p) {
                    if (ui->closed.load() || g_appExiting.load()) return;
                    bool shouldSchedule = false;
                    {
                        std::lock_guard<std::mutex> lock(ui->mtx);
                        ui->latest = p;
                        if (!ui->updateQueued) {
                            ui->updateQueued = true;
                            shouldSchedule = true;
                        }
                    }
                    if (!shouldSchedule) return;
                    brls::sync([ui]() {
                        if (ui->closed.load() || g_appExiting.load()) return;
                        installer::UninstallProgress snap;
                        {
                            std::lock_guard<std::mutex> lock(ui->mtx);
                            snap = ui->latest;
                            ui->updateQueued = false;
                        }
                        if (ui->stageLabel) ui->stageLabel->setText(formatUninstallStage(snap));
                        if (ui->itemLabel) ui->itemLabel->setText(snap.current_item);
                        const float pct = std::max(0.0f, std::min(100.0f, snap.percent));
                        if (ui->progressFill) ui->progressFill->setWidth(kBarWidth * (pct / 100.0f));
                        if (ui->percentLabel) {
                            ui->percentLabel->setText(std::to_string(static_cast<int>(std::lround(pct))) + "%");
                        }
                    });
                },
                []() { return g_appExiting.load(); });
        } catch (const std::exception& e) {
            err = e.what();
            util::logLine(std::string("PortInstallFlow: uninstall exception: ") + e.what());
        } catch (...) {
            err = "Uninstall failed";
            util::logLine("PortInstallFlow: uninstall unknown exception");
        }

        if (g_appExiting.load()) {
            ui->closed.store(true);
            return;
        }
        brls::sync([ui, ok, removed, err, onComplete]() {
            if (ui->closed.exchange(true)) return;
            ui->stageLabel = nullptr;
            ui->itemLabel = nullptr;
            ui->progressFill = nullptr;
            ui->percentLabel = nullptr;
            ui->dialog->close([ok, removed, err, onComplete]() {
                if (onComplete) onComplete(ok, removed, err);
            });
        });
    }, "port-uninstall");

    if (!started) {
        g_uninstallRunning.store(false);
        ui->closed.store(true);
        ui->stageLabel = nullptr;
        ui->itemLabel = nullptr;
        ui->progressFill = nullptr;
        ui->percentLabel = nullptr;
        ui->dialog->close([onComplete]() {
            if (onComplete) onComplete(false, 0, "Failed to start uninstall task");
        });
    }
}

void confirmPortUninstall(const Game& game, std::function<void(bool ok)> onFinished) {
    if (githubUpdateRunning.load()) { if (onFinished) onFinished(false); return; }
    const std::string key = installer::InstalledPorts::keyFor(game.topic_id, game.title);
    installer::InstalledPort port;
    if (!installer::InstalledPorts::instance().load(key, port)) {
        brls::Application::notify("app/ports/not_installed"_i18n);
        if (onFinished) onFinished(false);
        return;
    }
    const std::string displayName = cleanTitle(game.title);
    auto* dialog = new brls::Dialog(makeTextBox({{brls::getStr("app/ports/uninstall_confirm", displayName,
                                                               std::to_string(port.files.size()))}}));
    dialog->setCancelable(true);
    dialog->addButton("app/ports/uninstall_btn"_i18n, [key, displayName, onFinished]() {
        uninstallPortWithProgress(key, displayName,
                                  [onFinished](bool ok, size_t removed, const std::string& err) {
                                      brls::Application::notify(
                                          ok ? brls::getStr("app/ports/uninstall_done", std::to_string(removed))
                                             : err);
                                      if (onFinished) onFinished(ok);
                                  });
    });
    dialog->addButton("app/common/cancel"_i18n, []() {});
    dialog->open();
}

} // namespace ui


