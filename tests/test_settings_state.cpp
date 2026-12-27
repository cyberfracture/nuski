// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "../examples/settings/document_window.h"
#include "../examples/settings/durable_write.h"
#include "../examples/settings/settings_app.h"
#include "../examples/settings/settings_store.h"
#include "../examples/settings/window_state.h"
#include "../src/window/window_base.h"

#include <nuski/agent/audits.h>
#include <nuski/core/file_lock.h>
#include <nuski/core/fs.h>
#include <nuski/core/json.h>
#include <nuski/core/process.h>
#include <nuski/gfx/font.h>
#include <nuski/ui/overlays.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {

using namespace nuski;
using namespace nuski::ui;
using namespace nuski::settings;
namespace fs = std::filesystem;

void check(bool condition, const char* reason) {
    if (condition) return;
    std::cerr << "FAIL: " << reason << '\n';
    std::abort();
}

struct TempDir {
    fs::path path;

    TempDir() {
        std::error_code ec;
        path = fs::temp_directory_path(ec) / ("nuski-settings-test-" + core::uuidV4());
        check(!ec && fs::create_directories(path, ec) && !ec, "create temp dir");
    }

    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

std::string readBytes(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    check(bool(in), "open file for reading");
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void writeBytes(const fs::path& file, std::string_view bytes) {
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    check(bool(out), "open file for writing");
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    check(bool(out), "write file bytes");
}

bool containsPath(const std::vector<fs::path>& list, const fs::path& target) {
    return std::find(list.begin(), list.end(), target) != list.end();
}

bool hasTempArtifacts(const fs::path& dir) {
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (entry.path().filename().string().starts_with(".nuski-")) return true;
    }
    return false;
}

#ifndef _WIN32
struct ChmodGuard {
    fs::path dir;
    mode_t restore;
    ~ChmodGuard() { ::chmod(dir.c_str(), restore); }
};
#endif

struct TestSettingsApp {
    HeadlessEventLoop loop;
    SettingsApp ui;

    explicit TestSettingsApp(SettingsStore initialStore)
        : ui(std::move(initialStore), loop) {
        auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
        check(bool(font), "load test font");
        check(ui.setFont(std::move(*font)), "set test font");
        check(ui.openMain(true), "open headless settings window");
    }
};

bool requireSymlinkCreated(const std::error_code& ec, const char* what) {
    if (!ec) return true;
#ifdef _WIN32
    if (ec.category() == std::system_category() && ec.value() == 1314) {
        std::cerr << "NOTE: skipping " << what
                  << " on Windows without symlink privilege: " << ec.message() << '\n';
        return false;
    }
#endif
    std::cerr << "FAIL: " << what << ": " << ec.message() << '\n';
    std::abort();
}

void testFirstLaunchAndNestedAncestorSyncs() {
    TempDir tmp;
    const fs::path nested = tmp.path / "alpha" / "beta" / "gamma";
    std::vector<fs::path> syncedDirs;
    DurableIoOps ops;
    ops.fsyncDir = [&syncedDirs](const fs::path& dir, std::string* err) {
        syncedDirs.push_back(dir);
        return core::fsyncDir(dir, err);
    };
    SettingsStore store(nested, ops);
    check(store.load() == LoadState::Missing, "first launch missing");
    check(store.options() == kDefaultAppearance, "first launch defaults");
    check(!fs::exists(tmp.path / "alpha"), "load does not create dirs");
    const auto res = store.save({false, true, false});
    check(res.status == SaveStatus::Durable, "nested save durable");
    check(containsPath(syncedDirs, tmp.path), "synced root ancestor parent");
    check(containsPath(syncedDirs, tmp.path / "alpha"), "synced alpha ancestor parent");
    check(containsPath(syncedDirs, tmp.path / "alpha" / "beta"), "synced beta ancestor parent");
    check(containsPath(syncedDirs, nested), "synced target parent dir");
    check(fs::is_regular_file(nested / "settings.json"), "settings.json created");
}

void testApplyAndReopenPersistence() {
    TempDir tmp;
    const fs::path profile = tmp.path / "profile";
    {
        TestSettingsApp host{SettingsStore(profile)};
        auto& ui = host.ui;
        auto& ctx = ui.application.session(ui.main)->context();
        ui.controls[0]->activate(ctx);
        ui.controls[1]->activate(ctx);
        ui.apply->activate(ctx);
        check(ui.saved == AppearanceOptions{false, true, true}, "ui saved updated");
    }
    {
        TestSettingsApp reopened{SettingsStore(profile)};
        check(reopened.ui.store.loadState() == LoadState::Loaded, "reopened loaded");
        check(reopened.ui.values() == AppearanceOptions{false, true, true},
              "reopened values persisted");
    }
}

void testLivePreviewAndCancel() {
    TempDir tmp;
    const fs::path profile = tmp.path / "profile";
    SettingsStore seed(profile);
    check(seed.save({true, false, true}).status == SaveStatus::Durable, "seed save");
    const std::string beforeBytes = readBytes(profile / "settings.json");

    TestSettingsApp host{SettingsStore(profile)};
    auto& ui = host.ui;
    ui.showPreview();
    auto& ctx = ui.application.session(ui.main)->context();
    auto& prevCtx = ui.application.session(ui.preview)->context();
    ui.controls[0]->activate(ctx);
    ui.controls[1]->activate(ctx);
    ui.controls[2]->activate(ctx);
    check(prevCtx.compactDesktop(), "preview compact enabled live");
    check(!ui.previewLabel->visible, "preview tips hidden live");
    ui.cancel->activate(ctx);
    check(ui.values() == AppearanceOptions{true, false, true}, "cancel reverted toggles");
    check(!prevCtx.compactDesktop(), "preview compact reverted");
    check(ui.previewLabel->visible, "preview tips reverted");
    check(readBytes(profile / "settings.json") == beforeBytes, "cancel did not touch disk");
}

void testDiscardNeverPersistsDraft() {
    TempDir tmp;
    const fs::path profile = tmp.path / "profile";
    {
        TestSettingsApp host{SettingsStore(profile)};
        auto& ui = host.ui;
        ui.showPreview();
        auto& session = *ui.application.session(ui.main);
        auto& ctx = session.context();
        auto& stack = static_cast<OverlayStack&>(session.root());
        ui.controls[0]->activate(ctx);
        ui.controls[1]->activate(ctx);
        ui.controls[2]->activate(ctx);
        ui.apply->activate(ctx);
        check(ui.saved == AppearanceOptions{false, true, false}, "applied initial");

        ui.controls[0]->activate(ctx);
        check(ui.values() != ui.saved, "dirty draft created");
        check(!ui.application.close(ui.main) && ui.confirming, "close vetoed");
        gfx::DrawList frame;
        ctx.RenderFrame(stack, frame, 640, 480);
        ctx.dispatch(stack, window::KeyEvent{window::Key::Return, 0, true, false, 0, {}});
        check(ui.application.session(ui.main) != nullptr, "destructive return did not discard");
        check(!ui.application.close(ui.main) && ui.confirming, "re-prompt discard");
        ctx.RenderFrame(stack, frame, 640, 480);
        static_cast<ConfirmDialog*>(stack.top())->accept();
        ui.application.run();
        check(ui.saved == AppearanceOptions{false, true, false}, "discard kept saved unchanged");
        check(!ui.application.session(ui.main), "main closed on discard");
        check(!ui.application.session(ui.preview), "preview closed on discard");
    }
    SettingsStore verify(profile);
    check(verify.load() == LoadState::Loaded, "reopen after discard");
    check(verify.options() == AppearanceOptions{false, true, false}, "draft was never persisted");
}

void testRepeatedCloseAndEscapeFocusRestore() {
    TempDir tmp;
    TestSettingsApp host{SettingsStore(tmp.path / "profile")};
    auto& ui = host.ui;
    ui.showPreview();
    auto& session = *ui.application.session(ui.main);
    auto& ctx = session.context();
    auto& stack = static_cast<OverlayStack&>(session.root());
    ui.controls[2]->activate(ctx);
    ctx.focus(ui.search, FocusReason::Keyboard);
    check(!ui.application.close(ui.main) && ui.confirming, "first close opens dialog");
    Widget* firstDialog = stack.top();
    check(firstDialog != nullptr, "dialog pushed");
    check(!ui.application.close(ui.main) && stack.top() == firstDialog, "single dialog guard");
    gfx::DrawList frame;
    ctx.RenderFrame(stack, frame, 640, 480);
    ctx.dispatch(stack, window::KeyEvent{window::Key::Escape, 0, true, false, 0, {}});
    check(!ui.confirming && stack.top() == nullptr, "escape closed dialog");
    check(ctx.focused() == ui.search, "escape restored focus to search");
}

void testPreRenameFailureAndRetry() {
    TempDir tmp;
    const fs::path profile = tmp.path / "profile";
    bool failWrite = false;
    DurableIoOps ops;
    ops.writeAtomic = [&failWrite](const fs::path& path, std::string_view bytes,
                                   std::string* err, bool syncParent) {
        if (failWrite) {
            if (err) *err = "Injected pre-rename write failure";
            return false;
        }
        return core::AtomicFile::write(path, bytes, err, syncParent);
    };
    SettingsStore store(profile, ops);
    check(store.save({true, false, true}).status == SaveStatus::Durable, "initial durable write");
    const std::string before = readBytes(profile / "settings.json");

    failWrite = true;
    const auto failed = store.save({false, true, false});
    check(failed.status == SaveStatus::FailedBeforeReplace, "injected pre-rename failed");
    check(readBytes(profile / "settings.json") == before, "destination untouched on pre-rename failure");
    check(store.options() == AppearanceOptions{true, false, true}, "saved options unchanged");

    failWrite = false;
    const auto retried = store.save({false, true, false});
    check(retried.status == SaveStatus::Durable, "retry after pre-rename failure succeeded");
    check(store.options() == AppearanceOptions{false, true, false}, "retried options saved");

    const fs::path dirTarget = tmp.path / "dir_profile" / "settings.json";
    fs::create_directories(dirTarget);
    const auto directDirRes = writeFileDurable(dirTarget, "{}");
    check(directDirRes.status == DurableWriteStatus::FailedBeforeReplace, "real dir-at-target failed");
    check(fs::is_directory(dirTarget), "dir-at-target untouched");
    SettingsStore dirStore(tmp.path / "dir_profile");
    check(dirStore.load() == LoadState::Inaccessible, "dir-at-target inaccessible on load");
    check(!dirStore.canReset(), "dir-at-target cannot reset");
}

void testPostRenameDirSyncFailureInjected() {
    TempDir tmp;
    const fs::path profile = tmp.path / "profile";
    bool failDirSync = false;
    DurableIoOps ops;
    ops.fsyncDir = [&failDirSync, profile](const fs::path& dir, std::string* err) {
        if (failDirSync && dir == profile) {
            if (err) *err = "Injected dir fsync failure";
            return false;
        }
        return core::fsyncDir(dir, err);
    };
    TestSettingsApp host{SettingsStore(profile, ops)};
    auto& ui = host.ui;
    auto& ctx = ui.application.session(ui.main)->context();
    failDirSync = true;
    ui.controls[0]->activate(ctx);
    ui.apply->activate(ctx);
    check(ui.saved == AppearanceOptions{false, false, true}, "saved advanced after replace");
    check(ui.durabilityPending, "durabilityPending set");
    check(ui.retrySyncButton->visible, "retry sync button visible");
    check(ui.status->accessibleName.find("sync pending") != std::string::npos,
          "durability warning shown");
    check(ui.notice->visible, "durability notice visible");
    check(ui.notice->accessibleName.find("Injected dir fsync failure") != std::string::npos,
          "durability notice surfaces failure text");

    ui.controls[1]->activate(ctx);
    ui.cancel->activate(ctx);
    check(ui.durabilityPending, "cancel preserves durabilityPending");
    check(ui.retrySyncButton->visible, "retry sync button preserved after refresh");
    check(ui.notice->visible, "durability notice preserved after cancel");

    failDirSync = false;
    ui.retrySyncButton->activate(ctx);
    check(!ui.durabilityPending, "retryDurabilitySync cleared pending");
    check(!ui.retrySyncButton->visible, "retry sync button hidden");
    check(!ui.notice->visible, "durability notice cleared after retry");
    check(ui.status->accessibleName == "All changes applied", "status restored after retry");
}

void testPostRenameDirSyncFailurePosixChmod() {
#ifndef _WIN32
    if (::geteuid() == 0) {
        std::cerr << "NOTE: skipping POSIX chmod 0300 dir-sync test because euid == 0\n";
        return;
    }
    TempDir tmp;
    const fs::path profile = tmp.path / "chmod_profile";
    SettingsStore store(profile);
    check(store.save({true, false, true}).status == SaveStatus::Durable, "seed chmod dir");
    ChmodGuard guard{profile, 0700};
    check(::chmod(profile.c_str(), 0300) == 0, "chmod 0300");
    const auto res = store.save({false, true, false});
    check(res.status == SaveStatus::ReplacedSyncFailed, "chmod 0300 triggers ReplacedSyncFailed");
    check(store.hasPendingDurabilitySync(), "pending sync recorded under chmod 0300");
    check(::chmod(profile.c_str(), 0700) == 0, "restore chmod 0700");
    const auto retry = store.retryDurabilitySync();
    check(retry.status == SaveStatus::Durable, "retry after chmod 0700 durable");
    check(!store.hasPendingDurabilitySync(), "pending cleared after chmod retry");
    SettingsStore verify(profile);
    check(verify.load() == LoadState::Loaded, "reload after chmod retry");
    check(verify.options() == AppearanceOptions{false, true, false}, "replaced content persisted");
#endif
}

void testConsecutiveSavesPreservePendingDirSyncs() {
    TempDir tmp;
    const fs::path nested = tmp.path / "anc" / "profile";
    bool failAncestor = true;
    bool failParent = false;
    DurableIoOps ops;
    ops.fsyncDir = [&](const fs::path& dir, std::string* err) {
        if (failAncestor && dir == tmp.path) {
            if (err) *err = "Injected ancestor sync failure";
            return false;
        }
        if (failParent && dir == nested) {
            if (err) *err = "Injected parent sync failure";
            return false;
        }
        return core::fsyncDir(dir, err);
    };
    SettingsStore store(nested, ops);
    const auto r1 = store.save({false, false, true});
    check(r1.status == SaveStatus::ReplacedSyncFailed, "first save records ancestor sync failure");
    check(containsPath(r1.pendingSyncDirs, tmp.path), "first save pending includes ancestor parent");

    const auto r2 = store.save({false, true, false});
    check(r2.status == SaveStatus::ReplacedSyncFailed, "second save preserves unresolved ancestor sync");
    check(containsPath(r2.pendingSyncDirs, tmp.path), "second save still lists ancestor parent");
    check(store.hasPendingDurabilitySync(), "store retains pending sync across consecutive saves");

    failParent = true;
    const auto r3 = store.save({true, true, false});
    check(r3.status == SaveStatus::ReplacedSyncFailed, "third save accumulates parent and ancestor syncs");
    check(containsPath(r3.pendingSyncDirs, tmp.path), "accumulated pending keeps ancestor parent");
    check(containsPath(r3.pendingSyncDirs, nested), "accumulated pending adds profile dir");

    failAncestor = false;
    failParent = false;
    const auto r4 = store.save({true, false, false});
    check(r4.status == SaveStatus::Durable, "fourth save flushes prior pending syncs");
    check(!store.hasPendingDurabilitySync(), "pending syncs cleared once flushed");
    check(r4.pendingSyncDirs.empty(), "no pending dirs remain after flush");
}

void testEnsureDirectoryChainPartialCreationSyncsAncestors() {
    TempDir tmp;
    const fs::path targetA = tmp.path / "p1" / "p2" / "p3";
    std::vector<fs::path> syncedA;
    DurableIoOps opsA;
    opsA.createDirectory = [&](const fs::path& dir, std::error_code& ec) {
        if (dir == tmp.path / "p1" / "p2") {
            ec = std::make_error_code(std::errc::permission_denied);
            return false;
        }
        return fs::create_directory(dir, ec);
    };
    opsA.fsyncDir = [&](const fs::path& dir, std::string* err) {
        syncedA.push_back(dir);
        return core::fsyncDir(dir, err);
    };
    const auto resA = ensureDirectoryChain(targetA, opsA);
    check(!resA.ok, "partial directory creation reports failure");
    check(!resA.error.empty(), "partial directory creation records creation error");
    check(resA.syncError.empty(), "successful ancestor sync leaves syncError empty");
    check(containsPath(resA.createdDirs, tmp.path / "p1"), "earlier ancestor p1 recorded");
    check(containsPath(syncedA, tmp.path), "already-created ancestor parent was synced");
    check(resA.failedSyncDirs.empty(), "successful ancestor sync has no failedSyncDirs");

    auto makePartialFailOps = [root = tmp.path](const fs::path& failDir, const char* syncMsg) {
        DurableIoOps ops;
        ops.createDirectory = [failDir](const fs::path& dir, std::error_code& ec) {
            if (dir == failDir) {
                ec = std::make_error_code(std::errc::permission_denied);
                return false;
            }
            return fs::create_directory(dir, ec);
        };
        ops.fsyncDir = [root, syncMsg](const fs::path& dir, std::string* err) {
            if (dir == root) {
                if (err) *err = syncMsg;
                return false;
            }
            return core::fsyncDir(dir, err);
        };
        return ops;
    };

    const fs::path failDirB = tmp.path / "q1" / "q2";
    const auto resB = ensureDirectoryChain(
        failDirB, makePartialFailOps(failDirB, "Injected partial-create ancestor sync failure"));
    check(!resB.ok, "partial directory creation with sync fail reports failure");
    check(!resB.error.empty(), "partial creation preserves directory creation error");
    check(resB.syncError == "Injected partial-create ancestor sync failure",
          "partial creation preserves distinct syncError diagnostic");
    check(resB.error != resB.syncError, "creation error and syncError remain distinct");
    check(containsPath(resB.failedSyncDirs, tmp.path),
          "partial creation records failed ancestor sync dir");

    const fs::path failDirC = tmp.path / "r1" / "r2";
    const auto resC = writeFileDurable(
        failDirC / "settings.json", "{}",
        makePartialFailOps(failDirC, "Injected writeFileDurable partial-create sync failure"));
    check(resC.status == DurableWriteStatus::FailedBeforeReplace, "partial-create write fails");
    check(containsPath(resC.pendingSyncDirs, tmp.path), "partial-create records failed ancestor sync");

    const fs::path profileD = tmp.path / "s1" / "s2";
    SettingsStore storeD(
        profileD, makePartialFailOps(profileD, "Injected store partial-create sync failure"));
    const auto saveD = storeD.save({false, true, false});
    check(saveD.status == SaveStatus::FailedBeforeReplace, "store partial-create save fails");
    check(!saveD.error.empty(), "store partial-create save returns creation error");
    check(saveD.error != "Injected store partial-create sync failure",
          "store partial-create save error stays distinct from sync diagnostic");
    check(storeD.hasPendingDurabilitySync(), "store partial-create records pending sync");
    check(containsPath(storeD.pendingSyncDirs(), tmp.path),
          "store partial-create records pending ancestor dir");
    check(storeD.durabilityError() == "Injected store partial-create sync failure",
          "store partial-create records real syncError in durabilityError");
}

void testInterruptedAtomicFile() {
    TempDir tmp;
    const fs::path profile = tmp.path / "profile";
    SettingsStore store(profile);
    check(store.save({true, false, true}).status == SaveStatus::Durable, "initial atomic seed");
    const fs::path target = profile / "settings.json";
    const std::string original = readBytes(target);
    {
        core::AtomicFile uncommitted(target);
        check(uncommitted.append("{\"partial\":"), "append uncommitted");
    }
    check(readBytes(target) == original, "destructor left target intact");
    check(!hasTempArtifacts(profile), "destructor removed temp file");
    {
        core::AtomicFile aborted(target);
        check(aborted.append("{\"aborted\":"), "append aborted");
        aborted.abort();
    }
    check(readBytes(target) == original, "abort left target intact");
    check(!hasTempArtifacts(profile), "abort removed temp file");
}

void testV0MigrationAndUnknownKeys() {
    TempDir tmp;
    const fs::path profileA = tmp.path / "legacy_no_ver";
    const std::string rawA =
        R"({"dark":false,"compact":true,"tips":false,"note":"keep","meta":{"n":42}})";
    writeBytes(profileA / "settings.json", rawA);
    SettingsStore storeA(profileA);
    check(storeA.load() == LoadState::Migrated, "v0 missing version migrated");
    check(storeA.options() == AppearanceOptions{false, true, false}, "v0 values migrated");
    check(readBytes(profileA / "settings.json") == rawA, "migration does not write before Apply");
    check(storeA.save({true, true, false}).status == SaveStatus::Durable, "save migrated v0");

    const auto parsed = core::JsonValue::parse(readBytes(profileA / "settings.json"));
    check(parsed.has_value(), "migrated output is valid json");
    const auto* root = parsed->getIf<core::JsonValue::Object>();
    check(root != nullptr && *root->at("version").getIf<std::int64_t>() == 1, "upgraded to v1");
    check(*root->at("note").getIf<std::string>() == "keep", "unknown root string preserved");
    check(*root->at("meta").getIf<core::JsonValue::Object>()->at("n").getIf<std::int64_t>() == 42,
          "unknown nested object preserved");

    const fs::path profileB = tmp.path / "legacy_v0";
    writeBytes(profileB / "settings.json", R"({"version":0,"dark":false,"extra":true})");
    SettingsStore storeB(profileB);
    check(storeB.load() == LoadState::Migrated, "explicit version 0 migrated");
    check(storeB.options() == AppearanceOptions{false, false, true}, "v0 defaults missing bools");
    check(storeB.save({false, false, true}).status == SaveStatus::Durable, "save explicit v0");
    const auto parsedB = core::JsonValue::parse(readBytes(profileB / "settings.json"));
    check(*parsedB->getIf<core::JsonValue::Object>()->at("extra").getIf<bool>() == true,
          "explicit v0 unknown key preserved");
}

void testV1UnknownKeysAndCompactFallback() {
    TempDir tmp;
    const fs::path profile = tmp.path / "v1_compact";
    core::JsonValue::Array many;
    many.reserve(7500);
    for (int i = 0; i < 7500; ++i) many.emplace_back("abc");
    core::JsonValue::Object app{{"dark", true}, {"compact", false}, {"tips", true}, {"accent", "cobalt"}};
    core::JsonValue::Object root{
        {"version", std::int64_t{1}},
        {"appearance", core::JsonValue(app)},
        {"items", core::JsonValue(std::move(many))},
    };
    const std::string compact = core::JsonValue(root).serialize(0, kMaxJsonDepth);
    const std::string pretty = core::JsonValue(root).serialize(2, kMaxJsonDepth);
    check(compact.size() <= kMaxSettingsBytes && pretty.size() > kMaxSettingsBytes,
          "compact fits 64 KiB while pretty exceeds 64 KiB");

    writeBytes(profile / "settings.json", compact);
    SettingsStore store(profile);
    check(store.load() == LoadState::Loaded, "load compact v1");
    check(store.save({false, true, false}).status == SaveStatus::Durable, "save fell back to compact");
    const std::string savedBytes = readBytes(profile / "settings.json");
    check(savedBytes.size() <= kMaxSettingsBytes, "compact fallback within 64 KiB");
    const auto reparsed = core::JsonValue::parse(savedBytes);
    const auto* outRoot = reparsed->getIf<core::JsonValue::Object>();
    const auto* outApp = outRoot->at("appearance").getIf<core::JsonValue::Object>();
    check(*outApp->at("accent").getIf<std::string>() == "cobalt", "unknown appearance key preserved");
    check(outRoot->at("items").getIf<core::JsonValue::Array>()->size() == 7500, "unknown array preserved");
}

void testSizeExceededRefusal() {
    TempDir tmp;
    const fs::path profile = tmp.path / "size_limit";
    const std::string prefix =
        R"({"appearance":{"compact":true,"dark":true,"tips":true},"pad":")";
    const std::string suffix = R"(","version":1})";
    const std::size_t padLen = kMaxSettingsBytes - prefix.size() - suffix.size();
    const std::string exact = prefix + std::string(padLen, 'a') + suffix;
    check(exact.size() == kMaxSettingsBytes, "constructed exact 64 KiB compact file");
    writeBytes(profile / "settings.json", exact);
    SettingsStore store(profile);
    check(store.load() == LoadState::Loaded, "exact 64 KiB loads");
    const auto res = store.save({false, false, false});
    check(res.status == SaveStatus::SizeExceeded, "growth past 64 KiB refused");
    check(readBytes(profile / "settings.json") == exact, "size exceeded did not touch disk");
}

void testUnsupportedVersionAndLossyDoubleReadOnly() {
    TempDir tmp;
    const fs::path newerDir = tmp.path / "newer";
    const std::string newerRaw =
        R"({"version":2,"appearance":{"dark":false,"compact":false,"tips":false}})";
    writeBytes(newerDir / "settings.json", newerRaw);
    SettingsStore newer(newerDir);
    check(newer.load() == LoadState::UnsupportedNewerVersion, "version > 1 unsupported");
    check(newer.isReadOnly() && newer.canReset(), "newer version read-only & resettable");
    check(newer.save({true, true, true}).status == SaveStatus::ReadOnlyBlocked, "newer save blocked");
    check(readBytes(newerDir / "settings.json") == newerRaw, "newer file untouched");

    const fs::path bigDir = tmp.path / "big_double";
    const std::string bigRaw =
        R"({"version":1,"appearance":{"dark":true,"compact":false,"tips":true},"nested":{"id":9223372036854775808}})";
    writeBytes(bigDir / "settings.json", bigRaw);
    SettingsStore big(bigDir);
    check(big.load() == LoadState::Loaded, "lossy integral double loaded");
    check(big.isReadOnly() && big.canReset(), "lossy double >= 2^63 read-only & resettable");
    check(big.save({false, false, false}).status == SaveStatus::ReadOnlyBlocked, "lossy save blocked");
    check(readBytes(bigDir / "settings.json") == bigRaw, "lossy file untouched");

    const fs::path okDir = tmp.path / "safe_nums";
    writeBytes(okDir / "settings.json",
               R"({"version":1,"appearance":{"dark":true,"compact":false,"tips":true},"max":9223372036854775807,"ratio":1.5})");
    SettingsStore ok(okDir);
    check(ok.load() == LoadState::Loaded && !ok.isReadOnly(), "int64 max and 1.5 stay writable");
}

void testMalformedDuplicateAndOversizedReadOnly() {
    TempDir tmp;
    const std::array<std::string_view, 7> malformedCases = {
        R"({broken)",
        R"([1,2,3])",
        R"({"version":1.0,"appearance":{"dark":true,"compact":false,"tips":true}})",
        R"({"version":"1","appearance":{"dark":true,"compact":false,"tips":true}})",
        R"({"version":1,"appearance":{"dark":1,"compact":false,"tips":true}})",
        R"({"version":1,"appearance":{"dark":true,"dark":false,"compact":false,"tips":true}})",
        R"({"version":1,"appearance":{"dark":true,"compact":false,"tips":true},"d":[[[[[[[[[[[[[[[[[1]]]]]]]]]]]]]]]]]})",
    };
    for (std::size_t i = 0; i < malformedCases.size(); ++i) {
        const fs::path dir = tmp.path / ("bad_" + std::to_string(i));
        writeBytes(dir / "settings.json", malformedCases[i]);
        SettingsStore store(dir);
        check(store.load() == LoadState::Malformed, "malformed case rejected");
        check(store.isReadOnly() && store.canReset(), "malformed read-only & resettable");
        check(store.save({false, false, false}).status == SaveStatus::ReadOnlyBlocked, "malformed blocked");
    }

    const fs::path overDir = tmp.path / "oversized";
    writeBytes(overDir / "settings.json", std::string(kMaxSettingsBytes + 1, ' '));
    SettingsStore over(overDir);
    check(over.load() == LoadState::Oversized, "oversized detected");
    check(over.isReadOnly() && over.canReset(), "oversized read-only & resettable");
    check(over.save({false, false, false}).status == SaveStatus::ReadOnlyBlocked, "oversized blocked");
}

void testInaccessiblePathsFifoAndSymlinkLock() {
    SettingsStore relative("relative/settings/dir");
    check(relative.load() == LoadState::Inaccessible, "relative profileDir inaccessible");
    check(relative.isReadOnly() && !relative.canReset(), "relative cannot reset");
    check(relative.save({false, false, false}).status == SaveStatus::ReadOnlyBlocked, "relative save blocked");
    check(relative.resetWithBackup().status == SaveStatus::ReadOnlyBlocked, "relative reset blocked");

#ifndef _WIN32
    TempDir tmp;
    const fs::path fifoDir = tmp.path / "fifo_profile";
    fs::create_directories(fifoDir);
    const fs::path fifoPath = fifoDir / "settings.json";
    check(::mkfifo(fifoPath.c_str(), 0600) == 0, "create fifo");
    SettingsStore fifoStore(fifoDir);
    check(fifoStore.load() == LoadState::Inaccessible, "fifo rejected without blocking");
    check(!fifoStore.canReset(), "fifo cannot reset");
    check(fifoStore.save({false, false, false}).status == SaveStatus::ReadOnlyBlocked, "fifo save blocked");

    const fs::path lockDir = tmp.path / "symlink_lock";
    fs::create_directories(lockDir);
    writeBytes(tmp.path / "lock_target", "");
    std::error_code ec;
    fs::create_symlink(tmp.path / "lock_target", lockDir / "settings.json.lock", ec);
    check(!ec, "create symlink .lock");
    SettingsStore lockStore(lockDir);
    check(lockStore.load() == LoadState::Inaccessible, "symlink .lock inaccessible");
    check(!lockStore.canReset(), "symlink .lock cannot reset");
    check(lockStore.save({false, false, false}).status == SaveStatus::ReadOnlyBlocked, "symlink .lock blocked");
#endif
}

void testSymlinkLeafVsSymlinkParent() {
    TempDir tmp;
    const fs::path realFile = tmp.path / "real.json";
    const std::string targetContent =
        R"({"version":1,"appearance":{"dark":false,"compact":true,"tips":false}})";
    writeBytes(realFile, targetContent);

    const fs::path leafDir = tmp.path / "leaf_link_profile";
    fs::create_directories(leafDir);
    std::error_code ec;
    fs::create_symlink(realFile, leafDir / "settings.json", ec);
    if (!requireSymlinkCreated(ec, "create leaf symlink")) return;

    SettingsStore leafStore(leafDir);
    check(leafStore.load() == LoadState::SymlinkReadOnly, "symlink leaf read-only");
    check(leafStore.isReadOnly() && !leafStore.canReset(), "symlink leaf cannot reset");
    check(leafStore.save({true, true, true}).status == SaveStatus::ReadOnlyBlocked, "symlink leaf save blocked");
    check(leafStore.resetWithBackup().status == SaveStatus::ReadOnlyBlocked, "symlink leaf reset blocked");
    check(readBytes(realFile) == targetContent, "symlink target untouched");

    const fs::path realParent = tmp.path / "real_parent";
    const fs::path linkParent = tmp.path / "link_parent";
    fs::create_directories(realParent);
    fs::create_directory_symlink(realParent, linkParent, ec);
    if (!requireSymlinkCreated(ec, "create parent directory symlink")) return;

    SettingsStore parentStore(linkParent);
    check(parentStore.load() == LoadState::Missing, "symlink parent missing initially");
    check(parentStore.save({false, true, false}).status == SaveStatus::Durable, "symlink parent writable");
    check(fs::is_regular_file(realParent / "settings.json"), "written through symlink parent");
    SettingsStore reloadParent(linkParent);
    check(reloadParent.load() == LoadState::Loaded, "reload through symlink parent");
    check(reloadParent.options() == AppearanceOptions{false, true, false}, "reloaded options match");
}

void testResetWithNonClobberingBackups() {
    TempDir tmp;
    const fs::path profile = tmp.path / "reset_profile";
    const std::string oversized(kMaxSettingsBytes + 128, 'Z');
    writeBytes(profile / "settings.json", oversized);

    SettingsStore store(profile);
    check(store.load() == LoadState::Oversized && store.canReset(), "oversized resettable");
    const auto r1 = store.resetWithBackup();
    check(r1.status == SaveStatus::Durable, "first reset durable");
    check(r1.backupPath == profile / "settings.json.bak", "created .bak");
    check(readBytes(profile / "settings.json.bak") == oversized, ".bak has exact original bytes");
    check(store.options() == kDefaultAppearance, "reset restored defaults");

    const std::string bad2 = "{corrupt-second";
    writeBytes(profile / "settings.json", bad2);
    check(store.load() == LoadState::Malformed && store.canReset(), "malformed resettable");
    const auto r2 = store.resetWithBackup();
    check(r2.status == SaveStatus::Durable, "second reset durable");
    check(r2.backupPath == profile / "settings.json.bak.1", "created .bak.1 without clobbering .bak");
    check(readBytes(profile / "settings.json.bak") == oversized, ".bak preserved");
    check(readBytes(profile / "settings.json.bak.1") == bad2, ".bak.1 has malformed bytes");

    for (int i = 2; i <= 9; ++i) {
        writeBytes(profile / ("settings.json.bak." + std::to_string(i)), "occupied");
    }
    const std::string badFull = "{all-slots-full";
    writeBytes(profile / "settings.json", badFull);
    check(store.load() == LoadState::Malformed, "reload when backup slots full");
    const auto rFull = store.resetWithBackup();
    check(rFull.status == SaveStatus::FailedBeforeReplace, "aborts when all .bak..9 occupied");
    check(readBytes(profile / "settings.json") == badFull, "original untouched when slots full");

    const fs::path failDir = tmp.path / "reset_backup_fail";
    writeBytes(failDir / "settings.json", "{malformed");
    DurableIoOps failOps;
    failOps.createExclusiveBackup = [](const fs::path&, const fs::path&,
                                       bool& alreadyExists, std::string& err) {
        alreadyExists = false;
        err = "Permission denied";
        return false;
    };
    SettingsStore failStore(failDir, failOps);
    check(failStore.load() == LoadState::Malformed, "load for backup-fail reset");
    const auto rFail = failStore.resetWithBackup();
    check(rFail.status == SaveStatus::FailedBeforeReplace, "aborts when exclusive backup fails");
    check(readBytes(failDir / "settings.json") == "{malformed", "original untouched on backup failure");
}

void testResetExclusiveBackupConcurrentCollision() {
    TempDir tmp;
    const fs::path profile = tmp.path / "reset_race";
    const std::string originalBad = "{corrupt-before-race";
    const std::string concurrentBak = "concurrent-external-backup";
    writeBytes(profile / "settings.json", originalBad);

    bool injectedRace = false;
    DurableIoOps ops;
    ops.createExclusiveBackup = [&](const fs::path& from, const fs::path& to,
                                    bool& alreadyExists, std::string& err) {
        if (!injectedRace && to == profile / "settings.json.bak") {
            injectedRace = true;
            writeBytes(to, concurrentBak);
        }
        return createExclusiveBackupFile(from, to, alreadyExists, err);
    };
    SettingsStore store(profile, ops);
    check(store.load() == LoadState::Malformed && store.canReset(), "load malformed for collision test");
    const auto res = store.resetWithBackup();
    check(injectedRace, "injected concurrent .bak creation ran");
    check(res.status == SaveStatus::Durable, "reset recovered onto .bak.1");
    check(res.backupPath == profile / "settings.json.bak.1", "backup stepped cleanly to .bak.1");
    check(readBytes(profile / "settings.json.bak") == concurrentBak, "concurrent .bak untouched");
    check(readBytes(profile / "settings.json.bak.1") == originalBad, ".bak.1 has original bytes");
    check(store.options() == kDefaultAppearance, "defaults restored after collision recovery");
}

void testResetPreservesBackupPathOnPostBackupFailure() {
    TempDir tmp;
    const fs::path syncFailProfile = tmp.path / "reset_post_backup_fsync_fail";
    const std::string rawA = "{corrupt-post-backup-fsync";
    writeBytes(syncFailProfile / "settings.json", rawA);

    int profileFsyncCount = 0;
    DurableIoOps syncFailOps;
    syncFailOps.fsyncDir = [&](const fs::path& dir, std::string* err) {
        if (dir == syncFailProfile) {
            ++profileFsyncCount;
            if (profileFsyncCount == 2) {
                if (err) *err = "Injected post-backup dir fsync failure";
                return false;
            }
        }
        return core::fsyncDir(dir, err);
    };
    SettingsStore storeA(syncFailProfile, syncFailOps);
    check(storeA.load() == LoadState::Malformed, "load malformed for post-backup fsync fail");
    const auto resA = storeA.resetWithBackup();
    check(resA.status == SaveStatus::FailedBeforeReplace, "post-backup fsync failure reported");
    check(resA.backupPath == syncFailProfile / "settings.json.bak",
          "post-backup fsync failure preserves backupPath");
    check(fs::is_regular_file(resA.backupPath), "backup file exists after post-backup fsync fail");
    check(readBytes(resA.backupPath) == rawA, "backup contents intact after post-backup fsync fail");
    check(fs::is_regular_file(syncFailProfile / "settings.json"),
          "original settings.json stays intact after post-backup fsync fail");
    check(readBytes(syncFailProfile / "settings.json") == rawA,
          "original settings.json bytes intact after post-backup fsync fail");

    const fs::path writeFailProfile = tmp.path / "reset_post_backup_write_fail";
    const std::string rawB = "{corrupt-post-backup-write";
    writeBytes(writeFailProfile / "settings.json", rawB);
    DurableIoOps writeFailOps;
    writeFailOps.writeAtomic = [](const fs::path&, std::string_view, std::string* err, bool) {
        if (err) *err = "Injected post-backup default write failure";
        return false;
    };
    SettingsStore storeB(writeFailProfile, writeFailOps);
    check(storeB.load() == LoadState::Malformed, "load malformed for post-backup write fail");
    const auto resB = storeB.resetWithBackup();
    check(resB.status == SaveStatus::FailedBeforeReplace, "post-backup write failure reported");
    check(resB.backupPath == writeFailProfile / "settings.json.bak",
          "post-backup write failure preserves backupPath");
    check(fs::is_regular_file(resB.backupPath), "backup file exists after post-backup write fail");
    check(readBytes(resB.backupPath) == rawB, "backup contents intact after post-backup write fail");
    check(fs::is_regular_file(writeFailProfile / "settings.json"),
          "original settings.json stays intact after post-backup write fail");
    check(readBytes(writeFailProfile / "settings.json") == rawB,
          "original settings.json bytes intact after post-backup write fail");
}

void testCopyExclusiveBackupFallback() {
    TempDir tmp;
    const fs::path src = tmp.path / "source.json";
    std::string payload(20000, '\0');
    for (std::size_t i = 0; i < payload.size(); ++i) {
        payload[i] = static_cast<char>((i * 31 + 7) & 0xFF);
    }
    writeBytes(src, payload);

    const fs::path dstOk = tmp.path / "source.json.bak";
    bool existsOk = true;
    std::string errOk = "stale";
    bool synced = false;
    const nuski::settings::detail::SyncFileFn trackSync =
        [&synced](core::NativeFileHandle h, std::string* err) {
            synced = true;
            return core::syncFileDurable(h, err);
        };
    check(nuski::settings::detail::copyExclusiveBackupFile(
              src, dstOk, existsOk, errOk, trackSync),
          "exclusive copy fallback succeeds");
    check(!existsOk, "exclusive copy clears alreadyExists on success");
    check(errOk.empty(), "exclusive copy clears error on success");
    check(synced, "exclusive copy invokes durable file sync");
    check(readBytes(dstOk) == payload, "exclusive copy preserves exact bytes");
    check(readBytes(src) == payload, "exclusive copy leaves source intact");

    const std::string sentinel = "existing-backup-sentinel";
    const fs::path dstExisting = tmp.path / "source.json.bak.1";
    writeBytes(dstExisting, sentinel);
    bool existsCollision = false;
    std::string errCollision = "stale";
    check(!nuski::settings::detail::copyExclusiveBackupFile(
              src, dstExisting, existsCollision, errCollision),
          "exclusive copy fails on collision");
    check(existsCollision, "exclusive copy reports alreadyExists on EEXIST");
    check(errCollision.empty(), "exclusive copy leaves error empty on EEXIST");
    check(readBytes(dstExisting) == sentinel, "exclusive copy leaves existing backup untouched");
    check(readBytes(src) == payload, "exclusive copy leaves source intact on collision");

    const fs::path dstFail = tmp.path / "source.json.bak.2";
    bool existsFail = true;
    std::string errFail;
    const nuski::settings::detail::SyncFileFn failSync =
        [](core::NativeFileHandle, std::string* err) {
            if (err) *err = "Injected exclusive backup sync failure";
            return false;
        };
    check(!nuski::settings::detail::copyExclusiveBackupFile(
              src, dstFail, existsFail, errFail, failSync),
          "exclusive copy fails when sync fails");
    check(!existsFail, "sync failure does not set alreadyExists");
    check(errFail == "Injected exclusive backup sync failure",
          "sync failure propagates error message");
    check(!fs::exists(dstFail), "sync failure removes partial backup file");
    check(readBytes(src) == payload, "sync failure leaves source intact");
}

void testConflictReloadPreservesPendingDirSync() {
    TempDir tmp;
    const fs::path nested = tmp.path / "reload_anc" / "profile";
    bool failAncestor = true;
    DurableIoOps ops;
    ops.fsyncDir = [&](const fs::path& dir, std::string* err) {
        if (failAncestor && dir == tmp.path) {
            if (err) *err = "Injected reload ancestor sync failure";
            return false;
        }
        return core::fsyncDir(dir, err);
    };

    TestSettingsApp host{SettingsStore(nested, ops)};
    auto& ui = host.ui;
    auto& session = *ui.application.session(ui.main);
    auto& ctx = session.context();
    auto& stack = static_cast<OverlayStack&>(session.root());

    ui.controls[0]->activate(ctx);
    ui.apply->activate(ctx);
    check(ui.store.hasPendingDurabilitySync(), "initial save recorded pending ancestor sync");
    check(containsPath(ui.store.pendingSyncDirs(), tmp.path), "pending list contains ancestor");

    SettingsStore external(nested);
    check(external.load() == LoadState::Loaded, "external loaded file");
    check(external.save({true, true, false}).status == SaveStatus::Durable, "external updated file");

    ui.controls[1]->activate(ctx);
    ui.apply->activate(ctx);
    check(ui.confirming, "conflict dialog opened on stale draft");
    gfx::DrawList frame;
    ctx.RenderFrame(stack, frame, 640, 480);
    auto* reloadBtn = dynamic_cast<Button*>(stack.top()->find("settings/conflict-reload"));
    check(reloadBtn != nullptr, "conflict reload button present");
    reloadBtn->activate(ctx);

    check(ui.values() == AppearanceOptions{true, true, false}, "reload applied external values");
    check(ui.store.hasPendingDurabilitySync(), "conflict reload preserved pending sync dir");
    check(containsPath(ui.store.pendingSyncDirs(), tmp.path), "ancestor still pending after reload");
    check(ui.durabilityPending, "ui kept durabilityPending after reload");
    check(ui.retrySyncButton->visible, "retry sync button stayed visible after reload");
    check(ui.notice->visible, "notice stayed visible after reload");

    failAncestor = false;
    ui.reloadFromDisk();
    check(ui.store.loadState() == LoadState::Loaded, "subsequent reload succeeded");
    check(!ui.store.hasPendingDurabilitySync(), "reload retried and cleared pending sync once healthy");
    check(!ui.durabilityPending, "ui cleared durabilityPending on reload");
    check(!ui.retrySyncButton->visible, "reload hid retry sync button once healthy");
    check(!ui.notice->visible, "reload hid notice once healthy");
    check(ui.status->accessibleName == "All changes applied", "status restored after reload");
}

void testUiPostBackupResetSyncFailure() {
    TempDir tmp;
    const fs::path profile = tmp.path / "ui_post_backup_reset_sync_fail";
    writeBytes(profile / "settings.json", "{malformed-post-backup-ui");

    int profileFsyncCount = 0;
    bool failPostBackupSync = true;
    DurableIoOps ops;
    ops.fsyncDir = [&](const fs::path& dir, std::string* err) {
        if (dir == profile) {
            ++profileFsyncCount;
            if (failPostBackupSync && profileFsyncCount == 2) {
                if (err) *err = "Injected UI post-backup dir fsync failure";
                return false;
            }
        }
        return core::fsyncDir(dir, err);
    };

    TestSettingsApp host{SettingsStore(profile, ops)};
    auto& ui = host.ui;
    auto& session = *ui.application.session(ui.main);
    auto& ctx = session.context();
    auto& stack = static_cast<OverlayStack&>(session.root());

    gfx::DrawList frame;
    ui.resetButton->activate(ctx);
    ctx.RenderFrame(stack, frame, 640, 480);
    static_cast<ConfirmDialog*>(stack.top())->accept();
    ctx.RenderFrame(stack, frame, 640, 480);

    check(ui.store.isReadOnly(), "failed post-backup reset remains read-only");
    check(ui.store.hasPendingDurabilitySync(), "failed post-backup reset recorded pending dir sync");
    check(ui.durabilityPending, "ui synchronized durabilityPending on failed reset");
    check(ui.retrySyncButton->visible, "retry sync button visible after failed post-backup reset");
    check(ui.notice->visible, "notice visible after failed post-backup reset");
    check(ui.notice->accessibleName.find("Injected UI post-backup dir fsync failure") !=
              std::string::npos,
          "notice shows post-backup sync failure");

    failPostBackupSync = false;
    ui.retrySyncButton->activate(ctx);
    check(!ui.store.hasPendingDurabilitySync(), "retry cleared pending post-backup dir sync");
    check(!ui.durabilityPending, "ui cleared durabilityPending after retry");
    check(!ui.retrySyncButton->visible, "retry sync button hidden after retry");
    check(ui.store.isReadOnly(), "retry keeps read-only state until reset succeeds");
    check(ui.notice->visible, "read-only notice preserved after retry");
    check(ui.notice->accessibleName.find("Read-only:") != std::string::npos,
          "read-only prefix preserved after retry");
}

void testUiFailedApplyOnUnchangedDraft() {
    TempDir tmp;
    const fs::path profile = tmp.path / "unchanged_apply_fail";
    bool failWrite = true;
    DurableIoOps ops;
    ops.writeAtomic = [&failWrite](const fs::path& path, std::string_view bytes,
                                   std::string* err, bool syncParent) {
        if (failWrite) {
            if (err) *err = "Injected unchanged-draft write failure";
            return false;
        }
        return core::AtomicFile::write(path, bytes, err, syncParent);
    };

    TestSettingsApp host{SettingsStore(profile, ops)};
    auto& ui = host.ui;
    auto& session = *ui.application.session(ui.main);
    auto& ctx = session.context();
    auto& stack = static_cast<OverlayStack&>(session.root());
    check(ui.store.loadState() == LoadState::Missing, "profile starts missing");
    check(ui.values() == ui.saved, "draft starts unchanged");

    ui.apply->activate(ctx);
    gfx::DrawList frame;
    ctx.RenderFrame(stack, frame, 640, 480);

    check(ui.status->accessibleName != "All changes applied",
          "failed apply on unchanged draft never shows All changes applied");
    check(ui.status->accessibleName == "Settings not saved",
          "failed apply on unchanged draft shows concise failure summary");
    check(ui.lastSaveFailed, "failed apply sets lastSaveFailed");
    check(!ui.status->textTruncated, "failure status summary does not truncate");
    check(ui.notice->visible, "notice visible on failed unchanged-draft apply");
    check(ui.notice->accessibleName.find("Injected unchanged-draft write failure") !=
              std::string::npos,
          "notice shows full save failure error");
    check(agent::runAudits(stack, ctx, frame).passed,
          "failed apply state passes audits at 640x480");

    ui.controls[0]->activate(ctx);
    ui.apply->activate(ctx);
    check(ui.status->accessibleName == "Unsaved changes (last save failed)",
          "failed apply on dirty draft reports unsaved failure summary");

    failWrite = false;
    ui.apply->activate(ctx);
    check(!ui.lastSaveFailed, "successful retry clears lastSaveFailed");
    check(ui.status->accessibleName == "All changes applied",
          "successful retry restores All changes applied");
    check(!ui.notice->visible, "successful retry hides notice");
}

void testCombinedAncestorSyncAndWriteFailure() {
    TempDir tmp;
    const fs::path nested = tmp.path / "comb_anc" / "profile";
    bool failAncestor = true;
    bool failWrite = true;
    DurableIoOps ops;
    ops.fsyncDir = [&](const fs::path& dir, std::string* err) {
        if (failAncestor && dir == tmp.path) {
            if (err) *err = "Injected combined ancestor sync failure";
            return false;
        }
        return core::fsyncDir(dir, err);
    };
    ops.writeAtomic = [&](const fs::path& path, std::string_view bytes,
                          std::string* err, bool syncParent) {
        if (failWrite) {
            if (err) *err = "Injected combined write failure";
            return false;
        }
        return core::AtomicFile::write(path, bytes, err, syncParent);
    };

    TestSettingsApp host{SettingsStore(nested, ops)};
    auto& ui = host.ui;
    auto& session = *ui.application.session(ui.main);
    auto& ctx = session.context();
    auto& stack = static_cast<OverlayStack&>(session.root());
    check(ui.store.loadState() == LoadState::Missing, "combined test starts missing");
    check(ui.values() == ui.saved, "combined test starts with unchanged draft");

    ui.apply->activate(ctx);
    gfx::DrawList frame;
    ctx.RenderFrame(stack, frame, 640, 480);

    check(ui.lastSaveFailed, "combined failure marks lastSaveFailed");
    check(ui.durabilityPending, "combined failure marks durabilityPending");
    check(ui.retrySyncButton->visible, "combined failure shows retry sync button");
    check(ui.status->accessibleName != "Saved (sync pending)",
          "combined failure never claims Saved (sync pending)");
    check(ui.status->accessibleName != "All changes applied",
          "combined failure never claims All changes applied");
    check(ui.status->accessibleName == "Settings not saved",
          "combined failure reports Settings not saved");
    check(ui.notice->visible, "combined failure shows notice");
    check(ui.notice->accessibleName.find("Injected combined write failure") != std::string::npos,
          "combined failure notice includes write error");
    check(ui.notice->accessibleName.find("Injected combined ancestor sync failure") !=
              std::string::npos,
          "combined failure notice includes ancestor sync error");
    check(agent::runAudits(stack, ctx, frame).passed,
          "combined failure state passes audits at 640x480");

    ui.controls[0]->activate(ctx);
    ui.cancel->activate(ctx);
    ctx.RenderFrame(stack, frame, 640, 480);

    check(ui.values() == ui.saved, "cancel reverted draft controls");
    check(ui.lastSaveFailed, "cancel preserved unresolved lastSaveFailed");
    check(ui.durabilityPending, "cancel preserved unresolved durabilityPending");
    check(ui.status->accessibleName != "Saved (sync pending)",
          "cancel never turns failed save into Saved (sync pending)");
    check(ui.status->accessibleName != "All changes applied",
          "cancel never turns failed save into All changes applied");
    check(ui.status->accessibleName == "Settings not saved",
          "cancel keeps Settings not saved status");
    check(ui.notice->visible, "cancel keeps combined failure notice visible");
    check(ui.notice->accessibleName.find("Injected combined write failure") != std::string::npos,
          "cancel preserves write failure message in notice");

    failAncestor = false;
    ui.retrySyncButton->activate(ctx);
    ctx.RenderFrame(stack, frame, 640, 480);

    check(!ui.store.hasPendingDurabilitySync(), "retry cleared pending ancestor sync");
    check(!ui.durabilityPending, "retry cleared durabilityPending");
    check(!ui.retrySyncButton->visible, "retry hid retry sync button");
    check(ui.lastSaveFailed, "retry preserved unresolved lastSaveFailed");
    check(ui.status->accessibleName != "All changes applied",
          "retry never claims All changes applied while write failure remains");
    check(ui.status->accessibleName == "Settings not saved",
          "retry keeps Settings not saved status");
    check(ui.notice->visible, "retry keeps write failure notice visible");
    check(ui.notice->accessibleName.find("Injected combined write failure") != std::string::npos,
          "retry preserves write failure message in notice");

    failWrite = false;
    ui.apply->activate(ctx);
    check(!ui.lastSaveFailed, "successful apply clears lastSaveFailed");
    check(!ui.durabilityPending, "successful apply has no pending sync");
    check(!ui.notice->visible, "successful apply hides notice");
    check(ui.status->accessibleName == "All changes applied",
          "successful apply restores All changes applied");
}

void testRetryDurabilitySyncPreservesReadOnlyLoadError() {
    TempDir tmp;
    const fs::path nested = tmp.path / "ro_retry_anc" / "profile";
    bool failAncestor = true;
    DurableIoOps ops;
    ops.fsyncDir = [&](const fs::path& dir, std::string* err) {
        if (failAncestor && dir == tmp.path) {
            if (err) *err = "Injected read-only retry ancestor sync failure";
            return false;
        }
        return core::fsyncDir(dir, err);
    };

    SettingsStore store(nested, ops);
    check(store.load() == LoadState::Missing, "initial missing");
    const auto savedRes = store.save({false, true, false});
    check(savedRes.status == SaveStatus::ReplacedSyncFailed, "pending ancestor sync recorded");
    check(store.hasPendingDurabilitySync(), "store has pending sync before reload");

    writeBytes(nested / "settings.json", "{malformed-after-pending-sync");
    check(store.load() == LoadState::Malformed, "reload into malformed file");
    check(store.isReadOnly() && store.canReset(), "reloaded malformed file is read-only");
    check(store.hasPendingDurabilitySync(), "pending sync preserved across malformed reload");
    const std::string readOnlyErr = store.lastError();
    check(!readOnlyErr.empty(), "read-only load diagnostic populated");
    check(store.loadError() == readOnlyErr, "loadError matches lastError in read-only state");
    check(store.durabilityError().find("Injected read-only retry ancestor sync failure") !=
              std::string::npos,
          "durabilityError tracked separately from loadError");

    const auto failedRetry = store.retryDurabilitySync();
    check(failedRetry.status == SaveStatus::ReplacedSyncFailed, "failing retry stays pending");
    check(store.loadError() == readOnlyErr, "failing retry does not overwrite loadError");
    check(store.lastError() == readOnlyErr, "lastError keeps loadError when retry fails");

    failAncestor = false;
    const auto retryRes = store.retryDurabilitySync();
    check(retryRes.status == SaveStatus::Durable, "retryDurabilitySync succeeded");
    check(!store.hasPendingDurabilitySync(), "pending sync cleared by retry");
    check(store.durabilityError().empty(), "durabilityError cleared by retry");
    check(store.isReadOnly(), "read-only state preserved after retryDurabilitySync");
    check(store.loadError() == readOnlyErr, "loadError preserved after retryDurabilitySync");
    check(store.lastError() == readOnlyErr, "lastError still reports read-only diagnostic");
}

void testUiResetFailureVisibilityAndRecovery() {
    TempDir tmp;
    const fs::path profile = tmp.path / "ui_reset_fail";
    const std::string badRaw = "{malformed-ui-reset";
    writeBytes(profile / "settings.json", badRaw);
    writeBytes(profile / "settings.json.bak", "slot-0");
    for (int i = 1; i <= 9; ++i) {
        writeBytes(profile / ("settings.json.bak." + std::to_string(i)), "slot-" + std::to_string(i));
    }

    TestSettingsApp host{SettingsStore(profile)};
    auto& ui = host.ui;
    auto& session = *ui.application.session(ui.main);
    auto& ctx = session.context();
    auto& stack = static_cast<OverlayStack&>(session.root());
    check(ui.store.isReadOnly(), "malformed ui is read-only");
    check(ui.store.canReset(), "malformed ui is resettable");
    check(ui.resetButton->visible, "reset button visible");
    check(!ui.apply->states.enabled, "apply disabled while read-only");

    gfx::DrawList frame;
    ui.resetButton->activate(ctx);
    check(ui.confirming, "reset confirmation dialog opened");
    ctx.RenderFrame(stack, frame, 640, 480);
    static_cast<ConfirmDialog*>(stack.top())->accept();
    ctx.RenderFrame(stack, frame, 640, 480);

    check(!ui.confirming, "reset dialog closed");
    check(ui.store.isReadOnly(), "failed reset keeps read-only state");
    check(ui.notice != nullptr, "dedicated notice label exists");
    check(ui.notice->semanticId == "settings/notice", "notice has semanticId settings/notice");
    check(ui.notice->wordWrap, "notice enables wordWrap");
    check(ui.notice->visible, "notice visible on reset failure");
    check(!ui.notice->textTruncated, "notice does not ellipsize or truncate at 640x480");
    check(ui.notice->accessibleName.find("Read-only:") != std::string::npos,
          "notice retains read-only prefix after reset failure");
    check(ui.notice->accessibleName.find("occupied") != std::string::npos,
          "notice surfaces reset failure message");
    check(ui.status->accessibleName == "Read-only", "footer status remains concise");
    check(!ui.status->textTruncated, "footer status does not truncate at 640x480");
    check(agent::runAudits(stack, ctx, frame).passed,
          "reset failure state passes audits at 640x480");
    check(readBytes(profile / "settings.json") == badRaw, "failed reset leaves malformed file intact");

    fs::remove(profile / "settings.json.bak.9");
    ui.resetButton->activate(ctx);
    ctx.RenderFrame(stack, frame, 640, 480);
    static_cast<ConfirmDialog*>(stack.top())->accept();
    ctx.RenderFrame(stack, frame, 640, 480);
    check(!ui.store.isReadOnly(), "reset cleared read-only state");
    check(!ui.resetButton->visible, "reset button hidden after recovery");
    check(!ui.notice->visible, "notice hidden after recovery");
    check(ui.apply->states.enabled, "apply re-enabled after reset");
    check(ui.status->accessibleName == "All changes applied", "status cleared after reset");
    check(readBytes(profile / "settings.json.bak.9") == badRaw, "freed slot received backup");
}

void testConflictExternalChangeAndOverwrite() {
    TempDir tmp;
    const fs::path profile = tmp.path / "conflict_mod";
    SettingsStore storeA(profile);
    check(storeA.save({true, false, true}).status == SaveStatus::Durable, "seed conflict file");
    SettingsStore storeB(profile);
    check(storeA.load() == LoadState::Loaded && storeB.load() == LoadState::Loaded, "both loaded");

    check(storeA.save({false, false, true}).status == SaveStatus::Durable, "A saves");
    const auto conflict = storeB.save({true, true, true});
    check(conflict.status == SaveStatus::ConflictExternalChange, "B detects modified conflict");

    core::FileLock probeLock(profile / "settings.json.lock");
    check(probeLock.tryLock(), "B released lock before returning ConflictExternalChange");
    probeLock.unlock();

    const auto overwrite = storeB.save({true, true, true}, true);
    check(overwrite.status == SaveStatus::Durable, "B overwrites conflict");
    SettingsStore verify(profile);
    check(verify.load() == LoadState::Loaded && verify.options() == AppearanceOptions{true, true, true},
          "overwrite persisted");

    const fs::path appearedDir = tmp.path / "conflict_appeared";
    SettingsStore inst1(appearedDir);
    SettingsStore inst2(appearedDir);
    check(inst1.load() == LoadState::Missing && inst2.load() == LoadState::Missing, "both saw missing");
    check(inst1.save({false, true, false}).status == SaveStatus::Durable, "inst1 creates file");
    const auto appearedConflict = inst2.save({true, true, true});
    check(appearedConflict.status == SaveStatus::ConflictExternalChange, "inst2 detects appeared conflict");
}

void testUiConflictDialogAndLockBusy() {
    TempDir tmp;
    const fs::path profile = tmp.path / "ui_conflict";
    SettingsStore external(profile);
    check(external.save({true, false, true}).status == SaveStatus::Durable, "seed ui conflict");

    TestSettingsApp host{SettingsStore(profile)};
    auto& ui = host.ui;
    auto& session = *ui.application.session(ui.main);
    auto& ctx = session.context();
    auto& stack = static_cast<OverlayStack&>(session.root());
    check(external.save({false, true, false}).status == SaveStatus::Durable, "external modifies");

    gfx::DrawList frame;
    ui.controls[2]->activate(ctx);
    ui.apply->activate(ctx);
    check(ui.confirming && stack.top() != nullptr, "conflict dialog opened");
    ctx.RenderFrame(stack, frame, 640, 480);
    auto* cancelBtn = dynamic_cast<Button*>(stack.top()->find("settings/conflict-cancel"));
    check(cancelBtn != nullptr, "conflict cancel button exists");
    auto* reloadBtn = dynamic_cast<Button*>(stack.top()->find("settings/conflict-reload"));
    check(reloadBtn != nullptr, "conflict reload button exists");
    reloadBtn->activate(ctx);
    check(!ui.confirming && ui.values() == AppearanceOptions{false, true, false}, "reload synced external");

    check(external.save({true, true, true}).status == SaveStatus::Durable, "external modifies again");
    ui.controls[0]->activate(ctx);
    ui.apply->activate(ctx);
    ctx.RenderFrame(stack, frame, 640, 480);
    auto* overwriteBtn = dynamic_cast<Button*>(stack.top()->find("settings/conflict-overwrite"));
    check(overwriteBtn != nullptr, "conflict overwrite button exists");
    overwriteBtn->activate(ctx);
    check(!ui.confirming && ui.saved == AppearanceOptions{true, true, false}, "overwrite applied draft");

    core::FileLock holder(profile / "settings.json.lock");
    check(holder.tryLock(), "hold external lock");
    SettingsStore waiter(profile);
    check(waiter.load() == LoadState::Loaded, "waiter loaded");
    const auto busy = waiter.save({false, false, false});
    check(busy.status == SaveStatus::LockBusy, "LockBusy returned after timeout");
    holder.unlock();
}

void checkInvalidCliArgs(const fs::path& settingsBin, const core::Arguments& args) {
    core::ProcessSpec badSpec;
    badSpec.executable = settingsBin;
    badSpec.arguments = args;
    badSpec.timeoutMs = 15000;
    const auto badOut = core::Process::exec(badSpec);
    check(badOut.has_value() && badOut->exitCode != 0, "invalid CLI exits non-zero");
    check(!badOut->stderrData.empty(), "invalid CLI prints error to stderr");
    check(badOut->stdoutData.empty(), "invalid CLI prints nothing to stdout");
}

void testCliIsolation(const fs::path& settingsBin) {
    check(!settingsBin.empty() && fs::exists(settingsBin),
          "NUSKI_SETTINGS_BIN / nuski_settings binary must exist and be runnable");
    TempDir tmp;
    const fs::path untouched = tmp.path / "must_not_exist";

    core::ProcessSpec auditSpec;
    auditSpec.executable = settingsBin;
    auditSpec.arguments = {"--headless-audit", "--profile-dir", untouched.string()};
    auditSpec.timeoutMs = 30000;
    const auto auditOut = core::Process::exec(auditSpec);
    check(auditOut.has_value() && auditOut->exitCode == 0, "headless audit exits 0");
    check(!fs::exists(untouched), "headless audit overrides --profile-dir and touches no disk");
    const auto parsed = core::JsonValue::parse(auditOut->stdoutData);
    check(parsed.has_value(), "headless audit stdout is strictly valid JSON");
    const auto* obj = parsed->getIf<core::JsonValue::Object>();
    check(obj != nullptr && obj->contains("passed"), "headless audit JSON has passed field");
    check(*obj->at("passed").getIf<bool>() == true, "headless audit JSON passed is true");
    check(obj->contains("violations"), "headless audit JSON has violations field");
    check(obj->at("violations").getIf<core::JsonValue::Array>()->empty(),
          "headless audit violations array is empty");
    check(obj->contains("windows"), "headless audit JSON has windows breakdown");
    const auto* winsObj = obj->at("windows").getIf<core::JsonValue::Object>();
    check(winsObj != nullptr, "headless audit windows is object");
    check(winsObj->contains("document"), "headless audit includes document window");
    check(winsObj->contains("settings"), "headless audit includes settings window");

    core::ProcessSpec noHomeSpec;
    noHomeSpec.executable = settingsBin;
    noHomeSpec.arguments = {"--headless-audit"};
    noHomeSpec.environment = {
        {"HOME", "/nonexistent"},
        {"XDG_CONFIG_HOME", "/nonexistent"},
    };
    noHomeSpec.timeoutMs = 30000;
    const auto noHomeOut = core::Process::exec(noHomeSpec);
    check(noHomeOut.has_value(), "headless audit with nonexistent HOME executed");
    check(noHomeOut->exitCode == 0, "headless audit with nonexistent HOME exits 0");
    const auto noHomeParsed = core::JsonValue::parse(noHomeOut->stdoutData);
    check(noHomeParsed.has_value(), "headless audit with nonexistent HOME prints valid JSON");
    const auto* noHomeObj = noHomeParsed->getIf<core::JsonValue::Object>();
    check(noHomeObj != nullptr, "headless audit JSON is an object");
    check(noHomeObj->contains("passed"), "headless audit JSON contains passed");
    check(*noHomeObj->at("passed").getIf<bool>() == true, "headless audit passed is true");

    checkInvalidCliArgs(settingsBin, {"--unknown-flag"});
    checkInvalidCliArgs(settingsBin, {"--profile-dir", "relative/profile/dir"});
    checkInvalidCliArgs(settingsBin, {"--profile-dir"});
}

class StubFitWindow final : public window::Window {
public:
    std::uint32_t width = 640;
    std::uint32_t height = 480;
    float dpiScale = 1.0f;
    gfx::RectF workArea{0.0f, 0.0f, 1280.0f, 720.0f};
    gfx::SizeF normalSize{640.0f, 480.0f};
    window::WindowStateEvent state{};
    bool visible = false;
    bool closed = false;
    bool acceptResize = true;
    bool acceptMaximize = true;
    bool requireHiddenForResize = true;
    std::uint32_t lastRequestedW = 0;
    std::uint32_t lastRequestedH = 0;
    std::vector<std::string> callOrder;

    window::NativeSurfaceHandle surfaceHandle() const noexcept override { return {}; }
    std::uint32_t logicalWidth() const noexcept override { return width; }
    std::uint32_t logicalHeight() const noexcept override { return height; }
    std::uint32_t physicalWidth() const noexcept override {
        return static_cast<std::uint32_t>(std::round(double(width) * double(dpiScale)));
    }
    std::uint32_t physicalHeight() const noexcept override {
        return static_cast<std::uint32_t>(std::round(double(height) * double(dpiScale)));
    }
    float scale() const noexcept override { return dpiScale; }
    gfx::SizeF normalLogicalSize() const noexcept override { return normalSize; }
    window::WindowStateEvent presentationState() const noexcept override { return state; }
    gfx::RectF availableWorkArea() const noexcept override { return workArea; }
    bool isVisible() const noexcept override { return visible && !closed; }
    bool isClosed() const noexcept override { return closed; }

    bool requestSize(std::uint32_t nextW, std::uint32_t nextH) override {
        if (requireHiddenForResize) check(!visible, "requestSize called while hidden");
        callOrder.emplace_back("requestSize");
        lastRequestedW = nextW;
        lastRequestedH = nextH;
        if (!acceptResize) return false;
        width = nextW;
        height = nextH;
        normalSize = {float(nextW), float(nextH)};
        return true;
    }

    void setMaximized(bool maximized) override {
        check(!visible, "setMaximized called while hidden");
        callOrder.emplace_back("setMaximized");
        if (acceptMaximize) state.maximized = maximized;
    }

    void show() override {
        callOrder.emplace_back("show");
        visible = true;
    }

    void hide() override { visible = false; }
    void close() override { closed = true; }
    void setTitle(std::string_view) override {}
    void setCursor(window::CursorShape) override {}
    void setImeCursorRect(gfx::RectF) override {}
    void requestFrame() override {}
    void activate(std::string_view) override {}
    void requestActivationToken(std::string_view, std::function<void(std::string)>) override {}
    void setClipboardText(std::string_view) override {}
    std::string clipboardText() const override { return {}; }
    void setEventCallback(EventCallback) override {}
    void injectEvent(const window::InputEvent&) override {}
    using window::Window::commitSoftwarePixels;
    bool commitSoftwarePixels(std::span<const std::uint8_t>, std::uint32_t,
                              std::uint32_t) override {
        return false;
    }
};

class WorkAreaProxyWindow final : public window::Window {
public:
    window::Window& inner;
    gfx::RectF workArea;
    std::optional<LogicalWindowSize> logicalOverride;

    WorkAreaProxyWindow(window::Window& target, gfx::RectF initialWorkArea)
        : inner(target), workArea(initialWorkArea) {}

    window::NativeSurfaceHandle surfaceHandle() const noexcept override {
        return inner.surfaceHandle();
    }
    std::uint32_t logicalWidth() const noexcept override {
        return logicalOverride ? logicalOverride->width : inner.logicalWidth();
    }
    std::uint32_t logicalHeight() const noexcept override {
        return logicalOverride ? logicalOverride->height : inner.logicalHeight();
    }
    std::uint32_t physicalWidth() const noexcept override { return inner.physicalWidth(); }
    std::uint32_t physicalHeight() const noexcept override { return inner.physicalHeight(); }
    float scale() const noexcept override { return inner.scale(); }
    gfx::SizeF normalLogicalSize() const noexcept override { return inner.normalLogicalSize(); }
    window::WindowStateEvent presentationState() const noexcept override {
        return inner.presentationState();
    }
    bool requestSize(std::uint32_t w, std::uint32_t h) override { return inner.requestSize(w, h); }
    void setTitle(std::string_view title) override { inner.setTitle(title); }
    void setCursor(window::CursorShape shape) override { inner.setCursor(shape); }
    void setImeCursorRect(gfx::RectF rect) override { inner.setImeCursorRect(rect); }
    void show() override { inner.show(); }
    void hide() override { inner.hide(); }
    void setCloseInterceptor(CloseInterceptor cb) override {
        inner.setCloseInterceptor(std::move(cb));
    }
    void close() override { inner.close(); }
    bool isClosed() const noexcept override { return inner.isClosed(); }
    bool isVisible() const noexcept override { return inner.isVisible(); }
    bool isExposed() const noexcept override { return inner.isExposed(); }
    gfx::RectF availableWorkArea() const noexcept override { return workArea; }
    void requestFrame() override { inner.requestFrame(); }
    void minimize() override { inner.minimize(); }
    void setMaximized(bool maximized) override { inner.setMaximized(maximized); }
    void setFullscreen(bool fullscreen) override { inner.setFullscreen(fullscreen); }
    void activate(std::string_view token) override { inner.activate(token); }
    void requestActivationToken(std::string_view appId,
                                std::function<void(std::string)> cb) override {
        inner.requestActivationToken(appId, std::move(cb));
    }
    void setClipboardText(std::string_view utf8) override { inner.setClipboardText(utf8); }
    std::string clipboardText() const override { return inner.clipboardText(); }
    void setEventCallback(EventCallback cb) override { inner.setEventCallback(std::move(cb)); }
    void injectEvent(const window::InputEvent& ev) override { inner.injectEvent(ev); }
    void setPlatformEventCallback(PlatformEventCallback cb) override {
        inner.setPlatformEventCallback(std::move(cb));
    }
    void injectPlatformEvent(const window::PlatformEvent& ev) override {
        inner.injectPlatformEvent(ev);
    }
    using window::Window::commitSoftwarePixels;
    bool commitSoftwarePixels(std::span<const std::uint8_t> bytes, std::uint32_t w,
                              std::uint32_t h) override {
        return inner.commitSoftwarePixels(bytes, w, h);
    }
};

struct ScopedWorkAreaProxy {
    app::WindowSession& session;
    WeakRef<ui::Widget> rootRef;
    window::Window* original = nullptr;
    WorkAreaProxyWindow proxy;

    ScopedWorkAreaProxy(app::WindowSession& target, gfx::RectF initialWorkArea)
        : session(target),
          rootRef(target.root()),
          original(target.context().window),
          proxy(*original, initialWorkArea) {
        session.context().window = &proxy;
    }

    ~ScopedWorkAreaProxy() {
        if (rootRef.alive() && session.context().window == &proxy) {
            session.context().window = original;
        }
    }
};

void testWindowStateRoundTripAndSiblingMerge() {
    TempDir tmp;
    const fs::path profile = tmp.path / "win_roundtrip";
    WindowStateStore store(profile);
    check(store.load() == LoadState::Missing, "window state starts missing");
    check(!store.stateFor("settings").has_value(), "no saved settings window initially");

    const auto invalidId = store.save("", {640, 480, false});
    check(invalidId.status == SaveStatus::FailedBeforeReplace, "empty window ID rejected");
    const auto invalidDims = store.save("settings", {0, 480, false});
    check(invalidDims.status == SaveStatus::FailedBeforeReplace, "zero width rejected");
    check(!fs::exists(profile / "window-state.json"), "invalid saves do not create file");

    const auto savedRes = store.save("settings", {740, 520, true});
    check(savedRes.status == SaveStatus::Durable, "window state round-trip save durable");
    check(fs::is_regular_file(profile / "window-state.json.lock"),
          "sibling window-state.json.lock retained");

    const auto parsed = core::JsonValue::parse(readBytes(profile / "window-state.json"));
    check(parsed.has_value(), "window-state.json parses cleanly");
    const auto* root = parsed->getIf<core::JsonValue::Object>();
    check(root != nullptr, "window-state root is object");
    check(*root->at("version").getIf<std::int64_t>() == 1, "window-state version is 1");
    const auto* winMap = root->at("windows").getIf<core::JsonValue::Object>();
    const auto* settingsEntry = winMap->at("settings").getIf<core::JsonValue::Object>();
    check(*settingsEntry->at("width").getIf<std::int64_t>() == 740, "saved width matches");
    check(*settingsEntry->at("height").getIf<std::int64_t>() == 520, "saved height matches");
    check(*settingsEntry->at("maximized").getIf<bool>() == true, "saved maximized matches");
    check(!settingsEntry->contains("fullscreen"), "never persists fullscreen");
    check(!settingsEntry->contains("minimized"), "never persists minimized");
    check(!settingsEntry->contains("x"), "never persists x");
    check(!settingsEntry->contains("y"), "never persists y");

    WindowStateStore storeA(profile);
    WindowStateStore storeB(profile);
    check(storeA.load() == LoadState::Loaded, "sibling A loaded");
    check(storeB.load() == LoadState::Loaded, "sibling B loaded");
    check(storeA.save("settings", {780, 560, false}).status == SaveStatus::Durable,
          "sibling A saved settings");
    check(storeB.save("document", {1024, 700, true}).status == SaveStatus::Durable,
          "sibling B merged document");

    WindowStateStore verify(profile);
    check(verify.load() == LoadState::Loaded, "merged window state reloaded");
    check(verify.stateFor("settings") == SavedWindowState{780, 560, false},
          "merged settings state preserved");
    check(verify.stateFor("document") == SavedWindowState{1024, 700, true},
          "merged document state persisted");
}

void testWindowStateUnknownKeysAndCompactFallback() {
    TempDir tmp;
    const fs::path profile = tmp.path / "win_unknown";
    const std::string seed = R"({
        "version": 1,
        "note": "keep-top",
        "windows": {
            "settings": {"width": 680, "height": 500, "maximized": false, "extra": "keep-field"},
            "document": {"width": 900, "height": 640, "maximized": true},
            "custom_panel": {"custom": 123}
        }
    })";
    writeBytes(profile / "window-state.json", seed);
    WindowStateStore store(profile);
    check(store.load() == LoadState::Loaded, "seed with unknown keys loaded");
    check(store.stateFor("settings") == SavedWindowState{680, 500, false}, "settings loaded");
    check(store.stateFor("document") == SavedWindowState{900, 640, true}, "document loaded");
    check(!store.stateFor("custom_panel").has_value(), "custom panel without geometry skipped");

    check(store.save("settings", {810, 590, true}).status == SaveStatus::Durable,
          "save preserving unknown keys succeeded");
    const auto parsed = core::JsonValue::parse(readBytes(profile / "window-state.json"));
    const auto* root = parsed->getIf<core::JsonValue::Object>();
    check(*root->at("note").getIf<std::string>() == "keep-top", "unknown top-level key preserved");
    const auto* winMap = root->at("windows").getIf<core::JsonValue::Object>();
    const auto* settingsEntry = winMap->at("settings").getIf<core::JsonValue::Object>();
    check(*settingsEntry->at("extra").getIf<std::string>() == "keep-field",
          "unknown field inside known window preserved");
    check(*settingsEntry->at("width").getIf<std::int64_t>() == 810, "updated width persisted");
    const auto* customEntry = winMap->at("custom_panel").getIf<core::JsonValue::Object>();
    check(*customEntry->at("custom").getIf<std::int64_t>() == 123,
          "unknown window ID preserved");
    const auto* docEntry = winMap->at("document").getIf<core::JsonValue::Object>();
    check(*docEntry->at("width").getIf<std::int64_t>() == 900, "sibling window preserved");

    const fs::path compactProfile = tmp.path / "win_compact";
    core::JsonValue::Array items;
    items.reserve(7500);
    for (int i = 0; i < 7500; ++i) items.emplace_back("abc");
    core::JsonValue::Object winObj{
        {"settings", core::JsonValue(core::JsonValue::Object{
                         {"width", std::int64_t{700}},
                         {"height", std::int64_t{500}},
                         {"maximized", false},
                     })},
    };
    core::JsonValue::Object bigRoot{
        {"version", std::int64_t{1}},
        {"windows", core::JsonValue(std::move(winObj))},
        {"items", core::JsonValue(std::move(items))},
    };
    const std::string compact = core::JsonValue(bigRoot).serialize(0, kMaxJsonDepth);
    const std::string pretty = core::JsonValue(bigRoot).serialize(2, kMaxJsonDepth);
    check(compact.size() <= kMaxSettingsBytes, "compact window state fits 64 KiB");
    check(pretty.size() > kMaxSettingsBytes, "pretty window state exceeds 64 KiB");
    writeBytes(compactProfile / "window-state.json", compact);

    WindowStateStore compactStore(compactProfile);
    check(compactStore.load() == LoadState::Loaded, "compact window state loaded");
    check(compactStore.save("settings", {720, 540, true}).status == SaveStatus::Durable,
          "compact fallback write succeeded");
    const std::string written = readBytes(compactProfile / "window-state.json");
    check(written.size() <= kMaxSettingsBytes, "compact fallback stays within 64 KiB");
}

void testWindowStateSizeExceededRefusal() {
    TempDir tmp;
    const fs::path profile = tmp.path / "win_size_limit";
    const std::string prefix = R"({"pad":")";
    const std::string suffix =
        R"(","version":1,"windows":{"settings":{"height":480,"maximized":true,"width":640}}})";
    const std::size_t padLen = kMaxSettingsBytes - prefix.size() - suffix.size();
    const std::string exact = prefix + std::string(padLen, 'a') + suffix;
    check(exact.size() == kMaxSettingsBytes, "exact 64 KiB window-state file constructed");
    writeBytes(profile / "window-state.json", exact);

    WindowStateStore store(profile);
    check(store.load() == LoadState::Loaded, "exact 64 KiB window-state loads");
    const auto res = store.save("settings", {1640, 1480, false});
    check(res.status == SaveStatus::SizeExceeded, "growth past 64 KiB refused");
    check(readBytes(profile / "window-state.json") == exact, "size exceeded left disk untouched");
}

void testWindowStateReadOnlyProtection() {
    TempDir tmp;
    const fs::path newerDir = tmp.path / "win_newer";
    const std::string newerRaw = R"({"version":2,"windows":{"settings":{"width":700,"height":500,"maximized":false}}})";
    writeBytes(newerDir / "window-state.json", newerRaw);
    WindowStateStore newer(newerDir);
    check(newer.load() == LoadState::UnsupportedNewerVersion, "version > 1 unsupported");
    check(newer.isReadOnly(), "version > 1 read-only");
    check(newer.save("settings", {800, 600, false}).status == SaveStatus::ReadOnlyBlocked,
          "version > 1 save blocked");
    check(readBytes(newerDir / "window-state.json") == newerRaw, "newer file untouched");

    const fs::path lossyDir = tmp.path / "win_lossy";
    const std::string lossyRaw =
        R"({"version":1,"windows":{"settings":{"width":700,"height":500,"maximized":false}},"id":9223372036854775808})";
    writeBytes(lossyDir / "window-state.json", lossyRaw);
    WindowStateStore lossy(lossyDir);
    check(lossy.load() == LoadState::Loaded, "lossy integral double loaded");
    check(lossy.isReadOnly(), "lossy integral double >= 2^63 is read-only");
    check(lossy.save("settings", {800, 600, false}).status == SaveStatus::ReadOnlyBlocked,
          "lossy file save blocked");
    check(readBytes(lossyDir / "window-state.json") == lossyRaw, "lossy file untouched");

    const fs::path overDir = tmp.path / "win_over";
    writeBytes(overDir / "window-state.json", std::string(kMaxSettingsBytes + 1, ' '));
    WindowStateStore over(overDir);
    check(over.load() == LoadState::Oversized, "oversized window state detected");
    check(over.isReadOnly(), "oversized window state read-only");
    check(over.save("settings", {800, 600, false}).status == SaveStatus::ReadOnlyBlocked,
          "oversized save blocked");

    const fs::path raceDir = tmp.path / "win_race_protect";
    WindowStateStore raceStore(raceDir);
    check(raceStore.load() == LoadState::Missing, "race profile initially missing");
    writeBytes(raceDir / "window-state.json", newerRaw);
    check(raceStore.save("settings", {800, 600, false}).status == SaveStatus::ReadOnlyBlocked,
          "under-lock merge detects newer version written externally");
    check(readBytes(raceDir / "window-state.json") == newerRaw,
          "under-lock protection never overwrites external newer file");
}

void testWindowStateMalformedAndInaccessible() {
    TempDir tmp;
    const std::array<std::string_view, 12> badCases = {
        R"({broken)",
        R"([1,2,3])",
        R"({"version":0,"windows":{}})",
        R"({"version":1.0,"windows":{}})",
        R"({"version":1})",
        R"({"version":1,"windows":{"settings":123}})",
        R"({"version":1,"windows":{"settings":{"width":0,"height":480,"maximized":false}}})",
        R"({"version":1,"windows":{"settings":{"width":640,"maximized":false}}})",
        R"({"version":1,"windows":{"settings":{"maximized":true}}})",
        R"({"version":1,"windows":{"settings":{"width":640,"height":480,"maximized":1}}})",
        R"({"version":1,"windows":{"settings":{"width":640,"width":700,"height":480}}})",
        R"({"version":1,"windows":{},"d":[[[[[[[[[[[[[[[[[1]]]]]]]]]]]]]]]]]})",
    };
    for (std::size_t i = 0; i < badCases.size(); ++i) {
        const fs::path dir = tmp.path / ("win_bad_" + std::to_string(i));
        writeBytes(dir / "window-state.json", badCases[i]);
        WindowStateStore store(dir);
        check(store.load() == LoadState::Malformed, "malformed window state rejected");
        check(store.isReadOnly(), "malformed window state read-only");
        check(store.save("settings", {700, 500, false}).status == SaveStatus::ReadOnlyBlocked,
              "malformed window state save blocked");
    }

    const fs::path partialDir = tmp.path / "win_partial_malformed";
    writeBytes(
        partialDir / "window-state.json",
        R"({"version":1,"windows":{"settings":{"width":900,"height":600,"maximized":false},"zzz":123}})");
    WindowStateStore partialStore(partialDir);
    check(partialStore.load() == LoadState::Malformed, "partial valid + malformed sibling rejected");
    check(!partialStore.stateFor("settings").has_value(),
          "malformed window state never partially populates stateFor");
    check(partialStore.windows().empty(), "malformed window state leaves windows map empty");
    check(partialStore.isReadOnly(), "partial malformed window state read-only");
    check(partialStore.save("settings", {700, 500, false}).status == SaveStatus::ReadOnlyBlocked,
          "partial malformed window state save blocked");

    WindowStateStore relative("relative/window/dir");
    check(relative.load() == LoadState::Inaccessible, "relative profile dir inaccessible");
    check(relative.isReadOnly(), "relative profile dir read-only");
    check(relative.save("settings", {700, 500, false}).status == SaveStatus::ReadOnlyBlocked,
          "relative profile dir save blocked");

#ifndef _WIN32
    const fs::path lockDir = tmp.path / "win_symlink_lock";
    fs::create_directories(lockDir);
    writeBytes(tmp.path / "win_lock_target", "");
    std::error_code ec;
    fs::create_symlink(tmp.path / "win_lock_target", lockDir / "window-state.json.lock", ec);
    check(!ec, "create symlink window-state.json.lock");
    WindowStateStore lockStore(lockDir);
    check(lockStore.load() == LoadState::Inaccessible, "symlink lock inaccessible");
    check(lockStore.save("settings", {700, 500, false}).status == SaveStatus::ReadOnlyBlocked,
          "symlink lock save blocked");
#endif
}

void testWindowStateSymlinkLeafVsParent() {
    TempDir tmp;
    const fs::path realFile = tmp.path / "real_win.json";
    const std::string content =
        R"({"version":1,"windows":{"settings":{"width":700,"height":500,"maximized":false}}})";
    writeBytes(realFile, content);

    const fs::path leafDir = tmp.path / "win_leaf_link";
    fs::create_directories(leafDir);
    std::error_code ec;
    fs::create_symlink(realFile, leafDir / "window-state.json", ec);
    if (!requireSymlinkCreated(ec, "create window-state leaf symlink")) return;

    WindowStateStore leafStore(leafDir);
    check(leafStore.load() == LoadState::SymlinkReadOnly, "symlink leaf read-only");
    check(leafStore.isReadOnly(), "symlink leaf isReadOnly");
    check(leafStore.save("settings", {800, 600, true}).status == SaveStatus::ReadOnlyBlocked,
          "symlink leaf save blocked");
    check(readBytes(realFile) == content, "symlink target untouched");

    const fs::path realParent = tmp.path / "win_real_parent";
    const fs::path linkParent = tmp.path / "win_link_parent";
    fs::create_directories(realParent);
    fs::create_directory_symlink(realParent, linkParent, ec);
    if (!requireSymlinkCreated(ec, "create window-state parent symlink")) return;

    WindowStateStore parentStore(linkParent);
    check(parentStore.load() == LoadState::Missing, "symlink parent starts missing");
    check(parentStore.save("settings", {760, 540, true}).status == SaveStatus::Durable,
          "symlink parent writable");
    check(fs::is_regular_file(realParent / "window-state.json"),
          "written through symlink parent");
}

void testWindowStateLockBusyAndDurabilityPendingSync() {
    TempDir tmp;
    const fs::path busyDir = tmp.path / "win_lock_busy";
    fs::create_directories(busyDir);
    core::FileLock holder(busyDir / "window-state.json.lock");
    check(holder.tryLock(), "hold external window-state lock");
    WindowStateStore waiter(busyDir);
    waiter.setLockTimeoutMs(20);
    const auto busy = waiter.save("settings", {700, 500, false});
    check(busy.status == SaveStatus::LockBusy, "LockBusy returned when lock held");
    holder.unlock();
    check(fs::is_regular_file(busyDir / "window-state.json.lock"), "lock file not deleted");

    const fs::path nested = tmp.path / "win_anc" / "profile";
    bool failAncestor = true;
    DurableIoOps ops;
    ops.fsyncDir = [&](const fs::path& dir, std::string* err) {
        if (failAncestor && dir == tmp.path) {
            if (err) *err = "Injected window-state ancestor sync failure";
            return false;
        }
        return core::fsyncDir(dir, err);
    };
    WindowStateStore store(nested, ops);
    const auto r1 = store.save("settings", {720, 520, false});
    check(r1.status == SaveStatus::ReplacedSyncFailed, "first save records ancestor sync failure");
    check(containsPath(r1.pendingSyncDirs, tmp.path), "pending list includes ancestor");

    const auto r2 = store.save("document", {960, 680, true});
    check(r2.status == SaveStatus::ReplacedSyncFailed, "second save retains unresolved sync");
    check(containsPath(r2.pendingSyncDirs, tmp.path), "ancestor still pending after second save");
    check(store.hasPendingDurabilitySync(), "store retains pendingSyncDirs_");

    failAncestor = false;
    const auto retried = store.retryDurabilitySync();
    check(retried.status == SaveStatus::Durable, "retryDurabilitySync cleared pending");
    check(!store.hasPendingDurabilitySync(), "pendingSyncDirs_ empty after retry");

    WindowStateStore verify(nested);
    check(verify.load() == LoadState::Loaded, "reload after pending sync flush");
    check(verify.stateFor("settings") == SavedWindowState{720, 520, false}, "settings persisted");
    check(verify.stateFor("document") == SavedWindowState{960, 680, true}, "document persisted");
}

void testClampLogicalWindowSizeEdgeCases() {
    const WindowSizeBounds bounds{640, 480, 460, 400};

    const auto smallWa = clampLogicalWindowSize(
        640, 480, bounds, gfx::RectF{0.0f, 0.0f, 300.0f, 200.0f}, 1.0f);
    check(smallWa == LogicalWindowSize{300, 200}, "workArea smaller than minSize shrinks cleanly");

    const auto missingWa = clampLogicalWindowSize(800, 600, bounds, std::nullopt, 1.0f);
    check(missingWa == LogicalWindowSize{800, 600}, "missing workArea keeps valid size");

    const float nanVal = std::numeric_limits<float>::quiet_NaN();
    const float infVal = std::numeric_limits<float>::infinity();
    const auto invalidWa = clampLogicalWindowSize(
        700, 500, bounds, gfx::RectF{0.0f, 0.0f, -10.0f, nanVal}, 1.0f);
    check(invalidWa == LogicalWindowSize{700, 500}, "negative/NaN workArea ignored");
    const auto infWa = clampLogicalWindowSize(
        700, 500, bounds, gfx::RectF{0.0f, 0.0f, infVal, 0.0f}, 1.0f);
    check(infWa == LogicalWindowSize{700, 500}, "Inf/zero workArea ignored");

    const auto huge1x = clampLogicalWindowSize(
        std::numeric_limits<std::uint64_t>::max(), std::numeric_limits<std::uint64_t>::max(),
        bounds, std::nullopt, 1.0f);
    check(huge1x.width <= 16384 && huge1x.height <= 16384, "1x huge size capped by 16384 axis");
    check(std::uint64_t(huge1x.width) * huge1x.height <= kMaxWindowGpuPixels,
          "1x huge size capped by 64 Mi-pixel GPU limit");

    const auto hiDpi2x = clampLogicalWindowSize(6000, 4000, bounds, std::nullopt, 2.0f);
    const std::uint64_t physW2 = std::uint64_t(hiDpi2x.width) * 2;
    const std::uint64_t physH2 = std::uint64_t(hiDpi2x.height) * 2;
    check(physW2 <= 16384 && physH2 <= 16384, "2x physical axes <= 16384");
    check(physW2 * physH2 <= kMaxWindowGpuPixels, "2x physical area <= 64 Mi-pixels");

    const auto hiDpi3x = clampLogicalWindowSize(20000, 500, bounds, std::nullopt, 3.0f);
    check(std::uint64_t(hiDpi3x.width) * 3 <= 16384, "3x physical width <= 16384");
    check(hiDpi3x.height == 500, "3x height preserved when within limits");

    const auto extremeScale = clampLogicalWindowSize(800, 600, bounds, std::nullopt, 100000.0f);
    check(extremeScale == LogicalWindowSize{1, 1}, "extreme DPI still returns >= 1x1");

    const auto zeroInputs = clampLogicalWindowSize(
        0, 0, WindowSizeBounds{0, 0, 0, 0}, std::nullopt, nanVal);
    check(zeroInputs == LogicalWindowSize{1, 1}, "zero inputs and NaN scale return >= 1x1");

    const auto feasibleMin16x = clampLogicalWindowSize(1024, 400, bounds, std::nullopt, 16.0f);
    check(feasibleMin16x.width >= bounds.minWidth, "16x GPU clamp preserves feasible minWidth");
    check(feasibleMin16x.width == 655, "16x GPU clamp picks maximal feasible width");
    check(feasibleMin16x.height == bounds.minHeight, "16x GPU clamp preserves feasible minHeight");
    const std::uint64_t physW16 = std::uint64_t(feasibleMin16x.width) * 16;
    const std::uint64_t physH16 = std::uint64_t(feasibleMin16x.height) * 16;
    check(physW16 <= kMaxWindowPhysicalAxisPx, "16x physical width <= 16384");
    check(physH16 <= kMaxWindowPhysicalAxisPx, "16x physical height <= 16384");
    check(physW16 * physH16 <= kMaxWindowGpuPixels, "16x physical area <= 64 Mi-pixels");

    const auto infeasibleMin32x = clampLogicalWindowSize(512, 400, bounds, std::nullopt, 32.0f);
    const std::uint64_t physW32 = std::uint64_t(infeasibleMin32x.width) * 32;
    const std::uint64_t physH32 = std::uint64_t(infeasibleMin32x.height) * 32;
    check(infeasibleMin32x.width >= 1, "infeasible min GPU clamp width >= 1");
    check(infeasibleMin32x.height >= 1, "infeasible min GPU clamp height >= 1");
    check(physW32 * physH32 <= kMaxWindowGpuPixels,
          "infeasible min GPU clamp relaxes minima to fit 64 Mi-pixels");

    const auto rounded125x = clampLogicalWindowSize(
        6553, 6554, WindowSizeBounds{6553, 6554, 6553, 6554}, std::nullopt, 1.25f);
    check(rounded125x == LogicalWindowSize{6553, 6554},
          "1.25x rounded physical extent 8191x8193 <= 64 Mi-px preserves 6553x6554");
    const std::uint64_t physW125 = nuski::settings::detail::physicalExtentPx(6553, 1.25);
    const std::uint64_t physH125 = nuski::settings::detail::physicalExtentPx(6554, 1.25);
    check(physW125 == 8191 && physH125 == 8193,
          "physicalExtentPx uses std::round matching native pixels()");
    check(physW125 * physH125 == 67108863ull && physW125 * physH125 <= kMaxWindowGpuPixels,
          "8191x8193 fits 64 Mi-px GPU budget");
    check(nuski::settings::detail::maxLogicalAxisForScale(0.25) == 65537,
          "maxLogicalAxisForScale nudges up exact rounded fractional boundary");

    const float wayland33x = 396.0f / 120.0f;
    check(nuski::settings::detail::physicalExtentPx(2485, wayland33x) == 8201,
          "Wayland 396/120 exact integer rounding maps 2485 to 8201");
    check(nuski::settings::detail::physicalExtentPx(2480, wayland33x) == 8184,
          "Wayland 396/120 exact integer rounding maps 2480 to 8184");
    const auto clamped33x = clampLogicalWindowSize(
        2485, 2480, WindowSizeBounds{640, 480, 240, 160}, std::nullopt, wayland33x);
    const std::uint64_t wlPhysW = (std::uint64_t(clamped33x.width) * 396ull + 60ull) / 120ull;
    const std::uint64_t wlPhysH = (std::uint64_t(clamped33x.height) * 396ull + 60ull) / 120ull;
    check(clamped33x.width < 2485, "Wayland 396/120 clamps 2485x2480 below 64 Mi-px");
    check(wlPhysW <= kMaxWindowPhysicalAxisPx, "Wayland 396/120 physical width <= 16384");
    check(wlPhysH <= kMaxWindowPhysicalAxisPx, "Wayland 396/120 physical height <= 16384");
    check(wlPhysW * wlPhysH <= kMaxWindowGpuPixels,
          "Wayland 396/120 exact physical area fits <= 64 Mi-px");
}

void testSeedWindowConfigCapAndFallback() {
    const WindowSizeBounds bounds{640, 480, 460, 400};
    const SavedWindowState hugeSaved{16384, 480, false};

    check(kMaxSeedLogicalAxisPx == 2048u, "kMaxSeedLogicalAxisPx is 2048");
    auto cfg = app::defaultWindowConfig();
    seedWindowConfig(cfg, &hugeSaved, bounds);
    check(cfg.width <= kMaxSeedLogicalAxisPx, "seedWindowConfig caps logical width <= 2048");
    check(cfg.width == kMaxSeedLogicalAxisPx, "seedWindowConfig preserves capped width");
    check(cfg.height == 480, "seedWindowConfig preserves normal height");
    check(cfg.width * 4u <= 32767u, "4x DPI pre-create width stays below X11 32767 limit");
    check(cfg.width >= cfg.minWidth, "seeded width >= seeded minWidth");
    check(!cfg.visible, "seedWindowConfig creates window hidden");

    const SavedWindowState hugeSquareSaved{6000, 4000, false};
    auto squareCfg = app::defaultWindowConfig();
    seedWindowConfig(squareCfg, &hugeSquareSaved, bounds);
    check(squareCfg.width == kMaxSeedLogicalAxisPx, "huge square seed width capped to 2048");
    check(squareCfg.height == kMaxSeedLogicalAxisPx, "huge square seed height capped to 2048");
    const std::uint64_t area3x = nuski::settings::detail::physicalExtentPx(squareCfg.width, 3.0) *
                                 nuski::settings::detail::physicalExtentPx(squareCfg.height, 3.0);
    const std::uint64_t area4x = nuski::settings::detail::physicalExtentPx(squareCfg.width, 4.0) *
                                 nuski::settings::detail::physicalExtentPx(squareCfg.height, 4.0);
    check(area3x <= kMaxWindowGpuPixels, "2048x2048 seed stays <= 64 Mi-px at 3x DPI");
    check(area4x <= kMaxWindowGpuPixels, "2048x2048 seed stays <= 64 Mi-px at 4x DPI");

    auto largeMinCfg = app::defaultWindowConfig();
    const WindowSizeBounds hugeMinBounds{6000, 5000, 5000, 4500};
    seedWindowConfig(largeMinCfg, nullptr, hugeMinBounds);
    check(largeMinCfg.minWidth <= kMaxSeedLogicalAxisPx, "seeded minWidth capped <= 2048");
    check(largeMinCfg.minHeight <= kMaxSeedLogicalAxisPx, "seeded minHeight capped <= 2048");
    check(largeMinCfg.width >= largeMinCfg.minWidth, "seeded width >= capped minWidth");
    check(largeMinCfg.height >= largeMinCfg.minHeight, "seeded height >= capped minHeight");

    StubFitWindow fitStub;
    fitStub.width = cfg.width;
    fitStub.height = cfg.height;
    fitStub.workArea = {0.0f, 0.0f, 10000.0f, 1000.0f};
    fitStub.dpiScale = 2.0f;
    const auto fitRes = fitAndShowWindow(fitStub, &hugeSaved, bounds);
    check(fitRes.fittedSize == LogicalWindowSize{8192, 480},
          "fitAndShowWindow fits full un-truncated saved size against 2x scale");
    check(fitStub.width == 8192, "stub resized to fitted width");
    check(fitStub.height == 480, "stub kept fitted height");

    std::vector<LogicalWindowSize> attempts;
    auto fallbackCfg = app::defaultWindowConfig();
    const auto handle = createWindowWithSeedFallback(
        fallbackCfg, &hugeSaved, bounds, [&](const window::WindowConfig& attempt) {
            attempts.push_back({attempt.width, attempt.height});
            if (attempt.width > bounds.defaultWidth) return window::WindowHandle{};
            return window::WindowHandle{0, 1};
        });
    check(bool(handle), "createWindowWithSeedFallback succeeds on default fallback");
    check(attempts.size() == 2, "createWindowWithSeedFallback retries once");
    check(attempts[0] == LogicalWindowSize{kMaxSeedLogicalAxisPx, 480},
          "first attempt uses capped saved seed");
    check(attempts[1] == LogicalWindowSize{640, 480}, "second attempt falls back to defaults");

    std::size_t noSavedAttempts = 0;
    auto noSavedCfg = app::defaultWindowConfig();
    const auto noSavedHandle = createWindowWithSeedFallback(
        noSavedCfg, nullptr, bounds, [&](const window::WindowConfig&) {
            ++noSavedAttempts;
            return window::WindowHandle{};
        });
    check(!noSavedHandle, "failed create with no saved state returns invalid handle");
    check(noSavedAttempts == 1, "failed create with no saved state does not retry");
}

void testDelayedScaleAndWorkAreaRefitDirect() {
    const WindowSizeBounds bounds{640, 480, 460, 400};

    StubFitWindow stub;
    stub.width = 6000;
    stub.height = 4000;
    stub.normalSize = {6000.0f, 4000.0f};
    stub.workArea = {0.0f, 0.0f, 6000.0f, 4000.0f};
    stub.dpiScale = 2.0f;
    stub.visible = true;
    stub.requireHiddenForResize = false;
    check(refitWindowIfOversized(stub, bounds), "refitWindowIfOversized shrinks 6000x4000 @ 2x");
    check(stub.width < 6000, "refit shrunk width");
    check(stub.height < 4000, "refit shrunk height");
    check(std::uint64_t(stub.width) * 2 * std::uint64_t(stub.height) * 2 <= kMaxWindowGpuPixels,
          "refit stays within 64 Mi-pixel GPU limit");
    check(!refitWindowIfOversized(stub, bounds), "second refit is a no-op once within limits");

    stub.width = 6000;
    stub.height = 4000;
    stub.state = {false, true, false};
    check(!refitWindowIfOversized(stub, bounds), "maximized window skipped by refit");
    check(stub.width == 6000, "maximized width untouched");

    stub.state = {false, false, true};
    check(!refitWindowIfOversized(stub, bounds), "fullscreen window skipped by refit");
    check(stub.width == 6000, "fullscreen width untouched");

    stub.state = {true, false, false};
    check(!refitWindowIfOversized(stub, bounds), "minimized window skipped by refit");
    check(stub.width == 6000, "minimized width untouched");

    stub.state = {};
    stub.width = 1200;
    stub.height = 900;
    stub.dpiScale = 1.0f;
    stub.workArea = {0.0f, 0.0f, 800.0f, 600.0f};
    check(refitWindowIfOversized(stub, bounds), "delayed smaller workArea shrinks floating window");
    check(stub.width == 800, "workArea refit shrunk width to 800");
    check(stub.height == 600, "workArea refit shrunk height to 600");

    StubFitWindow oversizedStub;
    oversizedStub.width = 2500;
    oversizedStub.height = 2500;
    oversizedStub.normalSize = {2500.0f, 2500.0f};
    oversizedStub.workArea = {0.0f, 0.0f, 4096.0f, 4096.0f};
    oversizedStub.dpiScale = 396.0f / 120.0f;
    oversizedStub.visible = true;
    oversizedStub.requireHiddenForResize = false;
    auto guard = makeStartupRefitGuard(oversizedStub, SavedWindowState{2500, 2500, false}, bounds);
    guard.onWindowFrame(&oversizedStub);
    check(oversizedStub.width < 2500,
          "guard corrects actual oversized physical window even when scale/workArea are unchanged");
    check(std::uint64_t(oversizedStub.physicalWidth()) * oversizedStub.physicalHeight() <=
              kMaxWindowGpuPixels,
          "corrected physical window stays within 64 Mi-px");
}

void testDelayedScaleAndWorkAreaSessionGuard() {
    const WindowSizeBounds bounds{640, 480, 460, 400};
    HeadlessEventLoop loop;
    app::Application app(loop);
    auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    check(bool(font), "load test font for startup refit guard");
    check(app.setFont(std::move(*font)), "set test font for startup refit guard");

    window::WindowConfig cfg;
    cfg.width = 4096;
    cfg.height = 4096;
    cfg.visible = false;
    const auto h1 = app.createHeadless(std::make_unique<ui::OverlayStack>(), cfg);
    auto* session1 = app.session(h1);
    check(session1 != nullptr, "create floating headless session");
    int chainedFrames = 0;
    session1->onFrame = [&](const app::FrameReport&) { ++chainedFrames; };
    (void)fitAndShowWindow(*session1, nullptr, bounds);

    auto* win1 = session1->context().window;
    win1->injectEvent(window::ResizeEvent{4096, 4096, 12288, 12288, 3.0f});
    session1->onFrame(app::FrameReport{});
    check(chainedFrames == 1, "startup refit guard chains existing onFrame");
    check(win1->logicalWidth() == 2730, "delayed 3x scale shrinks floating width");
    check(win1->logicalHeight() == 2730, "delayed 3x scale shrinks floating height");
    check(std::uint64_t(win1->logicalWidth()) * 3 * std::uint64_t(win1->logicalHeight()) * 3 <=
              kMaxWindowGpuPixels,
          "delayed 3x scale refit fits 64 Mi-pixel GPU limit");

    win1->injectEvent(window::ResizeEvent{2730, 2730, 10920, 10920, 4.0f});
    session1->onFrame(app::FrameReport{});
    check(win1->logicalWidth() == 2048, "second refit shrinks floating width at 4x");
    check(win1->logicalHeight() == 2048, "second refit shrinks floating height at 4x");
    check(std::uint64_t(win1->logicalWidth()) * 4 * std::uint64_t(win1->logicalHeight()) * 4 <=
              kMaxWindowGpuPixels,
          "second refit attempt still fits 64 Mi-pixels");

    win1->injectEvent(window::ResizeEvent{2048, 2048, 16384, 16384, 8.0f});
    session1->onFrame(app::FrameReport{});
    check(win1->logicalWidth() == 2048, "startup refit guard stops after bounded attempts");
    check(win1->logicalHeight() == 2048, "bounded guard leaves height unchanged");
    check(chainedFrames == 3, "chained onFrame keeps firing after guard exhausts attempts");

    const auto h2 = app.createHeadless(std::make_unique<ui::OverlayStack>(), cfg);
    auto* session2 = app.session(h2);
    check(session2 != nullptr, "create maximized headless session");
    (void)fitAndShowWindow(*session2, nullptr, bounds);
    auto* win2 = session2->context().window;
    win2->setMaximized(true);
    win2->injectEvent(window::ResizeEvent{4096, 4096, 12288, 12288, 3.0f});
    session2->onFrame(app::FrameReport{});
    check(win2->logicalWidth() == 4096, "maximized session skipped by startup refit guard");
    check(win2->logicalHeight() == 4096, "maximized session height untouched");

    window::WindowConfig userCfg;
    userCfg.width = 2048;
    userCfg.height = 2048;
    userCfg.visible = false;
    const auto h3 = app.createHeadless(std::make_unique<ui::OverlayStack>(), userCfg);
    auto* session3 = app.session(h3);
    check(session3 != nullptr, "create user-resize headless session");
    const SavedWindowState savedLarge{4096, 4096, false};
    (void)fitAndShowWindow(*session3, &savedLarge, bounds);
    auto* win3 = session3->context().window;
    check(win3->requestSize(900, 700), "user resize within limits accepted");
    win3->injectEvent(window::ResizeEvent{900, 700, 3600, 2800, 4.0f});
    session3->onFrame(app::FrameReport{});
    check(win3->logicalWidth() == 900, "startup guard expires on user resize width");
    check(win3->logicalHeight() == 700, "startup guard expires on user resize height");

    (void)app.close(h1);
    (void)app.close(h2);
    (void)app.close(h3);
}

void testStartupRefitWaylandWorkAreaRejectedMaxAndUserResize() {
    const WindowSizeBounds bounds{640, 480, 460, 400};

    const SavedWindowState saved6k{6000, 4000, false};
    auto seedCfg = app::defaultWindowConfig();
    seedWindowConfig(seedCfg, &saved6k, bounds);
    check(seedCfg.width == 2048, "6000x4000 seeds width at 2048");
    check(seedCfg.height == 2048, "6000x4000 seeds height at 2048");

    StubFitWindow waylandStub;
    waylandStub.width = seedCfg.width;
    waylandStub.height = seedCfg.height;
    waylandStub.normalSize = {float(seedCfg.width), float(seedCfg.height)};
    waylandStub.workArea = {0.0f, 0.0f, 2048.0f, 2048.0f};
    waylandStub.dpiScale = 1.0f;
    waylandStub.requireHiddenForResize = false;

    const auto fitRes = fitAndShowWindow(waylandStub, &saved6k, bounds);
    check(fitRes.fittedSize == LogicalWindowSize{2048, 2048},
          "fallback workArea keeps seeded 2048x2048 before show");
    auto waylandGuard = makeStartupRefitGuard(
        waylandStub, saved6k, bounds,
        nuski::settings::detail::pendingFitSize(waylandStub, fitRes));

    waylandStub.workArea = {0.0f, 0.0f, 7680.0f, 4320.0f};
    waylandGuard.onWindowFrame(&waylandStub);
    check(waylandStub.width == 6000, "delayed Wayland workArea restores full saved width 6000");
    check(waylandStub.height == 4000, "delayed Wayland workArea restores full saved height 4000");
    check(waylandGuard.remaining == 1, "restoring full saved size consumes one attempt");

    const SavedWindowState savedMax4k{4096, 4096, true};
    auto maxSeedCfg = app::defaultWindowConfig();
    seedWindowConfig(maxSeedCfg, &savedMax4k, bounds);
    check(maxSeedCfg.width == 2048, "4096x4096 maximized seeds width at 2048");
    check(maxSeedCfg.height == 2048, "4096x4096 maximized seeds height at 2048");

    StubFitWindow rejectedMaxStub;
    rejectedMaxStub.width = maxSeedCfg.width;
    rejectedMaxStub.height = maxSeedCfg.height;
    rejectedMaxStub.normalSize = {float(maxSeedCfg.width), float(maxSeedCfg.height)};
    rejectedMaxStub.workArea = {0.0f, 0.0f, 2048.0f, 2048.0f};
    rejectedMaxStub.dpiScale = 1.0f;
    rejectedMaxStub.acceptMaximize = false;
    rejectedMaxStub.requireHiddenForResize = false;

    const auto maxFit = fitAndShowWindow(rejectedMaxStub, &savedMax4k, bounds);
    check(maxFit.maximizedApplied, "setMaximized(true) requested while hidden");
    check(!rejectedMaxStub.presentationState().maximized,
          "compositor rejected maximize and kept window floating");
    auto maxGuard = makeStartupRefitGuard(
        rejectedMaxStub, savedMax4k, bounds,
        nuski::settings::detail::pendingFitSize(rejectedMaxStub, maxFit));

    rejectedMaxStub.dpiScale = 3.0f;
    rejectedMaxStub.workArea = {0.0f, 0.0f, 4096.0f, 4096.0f};
    const std::uint64_t preRefitArea =
        nuski::settings::detail::physicalExtentPx(rejectedMaxStub.width, 3.0) *
        nuski::settings::detail::physicalExtentPx(rejectedMaxStub.height, 3.0);
    check(preRefitArea <= kMaxWindowGpuPixels,
          "seeded 2048x2048 stays <= 64 Mi-px at 3x before first onFrame");
    maxGuard.onWindowFrame(&rejectedMaxStub);
    check(rejectedMaxStub.width == 2730, "rejected maximize refits saved width cleanly at 3x");
    check(rejectedMaxStub.height == 2730, "rejected maximize refits saved height cleanly at 3x");
    const std::uint64_t refitArea3x =
        nuski::settings::detail::physicalExtentPx(rejectedMaxStub.width, 3.0) *
        nuski::settings::detail::physicalExtentPx(rejectedMaxStub.height, 3.0);
    check(refitArea3x <= kMaxWindowGpuPixels,
          "refitted floating window stays <= 64 Mi-px at 3x DPI");

    StubFitWindow userResizeStub;
    userResizeStub.width = 2048;
    userResizeStub.height = 2048;
    userResizeStub.normalSize = {2048.0f, 2048.0f};
    userResizeStub.workArea = {0.0f, 0.0f, 2048.0f, 2048.0f};
    userResizeStub.dpiScale = 1.0f;
    userResizeStub.requireHiddenForResize = false;

    const auto userFit = fitAndShowWindow(userResizeStub, &saved6k, bounds);
    auto userGuard = makeStartupRefitGuard(
        userResizeStub, saved6k, bounds,
        nuski::settings::detail::pendingFitSize(userResizeStub, userFit));

    check(userResizeStub.requestSize(900, 700), "intentional user resize applied");
    userResizeStub.workArea = {0.0f, 0.0f, 7680.0f, 4320.0f};
    userResizeStub.dpiScale = 2.0f;
    userGuard.onWindowFrame(&userResizeStub);
    check(userGuard.remaining == 0, "user resize expires startup refit guard immediately");
    check(userResizeStub.width == 900, "expired guard preserves user width");
    check(userResizeStub.height == 700, "expired guard preserves user height");
}

void testFitAndShowWindowRequestSizeFalseFallback() {
    const WindowSizeBounds bounds{640, 480, 460, 400};
    const SavedWindowState saved{1200, 900, true};

    StubFitWindow rejectStub;
    rejectStub.workArea = {0.0f, 0.0f, 800.0f, 600.0f};
    rejectStub.acceptResize = false;
    const auto resFalse = fitAndShowWindow(rejectStub, &saved, bounds);
    check(resFalse.fittedSize == LogicalWindowSize{800, 600}, "fitted size clamped to workArea");
    check(resFalse.resizeRequested, "requestSize attempted");
    check(!resFalse.resizeAccepted, "requestSize == false reported cleanly");
    check(resFalse.maximizedApplied, "maximized applied despite requestSize == false");
    check(rejectStub.lastRequestedW == 800 && rejectStub.lastRequestedH == 600,
          "requested clamped logical dimensions");
    check(rejectStub.width == 640 && rejectStub.height == 480,
          "stub kept original dimensions on requestSize == false");
    check(rejectStub.state.maximized, "maximized applied on stub");
    check(rejectStub.visible, "window shown after hidden fit and maximize");
    check(rejectStub.callOrder == std::vector<std::string>{"requestSize", "setMaximized", "show"},
          "strict hidden fit -> maximize -> show order");

    StubFitWindow acceptStub;
    acceptStub.workArea = {0.0f, 0.0f, 800.0f, 600.0f};
    acceptStub.dpiScale = 2.0f;
    acceptStub.acceptResize = true;
    const auto resTrue = fitAndShowWindow(acceptStub, &saved, bounds);
    check(resTrue.resizeAccepted, "requestSize == true recorded");
    check(acceptStub.width == 800 && acceptStub.height == 600, "stub resized to fitted size");
    check(acceptStub.visible && acceptStub.state.maximized, "accepted stub shown maximized");

    acceptStub.normalSize = {0.0f, 500.0f};
    check(!captureWindowState(acceptStub).has_value(), "zero normal width refused on capture");
    acceptStub.normalSize = {-10.0f, 500.0f};
    check(!captureWindowState(acceptStub).has_value(), "negative normal width refused on capture");
    acceptStub.normalSize = {std::numeric_limits<float>::quiet_NaN(), 500.0f};
    check(!captureWindowState(acceptStub).has_value(), "NaN normal width refused on capture");
    acceptStub.normalSize = {720.0f, 540.0f};
    acceptStub.state = {true, false, true};
    check(captureWindowState(acceptStub) == SavedWindowState{720, 540, false},
          "capture ignores fullscreen and minimized");
}

void testSettingsAppMaximizedCloseAndReopenRestoresNormalBounds() {
    TempDir tmp;
    const fs::path profile = tmp.path / "app_window_lifecycle";
    {
        TestSettingsApp host{SettingsStore(profile)};
        auto* win = host.ui.application.session(host.ui.main)->context().window;
        check(win != nullptr, "main window present");
        check(win->requestSize(740, 560), "resize normal window");
        win->setMaximized(true);
        win->injectEvent(window::ResizeEvent{1920, 1080, 0, 0, 1.0f});
        check(win->logicalWidth() == 1920 && win->logicalHeight() == 1080,
              "maximized logical size updated");
        check(win->normalLogicalSize().width == 740.0f &&
                  win->normalLogicalSize().height == 560.0f,
              "normal bounds preserved while maximized");
        check(host.ui.application.close(host.ui.main), "close main window");
        host.ui.application.run();
        check(host.ui.application.session(host.ui.main) == nullptr, "main retired");
    }

    WindowStateStore diskCheck(profile);
    check(diskCheck.load() == LoadState::Loaded, "window-state.json persisted by onClosing");
    check(diskCheck.stateFor("settings") == SavedWindowState{740, 560, true},
          "onClosing saved normal bounds and maximized flag");

    {
        TestSettingsApp reopened{SettingsStore(profile)};
        auto* win = reopened.ui.application.session(reopened.ui.main)->context().window;
        check(win != nullptr && win->isVisible(), "reopened window visible");
        check(win->presentationState().maximized, "reopened window restored maximized");
        check(win->normalLogicalSize().width == 740.0f &&
                  win->normalLogicalSize().height == 560.0f,
              "reopened window restored normal bounds");
        win->setMaximized(false);
        win->setFullscreen(true);
        win->injectEvent(window::ResizeEvent{2560, 1440, 0, 0, 1.0f});
        check(reopened.ui.application.close(reopened.ui.main), "close fullscreen window");
        reopened.ui.application.run();
    }

    WindowStateStore afterFullscreen(profile);
    check(afterFullscreen.load() == LoadState::Loaded, "reload after fullscreen close");
    check(afterFullscreen.stateFor("settings") == SavedWindowState{740, 560, false},
          "fullscreen close persisted normal bounds with maximized=false");

    {
        TestSettingsApp inMem{SettingsStore::inMemory()};
        check(inMem.ui.windowState.isInMemory(), "inMemory settings derives inMemory windowState");
        check(inMem.ui.application.close(inMem.ui.main), "close in-memory app");
        inMem.ui.application.run();
    }
}

void testAcceptedMaximizePreservesSeedTruncatedNormalBounds() {
    TempDir tmp;
    const fs::path profile = tmp.path / "seed_truncated_max";
    WindowStateStore seed(profile);
    check(seed.save("settings", {3000, 1200, true}).status == SaveStatus::Durable,
          "seed saved 3000x1200 maximized state");

    {
        TestSettingsApp host{SettingsStore(profile)};
        auto* win = host.ui.application.session(host.ui.main)->context().window;
        check(win != nullptr, "reopened maximized window present");
        check(win->presentationState().maximized, "reopened window accepted maximize");
        check(win->normalLogicalSize().width == 2048.0f &&
                  win->normalLogicalSize().height == 1200.0f,
              "hidden seed truncated normal width to 2048 while preserving height");
        win->injectEvent(window::ResizeEvent{1920, 1080, 0, 0, 1.0f});
        check(host.ui.application.close(host.ui.main), "close accepted-maximized window");
        host.ui.application.run();
    }

    WindowStateStore verify(profile);
    check(verify.load() == LoadState::Loaded, "reload after accepted-maximized close");
    check(verify.stateFor("settings") == SavedWindowState{3000, 1200, true},
          "closing accepted-maximized window preserves original 3000x1200 normal bounds");

    {
        TestSettingsApp unmax{SettingsStore(profile)};
        auto* win = unmax.ui.application.session(unmax.ui.main)->context().window;
        check(win != nullptr, "reopened window for unmaximize check");
        win->setMaximized(false);
        check(win->requestSize(900, 700), "unmaximized user resize succeeds");
        check(unmax.ui.application.close(unmax.ui.main), "close unmaximized window");
        unmax.ui.application.run();
    }

    WindowStateStore afterUnmax(profile);
    check(afterUnmax.load() == LoadState::Loaded, "reload after unmaximized resize");
    check(afterUnmax.stateFor("settings") == SavedWindowState{900, 700, false},
          "unmaximized resize persists updated normal bounds");
}

void testFloatingUnchangedClosePreservesSeedTruncatedNormalBounds() {
    TempDir tmp;
    const fs::path profile = tmp.path / "seed_truncated_floating";
    WindowStateStore seed(profile);
    check(seed.save("settings", {3000, 1200, false}).status == SaveStatus::Durable,
          "seed saved 3000x1200 floating state");

    {
        TestSettingsApp host{SettingsStore(profile)};
        auto* win = host.ui.application.session(host.ui.main)->context().window;
        check(win != nullptr, "reopened floating window present");
        check(!win->presentationState().maximized, "reopened window remains floating");
        check(win->logicalWidth() == 2048 && win->logicalHeight() == 1200,
              "hidden seed truncated floating width to 2048 with fallback workArea");
        check(host.ui.application.close(host.ui.main), "close unchanged floating window");
        host.ui.application.run();
    }

    WindowStateStore verify(profile);
    check(verify.load() == LoadState::Loaded, "reload after unchanged floating close");
    check(verify.stateFor("settings") == SavedWindowState{3000, 1200, false},
          "closing unchanged floating window preserves original 3000x1200 normal bounds");

    {
        TestSettingsApp resized{SettingsStore(profile)};
        auto* win = resized.ui.application.session(resized.ui.main)->context().window;
        check(win != nullptr, "reopened floating window for user resize");
        check(win->requestSize(900, 700), "floating user resize succeeds");
        check(resized.ui.application.close(resized.ui.main), "close resized floating window");
        resized.ui.application.run();
    }

    WindowStateStore afterResize(profile);
    check(afterResize.load() == LoadState::Loaded, "reload after floating user resize");
    check(afterResize.stateFor("settings") == SavedWindowState{900, 700, false},
          "floating user resize persists updated normal bounds");
}

void testTiledStartupPreservesSeedTruncatedNormalBounds() {
    TempDir tmp;
    const fs::path profile = tmp.path / "seed_truncated_tiled";
    WindowStateStore seed(profile);
    check(seed.save("settings", {3000, 1200, false}).status == SaveStatus::Durable,
          "seed saved 3000x1200 floating state for tiled startup");

    {
        TestSettingsApp host{SettingsStore(profile)};
        auto* session = host.ui.application.session(host.ui.main);
        check(session != nullptr, "reopened floating window session present");
        auto* win = session->context().window;
        check(win != nullptr, "reopened floating window present");
        check(!win->presentationState().maximized, "reopened window starts floating");
        check(win->logicalWidth() == 2048, "hidden seed truncated logical width to 2048");
        check(win->logicalHeight() == 1200, "hidden seed kept logical height at 1200");
        check(win->normalLogicalSize().width == 2048.0f, "seeded normal width is 2048");
        check(win->normalLogicalSize().height == 1200.0f, "seeded normal height is 1200");

        ScopedWorkAreaProxy scoped(*session, win->availableWorkArea());
        scoped.proxy.logicalOverride = LogicalWindowSize{1200, 900};
        check(scoped.proxy.logicalWidth() == 1200, "tiled configure sets logical width to 1200");
        check(scoped.proxy.logicalHeight() == 900, "tiled configure sets logical height to 900");
        check(scoped.proxy.normalLogicalSize().width == 2048.0f,
              "tiled configure keeps normalLogicalSize width at 2048");
        check(scoped.proxy.normalLogicalSize().height == 1200.0f,
              "tiled configure keeps normalLogicalSize height at 1200");

        session->onFrame(app::FrameReport{});
        scoped.proxy.workArea = {0.0f, 0.0f, 7680.0f, 4320.0f};
        session->onFrame(app::FrameReport{});
        check(win->logicalWidth() == 2048, "expired guard does not fight tiled window width");
        check(win->logicalHeight() == 1200, "expired guard does not fight tiled window height");

        check(host.ui.application.close(host.ui.main), "close tiled window");
        host.ui.application.run();
    }

    WindowStateStore verify(profile);
    check(verify.load() == LoadState::Loaded, "reload after tiled startup close");
    check(verify.stateFor("settings") == SavedWindowState{3000, 1200, false},
          "tiled startup preserves original 3000x1200 normal bounds on close");

    {
        TestSettingsApp userResized{SettingsStore(profile)};
        auto* session = userResized.ui.application.session(userResized.ui.main);
        check(session != nullptr, "reopened floating window session for user resize contrast");
        auto* win = session->context().window;
        check(win != nullptr, "reopened floating window for user resize contrast");
        check(win->requestSize(900, 700), "real user resize changes normalLogicalSize");
        session->onFrame(app::FrameReport{});
        check(win->requestSize(2048, 1200), "user resizes back to 2048x1200 explicitly");
        check(userResized.ui.application.close(userResized.ui.main),
              "close explicitly resized window");
        userResized.ui.application.run();
    }

    WindowStateStore afterExplicit(profile);
    check(afterExplicit.load() == LoadState::Loaded, "reload after explicit resize back");
    check(afterExplicit.stateFor("settings") == SavedWindowState{2048, 1200, false},
          "explicit user resize clears truncatedBySeed and persists 2048x1200");
}

void testStartupRefitEventLoopWakeTimerRestoresWorkArea() {
    const WindowSizeBounds bounds{640, 480, 460, 400};
    HeadlessEventLoop loop;
    app::Application app(loop);
    auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    check(bool(font), "load test font for wake timer test");
    check(app.setFont(std::move(*font)), "set test font for wake timer test");

    const SavedWindowState saved6k{6000, 4000, false};
    auto cfg = app::defaultWindowConfig();
    seedWindowConfig(cfg, &saved6k, bounds);
    const auto h = app.createHeadless(std::make_unique<ui::OverlayStack>(), cfg);
    auto* session = app.session(h);
    check(session != nullptr, "create session for wake timer test");
    auto* win = session->context().window;

    {
        ScopedWorkAreaProxy scoped(*session, gfx::RectF{0.0f, 0.0f, 2048.0f, 2048.0f});
        const auto fit = fitAndShowWindow(*session, &saved6k, bounds);
        check(fit.seedContext && fit.seedContext->truncatedBySeed,
              "seedContext marks 6000x4000 as truncated by 2048 seed");
        check(loop.activeTimerCount() == 2, "startup refit installs wake and expiry timers");
        loop.run();
        check(win->logicalWidth() == 2048 && win->logicalHeight() == 2048,
              "window stays seeded before delayed workArea update");

        scoped.proxy.workArea = {0.0f, 0.0f, 7680.0f, 4320.0f};
        loop.advance(std::chrono::milliseconds(kStartupRefitWakeMs));
        loop.run();
        check(win->logicalWidth() == 6000 && win->logicalHeight() == 4000,
              "EventLoop wake timer restores delayed workArea-only update without manual onFrame");
        check(!fit.seedContext->truncatedBySeed,
              "restoring full saved size clears truncatedBySeed");
    }

    check(app.close(h), "close wake timer session");
    loop.run();
    check(loop.activeTimerCount() == 0, "closing session cancels startup refit timers");
}

void testStartupRefitGuardLifetimeExpiry() {
    const WindowSizeBounds bounds{640, 480, 460, 400};
    HeadlessEventLoop loop;
    app::Application app(loop);
    auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    check(bool(font), "load test font for expiry test");
    check(app.setFont(std::move(*font)), "set test font for expiry test");

    const SavedWindowState saved6k{6000, 4000, false};
    auto cfg = app::defaultWindowConfig();
    seedWindowConfig(cfg, &saved6k, bounds);
    const auto h = app.createHeadless(std::make_unique<ui::OverlayStack>(), cfg);
    auto* session = app.session(h);
    check(session != nullptr, "create session for expiry test");
    auto* win = session->context().window;

    {
        ScopedWorkAreaProxy scoped(*session, gfx::RectF{0.0f, 0.0f, 2048.0f, 2048.0f});
        (void)fitAndShowWindow(*session, &saved6k, bounds);
        loop.run();
        check(win->logicalWidth() == 2048 && win->logicalHeight() == 2048,
              "window starts at seeded 2048x2048");

        loop.advance(std::chrono::milliseconds(kStartupRefitExpiryMs));
        loop.run();
        check(loop.activeTimerCount() == 0, "expiry timer fires and clears all guard timers");

        scoped.proxy.workArea = {0.0f, 0.0f, 7680.0f, 4320.0f};
        win->injectEvent(window::ResizeEvent{2048, 2048, 4096, 4096, 2.0f});
        loop.run();
        check(win->logicalWidth() == 2048 && win->logicalHeight() == 2048,
              "expired guard ignores later workArea and scale updates");
    }

    check(app.close(h), "close expiry test session");
    loop.run();
}

void testStartupRefitWorkAreaExpansionThenDelayed2xScaleRender() {
    const WindowSizeBounds bounds{640, 480, 460, 400};
    HeadlessEventLoop loop;
    app::Application app(loop);
    auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    check(bool(font), "load test font for expansion + 2x scale render test");
    check(app.setFont(std::move(*font)), "set test font for expansion + 2x scale render test");

    const SavedWindowState saved6k{6000, 4000, false};
    auto cfg = app::defaultWindowConfig();
    seedWindowConfig(cfg, &saved6k, bounds);
    const auto h = app.createHeadless(std::make_unique<ui::OverlayStack>(), cfg);
    auto* session = app.session(h);
    check(session != nullptr, "create session for expansion + 2x scale render test");
    auto* win = session->context().window;

    std::vector<app::FrameReport> reports;
    session->onFrame = [&](const app::FrameReport& report) { reports.push_back(report); };

    {
        ScopedWorkAreaProxy scoped(*session, gfx::RectF{0.0f, 0.0f, 2048.0f, 2048.0f});
        (void)fitAndShowWindow(*session, &saved6k, bounds);
        loop.run();
        check(!reports.empty() && reports.back().result.ok,
              "initial 2048x2048 seeded frame renders cleanly");

        scoped.proxy.workArea = {0.0f, 0.0f, 7680.0f, 4320.0f};
        loop.advance(std::chrono::milliseconds(kStartupRefitWakeMs));
        loop.run();
        check(win->logicalWidth() == 6000 && win->logicalHeight() == 4000,
              "workArea expansion restores 6000x4000");
        check(reports.back().result.ok, "expanded 6000x4000 @ 1x frame renders cleanly");

        const std::size_t beforeScaleCount = reports.size();
        win->injectEvent(window::ResizeEvent{6000, 4000, 12000, 8000, 2.0f});
        loop.run();
        check(reports.size() >= beforeScaleCount + 2,
              "oversized 12000x8000 frame triggers StartupRefitGuard refit and clean repaint");
        check(!reports[beforeScaleCount].result.ok,
              "oversized 12000x8000 (>64 Mi-px) render fails gracefully without crashing");
        check(reports.back().result.ok,
              "post-refit frame renders cleanly through real WindowSession");
        check(win->logicalWidth() < 6000 && win->logicalHeight() < 4000,
              "delayed 2x scale shrinks logical size below 6000x4000");
        const std::uint64_t physArea =
            std::uint64_t(win->physicalWidth()) * std::uint64_t(win->physicalHeight());
        check(win->physicalWidth() <= kMaxWindowPhysicalAxisPx &&
                  win->physicalHeight() <= kMaxWindowPhysicalAxisPx,
              "post-refit physical axes stay within 16384");
        check(physArea <= kMaxWindowGpuPixels,
              "post-refit physical area fits cleanly within 64 Mi-px");
        check(loop.activeTimerCount() == 0,
              "exhausted startup refit guard cancels remaining timers");
    }

    check(app.close(h), "close expansion + 2x scale render session");
    loop.run();
}

void testStartupRefitIndependentPhysicalOversizeShrink() {
    const WindowSizeBounds bounds{640, 480, 460, 400};
    HeadlessEventLoop loop;
    app::Application app(loop);
    auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    check(bool(font), "load test font for independent physical oversize test");
    check(app.setFont(std::move(*font)), "set test font for independent physical oversize test");

    window::WindowConfig cfg;
    cfg.width = 2048;
    cfg.height = 2048;
    cfg.scale = 4.0f;
    cfg.visible = false;
    const auto h = app.createHeadless(std::make_unique<ui::OverlayStack>(), cfg);
    auto* session = app.session(h);
    check(session != nullptr, "create session for independent physical oversize test");

    const SavedWindowState saved{2048, 2048, false};
    (void)fitAndShowWindow(*session, &saved, bounds);
    auto* win = session->context().window;
    check(win != nullptr, "window present for independent physical oversize test");

    win->injectEvent(window::ResizeEvent{2048, 2048, 8193, 8192, 4.0f});
    check(win->logicalWidth() == 2048, "logical width stays 2048 on oversized physical event");
    check(win->logicalHeight() == 2048, "logical height stays 2048 on oversized physical event");
    check(win->physicalWidth() == 8193, "physical width reflects independent 8193px");
    check(win->physicalHeight() == 8192, "physical height reflects independent 8192px");

    session->onFrame(app::FrameReport{});
    check(win->logicalWidth() < 2048,
          "StartupRefitGuard shrinks logical width for 8193x8192 @ 4x");
    check(win->logicalHeight() < 2048,
          "StartupRefitGuard shrinks logical height for 8193x8192 @ 4x");
    check(win->physicalWidth() <= kMaxWindowPhysicalAxisPx,
          "shrunk physical width stays <= 16384");
    check(win->physicalHeight() <= kMaxWindowPhysicalAxisPx,
          "shrunk physical height stays <= 16384");
    const std::uint64_t physArea =
        std::uint64_t(win->physicalWidth()) * std::uint64_t(win->physicalHeight());
    check(physArea <= kMaxWindowGpuPixels,
          "shrunk physical framebuffer fits below 64 Mi-px");

    check(nuski::settings::detail::nudgeOversizedResult({2048, 2048}, 2048, 2048, true) ==
              LogicalWindowSize{2047, 2048},
          "nudgeOversizedResult decrements larger axis when clamped equals current");
    check(nuski::settings::detail::nudgeOversizedResult({1, 1}, 1, 1, true) ==
              LogicalWindowSize{1, 1},
          "nudgeOversizedResult never shrinks below 1x1");

    (void)app.close(h);
}

void testPostExpiryResizeClearsSeedTruncatedNormalBounds() {
    TempDir tmp;
    const fs::path profile = tmp.path / "post_expiry_resize_back";
    WindowStateStore seed(profile);
    check(seed.save("settings", {3000, 1200, false}).status == SaveStatus::Durable,
          "seed saved 3000x1200 floating state for post-expiry test");

    {
        TestSettingsApp host{SettingsStore(profile)};
        auto* session = host.ui.application.session(host.ui.main);
        check(session != nullptr, "reopened floating window session present");
        auto* win = session->context().window;
        check(win != nullptr, "reopened floating window present");
        check(win->logicalWidth() == 2048, "hidden seed truncated logical width to 2048");
        check(win->logicalHeight() == 1200, "hidden seed kept logical height at 1200");
        host.loop.run();

        host.loop.advance(std::chrono::milliseconds(kStartupRefitExpiryMs + 10));
        host.loop.run();
        check(host.loop.activeTimerCount() == 0,
              "startup refit guard expired after 500ms timeout");

        check(win->requestSize(900, 700), "post-expiry resize to 900x700 accepted");
        host.loop.run();
        check(win->logicalWidth() == 900, "post-expiry resize updated width to 900");
        check(win->logicalHeight() == 700, "post-expiry resize updated height to 700");

        check(win->requestSize(2048, 1200), "post-expiry resize back to 2048x1200 accepted");
        host.loop.run();
        check(win->logicalWidth() == 2048, "resize back updated width to 2048");
        check(win->logicalHeight() == 1200, "resize back updated height to 1200");

        check(host.ui.application.close(host.ui.main),
              "close window after post-expiry resize back");
        host.ui.application.run();
    }

    WindowStateStore verify(profile);
    check(verify.load() == LoadState::Loaded, "reload after post-expiry resize back");
    check(verify.stateFor("settings") == SavedWindowState{2048, 1200, false},
          "post-expiry resize to 900x700 then back to 2048x1200 persists 2048x1200");
}

struct TestWorkspaceApp {
    HeadlessEventLoop loop;
    WorkspaceApp app;

    explicit TestWorkspaceApp(SettingsStore initialStore)
        : app(std::move(initialStore), loop) {
        init();
    }

    TestWorkspaceApp(SettingsStore initialStore, WindowStateStore initialWin,
                     DocumentStore initialDoc)
        : app(std::move(initialStore), std::move(initialWin), std::move(initialDoc), loop) {
        init();
    }

    void init() {
        auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
        check(bool(font), "load test font for workspace");
        check(app.setFont(std::move(*font)), "set test font for workspace");
        check(app.openBoth(true), "open both headless workspace windows");
    }
};

void renderDocWindow(DocumentWindowController& doc, gfx::DrawList& frame) {
    auto* s = doc.session();
    check(s != nullptr, "document session active for render");
    s->context().RenderFrame(s->root(), frame, 860, 580);
}

void renderSettingsWindow(SettingsWindowController& settings, gfx::DrawList& frame) {
    auto* s = settings.session();
    check(s != nullptr, "settings session active for render");
    s->context().RenderFrame(s->root(), frame, 640, 480);
}

void activateModalButton(app::WindowSession& session, std::string_view semanticId,
                         float width, float height) {
    gfx::DrawList frame;
    auto& stack = static_cast<OverlayStack&>(session.root());
    session.context().RenderFrame(stack, frame, width, height);
    check(stack.top() != nullptr, "modal dialog open");
    auto* btn = dynamic_cast<Button*>(stack.top()->find(semanticId));
    check(btn != nullptr, "modal button found");
    btn->activate(session.context());
}

void testDocumentStoreUtf8CapsAndSymlinks() {
    TempDir tmp;
    DocumentStore store;
    const fs::path docPath = tmp.path / "notes.txt";
    const std::string utf8Sample = "Hello 世界 🚀\nSecond line";
    const auto saved = store.save(docPath, utf8Sample);
    check(saved.status == DocumentSaveStatus::Durable, "valid UTF-8 document save durable");

    const auto loaded = store.load(docPath);
    check(loaded.status == DocumentLoadStatus::Ok, "valid UTF-8 document loaded");
    check(loaded.text == utf8Sample, "loaded UTF-8 text matches saved");

    const fs::path exactPath = tmp.path / "exact_1mib.txt";
    const std::string exact1MiB(kMaxDocumentBytes, 'a');
    check(store.save(exactPath, exact1MiB).status == DocumentSaveStatus::Durable,
          "exact 1 MiB document saves cleanly");
    const auto exactLoaded = store.load(exactPath);
    check(exactLoaded.status == DocumentLoadStatus::Ok, "exact 1 MiB document loads");
    check(exactLoaded.text.size() == kMaxDocumentBytes, "exact 1 MiB length preserved");

    const fs::path oversizedPath = tmp.path / "over_1mib.txt";
    writeBytes(oversizedPath, std::string(kMaxDocumentBytes + 1, 'b'));
    check(store.load(oversizedPath).status == DocumentLoadStatus::Oversized,
          "document > 1 MiB rejected");

    const fs::path invalidUtf8Path = tmp.path / "bad_utf8.txt";
    const std::string badBytes("\xFF\xFEinvalid", 9);
    writeBytes(invalidUtf8Path, badBytes);
    check(store.load(invalidUtf8Path).status == DocumentLoadStatus::InvalidUtf8,
          "invalid UTF-8 rejected on load");
    check(store.save(tmp.path / "reject_bad.txt", badBytes).status ==
              DocumentSaveStatus::FailedBeforeReplace,
          "invalid UTF-8 rejected on save");

    const fs::path dirPath = tmp.path / "dir_target";
    fs::create_directories(dirPath);
    check(store.load(dirPath).status == DocumentLoadStatus::Inaccessible,
          "directory rejected on load");
    check(store.save(dirPath, "x").status == DocumentSaveStatus::ReadOnlyBlocked,
          "directory rejected on save");

    const fs::path linkPath = tmp.path / "leaf_link.txt";
    std::error_code ec;
    fs::create_symlink(docPath, linkPath, ec);
    if (requireSymlinkCreated(ec, "create document leaf symlink")) {
        check(store.load(linkPath).status == DocumentLoadStatus::SymlinkReadOnly,
              "leaf symlink rejected on document load");
        check(store.save(linkPath, "overwrite").status == DocumentSaveStatus::ReadOnlyBlocked,
              "leaf symlink rejected on document save");
        check(readBytes(docPath) == utf8Sample, "leaf symlink target untouched");
    }

    const fs::path realParent = tmp.path / "real_doc_dir";
    const fs::path linkParent = tmp.path / "link_doc_dir";
    fs::create_directories(realParent);
    fs::create_directory_symlink(realParent, linkParent, ec);
    if (requireSymlinkCreated(ec, "create document parent dir symlink")) {
        check(store.save(linkParent / "through.txt", "ok").status == DocumentSaveStatus::Durable,
              "symlinked parent directory remains writable");
        check(store.load(linkParent / "through.txt").text == "ok",
              "symlinked parent directory remains readable");
    }

#ifndef _WIN32
    const fs::path fifoPath = tmp.path / "doc_fifo";
    check(::mkfifo(fifoPath.c_str(), 0600) == 0, "create document fifo");
    check(store.load(fifoPath).status == DocumentLoadStatus::Inaccessible,
          "fifo rejected without blocking");
#endif

    DocumentStore mem = DocumentStore::inMemory();
    check(mem.save("virtual.txt", "in-memory").status == DocumentSaveStatus::Durable,
          "in-memory document save durable");
    check(mem.load("virtual.txt").text == "in-memory", "in-memory document load matches");
}

void testDocumentDurabilityRetryAndFailedOpenIntegrity() {
    TempDir tmp;
    const fs::path profile = tmp.path / "doc_durability";
    const fs::path docPath = profile / "document.txt";
    bool failSync = true;
    DurableIoOps ops;
    ops.fsyncDir = [&](const fs::path& dir, std::string* err) {
        if (failSync && dir == profile) {
            if (err) *err = "Injected document dir sync failure";
            return false;
        }
        return core::fsyncDir(dir, err);
    };

    TestWorkspaceApp host{SettingsStore(profile), WindowStateStore(profile), DocumentStore(ops)};
    auto& doc = *host.app.document;
    doc.savePathChooser = [docPath](const window::FileDialogOptions&,
                                    std::function<void(std::optional<fs::path>)> done) {
        done(docPath);
    };
    doc.editor->insert("durable content");
    check(doc.actions.trigger("file.save"), "save with failing dir fsync triggered");
    check(!doc.isDirty(), "saved text advanced after atomic replace");
    check(doc.durabilityPending, "durabilityPending set on ReplacedSyncFailed");
    check(doc.retrySyncButton->visible, "document retry-sync button visible");
    check(doc.noticeLabel->accessibleName.find("Injected document dir sync failure") !=
              std::string::npos,
          "document notice surfaces dir sync failure");

    failSync = false;
    doc.retrySyncButton->activate(doc.session()->context());
    check(!doc.durabilityPending, "retry sync cleared document durabilityPending");
    check(!doc.retrySyncButton->visible, "retry sync button hidden after retry");

    // Failed opens (oversized, invalid UTF-8) must never corrupt current document.
    const fs::path badUtf8 = tmp.path / "corrupt.txt";
    writeBytes(badUtf8, std::string("\xFF\xFE", 2));
    const fs::path tooBig = tmp.path / "huge.txt";
    writeBytes(tooBig, std::string(kMaxDocumentBytes + 5, 'x'));
    check(doc.openDocumentPath(badUtf8).status == DocumentLoadStatus::InvalidUtf8,
          "controller open rejected invalid UTF-8");
    check(doc.editor->text() == "durable content", "invalid UTF-8 did not corrupt editor");
    check(doc.currentPath == docPath, "invalid UTF-8 did not corrupt currentPath");
    check(!doc.isDirty(), "invalid UTF-8 did not mark document dirty");
    check(doc.openDocumentPath(tooBig).status == DocumentLoadStatus::Oversized,
          "controller open rejected oversized file");
    check(doc.editor->text() == "durable content", "oversized file did not corrupt editor");
    check(doc.noticeBar->visible, "failed open shows inline notice");
}

void testWorkspaceFiveRouteActionsAndShadowing() {
    TestWorkspaceApp host{SettingsStore::inMemory()};
    auto& doc = *host.app.document;
    auto& session = *doc.session();
    auto& ctx = session.context();
    auto& root = static_cast<OverlayStack&>(session.root());

    int outerSaveHits = 0;
    ActionRegistry outerGlobal;
    outerGlobal.registerAction({"outer.save", "Outer Save", {}, {}, window::Key::S,
                                ui_detail::kPrimaryModifier, true, false, false,
                                [&] { ++outerSaveHits; }});
    outerGlobal.bindShortcuts(ctx);

    gfx::DrawList frame;
    renderDocWindow(doc, frame);
    auto* wrapTool = dynamic_cast<ToolButton*>(root.find("document/toolbar/view.wordWrap"));
    auto* undoTool = dynamic_cast<ToolButton*>(root.find("document/toolbar/edit.undo"));
    auto* redoTool = dynamic_cast<ToolButton*>(root.find("document/toolbar/edit.redo"));
    check(wrapTool != nullptr, "toolbar wrap button present");
    check(undoTool != nullptr, "toolbar undo button present");
    check(redoTool != nullptr, "toolbar redo button present");
    check(!undoTool->states.enabled, "undo starts disabled");
    check(wrapTool->states.checked == doc.wordWrap, "toolbar checked matches action");

    doc.editor->insert("hello world");
    check(doc.editor->canUndo(), "editor canUndo after insert");
    check(undoTool->states.enabled, "toolbar undo enabled after insert");

    // Route 1: Keyboard shortcut while focus is on transient chrome (ToolBar button).
    ctx.focus(wrapTool, FocusReason::Keyboard);
    check(ctx.dispatch(root, window::KeyEvent{
                                 window::Key::Z, 0, true, false, ui_detail::kPrimaryModifier, {}}),
          "shortcut undo operated while toolbar focused");
    check(doc.editor->text().empty(), "shortcut undo reverted editor text");
    check(redoTool->states.enabled, "toolbar redo enabled after undo");

    // Route 2: MenuBar popup trigger (highlightFirst skips disabled edit.undo to edit.redo).
    check(doc.menuBar->openMenu("edit", ctx), "open Edit menu");
    renderDocWindow(doc, frame);
    ctx.dispatch(root, window::KeyEvent{window::Key::Return, 0, true, false, 0, {}});
    check(doc.editor->text() == "hello world", "MenuBar Redo restored text");

    // Route 3: ToolBar activation.
    const bool wrapBefore = doc.wordWrap;
    wrapTool->activate(ctx);
    check(doc.wordWrap == !wrapBefore, "ToolBar toggled wordWrap");
    check(doc.actions.find("view.wordWrap")->checked == doc.wordWrap,
          "ActionRegistry checked synced with ToolBar");

    // Route 4: CommandPalette execution preserves TextEdit target for Select All.
    doc.actions.trigger("view.commandPalette");
    renderDocWindow(doc, frame);
    auto* palette = dynamic_cast<CommandPalette*>(root.top());
    check(palette != nullptr, "CommandPalette opened");
    palette->setQuery("Select All");
    ctx.dispatch(root, window::KeyEvent{window::Key::Return, 0, true, false, 0, {}});
    check(doc.editor->selectedText() == "hello world",
          "CommandPalette Select All operated on TextEdit");

    // Route 5: Semantic click on ToolBar button.
    renderDocWindow(doc, frame);
    SemanticActionRequest req;
    req.windowGeneration = ctx.semanticSnapshot()->windowGeneration;
    req.expectedRevision = ctx.semanticSnapshot()->revision;
    req.targetId = wrapTool->nodeId();
    req.action = SemanticAction::Click;
    check(ctx.dispatchSemanticAction(root, req), "semantic click toggled wrap");
    check(doc.wordWrap == wrapBefore, "semantic click restored wordWrap");

    // Deterministic disabled shadowing during DrainingClose (no modal) and Confirming modal state.
    check(!host.app.application.close(doc.handle), "dirty close starts drain");
    check(doc.closeState == WindowCloseState::DrainingClose, "entered DrainingClose state");
    check(!doc.actions.find("file.save")->enabled, "file.save disabled during DrainingClose");
    ctx.focus(wrapTool);
    check(ctx.dispatch(root, window::KeyEvent{
                                 window::Key::S, 0, true, false, ui_detail::kPrimaryModifier, {}}),
          "disabled file.save consumed shortcut during DrainingClose");
    check(outerSaveHits == 0, "disabled file.save shadowed outer shortcut during DrainingClose");

    host.loop.run();
    check(doc.closeState == WindowCloseState::Confirming, "entered Confirming state");
    check(!doc.actions.find("file.save")->enabled, "file.save disabled during Confirming");
    check(!wrapTool->states.enabled, "toolbar wrap disabled during Confirming");
    (void)ctx.dispatch(root, window::KeyEvent{
                                 window::Key::S, 0, true, false, ui_detail::kPrimaryModifier, {}});
    check(outerSaveHits == 0, "disabled file.save shadowed outer shortcut during Confirming");
    renderDocWindow(doc, frame);
    req.expectedRevision = ctx.semanticSnapshot()->revision;
    check(!ctx.dispatchSemanticAction(root, req), "semantic click blocked while disabled");

    activateModalButton(session, "document/close-cancel", 860, 580);
    check(doc.closeState == WindowCloseState::Open, "returned to Open after cancel");
    check(wrapTool->states.enabled, "actions re-enabled after leaving Confirming");
}

void testWorkspaceQueuedEditAndImeCommitCloseDrainGuard() {
    TestWorkspaceApp host{SettingsStore::inMemory()};
    auto& doc = *host.app.document;
    auto* s = doc.session();
    auto* win = s->context().window;
    s->context().focus(doc.editor, FocusReason::Programmatic);

    // 1. Queued TextInputEvent immediately before synchronous close().
    win->injectEvent(window::TextInputEvent{"queued-text"});
    check(!host.app.application.close(doc.handle), "initial close vetoed into DrainingClose");
    check(doc.closeState == WindowCloseState::DrainingClose, "state is DrainingClose");
    host.loop.run();
    check(doc.editor->text() == "queued-text", "queued text landed before dirty check");
    check(doc.closeState == WindowCloseState::Confirming, "dirty drain opened confirmation");
    activateModalButton(*s, "document/close-cancel", 860, 580);
    check(doc.closeState == WindowCloseState::Open, "cancel returned to Open");

    // 2. Queued IME preedit + commit immediately before close().
    check(doc.actions.trigger("file.new"), "dirty file.new prompts confirmation");
    activateModalButton(*s, "document/close-discard", 860, 580);
    check(!doc.isDirty(), "new document starts clean");
    s->context().focus(doc.editor, FocusReason::Programmatic);
    win->injectEvent(window::ImePreeditEvent{"kan", 0, 3});
    win->injectEvent(window::TextInputEvent{"漢"});
    check(!host.app.application.close(doc.handle), "close vetoed before IME commit");
    host.loop.run();
    check(doc.editor->text() == "漢", "IME commit landed before dirty check");
    check(doc.editor->preedit().empty(), "IME preedit cleared after commit");
    check(doc.closeState == WindowCloseState::Confirming, "IME commit triggered confirmation");
    activateModalButton(*s, "document/close-cancel", 860, 580);

    // 3. Queued active IME preedit (no commit yet) vetoes close non-destructively without modal.
    check(doc.actions.trigger("file.new"), "dirty file.new prompts before step 3");
    activateModalButton(*s, "document/close-discard", 860, 580);
    s->context().focus(doc.editor, FocusReason::Programmatic);
    win->injectEvent(window::ImePreeditEvent{"composing", 0, 9});
    check(!host.app.application.close(doc.handle), "close vetoed during active preedit");
    host.loop.run();
    check(!doc.isDirty(), "committed text remains clean during IME preview");
    check(doc.closeState == WindowCloseState::Open, "active preedit returned to Open without modal");
    check(!doc.modalActive, "active preedit did not open focus-stealing modal");
    check(static_cast<OverlayStack&>(s->root()).top() == nullptr, "no overlay pushed on preedit");
    check(s->context().focused() == doc.editor, "active preedit kept focus on editor");
    check(doc.editor->preedit() == "composing", "active preedit preserved intact");
    check(doc.noticeBar->visible, "active preedit displayed inline notice");
    s->context().dispatch(s->root(), window::KeyEvent{window::Key::Escape, 0, true, false, 0, {}});
    check(doc.editor->preedit().empty(), "Escape cancelled active preedit");
    check(!host.app.application.close(doc.handle), "close after Escape drains cleanly");
    host.loop.run();
    check(!doc.isOpen(), "clean document closed after cancelling preedit");

    // 4. Clean close freezes editor->readOnly = true during CloseAuthorized teardown.
    check(host.app.openDocument(true), "reopen clean document");
    bool frozeEditor = false;
    auto* reopenedSession = doc.session();
    auto* reopenedEditor = doc.editor;
    auto prevClosing = std::move(reopenedSession->onClosing);
    reopenedSession->onClosing = [reopenedEditor, &frozeEditor, prevClosing = std::move(prevClosing)] {
        frozeEditor = reopenedEditor->readOnly;
        if (prevClosing) prevClosing();
    };
    check(!host.app.application.close(doc.handle), "clean close drains first");
    host.loop.run();
    check(!doc.isOpen(), "clean document closed after drain");
    check(frozeEditor, "editor->readOnly was frozen true during CloseAuthorized teardown");
}

void testWorkspaceEditDuringAsyncSaveAndFailedSaveRecovery() {
    TempDir tmp;
    const fs::path profile = tmp.path / "async_save";
    const fs::path docPath = profile / "notes.txt";
    TestWorkspaceApp host{SettingsStore(profile)};
    auto& doc = *host.app.document;

    doc.savePathChooser = [docPath](const window::FileDialogOptions&,
                                    std::function<void(std::optional<fs::path>)> done) {
        done(docPath);
    };

    std::function<void(DocumentSaveResult)> pendingDone;
    std::string capturedPayload;
    doc.saveWriter = [&](const fs::path& p, std::string content,
                         std::function<void(DocumentSaveResult)> done) {
        capturedPayload = std::move(content);
        pendingDone = [thisDone = std::move(done), p](DocumentSaveResult res) {
            res.path = p;
            thisDone(std::move(res));
        };
    };

    doc.editor->insert("v1");
    check(!host.app.application.close(doc.handle), "close dirty doc");
    host.loop.run();
    activateModalButton(*doc.session(), "document/close-save", 860, 580);
    check(doc.closeState == WindowCloseState::Saving, "entered Saving state");
    check(!doc.actions.find("file.save")->enabled, "actions disabled during Saving");
    check(doc.editor->readOnly, "editor readOnly during Saving");
    check(capturedPayload == "v1", "async save snapshotted v1");

    // Interactive insert is blocked while Saving; programmatic edit still triggers revision guard.
    doc.editor->insert(" + blocked");
    check(doc.editor->text() == "v1", "interactive insert blocked during Saving");
    doc.editor->setText("v1 + v2");
    check(doc.editor->text() == "v1 + v2", "programmatic edit updated buffer");
    writeBytes(docPath, capturedPayload);
    pendingDone({DocumentSaveStatus::Durable, docPath, {}, {}});

    check(doc.isOpen(), "edit-during-async-save prevented close");
    check(doc.closeState == WindowCloseState::Open, "returned to Open after edit-during-save");
    check(doc.savedText == "v1", "savedText recorded exact persisted bytes");
    check(doc.editor->text() == "v1 + v2", "newer edit preserved intact");
    check(doc.isDirty(), "document remains dirty with newer edit");
    check(doc.noticeBar->visible, "edit-during-save notice displayed");

    // Failed save recovery.
    doc.saveWriter = [](const fs::path& p, std::string,
                        std::function<void(DocumentSaveResult)> done) {
        done({DocumentSaveStatus::FailedBeforeReplace, p, "Disk full", {}});
    };
    check(!host.app.application.close(doc.handle), "close for failed-save test");
    host.loop.run();
    activateModalButton(*doc.session(), "document/close-save", 860, 580);
    check(doc.isOpen(), "failed save kept document open");
    check(doc.closeState == WindowCloseState::Open, "failed save returned to Open");
    check(doc.noticeLabel->accessibleName.find("Disk full") != std::string::npos,
          "failed save error surfaced");

    // Recover with real durable save and close cleanly.
    doc.saveWriter = {};
    check(!host.app.application.close(doc.handle), "retry close with real save");
    host.loop.run();
    activateModalButton(*doc.session(), "document/close-save", 860, 580);
    host.loop.run();
    check(!doc.isOpen(), "recovered save closed document");
    check(readBytes(docPath) == "v1 + v2", "recovered save persisted latest edits");
}

void testWorkspaceIndependentSurvivalReopenBothOrdersAndBounds() {
    TempDir tmp;
    const fs::path profile = tmp.path / "two_window_bounds";
    TestWorkspaceApp host{SettingsStore(profile)};
    auto& doc = *host.app.document;
    auto& set = *host.app.settings;

    // Live appearance sync from Settings to Document + embedded preview.
    set.controls[1]->activate(set.session()->context());
    check(doc.session()->context().compactDesktop(), "compact applied live to document");
    check(set.embeddedSummary->accessibleName.find("Compact") != std::string::npos,
          "embedded preview updated live");
    set.controls[2]->activate(set.session()->context());
    check(!doc.tipsBanner->visible, "tips hidden live in document");
    check(!set.embeddedTips->visible, "embedded preview tips hidden live");
    set.cancelButton->activate(set.session()->context());
    check(!doc.session()->context().compactDesktop(), "cancel reverted document compact");
    check(doc.tipsBanner->visible, "cancel restored document tips");

    // Resize both windows to distinct bounds.
    check(doc.session()->context().window->requestSize(920, 620), "resize document to 920x620");
    check(set.session()->context().window->requestSize(700, 520), "resize settings to 700x520");

    // Order 1: Close Document first; Settings survives and reopens Document with saved bounds.
    check(!host.app.application.close(doc.handle), "drain-close document first");
    host.loop.run();
    check(!doc.isOpen(), "document closed");
    check(set.isOpen(), "settings survived document close");
    check(host.app.windowState.stateFor("document") == SavedWindowState{920, 620, false},
          "document bounds persisted on close");

    check(set.actions.trigger("window.document"), "settings reopened document");
    check(doc.isOpen(), "document reopened from settings");
    check(doc.session()->context().window->logicalWidth() == 920, "document width restored");
    check(doc.session()->context().window->logicalHeight() == 620, "document height restored");

    // Order 2: Close Settings first; Document survives and reopens Settings with saved bounds.
    check(!host.app.application.close(set.handle), "drain-close settings first");
    host.loop.run();
    check(!set.isOpen(), "settings closed");
    check(doc.isOpen(), "document survived settings close");
    check(host.app.windowState.stateFor("settings") == SavedWindowState{700, 520, false},
          "settings bounds persisted on close");

    check(doc.actions.trigger("window.settings"), "document reopened settings");
    check(set.isOpen(), "settings reopened from document");
    check(set.session()->context().window->logicalWidth() == 700, "settings width restored");
    check(set.session()->context().window->logicalHeight() == 520, "settings height restored");
}

void testWorkspaceCoordinatedQuitAndReopenAfterDiscard() {
    TempDir tmp;
    const fs::path profile = tmp.path / "coordinated_quit";
    const fs::path docPath = profile / "quit_doc.txt";
    TestWorkspaceApp host{SettingsStore(profile)};
    auto& doc = *host.app.document;
    auto& set = *host.app.settings;

    doc.savePathChooser = [docPath](const window::FileDialogOptions&,
                                    std::function<void(std::optional<fs::path>)> done) {
        done(docPath);
    };

    // Dirty both windows, then cancel Settings during Quit -> ENTIRE quit aborted!
    doc.editor->insert("unsaved doc");
    set.controls[0]->activate(set.session()->context());
    check(doc.isDirty(), "document dirty before quit");
    check(set.isDirty(), "settings dirty before quit");

    host.app.requestQuit();
    host.loop.run();
    check(doc.closeState == WindowCloseState::Confirming, "quit prompted document first");
    activateModalButton(*doc.session(), "document/close-discard", 860, 580);
    check(doc.isOpen(), "document stayed open while settings confirms");
    check(set.closeState == WindowCloseState::Confirming, "quit prompted settings second");
    activateModalButton(*set.session(), "settings/close-cancel", 640, 480);

    check(!host.app.quitInProgress, "cancelled quit cleared quitInProgress");
    check(doc.isOpen(), "cancelled quit kept document open");
    check(set.isOpen(), "cancelled quit kept settings open");
    check(doc.editor->text() == "unsaved doc", "cancelled quit kept document text intact");
    check(set.isDirty(), "cancelled quit kept settings draft intact");

    // Failed save during Quit aborts ENTIRE quit leaving both open!
    doc.saveWriter = [](const fs::path& p, std::string,
                        std::function<void(DocumentSaveResult)> done) {
        done({DocumentSaveStatus::FailedBeforeReplace, p, "Injected quit save fail", {}});
    };
    host.app.requestQuit();
    host.loop.run();
    activateModalButton(*doc.session(), "document/close-save", 860, 580);
    check(!host.app.quitInProgress, "failed save aborted quit");
    check(doc.isOpen(), "failed quit save kept document open");
    check(set.isOpen(), "failed quit save kept settings open");

    // Full coordinated Quit with Save + Apply persists both and closes both!
    doc.saveWriter = {};
    host.app.requestQuit();
    host.loop.run();
    activateModalButton(*doc.session(), "document/close-save", 860, 580);
    check(doc.isOpen(), "document stayed open until settings confirmed");
    activateModalButton(*set.session(), "settings/close-apply", 640, 480);
    host.loop.run();
    check(!doc.isOpen(), "full quit closed document");
    check(!set.isOpen(), "full quit closed settings");
    check(readBytes(docPath) == "unsaved doc", "full quit saved document");
    SettingsStore verifySettings(profile);
    check(verifySettings.load() == LoadState::Loaded, "full quit saved settings");
    check(!verifySettings.options()[0], "full quit persisted dark=false");

    // Reopen after discard starts clean and editable with restored bounds.
    check(host.app.openBoth(true), "reopen workspace after full quit");
    check(doc.session()->context().window->requestSize(880, 590), "set bounds before discard");
    doc.editor->insert("discard me");
    check(!host.app.application.close(doc.handle), "close dirty doc to discard");
    host.loop.run();
    activateModalButton(*doc.session(), "document/close-discard", 860, 580);
    host.loop.run();
    check(!doc.isOpen(), "discarded document closed");
    check(set.isOpen(), "settings survived discard close");
    check(set.actions.trigger("window.document"), "reopen document after discard");
    check(doc.editor->text().empty(), "reopened document after discard is clean");
    check(!doc.isDirty(), "reopened document is not dirty");
    check(!doc.editor->canUndo(), "reopened document has empty undo history");
    check(!doc.editor->readOnly, "reopened document is editable");
    check(doc.session()->context().window->logicalWidth() == 880,
          "reopened document restored width after discard");
}

void testWorkspaceNewAndOpenDirtyConfirmAndEditDuringChooser() {
    TempDir tmp;
    const fs::path profile = tmp.path / "new_open_confirm";
    const fs::path savedDoc = profile / "saved_first.txt";
    const fs::path otherDoc = profile / "other.txt";
    check(doc_detail::pathToUtf8(doc_detail::utf8ToPath("notes_日本語.txt")) == "notes_日本語.txt",
          "UTF-8 path round-trip preserves non-ASCII names");
    writeBytes(otherDoc, "loaded from disk");

    TestWorkspaceApp host{SettingsStore(profile)};
    auto& doc = *host.app.document;
    doc.savePathChooser = [savedDoc](const window::FileDialogOptions&,
                                     std::function<void(std::optional<fs::path>)> done) {
        done(savedDoc);
    };
    int openChooserCalls = 0;
    doc.openPathChooser = [&](const window::FileDialogOptions&,
                              std::function<void(std::optional<fs::path>)> done) {
        ++openChooserCalls;
        done(otherDoc);
    };

    // Dirty File -> New: Cancel preserves, Discard clears, Save persists then clears.
    doc.editor->insert("draft new");
    check(doc.actions.trigger("file.new"), "dirty New opened confirm");
    check(doc.modalActive, "New confirm modal active");
    auto* docSess = doc.session();
    auto& stack = static_cast<OverlayStack&>(docSess->root());
    check(docSess->context().focused() == stack.top()->find("document/close-cancel"),
          "New confirm focuses Cancel initially");
    activateModalButton(*docSess, "document/close-cancel", 860, 580);
    check(doc.editor->text() == "draft new", "New Cancel preserved edits");

    check(doc.actions.trigger("file.new"), "dirty New for Discard");
    activateModalButton(*docSess, "document/close-discard", 860, 580);
    check(doc.editor->text().empty(), "New Discard cleared buffer");
    check(!doc.isDirty(), "New Discard left clean buffer");

    doc.editor->insert("save before new");
    check(doc.actions.trigger("file.new"), "dirty New for Save");
    activateModalButton(*docSess, "document/close-save", 860, 580);
    check(readBytes(savedDoc) == "save before new", "New Save persisted prior document");
    check(doc.editor->text().empty(), "New Save cleared buffer afterward");
    check(!doc.currentPath.has_value(), "New Save reset currentPath");

    // Dirty File -> Open: Cancel skips chooser, Discard loads, Save persists then loads.
    doc.editor->insert("draft open");
    check(doc.actions.trigger("file.open"), "dirty Open prompted");
    activateModalButton(*docSess, "document/close-cancel", 860, 580);
    check(openChooserCalls == 0, "Open Cancel never invoked chooser");
    check(doc.editor->text() == "draft open", "Open Cancel preserved edits");

    check(doc.actions.trigger("file.open"), "dirty Open for Discard");
    activateModalButton(*docSess, "document/close-discard", 860, 580);
    check(openChooserCalls == 1, "Open Discard launched chooser");
    check(doc.editor->text() == "loaded from disk", "Open Discard loaded chosen file");
    check(doc.currentPath == otherDoc, "Open Discard updated currentPath");

    doc.editor->insert(" + saved");
    doc.openPathChooser = [savedDoc](const window::FileDialogOptions&,
                                     std::function<void(std::optional<fs::path>)> done) {
        done(savedDoc);
    };
    check(doc.actions.trigger("file.open"), "dirty Open for Save");
    activateModalButton(*docSess, "document/close-save", 860, 580);
    check(readBytes(otherDoc) == "loaded from disk + saved", "Open Save persisted edits first");
    check(doc.editor->text() == "save before new", "Open Save then loaded chosen file");
    check(doc.currentPath == savedDoc, "Open Save updated currentPath to chosen file");

    // Edit while async Open chooser is pending must confirm before replacing buffer.
    writeBytes(otherDoc, "replacement file");
    std::function<void(std::optional<fs::path>)> pendingOpenDone;
    doc.openPathChooser = [&](const window::FileDialogOptions&,
                              std::function<void(std::optional<fs::path>)> done) {
        pendingOpenDone = std::move(done);
    };
    check(!doc.isDirty(), "document clean before async Open");
    check(doc.actions.trigger("file.open"), "async Open started on clean doc");
    check(doc.dialogPending, "async Open set dialogPending");
    check(doc.editor->readOnly, "async Open froze editor");
    doc.editor->setText("edited while chooser pending");
    pendingOpenDone(otherDoc);
    check(doc.modalActive, "edit during Open chooser prompted confirmation");
    check(doc.editor->text() == "edited while chooser pending", "buffer not clobbered");
    activateModalButton(*docSess, "document/close-cancel", 860, 580);
    check(doc.editor->text() == "edited while chooser pending", "Cancel kept pending edit");
    check(!doc.editor->readOnly, "Cancel restored editor writability");

    // Save-before-replace on edit-during-Open-chooser persists edits, then loads chosen file.
    check(doc.actions.trigger("file.save"), "save baseline before second async Open");
    check(doc.actions.trigger("file.open"), "second async Open started on clean doc");
    doc.editor->setText("save me before opening");
    pendingOpenDone(otherDoc);
    check(doc.modalActive, "second edit during Open chooser prompted confirmation");
    activateModalButton(*docSess, "document/close-save", 860, 580);
    check(readBytes(savedDoc) == "save me before opening", "edit-during-Open Save persisted edits");
    check(doc.editor->text() == "replacement file", "edit-during-Open Save loaded target file");
    check(doc.currentPath == otherDoc, "edit-during-Open Save switched currentPath");
}

void testWorkspaceQuitDiscardFreezeAndRevisionProtection() {
    TempDir tmp;
    const fs::path profile = tmp.path / "quit_freeze";
    TestWorkspaceApp host{SettingsStore(profile)};
    auto& doc = *host.app.document;
    auto& set = *host.app.settings;

    doc.editor->insert("doc v1");
    set.controls[0]->activate(set.session()->context());
    host.app.requestQuit();
    host.loop.run();

    // Approve Discard on Document while Settings confirmation is still pending.
    activateModalButton(*doc.session(), "document/close-discard", 860, 580);
    check(doc.quitFrozen, "Document frozen after Quit Discard approval");
    check(doc.editor->readOnly, "Document editor readOnly while waiting on Settings");
    check(!doc.actions.find("file.save")->enabled, "Document actions disabled while frozen");
    doc.session()->context().focus(doc.editor, FocusReason::Programmatic);
    doc.session()->context().dispatch(
        doc.session()->root(),
        window::KeyEvent{window::Key::Z, 0, true, false, ui_detail::kPrimaryModifier, {}});
    doc.session()->context().dispatch(doc.session()->root(), window::TextInputEvent{"x"});
    check(doc.editor->text() == "doc v1", "frozen Document ignored typing and Ctrl+Z");

    // Cancel Settings -> abortQuit restores full writability on both windows.
    activateModalButton(*set.session(), "settings/close-cancel", 640, 480);
    check(!host.app.quitInProgress, "Quit aborted on Settings Cancel");
    check(!doc.quitFrozen, "Document unfrozen after Quit Cancel");
    check(!doc.editor->readOnly, "Document editor writable after Quit Cancel");
    check(set.controls[0]->states.enabled, "Settings controls re-enabled after Quit Cancel");
    doc.editor->insert(" + editable");
    check(doc.editor->text() == "doc v1 + editable", "Document accepts edits after Quit Cancel");

    // Final Quit revalidation catches programmatic edit after Document Discard approval.
    host.app.requestQuit();
    host.loop.run();
    activateModalButton(*doc.session(), "document/close-discard", 860, 580);
    doc.editor->setText("newer programmatic edit");
    activateModalButton(*set.session(), "settings/close-apply", 640, 480);
    host.loop.run();
    check(!host.app.quitInProgress, "final Quit revalidation aborted Quit");
    check(doc.isOpen(), "Document kept open when revision changed after Discard");
    check(set.isOpen(), "Settings kept open when Quit aborted at final revalidation");
    check(doc.editor->text() == "newer programmatic edit", "newer edit preserved");
    check(!doc.editor->readOnly, "Document unfrozen after final Quit abort");
}

void testWorkspaceNativeImeReplacementRangeCloseAndQuitVeto() {
    TempDir tmp;
    const fs::path profile = tmp.path / "native_ime_veto";
    const fs::path docPath = profile / "ime_commit.txt";
    const fs::path docPath2 = profile / "ime_escape.txt";
    const std::string sample = "A\xF0\x9F\x98\x80" "B\xC3\xA9" "C";
    const std::string kanji = "\xE5\x90\x8D";
    const std::string expectedCommit = "A\xE5\x90\x8D\xC3\xA9" "C";

    TestWorkspaceApp host{SettingsStore(profile)};
    auto& doc = *host.app.document;
    auto& set = *host.app.settings;
    doc.savePathChooser = [docPath](const window::FileDialogOptions&,
                                    std::function<void(std::optional<fs::path>)> done) {
        done(docPath);
    };

    doc.editor->setText(sample);
    check(doc.actions.trigger("file.save"), "save clean baseline before native IME test");
    check(!doc.isDirty(), "baseline clean before native IME preview");

    auto* docSess = doc.session();
    auto* winBase = dynamic_cast<window::detail::WindowBase*>(docSess->context().window);
    check(winBase != nullptr, "headless document window is WindowBase");
    docSess->context().focus(doc.editor, FocusReason::Programmatic);
    doc.editor->select(6, 8);
    check(doc.editor->selectedText() == "\xC3\xA9", "selection [6,8) covers e-acute");

    const auto tiCtx = winBase->textInputContext(window::TextInputQuery::Surrounding);
    check(tiCtx.has_value(), "surrounding context available");
    check(tiCtx->surrounding.has_value(), "surrounding payload available");
    check(tiCtx->surrounding->text == sample, "surrounding text matches committed buffer");
    check(tiCtx->surrounding->anchor == 6, "surrounding reports anchor 6");
    check(tiCtx->surrounding->cursor == 8, "surrounding reports cursor 8");

    // Native preedit replacing [1,6) differs from selection [6,8).
    winBase->submitTextInput(window::TextInputEdit{
        tiCtx->token, window::TextInputRange{1, 6}, {}, window::ImePreeditEvent{kanji, 3, 3}});
    host.loop.run();
    check(doc.editor->preedit() == kanji, "native preview active");
    check(doc.editor->text() == sample, "native preview never mutates committed document");
    check(doc.editor->selectedText() == "\xC3\xA9", "native preview preserved selection [6,8)");

    // 1. Single-window Close vetoes non-destructively without modal or focus theft.
    check(!host.app.application.close(doc.handle), "close drains with active native preview");
    host.loop.run();
    check(doc.isOpen(), "document stayed open on active native preview");
    check(doc.closeState == WindowCloseState::Open, "close veto returned to Open");
    check(!doc.modalActive, "close veto opened no modal dialog");
    check(static_cast<OverlayStack&>(docSess->root()).top() == nullptr,
          "close veto pushed no overlay");
    check(docSess->context().focused() == doc.editor, "close veto kept focus on editor");
    check(!doc.editor->readOnly, "close veto kept editor writable");
    check(doc.editor->preedit() == kanji, "close veto preserved native preview");
    check(doc.editor->selectedText() == "\xC3\xA9", "close veto preserved selection [6,8)");
    check(doc.noticeBar->visible, "close veto showed inline notice");
    check(doc.noticeLabel->accessibleName.find("composition") != std::string::npos,
          "close veto notice explains active composition");

    // 2. Coordinated Quit with dirty Settings aborts cleanly BEFORE prompting Settings.
    set.controls[0]->activate(set.session()->context());
    check(set.isDirty(), "settings dirty before coordinated Quit");
    host.app.requestQuit();
    host.loop.run();
    check(!host.app.quitInProgress, "active preview aborted coordinated Quit");
    check(doc.isOpen(), "Document stayed open after preview Quit veto");
    check(set.isOpen(), "Settings stayed open after preview Quit veto");
    check(doc.closeState == WindowCloseState::Open, "Document returned to Open");
    check(set.closeState == WindowCloseState::Open, "Settings returned to Open");
    check(!doc.modalActive, "Document opened no modal on preview Quit veto");
    check(!set.modalActive, "Settings opened no modal on preview Quit veto");
    check(static_cast<OverlayStack&>(set.session()->root()).top() == nullptr,
          "Settings never prompted while Document had active preview");
    check(docSess->context().focused() == doc.editor, "Quit veto kept focus on Document editor");
    check(doc.editor->preedit() == kanji, "Quit veto preserved native preview");
    check(doc.editor->selectedText() == "\xC3\xA9", "Quit veto preserved selection [6,8)");
    check(set.isDirty(), "Settings remained dirty after Quit veto");
    check(set.controls[0]->states.enabled, "Settings re-enabled after Quit veto");

    // 3. Defensive programmatic New/Open/Save also veto without stealing focus or preview.
    check(doc.actions.trigger("file.new"), "trigger file.new during preview");
    check(doc.actions.trigger("file.open"), "trigger file.open during preview");
    check(doc.actions.trigger("file.save"), "trigger file.save during preview");
    check(!doc.modalActive, "defensive file actions opened no modal");
    check(docSess->context().focused() == doc.editor, "defensive file actions kept editor focus");
    check(doc.editor->preedit() == kanji, "defensive file actions left native preview intact");
    check(doc.editor->text() == sample, "defensive file actions left committed text intact");

    // 4. Native commit applies exact [1,6) replacement -> A名éC, clears notice, saves durably.
    const auto liveId = winBase->textInputContext(window::TextInputQuery::Identity);
    check(liveId.has_value(), "editor text-input identity still available");
    check(liveId->token == tiCtx->token, "editor text-input token remained valid across vetoes");
    winBase->submitTextInput(window::TextInputEdit{tiCtx->token, {}, kanji});
    host.loop.run();
    check(doc.editor->text() == expectedCommit,
          "native commit applied exact [1,6) replacement range");
    check(doc.editor->preedit().empty(), "native commit cleared preview");
    check(!doc.noticeBar->visible, "native commit cleared active-composition notice");
    check(doc.isDirty(), "native commit marked document dirty");

    check(!host.app.application.close(doc.handle), "close after native commit drains");
    host.loop.run();
    check(doc.closeState == WindowCloseState::Confirming, "dirty close opened confirm modal");
    activateModalButton(*docSess, "document/close-save", 860, 580);
    host.loop.run();
    check(!doc.isOpen(), "Save closed Document cleanly after native commit");
    check(readBytes(docPath) == expectedCommit, "saved bytes equal exact native commit");

    // 5. Escape during native preview cancels cleanly, preserving A😀BéC + selection [6,8).
    check(host.app.openDocument(true), "reopen Document for Escape preview test");
    doc.savePathChooser = [docPath2](const window::FileDialogOptions&,
                                     std::function<void(std::optional<fs::path>)> done) {
        done(docPath2);
    };
    doc.editor->setText(sample);
    check(doc.actions.trigger("file.save"), "save second clean baseline");
    auto* docSess2 = doc.session();
    auto* winBase2 = dynamic_cast<window::detail::WindowBase*>(docSess2->context().window);
    check(winBase2 != nullptr, "reopened headless window is WindowBase");
    docSess2->context().focus(doc.editor, FocusReason::Programmatic);
    doc.editor->select(6, 8);
    const auto tiCtx2 = winBase2->textInputContext(window::TextInputQuery::Surrounding);
    check(tiCtx2.has_value(), "second surrounding context available");
    winBase2->submitTextInput(window::TextInputEdit{
        tiCtx2->token, window::TextInputRange{1, 6}, {}, window::ImePreeditEvent{kanji, 3, 3}});
    host.loop.run();
    check(!host.app.application.close(doc.handle), "close vetoed before Escape");
    host.loop.run();
    check(doc.noticeBar->visible, "second preview showed inline notice");
    check(doc.editor->preedit() == kanji, "second preview intact after veto");

    docSess2->context().dispatch(
        docSess2->root(), window::KeyEvent{window::Key::Escape, 0, true, false, 0, {}});
    check(doc.editor->preedit().empty(), "Escape dismissed native preview");
    check(doc.noticeError.empty(), "Escape cleared active-composition noticeError immediately");
    check(!doc.noticeBar->visible, "Escape hid active-composition notice bar immediately");
    check(doc.editor->text() == sample, "Escape restored exact committed text");
    check(doc.editor->anchor() == 6, "Escape preserved selection anchor 6");
    check(doc.editor->cursor() == 8, "Escape preserved selection cursor 8");
    check(doc.editor->selectedText() == "\xC3\xA9", "Escape preserved selected text");
    check(!doc.isDirty(), "Escape left document clean");

    // 6. Empty native TextInputEdit preedit clears inline notice immediately.
    const auto tiCtx3 = winBase2->textInputContext(window::TextInputQuery::Surrounding);
    check(tiCtx3.has_value(), "third surrounding context available");
    winBase2->submitTextInput(window::TextInputEdit{
        tiCtx3->token, window::TextInputRange{1, 6}, {}, window::ImePreeditEvent{kanji, 3, 3}});
    host.loop.run();
    check(!host.app.application.close(doc.handle), "close vetoed before empty native preedit");
    host.loop.run();
    check(doc.noticeBar->visible, "third preview showed inline notice");
    check(doc.editor->preedit() == kanji, "third preview intact before empty native preedit");
    winBase2->submitTextInput(
        window::TextInputEdit{tiCtx3->token, {}, {}, window::ImePreeditEvent{"", 0, 0}});
    host.loop.run();
    check(doc.editor->preedit().empty(), "empty native preedit cleared preview");
    check(doc.noticeError.empty(), "empty native preedit cleared noticeError immediately");
    check(!doc.noticeBar->visible, "empty native preedit hid notice bar immediately");
    check(doc.editor->text() == sample, "empty native preedit preserved committed text");

    // 7. Focus blur clears active preview and hides active-composition notice immediately.
    const auto tiCtx4 = winBase2->textInputContext(window::TextInputQuery::Surrounding);
    check(tiCtx4.has_value(), "fourth surrounding context available");
    winBase2->submitTextInput(window::TextInputEdit{
        tiCtx4->token, window::TextInputRange{1, 6}, {}, window::ImePreeditEvent{kanji, 3, 3}});
    host.loop.run();
    check(!host.app.application.close(doc.handle), "close vetoed before focus blur");
    host.loop.run();
    check(doc.noticeBar->visible, "fourth preview showed inline notice");
    check(doc.editor->preedit() == kanji, "fourth preview intact before focus blur");
    auto* wrapBtn = dynamic_cast<ToolButton*>(docSess2->root().find("document/toolbar/view.wordWrap"));
    check(wrapBtn != nullptr, "toolbar button found for blur target");
    docSess2->context().focus(wrapBtn, FocusReason::Keyboard);
    check(docSess2->context().focused() == wrapBtn, "focus moved away from editor");
    check(doc.editor->preedit().empty(), "focus blur cleared native preview");
    check(doc.noticeError.empty(), "focus blur cleared noticeError immediately");
    check(!doc.noticeBar->visible, "focus blur hid notice bar immediately");
    check(doc.editor->text() == sample, "focus blur preserved committed text");

    check(!host.app.application.close(doc.handle), "clean close after Escape drains");
    host.loop.run();
    check(!doc.isOpen(), "clean Document closed after Escape cancelled preview");
}

void testWorkspaceImmediateReopenGenerationGuard() {
    TempDir tmp;
    const fs::path profile = tmp.path / "gen_guard";
    TestWorkspaceApp host{SettingsStore(profile)};
    auto& doc = *host.app.document;
    auto& set = *host.app.settings;

    check(doc.session()->context().window->requestSize(910, 610), "resize doc to 910x610");
    const auto oldDocHandle = doc.handle;
    const auto oldDocGen = doc.generation;
    doc.authorizeAndClose();
    check(doc.session() == nullptr, "old doc closing before loop retirement");

    // Reopen Document BEFORE the retiring Document's CloseEvent runs onClosing.
    check(set.actions.trigger("window.document"), "reopen doc before old retirement");
    const auto newDocHandle = doc.handle;
    const auto newDocGen = doc.generation;
    auto* newDocEditor = doc.editor;
    auto* newDocWin = doc.session()->context().window;
    check(newDocGen != oldDocGen, "reopened doc got fresh windowGeneration");
    check(newDocHandle != oldDocHandle, "reopened doc handle differs from retiring handle");
    check(newDocWin != nullptr, "reopened doc window present");
    check(newDocWin->logicalWidth() == 910, "immediate reopen doc restored width 910");
    check(newDocWin->logicalHeight() == 610, "immediate reopen doc restored height 610");
    check(newDocWin->normalLogicalSize().width == 910.f,
          "immediate reopen doc normal width equals 910");
    check(newDocWin->normalLogicalSize().height == 610.f,
          "immediate reopen doc normal height equals 610");

    host.loop.run();
    check(doc.isOpen(), "old doc onClosing did not clobber reopened doc");
    check(doc.handle == newDocHandle, "reopened doc handle intact after old retirement");
    check(doc.generation == newDocGen, "reopened doc generation intact");
    check(doc.editor == newDocEditor, "reopened doc widgets intact");
    check(host.app.windowState.stateFor("document") == SavedWindowState{910, 610, false},
          "retiring doc still persisted its bounds");
    doc.editor->insert("alive");
    check(doc.editor->text() == "alive", "reopened doc fully functional");

    // Repeat the same immediate-reopen guard for Settings.
    check(set.session()->context().window->requestSize(680, 500), "resize settings to 680x500");
    const auto oldSetGen = set.generation;
    set.authorizeAndClose();
    check(doc.actions.trigger("window.settings"), "reopen settings before old retirement");
    const auto newSetHandle = set.handle;
    const auto newSetGen = set.generation;
    auto* newSetWin = set.session()->context().window;
    check(newSetGen != oldSetGen, "reopened settings got fresh windowGeneration");
    check(newSetWin != nullptr, "reopened settings window present");
    check(newSetWin->logicalWidth() == 680, "immediate reopen settings restored width 680");
    check(newSetWin->logicalHeight() == 500, "immediate reopen settings restored height 500");
    check(newSetWin->normalLogicalSize().width == 680.f,
          "immediate reopen settings normal width equals 680");
    check(newSetWin->normalLogicalSize().height == 500.f,
          "immediate reopen settings normal height equals 500");
    host.loop.run();
    check(set.isOpen(), "old settings onClosing did not clobber reopened settings");
    check(set.handle == newSetHandle, "reopened settings handle intact");
    check(host.app.windowState.stateFor("settings") == SavedWindowState{680, 500, false},
          "retiring settings still persisted its bounds");
}

void testWorkspaceFocusedEditorCtrlZBlockedDuringAsyncChooserAndSave() {
    TempDir tmp;
    const fs::path profile = tmp.path / "ctrlz_lockstep";
    const fs::path docPath = profile / "doc.txt";
    TestWorkspaceApp host{SettingsStore(profile)};
    auto& doc = *host.app.document;
    doc.savePathChooser = [docPath](const window::FileDialogOptions&,
                                    std::function<void(std::optional<fs::path>)> done) {
        done(docPath);
    };
    doc.editor->insert("abc");
    check(doc.actions.trigger("file.save"), "save baseline so clean with undo history");
    doc.editor->insert("d");
    doc.editor->undo();
    check(doc.editor->text() == "abc", "baseline back to abc with both undo and redo available");
    check(doc.editor->canUndo(), "undo history available on clean doc");
    check(doc.editor->canRedo(), "redo history available on clean doc");

    auto* docSess = doc.session();
    auto& ctx = docSess->context();
    auto& root = docSess->root();
    const window::KeyEvent ctrlZ{
        window::Key::Z, 0, true, false, ui_detail::kPrimaryModifier, {}};
    const window::KeyEvent ctrlShiftZ{
        window::Key::Z, 0, true, false,
        static_cast<std::uint8_t>(ui_detail::kPrimaryModifier | window::ModShift), {}};
    const window::KeyEvent ctrlY{
        window::Key::Y, 0, true, false, ui_detail::kPrimaryModifier, {}};
    const window::KeyEvent ctrlA{
        window::Key::A, 0, true, false, ui_detail::kPrimaryModifier, {}};

    // 1. Async Open chooser pending blocks focused editor Ctrl+Z, Ctrl+Shift+Z, Ctrl+Y, Ctrl+A, and typing.
    std::function<void(std::optional<fs::path>)> pendingOpen;
    doc.openPathChooser = [&](const window::FileDialogOptions&,
                              std::function<void(std::optional<fs::path>)> done) {
        pendingOpen = std::move(done);
    };
    check(doc.actions.trigger("file.open"), "start async Open chooser");
    check(doc.editor->readOnly, "editor readOnly during async Open chooser");
    check(!doc.actions.find("edit.undo")->enabled, "edit.undo disabled during async Open");
    check(!doc.actions.find("edit.redo")->enabled, "edit.redo disabled during async Open");
    check(!doc.actions.find("edit.selectAll")->enabled, "edit.selectAll disabled during async Open");
    ctx.focus(doc.editor, FocusReason::Programmatic);
    (void)ctx.dispatch(root, ctrlZ);
    (void)ctx.dispatch(root, ctrlShiftZ);
    (void)ctx.dispatch(root, ctrlY);
    (void)ctx.dispatch(root, ctrlA);
    (void)ctx.dispatch(root, window::TextInputEvent{"!"});
    check(doc.editor->text() == "abc", "focused editor undo/redo/typing blocked during Open");
    check(doc.editor->selectedText().empty(), "focused editor Ctrl+A blocked during async Open");
    pendingOpen(std::nullopt);
    check(!doc.editor->readOnly, "editor writable after Open chooser cancelled");

    // 2. Async Save in flight blocks focused editor Ctrl+Z, Ctrl+Shift+Z, Ctrl+Y, and Ctrl+A.
    std::function<void(DocumentSaveResult)> pendingSave;
    doc.saveWriter = [&](const fs::path& p, std::string,
                         std::function<void(DocumentSaveResult)> done) {
        pendingSave = [d = std::move(done), p](DocumentSaveResult r) {
            r.path = p;
            d(std::move(r));
        };
    };
    check(doc.actions.trigger("file.save"), "start async Save");
    check(doc.editor->readOnly, "editor readOnly during async Save");
    check(!doc.actions.find("edit.undo")->enabled, "edit.undo disabled during async Save");
    check(!doc.actions.find("edit.redo")->enabled, "edit.redo disabled during async Save");
    check(!doc.actions.find("edit.selectAll")->enabled, "edit.selectAll disabled during async Save");
    ctx.focus(doc.editor, FocusReason::Programmatic);
    (void)ctx.dispatch(root, ctrlZ);
    (void)ctx.dispatch(root, ctrlShiftZ);
    (void)ctx.dispatch(root, ctrlY);
    (void)ctx.dispatch(root, ctrlA);
    check(doc.editor->text() == "abc", "focused editor undo/redo blocked during async Save");
    check(doc.editor->selectedText().empty(), "focused editor Ctrl+A blocked during async Save");
    pendingSave({DocumentSaveStatus::Durable, docPath, {}, {}});
    check(!doc.editor->readOnly, "editor writable after async Save completes");
    (void)ctx.dispatch(root, ctrlA);
    check(doc.editor->selectedText() == "abc", "Ctrl+A works again once async Save finishes");
    doc.editor->select(3, 3);
    (void)ctx.dispatch(root, ctrlShiftZ);
    check(doc.editor->text() == "abcd", "Ctrl+Shift+Z works again once async Save finishes");
    (void)ctx.dispatch(root, ctrlZ);
    check(doc.editor->text() == "abc", "Ctrl+Z works again once async Save finishes");
}

void testWorkspaceFsyncDirFailureAbortsSaveAndQuit() {
    TempDir tmp;
    const fs::path profile = tmp.path / "quit_fsync_fail";
    const fs::path docPath = profile / "doc.txt";
    bool failDocSync = true;
    bool failSetSync = false;
    DurableIoOps docOps;
    docOps.fsyncDir = [&](const fs::path& dir, std::string* err) {
        if (failDocSync && dir == profile) {
            if (err) *err = "Injected doc quit fsyncDir failure";
            return false;
        }
        return core::fsyncDir(dir, err);
    };
    DurableIoOps setOps;
    setOps.fsyncDir = [&](const fs::path& dir, std::string* err) {
        if (failSetSync && dir == profile) {
            if (err) *err = "Injected settings quit fsyncDir failure";
            return false;
        }
        return core::fsyncDir(dir, err);
    };

    TestWorkspaceApp host{SettingsStore(profile, setOps), WindowStateStore(profile),
                          DocumentStore(docOps)};
    auto& doc = *host.app.document;
    auto& set = *host.app.settings;
    doc.savePathChooser = [docPath](const window::FileDialogOptions&,
                                    std::function<void(std::optional<fs::path>)> done) {
        done(docPath);
    };

    // Document fsyncDir failure during Save-and-Quit aborts Quit with Retry Sync visible.
    doc.editor->insert("must sync");
    set.controls[0]->activate(set.session()->context());
    host.app.requestQuit();
    host.loop.run();
    activateModalButton(*doc.session(), "document/close-save", 860, 580);
    check(!host.app.quitInProgress, "doc fsyncDir failure aborted Quit");
    check(doc.isOpen(), "doc remained open on ReplacedSyncFailed during Quit");
    check(set.isOpen(), "settings remained open on doc ReplacedSyncFailed during Quit");
    check(doc.closeState == WindowCloseState::Open, "doc returned to Open");
    check(doc.durabilityPending, "doc durabilityPending set");
    check(doc.retrySyncButton->visible, "doc Retry Sync button visible");
    check(!doc.isDirty(), "doc savedText updated after atomic replace");

    failDocSync = false;
    doc.retrySyncButton->activate(doc.session()->context());
    check(!doc.durabilityPending, "doc Retry Sync cleared pending sync");

    // Settings fsyncDir failure during Apply-and-Quit also aborts Quit with Retry Sync visible.
    failSetSync = true;
    host.app.requestQuit();
    host.loop.run();
    activateModalButton(*set.session(), "settings/close-apply", 640, 480);
    check(!host.app.quitInProgress, "settings fsyncDir failure aborted Quit");
    check(doc.isOpen(), "doc stayed open on settings ReplacedSyncFailed during Quit");
    check(set.isOpen(), "settings stayed open on ReplacedSyncFailed during Quit");
    check(set.durabilityPending, "settings durabilityPending set");
    check(set.retrySyncButton->visible, "settings Retry Sync button visible");

    failSetSync = false;
    set.retrySyncButton->activate(set.session()->context());
    check(!set.durabilityPending, "settings Retry Sync cleared pending sync");
    host.app.requestQuit();
    host.loop.run();
    check(!doc.isOpen(), "clean Quit closed doc after sync recovered");
    check(!set.isOpen(), "clean Quit closed settings after sync recovered");
}

void testWorkspaceEditDuringDeferredSaveAsChooserAbortsQuit() {
    TempDir tmp;
    const fs::path profile = tmp.path / "edit_during_save_as";
    const fs::path docPath = profile / "never_stale.txt";
    TestWorkspaceApp host{SettingsStore(profile)};
    auto& doc = *host.app.document;
    auto& set = *host.app.settings;

    std::function<void(std::optional<fs::path>)> pendingSavePath;
    doc.savePathChooser = [&](const window::FileDialogOptions&,
                              std::function<void(std::optional<fs::path>)> done) {
        pendingSavePath = std::move(done);
    };

    // 1. Coordinated Quit -> Save -> deferred Save As chooser -> programmatic setText("new").
    doc.editor->insert("old");
    set.controls[0]->activate(set.session()->context());
    host.app.requestQuit();
    host.loop.run();
    activateModalButton(*doc.session(), "document/close-save", 860, 580);
    check(doc.dialogPending, "deferred Save As chooser dialogPending");
    check(doc.saveInFlight, "deferred Save As chooser saveInFlight");

    doc.editor->setText("new");
    pendingSavePath(docPath);

    check(!host.app.quitInProgress, "edit during Save As chooser aborted Quit");
    check(doc.isOpen(), "Document remained open after chooser edit abort");
    check(set.isOpen(), "Settings remained open after chooser edit abort");
    check(doc.closeState == WindowCloseState::Open, "Document returned to Open");
    check(set.closeState == WindowCloseState::Open, "Settings returned to Open");
    check(!doc.dialogPending, "chooser dialogPending cleared on abort");
    check(!doc.saveInFlight, "chooser saveInFlight cleared on abort");
    check(!doc.quitFrozen, "Document quitFrozen cleared on abort");
    check(!doc.editor->readOnly, "Document editable after chooser edit abort");
    check(!fs::exists(docPath), "stale text was NOT written to disk");
    check(!doc.currentPath.has_value(), "currentPath remained unset on aborted Save As");
    check(doc.editor->text() == "new", "newer edit preserved after chooser abort");
    check(doc.isDirty(), "newer edit remained dirty after chooser abort");
    check(doc.noticeBar->visible, "inline notice shown for edit during Save As chooser");
    check(set.controls[0]->states.enabled, "Settings unfrozen after Quit abort");

    // 2. Direct Save As also aborts without writing stale data if modified while chooser is open.
    check(doc.actions.trigger("file.saveAs"), "direct Save As opened deferred chooser");
    check(doc.dialogPending, "direct Save As chooser pending");
    doc.editor->setText("newer still");
    pendingSavePath(docPath);
    check(!fs::exists(docPath), "direct Save As did not write stale snapshot");
    check(doc.editor->text() == "newer still", "direct Save As preserved newer edit");
    check(doc.isDirty(), "direct Save As kept document dirty");
    check(doc.noticeBar->visible, "direct Save As surfaced revision change notice");
}

void testWorkspaceDiscardedDurabilityDoesNotResurfaceOnReopen() {
    TempDir tmp;
    const fs::path profile = tmp.path / "discard_durability_reopen";
    const fs::path docPath = profile / "pending_sync.txt";
    bool failDocSync = true;
    DurableIoOps docOps;
    docOps.fsyncDir = [&](const fs::path& dir, std::string* err) {
        if (failDocSync && dir == profile) {
            if (err) *err = "Injected abandoned dir sync failure";
            return false;
        }
        return core::fsyncDir(dir, err);
    };

    TestWorkspaceApp host{SettingsStore(profile), WindowStateStore(profile),
                          DocumentStore(docOps)};
    auto& doc = *host.app.document;
    auto& set = *host.app.settings;
    int saveChooserCalls = 0;
    doc.savePathChooser = [docPath, &saveChooserCalls](
                              const window::FileDialogOptions&,
                              std::function<void(std::optional<fs::path>)> done) {
        ++saveChooserCalls;
        done(docPath);
    };

    // 1. Force fsyncDir failure -> Save -> Close -> Discard -> reopen blank Untitled Document.
    doc.editor->insert("will discard sync");
    check(doc.actions.trigger("file.save"), "save with failing fsyncDir");
    check(saveChooserCalls == 1, "initial Save invoked chooser once");
    check(doc.durabilityPending, "durabilityPending set after ReplacedSyncFailed");
    check(doc.documentStore->hasPendingDurabilitySync(), "store tracked pending sync dir");

    check(!host.app.application.close(doc.handle), "close with pending durability prompts");
    host.loop.run();
    check(doc.closeState == WindowCloseState::Confirming, "pending durability prompted close");
    activateModalButton(*doc.session(), "document/close-discard", 860, 580);
    host.loop.run();
    check(!doc.isOpen(), "Discard closed Document");
    check(!doc.documentStore->hasPendingDurabilitySync(),
          "Discard cleared abandoned pending durability sync");

    check(set.actions.trigger("window.document"), "reopen blank Untitled Document from Settings");
    check(doc.isOpen(), "blank Untitled Document reopened");
    check(!doc.currentPath.has_value(), "reopened blank doc has no path");
    check(doc.editor->text().empty(), "reopened blank doc is empty");
    check(!doc.durabilityPending, "reopened blank doc did NOT inherit durabilityPending");
    check(!doc.retrySyncButton->visible, "reopened blank doc hides Retry Sync");
    check(!doc.noticeBar->visible, "reopened blank doc shows no stale durability warning");

    check(!host.app.application.close(doc.handle), "closing clean reopened blank doc drains");
    host.loop.run();
    check(!doc.isOpen(), "reopened blank doc closed cleanly without prompting");
    check(saveChooserCalls == 1, "closing blank doc never opened spurious Save As");

    // 2. Full Quit with Discard on pending durability also clears abandoned sync on reopen.
    check(set.actions.trigger("window.document"), "reopen Document for Quit Discard check");
    doc.editor->insert("quit discard sync");
    check(doc.actions.trigger("file.save"), "second save with failing fsyncDir");
    check(doc.durabilityPending, "second save set durabilityPending");
    host.app.requestQuit();
    host.loop.run();
    activateModalButton(*doc.session(), "document/close-discard", 860, 580);
    host.loop.run();
    check(!doc.isOpen(), "full Quit with Discard closed Document");
    check(!set.isOpen(), "full Quit with Discard closed Settings");
    check(!host.app.documentStore.hasPendingDurabilitySync(),
          "full Quit Discard cleared abandoned pending durability sync");
    check(host.app.openBoth(true), "reopen workspace after Quit Discard");
    check(!doc.durabilityPending, "reopened Document after Quit Discard clears durabilityPending");
    check(!doc.noticeBar->visible, "reopened Document after Quit Discard hides notice bar");
}

void testWorkspaceLineEndingCrLfPreservedOnOpenAndSave() {
    check(doc_detail::detectLineEnding("") == doc_detail::LineEnding::Lf, "empty defaults to LF");
    check(doc_detail::detectLineEnding("single line") == doc_detail::LineEnding::Lf,
          "no newlines defaults to LF");
    check(doc_detail::detectLineEnding("a\nb\n") == doc_detail::LineEnding::Lf, "pure LF detected");
    check(doc_detail::detectLineEnding("a\r\nb\r\n") == doc_detail::LineEnding::CrLf,
          "pure CRLF detected");
    check(doc_detail::detectLineEnding("a\nb\r\n") == doc_detail::LineEnding::Lf,
          "mixed LF+CRLF falls back to LF");
    check(doc_detail::serializeLineEnding("a\nb\n", doc_detail::LineEnding::CrLf) == "a\r\nb\r\n",
          "serializeLineEnding expands LF to CRLF");
    check(doc_detail::serializeLineEnding("a\nb\n", doc_detail::LineEnding::Lf) == "a\nb\n",
          "serializeLineEnding preserves LF");

    TempDir tmp;
    const fs::path profile = tmp.path / "crlf_preserve";
    const fs::path crlfPath = profile / "windows.txt";
    const fs::path lfPath = profile / "unix.txt";
    const fs::path mixedPath = profile / "mixed.txt";
    writeBytes(crlfPath, "line1\r\nline2\r\n");
    writeBytes(mixedPath, "line1\nline2\r\n");

    TestWorkspaceApp host{SettingsStore(profile)};
    auto& doc = *host.app.document;

    check(doc.openDocumentPath(crlfPath).ok(), "open CRLF file");
    check(doc.editor->text() == "line1\nline2\n", "editor displays LF-normalized text");
    check(!doc.isDirty(), "unmodified opened CRLF file is NOT dirty");
    check(doc.lineEnding == doc_detail::LineEnding::CrLf, "controller recorded CrLf line ending");

    doc.editor->insert("line3");
    check(doc.isDirty(), "appending line3 marks CRLF document dirty");
    check(doc.actions.trigger("file.save"), "save edited CRLF file");
    check(!doc.isDirty(), "saved CRLF file is clean");
    check(readBytes(crlfPath) == "line1\r\nline2\r\nline3",
          "saved CRLF file preserved exact CRLF line endings");

    doc.editor->insert("\nline4\n");
    check(doc.actions.trigger("file.save"), "save CRLF file with newly inserted newlines");
    check(readBytes(crlfPath) == "line1\r\nline2\r\nline3\r\nline4\r\n",
          "newly inserted newlines serialized as CRLF");

    check(doc.actions.trigger("file.new"), "New resets lineEnding to LF");
    check(doc.lineEnding == doc_detail::LineEnding::Lf, "New document uses LF");
    doc.savePathChooser = [lfPath](const window::FileDialogOptions&,
                                   std::function<void(std::optional<fs::path>)> done) {
        done(lfPath);
    };
    doc.editor->insert("unix1\nunix2\n");
    check(doc.actions.trigger("file.save"), "save new LF document");
    check(readBytes(lfPath) == "unix1\nunix2\n", "new document serialized as LF");

    check(doc.openDocumentPath(mixedPath).ok(), "open mixed line ending file");
    check(!doc.isDirty(), "unmodified mixed file is clean");
    check(doc.lineEnding == doc_detail::LineEnding::Lf, "mixed file uses LF");
}

void testWorkspaceCleanWindowsFrozenDuringCoordinatedQuit() {
    TempDir tmp;
    const fs::path profile = tmp.path / "clean_quit_freeze";
    const fs::path docPath = profile / "clean.txt";
    TestWorkspaceApp host{SettingsStore(profile)};
    auto& doc = *host.app.document;
    auto& set = *host.app.settings;
    doc.savePathChooser = [docPath](const window::FileDialogOptions&,
                                    std::function<void(std::optional<fs::path>)> done) {
        done(docPath);
    };

    doc.editor->insert("saved text");
    check(doc.actions.trigger("file.save"), "save clean baseline document");
    check(!doc.isDirty(), "document is clean before Quit");
    set.controls[0]->activate(set.session()->context());
    check(set.isDirty(), "settings is dirty before Quit");

    // 1. Clean Document must be frozen while dirty Settings confirms Quit.
    host.app.requestQuit();
    host.loop.run();
    check(doc.closeState == WindowCloseState::QuitApproved,
          "clean Document transitioned to QuitApproved");
    check(doc.quitFrozen, "clean Document quitFrozen during Quit");
    check(doc.editor->readOnly, "clean Document editor readOnly while Settings confirms");
    check(!doc.actions.find("edit.selectAll")->enabled,
          "clean Document Select All disabled while frozen");
    auto* docSess = doc.session();
    docSess->context().focus(doc.editor, FocusReason::Programmatic);
    docSess->context().dispatch(docSess->root(), window::TextInputEvent{"!"});
    docSess->context().dispatch(
        docSess->root(),
        window::KeyEvent{window::Key::A, 0, true, false, ui_detail::kPrimaryModifier, {}});
    check(doc.editor->text() == "saved text", "clean frozen Document ignored typing");
    check(doc.editor->selectedText().empty(), "clean frozen Document blocked Ctrl+A");

    activateModalButton(*set.session(), "settings/close-cancel", 640, 480);
    check(!doc.quitFrozen, "Document unfrozen after Quit Cancel");
    check(!doc.editor->readOnly, "Document writable again after Quit Cancel");
    docSess->context().dispatch(
        docSess->root(),
        window::KeyEvent{window::Key::A, 0, true, false, ui_detail::kPrimaryModifier, {}});
    check(doc.editor->selectedText() == "saved text", "Ctrl+A works again after Quit Cancel");
    doc.editor->select(10, 10);

    // 2. Clean Settings must be frozen while dirty Document confirms Quit.
    set.cancelButton->activate(set.session()->context());
    check(!set.isDirty(), "settings clean before second Quit");
    doc.editor->insert(" + dirty");
    host.app.requestQuit();
    host.loop.run();
    check(doc.closeState == WindowCloseState::Confirming, "dirty Document confirming Quit");
    check(!set.controls[0]->states.enabled, "clean Settings toggles disabled during Quit");
    check(set.search->readOnly, "clean Settings search readOnly during Quit");
    check(!set.applyButton->states.enabled, "clean Settings Apply disabled during Quit");
    activateModalButton(*docSess, "document/close-cancel", 860, 580);
    check(set.controls[0]->states.enabled, "Settings toggles re-enabled after Quit Cancel");
    check(!set.search->readOnly, "Settings search editable again after Quit Cancel");
}

void testWorkspacePendingDurabilityBlocksSecondCloseAndQuit() {
    TempDir tmp;
    const fs::path profile = tmp.path / "durability_reclose";
    const fs::path docPath = profile / "durable.txt";
    bool failDocSync = true;
    bool failSetSync = false;
    DurableIoOps docOps;
    docOps.fsyncDir = [&](const fs::path& dir, std::string* err) {
        if (failDocSync && dir == profile) {
            if (err) *err = "Persistent doc fsyncDir failure";
            return false;
        }
        return core::fsyncDir(dir, err);
    };
    DurableIoOps setOps;
    setOps.fsyncDir = [&](const fs::path& dir, std::string* err) {
        if (failSetSync && dir == profile) {
            if (err) *err = "Persistent settings fsyncDir failure";
            return false;
        }
        return core::fsyncDir(dir, err);
    };

    TestWorkspaceApp host{SettingsStore(profile, setOps), WindowStateStore(profile),
                          DocumentStore(docOps)};
    auto& doc = *host.app.document;
    auto& set = *host.app.settings;
    doc.savePathChooser = [docPath](const window::FileDialogOptions&,
                                    std::function<void(std::optional<fs::path>)> done) {
        done(docPath);
    };

    // 1. Document single Close: first Save fails fsyncDir -> second Close STILL prompts!
    doc.editor->insert("sync me");
    check(!host.app.application.close(doc.handle), "first dirty close drains");
    host.loop.run();
    activateModalButton(*doc.session(), "document/close-save", 860, 580);
    check(doc.isOpen(), "first Save aborted close on fsyncDir failure");
    check(!doc.isDirty(), "first Save advanced savedText after atomic replace");
    check(doc.durabilityPending, "first Save set durabilityPending");

    check(!host.app.application.close(doc.handle), "second close with pending durability drains");
    host.loop.run();
    check(doc.closeState == WindowCloseState::Confirming,
          "second close did NOT bypass pending durability");
    activateModalButton(*doc.session(), "document/close-save", 860, 580);
    check(doc.isOpen(), "still-failing retry kept Document open");
    check(doc.durabilityPending, "still-failing retry kept durabilityPending set");

    failDocSync = false;
    check(!host.app.application.close(doc.handle), "third close after clearing fsync failure");
    host.loop.run();
    check(doc.closeState == WindowCloseState::Confirming, "third close prompted for sync");
    activateModalButton(*doc.session(), "document/close-save", 860, 580);
    host.loop.run();
    check(!doc.isOpen(), "durable retry closed Document cleanly");

    // 2. Coordinated Quit: discarding Document durability then cancelling Settings preserves it!
    check(host.app.openDocument(true), "reopen Document for Quit durability test");
    doc.savePathChooser = [docPath](const window::FileDialogOptions&,
                                    std::function<void(std::optional<fs::path>)> done) {
        done(docPath);
    };
    failDocSync = true;
    doc.editor->insert("quit sync");
    check(doc.actions.trigger("file.save"), "save doc with failing fsyncDir");
    check(!doc.isDirty(), "doc clean after replace");
    check(doc.durabilityPending, "doc durabilityPending set");
    set.controls[0]->activate(set.session()->context());

    host.app.requestQuit();
    host.loop.run();
    check(doc.closeState == WindowCloseState::Confirming, "Quit prompted Document for durability");
    activateModalButton(*doc.session(), "document/close-discard", 860, 580);
    check(set.closeState == WindowCloseState::Confirming, "Quit prompted Settings");
    activateModalButton(*set.session(), "settings/close-cancel", 640, 480);
    check(doc.durabilityPending,
          "cancelled Quit preserved Document durabilityPending after provisional Discard");

    // 3. Settings pending durability blocks second Quit until sync succeeds!
    failDocSync = false;
    failSetSync = true;
    host.app.requestQuit();
    host.loop.run();
    check(doc.closeState == WindowCloseState::Confirming,
          "second Quit still prompted Document for preserved durabilityPending");
    activateModalButton(*doc.session(), "document/close-save", 860, 580);
    check(!doc.durabilityPending, "Document sync succeeded durably");
    check(set.closeState == WindowCloseState::Confirming, "Settings prompted during Quit");
    activateModalButton(*set.session(), "settings/close-apply", 640, 480);
    check(!host.app.quitInProgress, "Settings fsyncDir failure aborted Quit");
    check(set.isOpen(), "Settings stayed open on fsyncDir failure");
    check(!set.isDirty(), "Settings saved advanced after replace");
    check(set.durabilityPending, "Settings durabilityPending set");

    host.app.requestQuit();
    host.loop.run();
    check(set.closeState == WindowCloseState::Confirming,
          "subsequent Quit did NOT bypass Settings durabilityPending");
    failSetSync = false;
    activateModalButton(*set.session(), "settings/close-apply", 640, 480);
    host.loop.run();
    check(!doc.isOpen(), "durable Settings sync retry closed Document");
    check(!set.isOpen(), "durable Settings sync retry closed Settings");
}

void testWorkspaceDeferredAsyncSaveAsChooserDuringQuit() {
    TempDir tmp;
    const fs::path profile = tmp.path / "deferred_save_as_quit";
    const fs::path docPath = profile / "chosen_on_quit.txt";
    TestWorkspaceApp host{SettingsStore(profile)};
    auto& doc = *host.app.document;
    auto& set = *host.app.settings;

    std::function<void(std::optional<fs::path>)> pendingSavePath;
    doc.savePathChooser = [&](const window::FileDialogOptions&,
                              std::function<void(std::optional<fs::path>)> done) {
        pendingSavePath = std::move(done);
    };

    doc.editor->insert("deferred quit payload");
    set.controls[0]->activate(set.session()->context());
    auto* docSess = doc.session();

    // 1. Start Quit -> choose Save -> deferred Save As chooser blocks editor & Ctrl+A -> Cancel.
    host.app.requestQuit();
    host.loop.run();
    activateModalButton(*docSess, "document/close-save", 860, 580);
    check(doc.dialogPending, "deferred Save As chooser dialogPending");
    check(doc.saveInFlight, "deferred Save As chooser saveInFlight");
    check(doc.editor->readOnly, "editor frozen while deferred Save As chooser pending");
    check(!doc.actions.find("edit.selectAll")->enabled,
          "Select All disabled while deferred Save As chooser pending");
    docSess->context().focus(doc.editor, FocusReason::Programmatic);
    docSess->context().dispatch(
        docSess->root(),
        window::KeyEvent{window::Key::A, 0, true, false, ui_detail::kPrimaryModifier, {}});
    docSess->context().dispatch(docSess->root(), window::TextInputEvent{"!"});
    check(doc.editor->selectedText().empty(), "Ctrl+A blocked while Save As chooser open");
    check(doc.editor->text() == "deferred quit payload", "typing blocked while Save As open");

    pendingSavePath(std::nullopt);
    check(!host.app.quitInProgress, "cancelling deferred Save As chooser aborted Quit");
    check(doc.isOpen(), "Document survived cancelled Save As chooser");
    check(set.isOpen(), "Settings survived cancelled Save As chooser");
    check(!doc.dialogPending, "chooser dialogPending cleared on cancel");
    check(!doc.saveInFlight, "chooser saveInFlight cleared on cancel");
    check(!doc.editor->readOnly, "Document unfrozen after cancelled Save As chooser");
    check(set.controls[0]->states.enabled, "Settings unfrozen after cancelled Save As chooser");

    // 2. Start Quit again -> choose Save -> resolve deferred Save As chooser -> Apply Settings.
    host.app.requestQuit();
    host.loop.run();
    activateModalButton(*docSess, "document/close-save", 860, 580);
    check(doc.dialogPending, "second deferred Save As chooser pending");
    pendingSavePath(docPath);
    check(!doc.dialogPending, "resolved Save As cleared dialogPending");
    check(!doc.saveInFlight, "resolved Save As cleared saveInFlight");
    check(readBytes(docPath) == "deferred quit payload", "resolved Save As wrote file");
    check(doc.isOpen(), "Document stayed open waiting for Settings confirmation");
    check(doc.quitFrozen, "Document stayed frozen waiting for Settings confirmation");
    check(set.closeState == WindowCloseState::Confirming, "Quit advanced to Settings");
    activateModalButton(*set.session(), "settings/close-apply", 640, 480);
    host.loop.run();
    check(!doc.isOpen(), "resolved deferred Save As closed Document");
    check(!set.isOpen(), "resolved deferred Save As closed Settings");
}

void testWorkspaceDirectValueMutationGuardedAcrossQuitSaveAndOpen() {
    TempDir tmp;
    const fs::path profile = tmp.path / "direct_value_guard";
    const fs::path docPath = profile / "guarded.txt";
    const fs::path otherPath = profile / "other.txt";
    writeBytes(otherPath, "from disk");
    TestWorkspaceApp host{SettingsStore(profile)};
    auto& doc = *host.app.document;
    auto& set = *host.app.settings;

    // 1. Direct editor->value mutation after Document Quit Discard aborts Quit cleanly.
    doc.editor->insert("initial");
    set.controls[0]->activate(set.session()->context());
    host.app.requestQuit();
    host.loop.run();
    activateModalButton(*doc.session(), "document/close-discard", 860, 580);
    doc.editor->value = "newer edit";
    activateModalButton(*set.session(), "settings/close-apply", 640, 480);
    host.loop.run();
    check(!host.app.quitInProgress, "direct value mutation aborted Quit at final revalidation");
    check(doc.isOpen(), "Document remained open after direct value mutation during Quit");
    check(set.isOpen(), "Settings remained open after direct value mutation during Quit");
    check(doc.editor->text() == "newer edit", "direct value edit preserved after Quit abort");
    check(!doc.editor->readOnly, "Document unfrozen after direct value Quit abort");

    // 2. Direct editor->value mutation while deferred Save As chooser is open aborts Save.
    std::function<void(std::optional<fs::path>)> pendingSavePath;
    doc.savePathChooser = [&](const window::FileDialogOptions&,
                              std::function<void(std::optional<fs::path>)> done) {
        pendingSavePath = std::move(done);
    };
    check(doc.actions.trigger("file.saveAs"), "start deferred Save As chooser");
    check(doc.dialogPending, "Save As chooser pending");
    doc.editor->value = "newer save-as edit";
    pendingSavePath(docPath);
    check(!fs::exists(docPath), "direct value mutation prevented stale Save As write");
    check(doc.editor->text() == "newer save-as edit", "direct value edit preserved on Save As");
    check(doc.isDirty(), "document remained dirty after Save As direct value abort");
    check(doc.noticeBar->visible, "notice displayed on Save As direct value abort");

    // 3. Direct editor->value mutation while async saveWriter is in flight prevents close.
    doc.savePathChooser = [docPath](const window::FileDialogOptions&,
                                    std::function<void(std::optional<fs::path>)> done) {
        done(docPath);
    };
    std::function<void(DocumentSaveResult)> pendingSaveDone;
    doc.saveWriter = [&](const fs::path& p, std::string content,
                         std::function<void(DocumentSaveResult)> done) {
        writeBytes(p, content);
        pendingSaveDone = [d = std::move(done), p](DocumentSaveResult r) {
            r.path = p;
            d(std::move(r));
        };
    };
    check(!host.app.application.close(doc.handle), "start close for async save value check");
    host.loop.run();
    activateModalButton(*doc.session(), "document/close-save", 860, 580);
    check(doc.saveInFlight, "async save in flight");
    doc.editor->value = "newer async-save edit";
    pendingSaveDone({DocumentSaveStatus::Durable, docPath, {}, {}});
    check(doc.isOpen(), "direct value mutation during async save prevented close");
    check(doc.editor->text() == "newer async-save edit", "direct value edit preserved after save");
    check(doc.isDirty(), "newer direct value edit remained dirty after save");
    doc.saveWriter = {};
    check(doc.actions.trigger("file.save"), "save clean baseline before Open chooser check");
    check(!doc.isDirty(), "document clean before deferred Open chooser");

    // 4. Direct editor->value mutation while deferred Open chooser is open prompts confirmation.
    std::function<void(std::optional<fs::path>)> pendingOpenPath;
    doc.openPathChooser = [&](const window::FileDialogOptions&,
                              std::function<void(std::optional<fs::path>)> done) {
        pendingOpenPath = std::move(done);
    };
    check(doc.actions.trigger("file.open"), "start deferred Open chooser");
    check(doc.dialogPending, "Open chooser pending");
    doc.editor->value = "newer open edit";
    pendingOpenPath(otherPath);
    check(doc.modalActive, "direct value mutation during Open chooser prompted confirmation");
    check(doc.editor->text() == "newer open edit", "direct value edit not clobbered by Open");
    activateModalButton(*doc.session(), "document/close-cancel", 860, 580);
    check(doc.editor->text() == "newer open edit", "Open Cancel kept direct value edit");

    // 5. Even after Open Discard approval, direct editor->value mutation during chooser re-prompts.
    check(doc.actions.trigger("file.open"), "dirty Open prompts before Discard");
    activateModalButton(*doc.session(), "document/close-discard", 860, 580);
    check(doc.dialogPending, "Open chooser launched after Discard");
    doc.editor->value = "post-discard open edit";
    pendingOpenPath(otherPath);
    check(doc.modalActive, "direct value mutation after Open Discard re-prompted confirmation");
    check(doc.editor->text() == "post-discard open edit",
          "post-discard direct value edit not clobbered by Open");
    activateModalButton(*doc.session(), "document/close-cancel", 860, 580);
    check(doc.editor->text() == "post-discard open edit",
          "Cancel preserved post-discard direct value edit");
}

void testWorkspaceDrainingCloseBlocksCtrlHistoryWhileDrainingText() {
    TempDir tmp;
    const fs::path profile = tmp.path / "drain_history_block";
    const fs::path docPath = profile / "baseline.txt";
    TestWorkspaceApp host{SettingsStore(profile)};
    auto& doc = *host.app.document;
    doc.savePathChooser = [docPath](const window::FileDialogOptions&,
                                    std::function<void(std::optional<fs::path>)> done) {
        done(docPath);
    };

    doc.editor->insert("a");
    doc.editor->insert("b");
    doc.editor->undo();
    check(doc.editor->text() == "a", "undo baseline text");
    check(doc.editor->canUndo(), "undo stack populated");
    check(doc.editor->canRedo(), "redo stack populated");
    check(doc.actions.trigger("file.save"), "save clean baseline with live undo/redo stacks");
    check(!doc.isDirty(), "document clean before DrainingClose");

    auto* docSess = doc.session();
    auto* win = docSess->context().window;
    docSess->context().focus(doc.editor, FocusReason::Programmatic);

    const window::KeyEvent ctrlZ{
        window::Key::Z, 0, true, false, ui_detail::kPrimaryModifier, {}};
    const window::KeyEvent ctrlShiftZ{
        window::Key::Z, 0, true, false,
        static_cast<std::uint8_t>(ui_detail::kPrimaryModifier | window::ModShift), {}};
    const window::KeyEvent ctrlY{
        window::Key::Y, 0, true, false, ui_detail::kPrimaryModifier, {}};
    const window::KeyEvent ctrlShiftY{
        window::Key::Y, 0, true, false,
        static_cast<std::uint8_t>(ui_detail::kPrimaryModifier | window::ModShift), {}};

    // Queue a TextInputEvent commit and initiate close -> enters DrainingClose.
    win->injectEvent(window::TextInputEvent{"!"});
    check(!host.app.application.close(doc.handle), "close entered DrainingClose");
    check(doc.closeState == WindowCloseState::DrainingClose, "state is DrainingClose");
    check(!doc.editor->readOnly, "editor accepts queued native text commits during DrainingClose");

    // Focused-editor Ctrl+Z / Ctrl+Shift+Z / Ctrl+Y / Ctrl+Shift+Y must be blocked during DrainingClose.
    check(docSess->context().dispatch(docSess->root(), ctrlZ),
          "Ctrl+Z consumed without mutating during DrainingClose");
    check(docSess->context().dispatch(docSess->root(), ctrlShiftZ),
          "Ctrl+Shift+Z consumed without mutating during DrainingClose");
    check(docSess->context().dispatch(docSess->root(), ctrlY),
          "Ctrl+Y consumed without mutating during DrainingClose");
    check(docSess->context().dispatch(docSess->root(), ctrlShiftY),
          "Ctrl+Shift+Y consumed without mutating during DrainingClose");
    check(doc.editor->text() == "a", "history keys did not mutate buffer during DrainingClose");

    // Drain loop: queued TextInputEvent lands and triggers unsaved close confirmation.
    host.loop.run();
    check(doc.editor->text() == "a!", "queued TextInputEvent landed during DrainingClose");
    check(doc.isDirty(), "queued commit marked document dirty");
    check(doc.closeState == WindowCloseState::Confirming,
          "queued commit triggered unsaved confirmation");
    activateModalButton(*docSess, "document/close-cancel", 860, 580);
    check(doc.closeState == WindowCloseState::Open, "returned to Open after Cancel");
    docSess->context().focus(doc.editor, FocusReason::Programmatic);
    check(docSess->context().dispatch(docSess->root(), ctrlZ), "Ctrl+Z works again after Open");
    check(doc.editor->text() == "a", "Ctrl+Z undid queued commit once back in Open");
}

void testWorkspaceCoordinatedQuitSurfacesHiddenDirtyWindow() {
    TempDir tmp;
    const fs::path profile = tmp.path / "quit_surface_hidden";
    TestWorkspaceApp host{SettingsStore(profile)};
    auto& doc = *host.app.document;
    auto& set = *host.app.settings;

    // 1. Dirty hidden/minimized Settings is surfaced when Quit starts from Document.
    set.controls[0]->activate(set.session()->context());
    check(set.isDirty(), "Settings dirty before hiding");
    set.session()->hide();
    set.session()->context().window->minimize();
    check(!set.session()->context().window->isVisible(), "Settings hidden before Quit");

    check(doc.actions.trigger("app.quit"), "initiate coordinated Quit from Document");
    host.loop.run();
    check(set.closeState == WindowCloseState::Confirming, "Settings entered Confirming");
    check(set.session()->context().window->isVisible(),
          "coordinated Quit surfaced hidden Settings window before modal");
    check(static_cast<OverlayStack&>(set.session()->root()).top() != nullptr,
          "Settings confirmation modal pushed");

    activateModalButton(*set.session(), "settings/close-cancel", 640, 480);
    check(!host.app.quitInProgress, "Cancel aborted Quit cleanly");
    check(doc.isOpen() && set.isOpen(), "both windows remained open after Cancel");
    check(set.isDirty(), "Settings kept dirty draft after Cancel");

    // 2. Both dirty & hidden: Quit starting in Settings surfaces Document, then updates
    // quitSourceHandle to Document so Settings receives a fresh activation token from Document.
    doc.editor->insert("hidden doc edit");
    doc.session()->hide();
    set.session()->hide();
    check(!doc.session()->context().window->isVisible(), "Document hidden before Quit");
    check(!set.session()->context().window->isVisible(), "Settings hidden before Quit");

    check(set.actions.trigger("app.quit"), "initiate coordinated Quit from Settings");
    host.loop.run();
    check(doc.closeState == WindowCloseState::Confirming, "Document entered Confirming");
    check(host.app.quitSourceHandle == set.handle,
          "initial quitSourceHandle tracks initiating Settings window");
    check(doc.session()->context().window->isVisible(),
          "coordinated Quit surfaced hidden Document window before modal");
    activateModalButton(*doc.session(), "document/close-discard", 860, 580);
    check(set.closeState == WindowCloseState::Confirming,
          "Settings entered Confirming after Document confirmed");
    check(host.app.quitSourceHandle == doc.handle,
          "quitSourceHandle updated to confirmed Document before surfacing Settings");
    check(set.session()->context().window->isVisible(),
          "coordinated Quit surfaced hidden Settings window after Document confirmed");
    activateModalButton(*set.session(), "settings/close-discard", 640, 480);
    host.loop.run();
    check(!doc.isOpen() && !set.isOpen(), "coordinated Quit closed both windows after Discard");
    check(!host.app.quitSourceHandle, "quitSourceHandle cleared after Quit finalized");
}

void testWorkspaceAsyncSaveWriterReplacedSyncFailedImportsPendingDirsAndRetries() {
    TempDir tmp;
    const fs::path profile = tmp.path / "async_writer_sync_retry";
    const fs::path docPath = profile / "async_doc.txt";
    const fs::path docPath2 = profile / "async_doc_empty_dirs.txt";
    bool failDocSync = true;
    int fsyncCalls = 0;
    DurableIoOps docOps;
    docOps.fsyncDir = [&](const fs::path& dir, std::string* err) {
        if (dir == profile) {
            ++fsyncCalls;
            if (failDocSync) {
                if (err) *err = "Injected async saveWriter fsyncDir failure";
                return false;
            }
        }
        return core::fsyncDir(dir, err);
    };

    TestWorkspaceApp host{SettingsStore(profile), WindowStateStore(profile),
                          DocumentStore(docOps)};
    auto& doc = *host.app.document;
    auto& set = *host.app.settings;
    fs::path nextPath = docPath;
    doc.savePathChooser = [&nextPath](const window::FileDialogOptions&,
                                      std::function<void(std::optional<fs::path>)> done) {
        done(nextPath);
    };
    std::function<void(DocumentSaveResult)> pendingSaveDone;
    int saveWriterCalls = 0;
    doc.saveWriter = [&](const fs::path& p, std::string content,
                         std::function<void(DocumentSaveResult)> done) {
        ++saveWriterCalls;
        writeBytes(p, content);
        pendingSaveDone = std::move(done);
    };

    // 1. Deferred saveWriter returns ReplacedSyncFailed with explicit pendingSyncDirs = {profile}.
    doc.editor->insert("async writer content");
    check(doc.actions.trigger("file.save"), "start deferred async saveWriter");
    check(doc.saveInFlight, "deferred async saveWriter in flight");
    check(saveWriterCalls == 1, "saveWriter invoked once");
    pendingSaveDone({DocumentSaveStatus::ReplacedSyncFailed, docPath,
                     "async writer dir sync failed", {profile}});

    check(!doc.saveInFlight, "deferred async saveWriter completed");
    check(!doc.isDirty(), "savedText advanced after async ReplacedSyncFailed");
    check(doc.durabilityPending, "durabilityPending set after async ReplacedSyncFailed");
    check(doc.documentStore->hasPendingDurabilitySync(),
          "DocumentStore imported pendingSyncDirs from async saveWriter");
    check(doc.retrySyncButton->visible, "Retry Sync button shown after async ReplacedSyncFailed");

    // Retry Sync while fsyncDir still fails must actually run fsyncDir and keep pending state.
    doc.retrySyncButton->activate(doc.session()->context());
    check(fsyncCalls == 1, "Retry Sync invoked fsyncDir on imported pending directory");
    check(doc.durabilityPending, "durabilityPending stayed true while fsyncDir still fails");
    check(doc.documentStore->hasPendingDurabilitySync(),
          "pending sync directory retained after failed retry");

    // Choosing Save in Close confirmation while fsyncDir fails retries imported pending dirs directly.
    check(!host.app.application.close(doc.handle), "close with failed async sync drains");
    host.loop.run();
    check(doc.closeState == WindowCloseState::Confirming,
          "close still prompted while async saveWriter durability remained pending");
    activateModalButton(*doc.session(), "document/close-save", 860, 580);
    check(fsyncCalls == 2, "Close-Save retried imported pending dir directly via fsyncDir");
    check(saveWriterCalls == 1, "Close-Save on durabilityPending did not re-invoke saveWriter");
    check(doc.isOpen(), "failed Close-Save retry kept Document open");
    check(doc.closeState == WindowCloseState::Open, "failed Close-Save retry returned to Open");
    check(doc.durabilityPending, "failed Close-Save retry kept durabilityPending set");
    check(!doc.noticeError.empty(), "failed Close-Save retry updated noticeError");

    // Clear fsyncDir failure and choose Save directly inside Close confirmation dialog -> closes cleanly.
    failDocSync = false;
    check(!host.app.application.close(doc.handle), "second close after clearing fsync failure");
    host.loop.run();
    check(doc.closeState == WindowCloseState::Confirming,
          "second close prompted before retrying imported pending dirs");
    activateModalButton(*doc.session(), "document/close-save", 860, 580);
    host.loop.run();
    check(fsyncCalls == 3, "Close-Save retried imported pending dir and succeeded");
    check(saveWriterCalls == 1, "durable Close-Save retry did not re-invoke saveWriter");
    check(!doc.durabilityPending, "durable Close-Save retry cleared durabilityPending");
    check(!doc.documentStore->hasPendingDurabilitySync(),
          "durable Close-Save retry cleared DocumentStore pending dirs");
    check(!doc.isOpen(), "Document closed cleanly via Close-Save once sync succeeded");

    // 2. ReplacedSyncFailed with empty pendingSyncDirs falls back to path.parent_path().
    check(set.actions.trigger("window.document"), "reopen Document for empty-dirs fallback check");
    failDocSync = true;
    fsyncCalls = 0;
    nextPath = docPath2;
    doc.editor->insert("fallback parent dir");
    check(doc.actions.trigger("file.save"), "start second deferred async saveWriter");
    pendingSaveDone({DocumentSaveStatus::ReplacedSyncFailed, docPath2,
                     "empty pending dirs fallback", {}});
    check(doc.durabilityPending, "durabilityPending set on empty-dirs ReplacedSyncFailed");
    check(doc.documentStore->hasPendingDurabilitySync(),
          "DocumentStore recorded path.parent_path() when pendingSyncDirs was empty");
    doc.retrySyncButton->activate(doc.session()->context());
    check(fsyncCalls == 1, "Retry Sync invoked fsyncDir on fallback parent directory");
    check(doc.durabilityPending, "fallback parent Retry Sync stayed pending while failing");
    failDocSync = false;
    doc.retrySyncButton->activate(doc.session()->context());
    check(fsyncCalls == 2, "fallback parent Retry Sync ran and succeeded");
    check(!doc.durabilityPending, "fallback parent Retry Sync cleared durabilityPending");

    // 3. Subsequent Durable write from injected saveWriter clears previously imported pending dirs.
    failDocSync = true;
    doc.editor->insert(" stale");
    check(doc.actions.trigger("file.save"), "start third deferred async saveWriter");
    pendingSaveDone({DocumentSaveStatus::ReplacedSyncFailed, docPath2,
                     "sync failed before durable save", {profile}});
    check(doc.durabilityPending, "durabilityPending set before subsequent Durable write");
    check(doc.documentStore->hasPendingDurabilitySync(),
          "DocumentStore holds pending dirs before subsequent Durable write");
    doc.editor->insert(" durable");
    check(doc.actions.trigger("file.save"), "start fourth deferred async saveWriter");
    pendingSaveDone({DocumentSaveStatus::Durable, docPath2, {}, {}});
    check(!doc.durabilityPending, "subsequent Durable write cleared durabilityPending");
    check(!doc.documentStore->hasPendingDurabilitySync(),
          "subsequent Durable write cleared previously imported DocumentStore pending dirs");
    check(!doc.retrySyncButton->visible, "subsequent Durable write hid Retry Sync button");
}

void testWorkspaceGeometrySaveRetriesOnTransientFailure() {
    TempDir tmp;
    const fs::path profile = tmp.path / "geom_retry_once";
    bool failNextWrite = false;
    int writeCalls = 0;
    DurableIoOps winOps;
    winOps.writeAtomic = [&](const fs::path& path, std::string_view bytes,
                             std::string* err, bool syncParent) {
        ++writeCalls;
        if (failNextWrite) {
            failNextWrite = false;
            if (err) *err = "Injected one-shot window-state write failure";
            return false;
        }
        return core::AtomicFile::write(path, bytes, err, syncParent);
    };

    TestWorkspaceApp host{SettingsStore(profile), WindowStateStore(profile, winOps),
                          DocumentStore()};
    auto& doc = *host.app.document;
    auto& set = *host.app.settings;

    check(doc.session()->context().window->requestSize(920, 620), "resize doc to 920x620");
    failNextWrite = true;
    writeCalls = 0;
    doc.authorizeAndClose();
    check(writeCalls == 1, "authorizeAndClose attempted initial doc geometry save");
    check(!host.app.windowState.stateFor("document").has_value(),
          "failed initial doc geometry save left state absent");
    host.loop.run();
    check(writeCalls == 2, "onWindowClosing retried doc geometry save after transient failure");
    check(host.app.windowState.stateFor("document") == SavedWindowState{920, 620, false},
          "retried doc geometry save persisted 920x620");

    check(set.session()->context().window->requestSize(700, 510), "resize settings to 700x510");
    failNextWrite = true;
    writeCalls = 0;
    set.authorizeAndClose();
    check(writeCalls == 1, "authorizeAndClose attempted initial settings geometry save");
    host.loop.run();
    check(writeCalls == 2, "onWindowClosing retried settings geometry save after transient failure");
    check(host.app.windowState.stateFor("settings") == SavedWindowState{700, 510, false},
          "retried settings geometry save persisted 700x510");
}

void testWorkspaceStaleRetiringGeometryDoesNotOverwriteReplacement() {
    TempDir tmp;
    const fs::path profile = tmp.path / "geom_stale_guard";
    bool failNextWrite = false;
    DurableIoOps winOps;
    winOps.writeAtomic = [&](const fs::path& path, std::string_view bytes,
                             std::string* err, bool syncParent) {
        if (failNextWrite) {
            failNextWrite = false;
            if (err) *err = "Injected one-shot window-state write failure";
            return false;
        }
        return core::AtomicFile::write(path, bytes, err, syncParent);
    };

    TestWorkspaceApp host{SettingsStore(profile), WindowStateStore(profile, winOps),
                          DocumentStore()};
    auto& doc = *host.app.document;
    auto& set = *host.app.settings;

    // 1. Document: one-shot write failure -> immediate reopen -> resize -> close -> pump retirements.
    check(doc.session()->context().window->requestSize(910, 610), "resize stale doc to 910x610");
    failNextWrite = true;
    doc.authorizeAndClose();
    check(!host.app.windowState.stateFor("document").has_value(),
          "stale doc initial geometry save failed");
    check(set.actions.trigger("window.document"), "reopen replacement doc before stale retirement");
    check(doc.session()->context().window->requestSize(980, 660),
          "resize replacement doc to 980x660");
    doc.authorizeAndClose();
    check(host.app.windowState.stateFor("document") == SavedWindowState{980, 660, false},
          "replacement doc saved 980x660");
    host.loop.run();
    check(host.app.windowState.stateFor("document") == SavedWindowState{980, 660, false},
          "stale retiring doc did NOT overwrite replacement doc 980x660 bounds");

    // 2. Settings: symmetric one-shot write failure -> immediate reopen -> resize -> close -> pump.
    check(host.app.openDocument(true), "reopen doc to trigger settings reopen");
    check(set.session()->context().window->requestSize(700, 510),
          "resize stale settings to 700x510");
    failNextWrite = true;
    set.authorizeAndClose();
    check(!host.app.windowState.stateFor("settings").has_value(),
          "stale settings initial geometry save failed");
    check(doc.actions.trigger("window.settings"),
          "reopen replacement settings before stale retirement");
    check(set.session()->context().window->requestSize(740, 540),
          "resize replacement settings to 740x540");
    set.authorizeAndClose();
    check(host.app.windowState.stateFor("settings") == SavedWindowState{740, 540, false},
          "replacement settings saved 740x540");
    host.loop.run();
    check(host.app.windowState.stateFor("settings") == SavedWindowState{740, 540, false},
          "stale retiring settings did NOT overwrite replacement settings 740x540 bounds");
}

void testWorkspacePerActionUndoRedoBlocking() {
    TempDir tmp;
    const fs::path profile = tmp.path / "per_action_history_block";
    TestWorkspaceApp host{SettingsStore(profile)};
    auto& doc = *host.app.document;
    doc.editor->insert("one");
    doc.editor->insert("two");
    doc.editor->undo();
    check(doc.editor->text() == "one", "baseline text is one");
    check(doc.editor->canUndo(), "undo available");
    check(doc.editor->canRedo(), "redo available");

    auto* docSess = doc.session();
    auto& ctx = docSess->context();
    auto& root = docSess->root();
    ctx.focus(doc.editor, FocusReason::Programmatic);

    const window::KeyEvent ctrlZ{
        window::Key::Z, 0, true, false, ui_detail::kPrimaryModifier, {}};
    const window::KeyEvent ctrlShiftZ{
        window::Key::Z, 0, true, false,
        static_cast<std::uint8_t>(ui_detail::kPrimaryModifier | window::ModShift), {}};
    const window::KeyEvent ctrlY{
        window::Key::Y, 0, true, false, ui_detail::kPrimaryModifier, {}};
    const window::KeyEvent ctrlShiftY{
        window::Key::Y, 0, true, false,
        static_cast<std::uint8_t>(ui_detail::kPrimaryModifier | window::ModShift), {}};

    // Disable only edit.undo: Ctrl+Z is blocked while Redo still works.
    check(doc.actions.setEnabled("edit.undo", false), "disable edit.undo");
    check(ctx.dispatch(root, ctrlZ), "Ctrl+Z consumed when edit.undo disabled");
    check(doc.editor->text() == "one", "Ctrl+Z did not mutate buffer when edit.undo disabled");
    check(ctx.dispatch(root, ctrlShiftZ), "Ctrl+Shift+Z still works when only edit.undo disabled");
    check(doc.editor->text() == "onetwo", "Ctrl+Shift+Z redid while edit.redo remained enabled");
    check(ctx.dispatch(root, ctrlZ), "Ctrl+Z works again after redo re-synced edit.undo enabled");
    check(doc.editor->text() == "one", "Ctrl+Z undid back to one");

    // Disable only edit.redo: Ctrl+Shift+Z, Ctrl+Y, and Ctrl+Shift+Y are all blocked while Undo works.
    check(doc.actions.setEnabled("edit.redo", false), "disable edit.redo");
    check(ctx.dispatch(root, ctrlShiftZ), "Ctrl+Shift+Z consumed when edit.redo disabled");
    check(ctx.dispatch(root, ctrlY), "Ctrl+Y consumed when edit.redo disabled");
    check(ctx.dispatch(root, ctrlShiftY), "Ctrl+Shift+Y consumed when edit.redo disabled");
    check(doc.editor->text() == "one",
          "redo shortcuts did not mutate buffer when edit.redo disabled");
    check(ctx.dispatch(root, ctrlZ), "Ctrl+Z still works when only edit.redo disabled");
    check(doc.editor->text().empty(), "Ctrl+Z undid to empty while edit.undo remained enabled");

    // Chrome-focused Ctrl+Y routes through edit.redo when enabled and shadows when disabled.
    auto* wrapBtn = dynamic_cast<ToolButton*>(root.find("document/toolbar/view.wordWrap"));
    check(wrapBtn != nullptr, "toolbar button found for chrome Ctrl+Y test");
    ctx.focus(wrapBtn, FocusReason::Keyboard);
    check(ctx.focused() == wrapBtn, "toolbar button received focus");
    check(doc.actions.find("edit.redo")->enabled, "edit.redo enabled after undo");
    check(ctx.dispatch(root, ctrlY), "chrome-focused Ctrl+Y performed redo when enabled");
    check(doc.editor->text() == "one", "chrome-focused Ctrl+Y redid to one");
    check(doc.editor->canRedo(), "second redo step still available");

    check(doc.actions.setEnabled("edit.redo", false),
          "disable edit.redo while toolbar button focused");
    check(ctx.dispatch(root, ctrlY), "chrome-focused Ctrl+Y consumed when edit.redo disabled");
    check(ctx.dispatch(root, ctrlShiftY),
          "chrome-focused Ctrl+Shift+Y consumed when edit.redo disabled");
    check(doc.editor->text() == "one",
          "chrome-focused Ctrl+Y did not mutate buffer when edit.redo disabled");
    check(doc.actions.setEnabled("edit.redo", true), "re-enable edit.redo");
    check(ctx.dispatch(root, ctrlY), "re-enabled chrome-focused Ctrl+Y performed redo");
    check(doc.editor->text() == "onetwo", "re-enabled chrome-focused Ctrl+Y redid to onetwo");
}

void testWorkspaceEditDuringDurabilityRetryAbortsCloseAndQuit() {
    TempDir tmp;
    const fs::path profile = tmp.path / "durability_retry_edit";
    const fs::path docPath = profile / "doc.txt";
    bool failSync = true;
    std::function<void()> onSyncSuccess;
    DurableIoOps docOps;
    docOps.fsyncDir = [&](const fs::path& dir, std::string* err) {
        if (failSync && dir == profile) {
            if (err) *err = "Injected initial fsyncDir failure";
            return false;
        }
        if (onSyncSuccess) {
            auto cb = std::exchange(onSyncSuccess, {});
            cb();
        }
        return core::fsyncDir(dir, err);
    };

    TestWorkspaceApp host{SettingsStore(profile), WindowStateStore(profile),
                          DocumentStore(docOps)};
    auto& doc = *host.app.document;
    auto& set = *host.app.settings;
    doc.savePathChooser = [docPath](const window::FileDialogOptions&,
                                    std::function<void(std::optional<fs::path>)> done) {
        done(docPath);
    };

    // 1. Single-window Close -> Save retries durability; setText inside fsyncDir aborts close.
    doc.editor->insert("baseline");
    check(doc.actions.trigger("file.save"), "initial save with failing fsyncDir");
    check(!doc.isDirty(), "document clean after atomic replace");
    check(doc.durabilityPending, "durabilityPending set before close retry");

    failSync = false;
    onSyncSuccess = [&] { doc.editor->setText("newer edit"); };
    check(!host.app.application.close(doc.handle), "close with pending durability drains");
    host.loop.run();
    check(doc.closeState == WindowCloseState::Confirming, "close opened confirm dialog");
    activateModalButton(*doc.session(), "document/close-save", 860, 580);
    host.loop.run();
    check(doc.isOpen(), "edit during durability retry aborted Close");
    check(doc.closeState == WindowCloseState::Open, "Document returned to Open");
    check(!doc.durabilityPending, "directory sync itself completed");
    check(doc.editor->text() == "newer edit", "newer edit preserved after retry abort");
    check(doc.isDirty(), "newer edit remained dirty");
    check(!doc.editor->readOnly, "Document remained writable after retry abort");
    check(doc.noticeBar->visible, "inline notice shown for edit during durability retry");

    // 2. Coordinated Quit -> Save retries durability; direct value edit inside fsyncDir aborts Quit.
    failSync = true;
    check(doc.actions.trigger("file.save"), "save newer edit with failing fsyncDir");
    check(!doc.isDirty() && doc.durabilityPending, "clean with durabilityPending before Quit");
    failSync = false;
    onSyncSuccess = [&] { doc.editor->value = "direct quit edit"; };
    host.app.requestQuit();
    host.loop.run();
    check(doc.closeState == WindowCloseState::Confirming, "Quit opened confirm dialog");
    activateModalButton(*doc.session(), "document/close-save", 860, 580);
    host.loop.run();
    check(!host.app.quitInProgress, "direct edit during durability retry aborted Quit");
    check(doc.isOpen() && set.isOpen(), "both windows remained open after Quit retry abort");
    check(doc.editor->text() == "direct quit edit", "direct edit preserved after Quit retry abort");
    check(doc.isDirty(), "direct edit remained dirty after Quit retry abort");
}

void testWorkspaceUnmodifiedUtf8RoundTripPreservesExactBytes() {
    TempDir tmp;
    const fs::path profile = tmp.path / "utf8_exact_roundtrip";
    const fs::path rawPath = profile / "special_breaks.txt";
    const fs::path copyPath = profile / "special_breaks_copy.txt";
    const std::string exactBytes = "A\xE2\x80\xA8" "B\rC";
    writeBytes(rawPath, exactBytes);

    TestWorkspaceApp host{SettingsStore(profile)};
    auto& doc = *host.app.document;

    check(doc.openDocumentPath(rawPath).ok(), "open UTF-8 file with U+2028 and standalone CR");
    check(!doc.isDirty(), "unmodified U+2028 + CR file is clean");
    check(doc.editor->text() == "A\nB\nC", "editor shows normalized lines");

    check(doc.actions.trigger("file.save"), "immediately save unmodified special-break file");
    check(!doc.isDirty(), "file remains clean after unmodified save");
    check(readBytes(rawPath) == exactBytes, "immediate save preserved exact raw bytes");

    check(doc.actions.trigger("file.save"), "second immediate save without edits");
    check(readBytes(rawPath) == exactBytes, "second unmodified save stayed byte-identical");

    doc.savePathChooser = [copyPath](const window::FileDialogOptions&,
                                     std::function<void(std::optional<fs::path>)> done) {
        done(copyPath);
    };
    check(doc.actions.trigger("file.saveAs"), "Save As unmodified file");
    check(readBytes(copyPath) == exactBytes, "unmodified Save As preserved exact raw bytes");

    doc.editor->insert("D");
    check(doc.isDirty(), "editing marks document dirty");
    check(doc.actions.trigger("file.save"), "save edited document");
    check(readBytes(copyPath) == "A\nB\nCD", "edited document serialized updated content");
    check(doc.actions.trigger("file.save"), "second save of edited document");
    check(readBytes(copyPath) == "A\nB\nCD", "subsequent unmodified save preserved written bytes");
}

void testWorkspaceHeadlessAuditInProcess() {
    WorkspaceApp auditApp(SettingsStore::inMemory());
    auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    check(bool(font), "load font for workspace audit");
    check(auditApp.setFont(std::move(*font)), "set font for workspace audit");
    check(auditApp.openBoth(true), "open both audit windows");
    gfx::DrawList docFrame;
    gfx::DrawList setFrame;
    renderDocWindow(*auditApp.document, docFrame);
    renderSettingsWindow(*auditApp.settings, setFrame);
    auto* docSess = auditApp.document->session();
    auto* setSess = auditApp.settings->session();
    const auto docReport = agent::runAudits(docSess->root(), docSess->context(), docFrame);
    const auto setReport = agent::runAudits(setSess->root(), setSess->context(), setFrame);
    check(docReport.passed && docReport.violations.empty(), "document window passed audits");
    check(setReport.passed && setReport.violations.empty(), "settings window passed audits");
    check(auditApp.verifyAuditActions(), "audit workflow actions passed");
    check(auditApp.verifyAuditCloseVetoAndReopen(), "audit workflow close veto and reopen passed");
    check(auditApp.verifyAuditLiveSyncAndQuit(), "audit workflow live sync and quit passed");
}

fs::path envSettingsBinary() {
#ifdef _WIN32
    char* raw = nullptr;
    std::size_t len = 0;
    if (_dupenv_s(&raw, &len, "NUSKI_SETTINGS_BIN") != 0 || !raw) return {};
    struct FreeDeleter {
        void operator()(char* p) const noexcept { std::free(p); }
    };
    std::unique_ptr<char, FreeDeleter> guard(raw);
    return (raw[0] != '\0') ? fs::path(raw) : fs::path{};
#else
    const char* env = std::getenv("NUSKI_SETTINGS_BIN");
    return (env && env[0] != '\0') ? fs::path(env) : fs::path{};
#endif
}

fs::path resolveSettingsBinary(int argc, char** argv) {
    if (argc >= 2 && argv[1] && argv[1][0] != '\0') return fs::path(argv[1]);
    if (auto envBin = envSettingsBinary(); !envBin.empty()) return envBin;
    if (argc >= 1 && argv[0]) {
        const fs::path dir = fs::path(argv[0]).parent_path();
#ifdef _WIN32
        const fs::path sibling = dir / "nuski_settings.exe";
#else
        const fs::path sibling = dir / "nuski_settings";
#endif
        if (fs::exists(sibling)) return sibling;
    }
    return {};
}

} // namespace

int main(int argc, char** argv) {
    testFirstLaunchAndNestedAncestorSyncs();
    testApplyAndReopenPersistence();
    testLivePreviewAndCancel();
    testDiscardNeverPersistsDraft();
    testRepeatedCloseAndEscapeFocusRestore();
    testPreRenameFailureAndRetry();
    testPostRenameDirSyncFailureInjected();
    testPostRenameDirSyncFailurePosixChmod();
    testConsecutiveSavesPreservePendingDirSyncs();
    testEnsureDirectoryChainPartialCreationSyncsAncestors();
    testInterruptedAtomicFile();
    testV0MigrationAndUnknownKeys();
    testV1UnknownKeysAndCompactFallback();
    testSizeExceededRefusal();
    testUnsupportedVersionAndLossyDoubleReadOnly();
    testMalformedDuplicateAndOversizedReadOnly();
    testInaccessiblePathsFifoAndSymlinkLock();
    testSymlinkLeafVsSymlinkParent();
    testResetWithNonClobberingBackups();
    testResetExclusiveBackupConcurrentCollision();
    testResetPreservesBackupPathOnPostBackupFailure();
    testCopyExclusiveBackupFallback();
    testConflictReloadPreservesPendingDirSync();
    testUiPostBackupResetSyncFailure();
    testUiFailedApplyOnUnchangedDraft();
    testCombinedAncestorSyncAndWriteFailure();
    testRetryDurabilitySyncPreservesReadOnlyLoadError();
    testUiResetFailureVisibilityAndRecovery();
    testConflictExternalChangeAndOverwrite();
    testUiConflictDialogAndLockBusy();
    testWindowStateRoundTripAndSiblingMerge();
    testWindowStateUnknownKeysAndCompactFallback();
    testWindowStateSizeExceededRefusal();
    testWindowStateReadOnlyProtection();
    testWindowStateMalformedAndInaccessible();
    testWindowStateSymlinkLeafVsParent();
    testWindowStateLockBusyAndDurabilityPendingSync();
    testClampLogicalWindowSizeEdgeCases();
    testSeedWindowConfigCapAndFallback();
    testDelayedScaleAndWorkAreaRefitDirect();
    testDelayedScaleAndWorkAreaSessionGuard();
    testStartupRefitWaylandWorkAreaRejectedMaxAndUserResize();
    testFitAndShowWindowRequestSizeFalseFallback();
    testSettingsAppMaximizedCloseAndReopenRestoresNormalBounds();
    testAcceptedMaximizePreservesSeedTruncatedNormalBounds();
    testFloatingUnchangedClosePreservesSeedTruncatedNormalBounds();
    testTiledStartupPreservesSeedTruncatedNormalBounds();
    testStartupRefitEventLoopWakeTimerRestoresWorkArea();
    testStartupRefitGuardLifetimeExpiry();
    testStartupRefitWorkAreaExpansionThenDelayed2xScaleRender();
    testStartupRefitIndependentPhysicalOversizeShrink();
    testPostExpiryResizeClearsSeedTruncatedNormalBounds();
    testDocumentStoreUtf8CapsAndSymlinks();
    testDocumentDurabilityRetryAndFailedOpenIntegrity();
    testWorkspaceFiveRouteActionsAndShadowing();
    testWorkspaceQueuedEditAndImeCommitCloseDrainGuard();
    testWorkspaceEditDuringAsyncSaveAndFailedSaveRecovery();
    testWorkspaceIndependentSurvivalReopenBothOrdersAndBounds();
    testWorkspaceCoordinatedQuitAndReopenAfterDiscard();
    testWorkspaceNewAndOpenDirtyConfirmAndEditDuringChooser();
    testWorkspaceQuitDiscardFreezeAndRevisionProtection();
    testWorkspaceNativeImeReplacementRangeCloseAndQuitVeto();
    testWorkspaceImmediateReopenGenerationGuard();
    testWorkspaceFocusedEditorCtrlZBlockedDuringAsyncChooserAndSave();
    testWorkspaceFsyncDirFailureAbortsSaveAndQuit();
    testWorkspaceEditDuringDeferredSaveAsChooserAbortsQuit();
    testWorkspaceDiscardedDurabilityDoesNotResurfaceOnReopen();
    testWorkspaceLineEndingCrLfPreservedOnOpenAndSave();
    testWorkspaceCleanWindowsFrozenDuringCoordinatedQuit();
    testWorkspacePendingDurabilityBlocksSecondCloseAndQuit();
    testWorkspaceDeferredAsyncSaveAsChooserDuringQuit();
    testWorkspaceDirectValueMutationGuardedAcrossQuitSaveAndOpen();
    testWorkspaceDrainingCloseBlocksCtrlHistoryWhileDrainingText();
    testWorkspaceCoordinatedQuitSurfacesHiddenDirtyWindow();
    testWorkspaceAsyncSaveWriterReplacedSyncFailedImportsPendingDirsAndRetries();
    testWorkspaceGeometrySaveRetriesOnTransientFailure();
    testWorkspaceStaleRetiringGeometryDoesNotOverwriteReplacement();
    testWorkspacePerActionUndoRedoBlocking();
    testWorkspaceEditDuringDurabilityRetryAbortsCloseAndQuit();
    testWorkspaceUnmodifiedUtf8RoundTripPreservesExactBytes();
    testWorkspaceHeadlessAuditInProcess();
    testCliIsolation(resolveSettingsBinary(argc, argv));
    return 0;
}
