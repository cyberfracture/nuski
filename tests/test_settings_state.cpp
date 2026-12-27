// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "../examples/settings/durable_write.h"
#include "../examples/settings/settings_app.h"
#include "../examples/settings/settings_store.h"
#include "../examples/settings/window_state.h"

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
    testCliIsolation(resolveSettingsBinary(argc, argv));
    return 0;
}
