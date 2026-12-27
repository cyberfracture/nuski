// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "durable_write.h"
#include "settings_app.h"
#include "settings_store.h"

#include <nuski/agent/audits.h>
#include <nuski/core/file_lock.h>
#include <nuski/core/fs.h>
#include <nuski/core/json.h>
#include <nuski/core/process.h>
#include <nuski/gfx/font.h>
#include <nuski/ui/overlays.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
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

    checkInvalidCliArgs(settingsBin, {"--unknown-flag"});
    checkInvalidCliArgs(settingsBin, {"--profile-dir", "relative/profile/dir"});
    checkInvalidCliArgs(settingsBin, {"--profile-dir"});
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
    testCliIsolation(resolveSettingsBinary(argc, argv));
    return 0;
}
