// CameraUnlock.ini on the canonical format: the committed file is the table's
// fresh render, a first launch creates exactly those bytes, the tracking mode
// cycle changes the lines of its own rows and no other byte, and a row holding
// default takes Defaults.ini's value.
//
// config_test --render-config <path> writes the rendered file to <path>
// instead (pixi run render-config).

#include "core/config.h"

#include <cameraunlock/ads/aim_mode.h>
#include <cameraunlock/config/canonical_ini.h>

#include <windows.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace cfg = cameraunlock::config;

using NMSHT::Config;

namespace {

int g_failures = 0;

void Check(bool condition, const std::string& message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message.c_str());
        ++g_failures;
    }
}

std::string ReadBytes(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + path.string());
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void WriteBytes(const fs::path& path, const std::string& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!out) throw std::runtime_error("cannot write " + path.string());
}

std::string Replace(std::string text, const std::string& from, const std::string& to) {
    const std::size_t at = text.find(from);
    if (at == std::string::npos) throw std::logic_error("'" + from + "' is not in the text");
    return text.replace(at, from.size(), to);
}

std::string Rendered() {
    cfg::RenderHeader header;
    header.display_name = NMSHT::kGameDisplayName;
    return cfg::RenderCanonicalFresh(NMSHT::ConfigTable(), header);
}

cfg::ConfigOwnerOptions<Config> Options(const fs::path& folder, const fs::path& defaults) {
    return NMSHT::ConfigOwnerOptions(folder, cfg::DefaultsFile::At(defaults.wstring()));
}

std::vector<std::string> Lines(const std::string& bytes) {
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (start < bytes.size()) {
        const std::size_t end = bytes.find("\r\n", start);
        if (end == std::string::npos) throw std::logic_error("a rendered line does not end in CRLF");
        lines.push_back(bytes.substr(start, end - start));
        start = end + 2;
    }
    return lines;
}

// The lines that differ between two files with the same number of lines.
std::vector<std::string> ChangedLines(const std::string& before, const std::string& after) {
    const std::vector<std::string> a = Lines(before);
    const std::vector<std::string> b = Lines(after);
    if (a.size() != b.size()) throw std::logic_error("a save added or removed a line");
    std::vector<std::string> changed;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i] != b[i]) changed.push_back(a[i] + " -> " + b[i]);
    }
    return changed;
}

fs::path TempDir() {
    wchar_t temp[MAX_PATH + 1];
    if (GetTempPathW(MAX_PATH + 1, temp) == 0) throw std::runtime_error("GetTempPathW failed");
    const fs::path dir = fs::path(temp) / ("nms-config-tests-" + std::to_string(GetCurrentProcessId()));
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

void RenderMatchesCommittedFile() {
    const std::string committed = ReadBytes(fs::path(NMS_SOURCE_DIR) / "HeadTracking.ini");
    Check(committed == Rendered(),
          "HeadTracking.ini, the committed CameraUnlock.ini, is not the table's fresh render; run pixi run render-config");
    const cfg::CanonicalIni doc = cfg::ParseCanonicalIni(committed);
    Check(doc.IsReadable() && doc.diagnostics.empty(), "the committed file reads without a diagnostic");
    Config read = NMSHT::ConfigTable().defaults();
    Check(cfg::ApplyCanonical(doc, NMSHT::ConfigTable(), read).diagnostics.empty(),
          "the committed file applies without a diagnostic");
}

void DefaultsAreTheFleetDefaults() {
    using cameraunlock::input::KeyModifiers;
    const Config defaults = NMSHT::ConfigTable().defaults();
    Check(defaults.toggleKey == "End, Ctrl+Shift+Y", "ToggleKey defaults to End, Ctrl+Shift+Y");
    Check(defaults.cycleTrackingModeKey == "PageUp, Ctrl+Shift+G",
          "CycleTrackingModeKey defaults to PageUp, Ctrl+Shift+G");
    Check(defaults.enableOnStartup, "head tracking is on at startup by default");
    Check(NMSHT::StartupTrackingMode(defaults) == cameraunlock::TrackingMode::RotationAndPosition,
          "the default tracking mode is rotation and position");
    const auto toggle = NMSHT::KeyBindings(defaults.toggleKey);
    Check(toggle.size() == 2 && toggle[0].vk == VK_END && toggle[0].modifiers == KeyModifiers::kNone &&
              toggle[1].vk == 'Y' && toggle[1].modifiers == (KeyModifiers::kCtrl | KeyModifiers::kShift),
          "ToggleKey registers End and Ctrl+Shift+Y");
    const auto cycle = NMSHT::KeyBindings(defaults.cycleTrackingModeKey);
    Check(cycle.size() == 2 && cycle[0].vk == VK_PRIOR && cycle[0].modifiers == KeyModifiers::kNone &&
              cycle[1].vk == 'G' && cycle[1].modifiers == (KeyModifiers::kCtrl | KeyModifiers::kShift),
          "CycleTrackingModeKey registers PageUp and Ctrl+Shift+G");
    const auto freeze = NMSHT::KeyBindings(defaults.sweepFreezeKey);
    Check(freeze.size() == 1 && freeze[0].vk == 'J' &&
              freeze[0].modifiers == (KeyModifiers::kCtrl | KeyModifiers::kShift),
          "SweepFreezeKey registers Ctrl+Shift+J");
    Check(!defaults.trueFreeLook && !defaults.freeLookMarker && !defaults.stockSights,
          "TrueFreeLook, FreeLookMarker and StockSights default to false: sights locked");
    const auto freeLook = NMSHT::KeyBindings(defaults.trueFreeLookKey);
    Check(freeLook.size() == 2 && freeLook[0].vk == VK_INSERT && freeLook[0].modifiers == KeyModifiers::kNone &&
              freeLook[1].vk == 'U' && freeLook[1].modifiers == (KeyModifiers::kCtrl | KeyModifiers::kShift),
          "TrueFreeLookKey registers Insert and Ctrl+Shift+U");
    Check(defaults.aimTransformCallers.empty() && defaults.aimCopyCallers.empty() &&
              defaults.trackedTransformCallers.empty() && defaults.sceneSampleRva.empty(),
          "the [Debug] address lists default to the build's own");
}

void TheModeCycleSavesOnlyItsRows(const fs::path& dir) {
    const fs::path folder = dir / "saves";
    fs::create_directories(folder);
    const fs::path defaults = dir / "saves-global" / "Defaults.ini";
    const fs::path path = folder / "CameraUnlock.ini";
    cfg::ConfigOwner<Config> owner(Options(folder, defaults));
    const auto created = owner.Load();
    Check(created.status == cfg::ConfigLoadStatus::Created,
          std::string("a first launch creates the file, not ") + cfg::ConfigLoadStatusName(created.status) + ": " +
              created.reason);
    const std::string fresh = ReadBytes(path);
    Check(fresh == Rendered(), "a first launch writes the committed file's bytes");
    Check(!fs::exists(folder / "HeadTracking.ini"), "a first launch writes no legacy file");
    const std::string defaultsBytes = ReadBytes(defaults);

    const auto save = [&owner](cameraunlock::TrackingMode mode) {
        const auto channels = cameraunlock::EncodeTrackingMode(mode);
        return owner.Save([channels](Config& c) {
            c.rotationEnabled = channels.rotation_enabled;
            c.positionEnabled = channels.position_enabled;
        });
    };

    const cfg::ConfigSaveResult rotationSaved = save(cameraunlock::TrackingMode::RotationOnly);
    Check(rotationSaved.status == cfg::ConfigSaveStatus::Saved, "rotation only saves");
    Check(!rotationSaved.log.empty(), "the first mode save logs that the pair no longer follows Defaults.ini");
    const std::string rotationOnly = ReadBytes(path);
    const auto first = ChangedLines(fresh, rotationOnly);
    Check(first.size() == 2 && first[0] == "RotationEnabled=default -> RotationEnabled=true" &&
              first[1] == "PositionEnabled=default -> PositionEnabled=false",
          "saving rotation only writes both tracking mode rows over default and changes no other byte");

    Check(save(cameraunlock::TrackingMode::PositionOnly).status == cfg::ConfigSaveStatus::Saved,
          "position only saves");
    const auto second = ChangedLines(rotationOnly, ReadBytes(path));
    Check(second.size() == 2 && second[0] == "RotationEnabled=true -> RotationEnabled=false" &&
              second[1] == "PositionEnabled=false -> PositionEnabled=true",
          "saving position only changes the two mode lines and no other byte");
    Check(ReadBytes(defaults) == defaultsBytes, "no save changes Defaults.ini");

    bool refused = false;
    try {
        owner.Save([](Config& c) { c.enableOnStartup = false; });
    } catch (const std::logic_error&) {
        refused = true;
    }
    Check(refused, "EnableOnStartup is not Writable, so the toggle key never saves it");

    Check(owner.Reload().status == cfg::ConfigReloadStatus::Unchanged, "a reload after a save finds nothing new");

    cfg::ConfigOwner<Config> relaunch(Options(folder, defaults));
    const auto again = relaunch.Load();
    Check(again.status == cfg::ConfigLoadStatus::Canonical, "the next launch reads the saved file as canonical");
    Check(NMSHT::StartupTrackingMode(again.config) == cameraunlock::TrackingMode::PositionOnly,
          "the saved tracking mode comes back");
    Check(again.config.enableOnStartup, "EnableOnStartup stays as the file had it");
}

// Each press of the aim mode key saves the three values in one save, changes no other
// byte, and the next launch comes back in the mode last chosen.
void TheAimModeCycleSavesOnlyItsRows(const fs::path& dir) {
    namespace ads = cameraunlock::ads;
    const fs::path folder = dir / "aimmode";
    fs::create_directories(folder);
    const fs::path defaults = dir / "aimmode-global" / "Defaults.ini";
    const fs::path path = folder / "CameraUnlock.ini";
    cfg::ConfigOwner<Config> owner(Options(folder, defaults));
    const auto created = owner.Load();
    Check(created.status == cfg::ConfigLoadStatus::Created, "a first launch creates the file");
    const auto modeOf = [](const Config& c) {
        return ads::DecodeAimMode(c.trueFreeLook, c.freeLookMarker, c.stockSights);
    };
    Check(modeOf(created.config) == ads::AimMode::SightsLocked, "a first launch is in sights locked");

    const auto press = [&](ads::AimMode from) {
        const ads::AimMode next = ads::NextAimMode(from);
        const auto settings = ads::EncodeAimMode(next);
        const std::string before = ReadBytes(path);
        const auto saved = owner.Save([settings](Config& c) {
            c.trueFreeLook = settings.trueFreeLook;
            c.freeLookMarker = settings.freeLookMarker;
            c.stockSights = settings.stockSights;
        });
        Check(saved.status == cfg::ConfigSaveStatus::Saved, std::string(ads::AimModeLabel(next)) + " saves");
        Check(modeOf(cfg::ConfigOwner<Config>(Options(folder, defaults)).Load().config) == next,
              std::string("a restart comes back in ") + ads::AimModeLabel(next));
        return ChangedLines(before, ReadBytes(path));
    };

    const auto first = press(ads::AimMode::SightsLocked);
    Check(first.size() == 3 && first[0] == "TrueFreeLook=default -> TrueFreeLook=true" &&
              first[1] == "FreeLookMarker=default -> FreeLookMarker=true" &&
              first[2] == "StockSights=default -> StockSights=false",
          "the first press writes the three aim mode rows over default, free look with a marker, and changes no other byte");
    const auto second = press(ads::AimMode::FreeLookMarker);
    Check(second.size() == 1 && second[0] == "FreeLookMarker=true -> FreeLookMarker=false",
          "the second press is true free look: only the marker line changes");
    const auto third = press(ads::AimMode::TrueFreeLook);
    Check(third.size() == 2 && third[0] == "TrueFreeLook=true -> TrueFreeLook=false" &&
              third[1] == "StockSights=false -> StockSights=true",
          "the third press is stock sights: free look goes off and stock sights on");
    const auto fourth = press(ads::AimMode::StockSights);
    Check(fourth.size() == 1 && fourth[0] == "StockSights=true -> StockSights=false",
          "the fourth press is back in sights locked");
}

// A file from before the marker existed holds TrueFreeLook alone and stays in
// true free look. The marker bit alone is sights locked. StockSights is stock
// sights whatever the other two hold.
void TheAimModeSettingsDecode(const fs::path& dir) {
    namespace ads = cameraunlock::ads;
    const auto load = [&dir](const char* name, std::initializer_list<const char*> keys) {
        const fs::path folder = dir / name;
        fs::create_directories(folder);
        std::string text = Rendered();
        for (const char* key : keys) {
            const std::string from = std::string(key) + "=default";
            const auto at = text.find(from);
            Check(at != std::string::npos, "the committed file holds " + from);
            text.replace(at, from.size(), std::string(key) + "=true");
        }
        WriteBytes(folder / "CameraUnlock.ini", text);
        const auto loaded =
            cfg::ConfigOwner<Config>(Options(folder, dir / (std::string(name) + "-global") / "Defaults.ini")).Load();
        Check(loaded.status == cfg::ConfigLoadStatus::Canonical, std::string(name) + " loads as canonical");
        return ads::DecodeAimMode(loaded.config.trueFreeLook, loaded.config.freeLookMarker,
                                  loaded.config.stockSights);
    };
    Check(load("aim-freelook-only", {"TrueFreeLook"}) == ads::AimMode::TrueFreeLook,
          "TrueFreeLook alone is true free look");
    Check(load("aim-marker-only", {"FreeLookMarker"}) == ads::AimMode::SightsLocked,
          "FreeLookMarker alone is sights locked");
    Check(load("aim-stock-only", {"StockSights"}) == ads::AimMode::StockSights, "StockSights alone is stock sights");
    Check(load("aim-stock-all", {"TrueFreeLook", "FreeLookMarker", "StockSights"}) == ads::AimMode::StockSights,
          "StockSights wins over the other two");
}

// The retired ADS cycle's keys, in a legacy file or in CameraUnlock.ini, load
// without an error and never turn free look on: `tracked` was not free look.
void TheRetiredAdsModeIsIgnored(const fs::path& dir) {
    const fs::path legacyFolder = dir / "ads-legacy";
    fs::create_directories(legacyFolder);
    WriteBytes(legacyFolder / "HeadTracking.ini", "[ADS]\r\nMode=tracked\r\n[Hotkeys]\r\nAdsModeKey=0x2D\r\n");
    const auto imported = cfg::ConfigOwner<Config>(Options(legacyFolder, dir / "ads-global" / "Defaults.ini")).Load();
    Check(imported.status == cfg::ConfigLoadStatus::Migrated,
          std::string("a legacy file carrying [ADS] Mode migrates, not ") + cfg::ConfigLoadStatusName(imported.status) +
              ": " + imported.reason);
    Check(!imported.config.trueFreeLook && !imported.config.freeLookMarker && !imported.config.stockSights,
          "a legacy [ADS] Mode=tracked leaves all three aim mode values off");
    Check(imported.config.trueFreeLookKey == "Insert, Ctrl+Shift+U", "and the free-look key at its default");

    const fs::path canonicalFolder = dir / "ads-canonical";
    fs::create_directories(canonicalFolder);
    WriteBytes(canonicalFolder / "CameraUnlock.ini", Rendered() + "\r\n[ADS]\r\nads_mode=tracked\r\n");
    const auto loaded =
        cfg::ConfigOwner<Config>(Options(canonicalFolder, dir / "ads-global" / "Defaults.ini")).Load();
    Check(loaded.status == cfg::ConfigLoadStatus::Canonical,
          std::string("CameraUnlock.ini carrying ads_mode still loads as canonical, not ") +
              cfg::ConfigLoadStatusName(loaded.status) + ": " + loaded.reason);
    Check(!loaded.config.trueFreeLook && !loaded.config.freeLookMarker && !loaded.config.stockSights,
          "an ads_mode line leaves all three aim mode values off");
}

void AnEditIsPickedUpMidSession(const fs::path& dir) {
    const fs::path folder = dir / "edited";
    fs::create_directories(folder);
    const fs::path path = folder / "CameraUnlock.ini";
    cfg::ConfigOwner<Config> owner(Options(folder, dir / "edited-global" / "Defaults.ini"));
    Check(owner.Load().status == cfg::ConfigLoadStatus::Created, "a first launch creates the file");
    std::string edited = ReadBytes(path);
    const std::string from = "; AimCopyCallers=\r\n";
    const std::size_t at = edited.find(from);
    Check(at != std::string::npos, "an unset caller list is written as a comment");
    if (at == std::string::npos) return;
    edited.replace(at, from.size(), "AimCopyCallers=0x1A2B, 0x3C4D\r\n");
    Sleep(20);
    WriteBytes(path, edited);
    Check(owner.FileChanged(), "the owner sees the edit");
    const auto reloaded = owner.Reload();
    Check(reloaded.status == cfg::ConfigReloadStatus::Applied && reloaded.config &&
              reloaded.config->aimCopyCallers == std::vector<std::uint32_t>{0x1A2B, 0x3C4D},
          "a reload reads the edited caller list");
}

// A fresh file holds default on every global row, so a Defaults.ini the player
// edited reaches the game, and a value the game's own file holds wins over it.
void DefaultRowsFollowDefaultsIni(const fs::path& dir) {
    const fs::path folder = dir / "follows";
    const fs::path defaults = dir / "follows-global" / "Defaults.ini";
    fs::create_directories(folder);
    fs::create_directories(defaults.parent_path());
    WriteBytes(folder / "CameraUnlock.ini", Rendered());
    WriteBytes(defaults,
               "[CameraUnlock]\r\nConfigFormat=1\r\n\r\n[Network]\r\nUdpPort=5252\r\n\r\n[General]\r\n"
               "EnableOnStartup=false\r\n\r\n[Hotkeys]\r\nToggleKey=F8\r\n");
    const auto loaded = cfg::ConfigOwner<Config>(Options(folder, defaults)).Load();
    Check(loaded.status == cfg::ConfigLoadStatus::Canonical, "the committed file loads as canonical");
    Check(loaded.config.udpPort == 5252 && !loaded.config.enableOnStartup && loaded.config.toggleKey == "F8",
          "rows holding default take Defaults.ini's values");
    Check(loaded.config.cycleTrackingModeKey == "PageUp, Ctrl+Shift+G",
          "a row Defaults.ini leaves out takes the built-in value");

    WriteBytes(folder / "CameraUnlock.ini", Replace(Rendered(), "UdpPort=default\r\n", "UdpPort=4242\r\n"));
    Check(cfg::ConfigOwner<Config>(Options(folder, defaults)).Load().config.udpPort == 4242,
          "a value written in CameraUnlock.ini wins over Defaults.ini");
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--render-config") {
        WriteBytes(argv[2], Rendered());
        return 0;
    }
    if (argc != 1) {
        std::fprintf(stderr, "usage: config_test [--render-config <path>]\n");
        return 2;
    }

    const fs::path dir = TempDir();
    RenderMatchesCommittedFile();
    DefaultsAreTheFleetDefaults();
    TheModeCycleSavesOnlyItsRows(dir);
    TheAimModeCycleSavesOnlyItsRows(dir);
    TheAimModeSettingsDecode(dir);
    TheRetiredAdsModeIsIgnored(dir);
    AnEditIsPickedUpMidSession(dir);
    DefaultRowsFollowDefaultsIni(dir);
    fs::remove_all(dir);

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::puts("Config tests passed");
    return 0;
}
