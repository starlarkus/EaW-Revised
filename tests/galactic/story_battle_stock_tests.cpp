#include "../support/env.hpp"
#include "../support/result.hpp"
#include "../support/temp_dir.hpp"
#include "galactic_support.hpp"
#include "eawr/campaign/live_conflict.hpp"
#include "eawr/campaign/live_setup.hpp"
#include "eawr/campaign/setup.hpp"
#include "eawr/campaign/space_entry.hpp"
#include "eawr/data/galactic/galactic_data.hpp"
#include "eawr/data/xml.hpp"
#include "eawr/platform/sim_workers.hpp"
#include "eawr/units/unit_tables_galactic.hpp"
#include "eawr/vfs/vfs.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

// WST-45/50/51/55 on the installed FoC story campaign: a LINK_TACTICAL to a space mission queues a story battle, the battle
// runs the mission's plot and Lua script, and its end hands the plot's flags back and closes the battle-end screen for the
// galactic plots. The test overlays the campaign's main plot with a few events of its own and starts Tyber Zann at Yavin
// (both read from the installed data at run time and rewritten in a temporary folder), so no movement has to be driven.
namespace {
namespace st = eawr::sim::galactic::story;
namespace cp = eawr::campaign;
namespace gc = eawr::sim::galactic;
namespace tt = eawr::sim::tactical;
using eawr::testing::must;
using galactic_test::expect;

constexpr std::string_view campaign_name = "Full_Story_Campaign_Underworld";
constexpr std::string_view plot_name = "Story_Campaign_Underworld.xml";
constexpr std::string_view mission_plot = "Story_Plots_Underworld_M02_SPACE.xml";

std::vector<eawr::vfs::MountSpec> base_mounts() {
    const auto root = eawr::testing::game_root();
    if (!root) throw std::runtime_error("the story battle test needs EAWR_EAW_GAME_ROOT");
    std::vector<eawr::vfs::MountSpec> mounts;
    for (const auto& [id, folder] : {std::pair{"expansion", "corruption"}, std::pair{"base", "GameData"}})
        mounts.push_back(must(eawr::vfs::resolve_manifest_mount(id, std::filesystem::path(*root) / folder / "Data")).mount);
    return mounts;
}

struct Installed {
    std::shared_ptr<const eawr::vfs::Vfs> files;
    eawr::data::LoadResult loaded;
    eawr::data::galactic::GalacticData data;
    eawr::units::GalacticTypeTable types;
    cp::CampaignSetupOptions options;
    explicit Installed(const std::vector<eawr::vfs::MountSpec>& mounts)
        : files(std::make_shared<const eawr::vfs::Vfs>(must(eawr::vfs::Vfs::mount(mounts)))),
          loaded(must(eawr::data::load_catalog(*files, eawr::data::Profile::foc))),
          data(must(eawr::data::galactic::load_galactic_data(*files, loaded.catalog))),
          types(eawr::units::galactic_type_table(loaded.catalog)) {
        const auto* source = data.campaign(campaign_name);
        if (!source) throw std::runtime_error("installed story campaign missing");
        options.seed = 42;
        for (const auto& faction : data.factions) {
            const auto id = static_cast<gc::PlayerId>(options.players.size() + 1);
            const bool local = faction.name == source->starting_active_player;
            options.players.push_back({{id, id, 0}, faction.name, true});
            options.seats.push_back({gc::SeatId{id}, id, local ? gc::SeatKind::human : gc::SeatKind::ai, id - 1, true, local ? id : 0});
            if (local) options.solo_reference_human = id;
        }
        std::vector<std::string> originals;
        for (const auto& type : types.types) originals.push_back(type.name);
        std::sort(originals.begin(), originals.end());
        for (const auto& name : originals) options.types.push_back({options.types.size() + 1, name});
    }
    [[nodiscard]] cp::CampaignSetupPlan plan() const {
        return must(cp::plan_live_campaign_setup(*files, data, types, campaign_name, options, "Normal_Default"));
    }
    [[nodiscard]] gc::PlayerId player_of(const cp::CampaignSetupPlan& plan, std::string_view faction) const {
        for (const auto& binding : plan.player_bindings()) if (binding.faction == faction) return binding.player.player_id;
        throw std::runtime_error("no such player");
    }
};

std::string read_text(const eawr::vfs::Vfs& files, std::string_view path) {
    const auto bytes = must(files.open(path));
    return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

void write_text(const std::filesystem::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary);
    out << text;
    if (!out) throw std::runtime_error("overlay write failed: " + path.string());
}

std::string event(std::string_view name, std::string_view type, std::vector<std::string> params, std::string_view reward = {},
    std::vector<std::string> reward_params = {}) {
    std::string out = "\t<Event Name=\"" + std::string(name) + "\">\n\t\t<Event_Type>" + std::string(type) + "</Event_Type>\n";
    for (std::size_t i = 0; i < params.size(); ++i)
        out += "\t\t<Event_Param" + std::to_string(i + 1) + ">" + params[i] + "</Event_Param" + std::to_string(i + 1) + ">\n";
    if (!reward.empty()) out += "\t\t<Reward_Type>" + std::string(reward) + "</Reward_Type>\n";
    for (std::size_t i = 0; i < reward_params.size(); ++i)
        out += "\t\t<Reward_Param" + std::to_string(i + 1) + ">" + reward_params[i] + "</Reward_Param" + std::to_string(i + 1) + ">\n";
    return out + "\t</Event>\n";
}

// The campaign's main plot, replaced: one second in, the Yavin mission's LINK_TACTICAL exactly as the stock plot authors it,
// then the events that read its end.
std::string campaign_plot() {
    return "<?xml version=\"1.0\" ?>\n<Story>\n"
        + event("Test_Start_Mission_Two", "STORY_ELAPSED", {"1"}, "LINK_TACTICAL", {"Yavin", "SPACE", "Underworld",
            "UM02_Remnants_Of_The_Death_Star.TED", "Rebel", "", std::string(mission_plot), "1", "0", "1", "0", "RETREAT_PLAYER", "0", "0"})
        + event("Test_Mission_Two_Won", "STORY_FLAG", {"Underworld_Mission_02_Win", "1", "GREATER_THAN_EQUAL_TO"})
        + event("Test_End_Screen", "STORY_GENERIC", {"battle_end_closed"})
        + event("Test_Mission_Two_Lost", "STORY_MISSION_LOST", {std::string(mission_plot)})
        + "</Story>\n";
}

struct Overlay {
    std::filesystem::path directory;
    ~Overlay() { eawr::testing::remove_temp_directory(directory); }
};

// `tiny`: replace the mission's own plot with three events (hold ordinary victory, then win after three seconds, then
// set the win flag on STORY_VICTORY) and no script, so the battle ends by itself.
std::vector<eawr::vfs::MountSpec> overlay(const Overlay& folder, bool tiny) {
    const auto base = base_mounts();
    const auto plain = std::make_shared<const eawr::vfs::Vfs>(must(eawr::vfs::Vfs::mount(base)));
    std::filesystem::create_directories(folder.directory / "xml");
    auto campaigns = read_text(*plain, "data/xml/campaigns_underworld_story.xml");
    const std::string ryloth = "Underworld, Ryloth, Tyber_Zann_Team_No_Peacebringer";
    const auto at = campaigns.find(ryloth);
    if (at == std::string::npos) throw std::runtime_error("Tyber's starting force is not where the test expects it");
    campaigns.replace(at, ryloth.size(), "Underworld, Yavin, Tyber_Zann_Team_No_Peacebringer");
    write_text(folder.directory / "xml" / "campaigns_underworld_story.xml", campaigns);
    write_text(folder.directory / "xml" / "story_campaign_underworld.xml", campaign_plot());
    if (tiny) {
        write_text(folder.directory / "xml" / "story_plots_underworld_m02_space.xml",
            "<?xml version=\"1.0\" ?>\n<Story_Mode_Plots>\n\t<Active_Plot>Story_Underworld_M02_SPACE.xml</Active_Plot>\n</Story_Mode_Plots>\n");
        write_text(folder.directory / "xml" / "story_underworld_m02_space.xml", "<?xml version=\"1.0\" ?>\n<Story>\n"
            + event("Tiny_Begin", "STORY_ELAPSED", {"0"}, "ENABLE_VICTORY", {"0"})
            + event("Tiny_Win", "STORY_ELAPSED", {"3"}, "VICTORY", {"Underworld"})
            + event("Tiny_Flag", "STORY_VICTORY", {"Underworld"}, "SET_FLAG", {"Underworld_Mission_02_Win", "1"})
            + "</Story>\n");
    }
    auto layered = base;
    layered.insert(layered.begin(), {"story-battle-overlay", folder.directory, "data", {}});
    return layered;
}

struct Run {
    std::optional<eawr::campaign::CampaignRoot> root;
    cp::GameSession* game{};
};

void story_battle(bool tiny) {
    const Overlay folder{std::filesystem::current_path() / ("story-battle-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))};
    const Installed installed(overlay(folder, tiny));
    const auto plan = installed.plan();
    const auto services = must(cp::prepare_live_campaign_services(*installed.files, installed.loaded.catalog, installed.data, installed.types, plan, "Normal_Default"));
    auto root = must(cp::CampaignRoot::create(plan, services));
    const auto space = must(cp::prepare_stock_space_entry(*installed.files, installed.loaded.catalog, installed.data, installed.types, *root.plan()));
    must(cp::configure_live_campaign_conflicts(root, *installed.files, installed.loaded.catalog, installed.data, installed.types, space));
    auto* game = root.game();
    const auto rebel = installed.player_of(plan, "Rebel");
    const auto underworld = installed.player_of(plan, "Underworld");
    eawr::platform::ThreadWorkerAdapter executor(1);
    // Tyber's company starts on Yavin's surface (the overlay); it goes up into orbit, as it would arrive in a fleet.
    gc::TypeId team{};
    for (const auto& binding : plan.type_bindings()) if (binding.original_type == "Tyber_Zann_Team_No_Peacebringer") team = binding.id;
    eawr::sim::EntityId tyber{};
    for (const auto& object : game->galaxy().snapshot()->actor_records())
        if (!object.dead && object.owner == underworld && object.original_type == team) tyber = object.id;
    if (!tyber) throw std::runtime_error("Tyber's company is not at Yavin");
    gc::SeatId human{};
    for (const auto& seat : installed.options.seats) if (seat.kind == gc::SeatKind::human) human = seat.seat_id;
    must(game->submit({{game->completed_tick(), human, 1}, gc::LaunchFromSurface{{tyber}, 0, 0}}));
    std::vector<std::string> presented;
    bool battled{}, held{}, blocked{}, ended{};
    std::optional<cp::BattleResult> result;
    int after_end = 0;
    for (int i = 0; i < 6000 && after_end < 30; ++i) {
        const auto tick = must(game->step(executor));
        for (const auto& command : tick.battle_presentation)
            if (command.verb == cp::verb_story_presentation && !command.arguments.empty())
                if (const auto* type = std::get_if<std::string>(&command.arguments[0].data)) presented.push_back(*type);
        if (const auto* battle = game->battle()) {
            battled = true;
            held = held || battle->story_world().victory_waits > 0;
            const auto& blocks = battle->story_world().retreat_blocked;
            blocked = blocked || (std::binary_search(blocks.begin(), blocks.end(), rebel) && std::binary_search(blocks.begin(), blocks.end(), underworld));
            if (!tiny && battle->completed_tick() > 3600) break;
        }
        if (tick.result) { result = tick.result; ended = true; }
        if (ended) ++after_end;
    }
    const auto seen = [&](std::string_view type) { return std::find(presented.begin(), presented.end(), type) != presented.end(); };
    expect(battled, "WST-50: the LINK_TACTICAL queues the story battle and the battle is entered");
    expect(held, "WGS-18: the mission plot holds ordinary victory (ENABLE_VICTORY 0)");
    const auto& story = *game->story_engine();
    if (tiny) {
        expect(ended && result && result->winner == underworld, "WGS-130: the plot's VICTORY ends the battle for the Underworld");
        expect(story.flag("Underworld_Mission_02_Win") == std::optional<std::int64_t>(1)
                && story.triggered(plot_name, "TEST_MISSION_TWO_WON"),
            "WST-62: the mission's win flag reaches the galactic plots");
        expect(story.triggered(plot_name, "TEST_END_SCREEN") && !story.triggered(plot_name, "TEST_MISSION_TWO_LOST"),
            "WST-50/114: the linked battle closes its skipped battle-end screen; the mission is not lost");
    } else {
        expect(blocked, "DISABLE_RETREAT blocks both sides' retreat in the stock mission");
        expect(seen("HIDE_AUTORESOLVE") && seen("SET_ADVISOR"), "the mission's begin rewards reach the battle presentation");
        expect(seen("ADD_OBJECTIVE"), "WST-55: the mission script's Story_Event reaches the plot (its objectives appear)");
    }
}
} // namespace

int case_galactic_story_battle_stock_tests() {
    try {
        story_battle(true);
        story_battle(false);
    } catch (const std::exception& error) { std::cerr << "FAIL: " << error.what() << '\n'; return 1; }
    return galactic_test::failures ? 1 : 0;
}
