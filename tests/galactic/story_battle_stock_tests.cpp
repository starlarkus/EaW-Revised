#include "../support/env.hpp"
#include "../support/result.hpp"
#include "../support/temp_dir.hpp"
#include "../presentation/galactic/stock_hero_place.hpp"
#include "galactic_support.hpp"
#include "galactic/map_input.hpp"
#include "eawr/campaign/live_conflict.hpp"
#include "eawr/campaign/live_setup.hpp"
#include "eawr/campaign/planet_economy.hpp"
#include "eawr/campaign/setup.hpp"
#include "eawr/campaign/space_entry.hpp"
#include "eawr/data/galactic/galactic_data.hpp"
#include "eawr/data/xml.hpp"
#include "eawr/platform/sim_workers.hpp"
#include "eawr/units/unit_tables_galactic.hpp"
#include "eawr/vfs/vfs.hpp"

#include <algorithm>
#include <cctype>
#include <map>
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
// The walk then plays the unchanged campaign as a player would, from its start through the corruption tutorial to its first
// space mission (Mandalore's piracy mission) and on to the Yavin mission.
namespace {
namespace st = eawr::sim::galactic::story;
namespace cp = eawr::campaign;
namespace gc = eawr::sim::galactic;
namespace tt = eawr::sim::tactical;
namespace view = eawr::viewer::galactic;
using eawr::testing::galactic::find_hero_place;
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

// The space missions' plots, replaced by ones that win after three seconds (and set the mission's win flag, as the stock
// plot does on its victory), so the walk can go on past them.
std::vector<eawr::vfs::MountSpec> missions_overlay(const Overlay& folder) {
    std::filesystem::create_directories(folder.directory / "xml");
    const auto lower = [](std::string text) {
        for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return text;
    };
    const auto tiny = [&](const std::string& plot, std::string_view flag) {
        write_text(folder.directory / "xml" / lower("Story_Plots_" + plot + ".xml"), "<?xml version=\"1.0\" ?>\n<Story_Mode_Plots>\n"
            "\t<Active_Plot>Story_" + plot + ".xml</Active_Plot>\n</Story_Mode_Plots>\n");
        std::string events = event("Tiny_Begin", "STORY_ELAPSED", {"0"}, "ENABLE_VICTORY", {"0"})
            + event("Tiny_Win", "STORY_ELAPSED", {"3"}, "VICTORY", {"Underworld"});
        if (!flag.empty()) events += event("Tiny_Flag", "STORY_VICTORY", {"Underworld"}, "SET_FLAG", {std::string(flag), "1"});
        write_text(folder.directory / "xml" / lower("Story_" + plot + ".xml"), "<?xml version=\"1.0\" ?>\n<Story>\n" + events + "</Story>\n");
    };
    tiny("Underworld_Mandalore_Piracy_Story", "");
    tiny("Underworld_M02_SPACE", "Underworld_Mission_02_Win");
    tiny("Underworld_M09_SPACE", "Underworld_Mission_09_Win");
    tiny("Underworld_M12_SPACE", "Underworld_Mission_12_Win");
    auto layered = base_mounts();
    layered.insert(layered.begin(), {"story-walk-overlay", folder.directory, "data", {}});
    return layered;
}

std::vector<view::InputPlanet> input_planets(const gc::GalacticSnapshot& snapshot) {
    std::vector<view::InputPlanet> result;
    for (const auto& planet : snapshot.planets()) result.push_back({planet.id, {}, planet.owner, true});
    return result;
}

// The local player's side of the session: every order goes in as the viewer sends it; story speech ends as soon as it starts,
// a battle prompt is answered (Fight for a forced battle, otherwise Resolve) and a battle summary is acknowledged.
struct Walk {
    Walk(cp::GameSession& session, gc::SeatId local, gc::PlayerId owner, const eawr::platform::ThreadWorkerAdapter& workers)
        : game(session), seat(local), player(owner), executor(workers) {}
    cp::GameSession& game;
    gc::SeatId seat;
    gc::PlayerId player;
    const eawr::platform::ThreadWorkerAdapter& executor;
    std::map<std::string, gc::PlanetId> planets;
    std::map<std::string, gc::TypeId> types;
    std::vector<std::string> market_items; // a black market item's id is its position here, from one
    std::uint64_t sequence{};
    eawr::sim::EntityId answered{}, acknowledged{};
    std::vector<std::string> refused, presented, battles;
    std::optional<cp::BattleResult> result;
    std::uint64_t battle_ticks{};

    void submit(gc::CommandPayload payload) { must(game.submit({{game.completed_tick(), seat, ++sequence}, std::move(payload)})); }
    [[nodiscard]] std::shared_ptr<const gc::GalacticSnapshot> snapshot() const { return game.galaxy().snapshot(); }
    [[nodiscard]] bool reached(std::string_view name) const { return game.story_engine()->triggered(plot_name, name); }
    void step() {
        if (const auto& lines = game.story_engine()->speech().lines; !lines.empty()) submit(gc::StorySpeechDone{lines.front().line});
        if (const auto pending = game.pending_conflict_view(seat); pending && pending->choice_ready && pending->conflict.id != answered) {
            answered = pending->conflict.id;
            battles.push_back("battle at planet " + std::to_string(pending->conflict.planet) + (pending->arbitration.forced_tactical ? " (forced)" : ""));
            submit(gc::BattleChoice{answered, pending->arbitration.forced_tactical});
        }
        if (const auto hold = game.battle_summary_hold(); hold && hold != acknowledged) {
            acknowledged = hold;
            submit(gc::BattleSummaryAcknowledge{hold});
        }
        const auto tick = must(game.step(executor));
        for (const auto& row : tick.story_triggers)
            if (row.outcome.starts_with("refused") && row.outcome.find("no live owner yet") == std::string::npos)
                refused.push_back(row.subplot + " / " + row.event + ": " + row.outcome);
        if (tick.galaxy) for (const auto& event : tick.galaxy->events())
            if (event.kind == gc::GalacticEventKind::command_rejected && event.producer == seat)
                refused.push_back("order at tick " + std::to_string(event.tick) + ": " + std::string(gc::to_string(event.reason))
                    + " subject=" + std::to_string(event.subject));
        for (const auto& command : tick.battle_presentation)
            if (command.verb == cp::verb_story_presentation && !command.arguments.empty())
                if (const auto* type = std::get_if<std::string>(&command.arguments[0].data)) presented.push_back(*type);
        if (game.battle()) ++battle_ticks;
        if (tick.result) result = tick.result;
    }
    template <class Done> bool until(Done done, int limit, const std::string& what) {
        for (int i = 0; i < limit && !done(); ++i) step();
        const bool ok = done();
        expect(ok, "the walk reaches: " + what);
        if (!ok) std::cerr << "  stopped at tick " << game.completed_tick() << '\n';
        return ok;
    }
    bool event(std::string_view name, int limit = 20000) { return until([&] { return reached(name); }, limit, std::string(name)); }
    [[nodiscard]] std::optional<eawr::testing::galactic::HeroPlace> place(std::string_view type) const {
        return find_hero_place(*snapshot(), player, types.at(std::string(type)));
    }
    // Where the player's objects of `type` are: each one's fleet, or the object a player drags off a planet's surface.
    struct Holder { eawr::sim::EntityId id{}; bool fleet{}, transit{}; gc::PlanetId planet{}; };
    [[nodiscard]] std::vector<Holder> holders(std::string_view type) const {
        const auto now = snapshot();
        const auto actors = now->actor_records();
        const auto fleets = now->fleets();
        const auto planet_ids = now->planets();
        std::vector<Holder> result;
        for (const auto& actor : actors) {
            const auto wanted = types.at(std::string(type));
            if (actor.dead || actor.delete_pending || actor.owner != player || (actor.original_type != wanted && actor.current_type != wanted)) continue;
            auto id = actor.id;
            for (std::size_t hops = 0; id && hops <= actors.size(); ++hops) {
                const auto row = std::find_if(actors.begin(), actors.end(), [&](const auto& other) { return other.id == id; });
                if (row == actors.end()) break;
                const auto fleet = std::find_if(fleets.begin(), fleets.end(), [&](const auto& other) { return other.id == row->container; });
                Holder holder;
                if (fleet != fleets.end()) holder = {fleet->id, true, fleet->motion.transit.has_value(), fleet->orbit};
                else if (std::any_of(planet_ids.begin(), planet_ids.end(), [&](const auto& planet) { return planet.id == row->container; }))
                    holder = {id, false, false, row->container};
                else { id = row->container; continue; }
                if (std::none_of(result.begin(), result.end(), [&](const auto& seen) { return seen.id == holder.id; })) result.push_back(holder);
                break;
            }
        }
        return result;
    }
    // The Saboteur's sabotage of `structure` at the planet it orbits, through the sabotage menu.
    bool sabotage(std::string_view planet_name, std::string_view structure) {
        const auto planet = planets.at(std::string(planet_name));
        const auto where = place("Underworld_Saboteur");
        const auto& host = game.galaxy().setup().ability_host;
        if (!where || !host) return false;
        const auto tile = view::ability_drop_candidate(*snapshot(), player, where->dragged, *host, {}, planet);
        expect(tile.has_value(), "the Saboteur shows an action tile at " + std::string(planet_name));
        if (!tile) return false;
        submit(gc::PrepareGalacticAbility{tile->actor, planet, gc::AbilityKind::structure_sabotage});
        std::shared_ptr<const gc::GalacticSnapshot> held;
        const gc::HeroActionMenus* menu{};
        if (!until([&] { held = snapshot(); menu = held->hero_action_menus(); return menu && menu->planet == planet && menu->sabotage; },
                120, "the sabotage menu at " + std::string(planet_name))) return false;
        for (const auto& choice : *menu->sabotage)
            if (choice.structure_type == types.at(std::string(structure)) && choice.live_prepared) {
                if (!choice.affordable && !afford(static_cast<double>(choice.price.raw()) / static_cast<double>(1 << 24))) return false;
                submit(gc::ExecutePreparedAbility{*choice.live_prepared});
                return true;
            }
        expect(false, "the sabotage menu offers " + std::string(structure));
        return false;
    }
    // Tyber Zann opens the black market at the planet he orbits and buys `item`.
    bool buy(std::string_view planet_name, std::string_view item) {
        if (!afford(3000)) return false;
        const auto planet = planets.at(std::string(planet_name));
        eawr::sim::EntityId buyer{};
        for (const auto& actor : snapshot()->actor_records())
            if (!actor.dead && actor.owner == player && actor.original_type == types.at("Tyber_Zann_Passenger")) buyer = actor.id;
        submit(gc::PrepareBlackMarket{buyer, planet});
        std::shared_ptr<const gc::GalacticSnapshot> held;
        const gc::ObservedBlackMarketMenu* menu{};
        if (!until([&] {
                held = snapshot(); menu = nullptr;
                for (const auto& row : held->black_market_menus()) if (row.planet == planet) menu = &row;
                return menu != nullptr;
            }, 120, "the black market at " + std::string(planet_name))) return false;
        const auto named = std::find(market_items.begin(), market_items.end(), item);
        const auto id = static_cast<std::uint32_t>(named - market_items.begin()) + 1;
        for (const auto& offer : menu->offers)
            if (named != market_items.end() && offer.item == id) { submit(gc::BuyBlackMarket{menu->buyer, offer.index}); return true; }
        expect(false, "the black market offers " + std::string(item));
        return false;
    }
    // The heroes of `types` in one fleet at `planet`: each goes there, then their fleets merge into the first one's.
    bool gather(const std::vector<std::string_view>& group, std::string_view planet_name) {
        for (const auto type : group) if (!send(type, planet_name)) return false;
        const auto first = holders(group.front());
        if (first.empty()) return false;
        const auto target = first.front().id;
        for (const auto type : group)
            for (const auto& holder : holders(type)) if (holder.id != target) submit(gc::MergeFleets{holder.id, target});
        return until([&] {
            return std::all_of(group.begin(), group.end(), [&](const auto type) {
                const auto at = holders(type);
                return at.size() == 1 && at.front().id == target;
            });
        }, 300, "the heroes share one fleet");
    }
    [[nodiscard]] gc::corruption_fixture::Type corruption(std::string_view planet_name) const {
        const auto now = snapshot();
        if (const auto* state = now->economy_corruption())
            for (const auto& row : state->planets) if (row.planet == planets.at(std::string(planet_name))) return row.corruption;
        return gc::corruption_fixture::Type::none;
    }
    [[nodiscard]] std::string planet_name(const gc::PlanetId id) const {
        for (const auto& [name, planet] : planets) if (planet == id) return name;
        return {};
    }
    // The walk spends faster than a player would: before a purchase it waits, as a player does, for the credits.
    [[nodiscard]] double credits() const {
        if (const auto& economy = snapshot()->player_economy())
            for (const auto& row : economy->players) if (row.player == player) return row.credits.raw() / static_cast<double>(1 << 24);
        return 0.0;
    }
    bool afford(const double amount) { return until([&] { return credits() >= amount; }, 60000, std::to_string(static_cast<int>(amount)) + " credits"); }
    // A corruption uses up the Saboteur, so each planet needs a new one: bought at Ryloth, then waited for.
    bool build_saboteur() {
        if (!afford(1500)) return false;
        submit(gc::ProductionCommand{planets.at("Ryloth"), types.at("Underworld_Saboteur_Team"), gc::ProductionAction::buy, gc::ProductionDomain::ground});
        return until([&] { return !holders("Underworld_Saboteur").empty(); }, 20000, "a Saboteur is built");
    }
    // Every holder of the player's objects of `type` goes to `to`: a fleet moves, a landed one launches in its own fleet.
    bool send(std::string_view type, std::string_view to_name) {
        const auto to = planets.at(std::string(to_name));
        const auto start = holders(type);
        expect(!start.empty(), std::string(type) + " is on the map");
        if (start.empty()) return false;
        const auto now = snapshot();
        std::map<gc::PlanetId, std::vector<eawr::sim::EntityId>> launches;
        for (const auto& holder : start) {
            if (holder.fleet && holder.planet == to) continue;
            if (holder.planet == to) { submit(gc::LaunchFromSurface{{holder.id}, 0, 0}); continue; } // on the surface there: up to orbit
            const auto path = view::destination_path(*now, player, holder.planet, to, input_planets(*now), true);
            expect(path.has_value(), std::string(type) + " has a route to " + std::string(to_name));
            if (!path) return false;
            if (holder.fleet) submit(gc::MoveFleet{holder.id, *path, std::nullopt, false, 0});
            else launches[holder.planet].push_back(holder.id);
        }
        for (const auto& [from, units] : launches) {
            const auto path = view::destination_path(*now, player, from, to, input_planets(*now), true);
            submit(gc::LaunchFleet{units, *path, std::nullopt, 0});
        }
        const auto count = std::count_if(start.begin(), start.end(), [](const auto&) { return true; });
        return until([&] {
            const auto at = holders(type);
            return !at.empty() && static_cast<std::ptrdiff_t>(at.size()) <= count
                && std::all_of(at.begin(), at.end(), [&](const auto& holder) { return holder.fleet && !holder.transit && holder.planet == to; });
        }, 20000, std::string(type) + " arrives at " + std::string(to_name));
    }
    // The Saboteur's corruption at the planet it orbits: the drop on the planet's own tile, the menu opened as the HUD reports
    // it, then the menu's order for the choice of `type`.
    bool corrupt(gc::corruption_fixture::Type type, std::string_view planet_name) {
        const auto planet = planets.at(std::string(planet_name));
        const auto where = place("Underworld_Saboteur");
        const auto& host = game.galaxy().setup().ability_host;
        if (!where || !host) return false;
        const auto now = snapshot();
        const auto tile = view::ability_drop_candidate(*now, player, where->dragged, *host, {}, planet);
        expect(tile.has_value(), "the Saboteur shows an action tile at " + std::string(planet_name));
        if (!tile) return false;
        submit(gc::PrepareGalacticAbility{tile->actor, planet, gc::AbilityKind::corruption});
        std::shared_ptr<const gc::GalacticSnapshot> held;
        const gc::CorruptionMenu* menu{};
        if (!until([&] { held = snapshot(); menu = held->corruption_menu(); return menu && menu->planet == planet && menu->player == player; },
                120, "the Corrupt Planet menu at " + std::string(planet_name))) return false;
        submit(gc::CorruptionDialogOpened{planet});
        const gc::ObservedCorruptionChoice* chosen{};
        for (const auto& row : menu->choices) if (row.prepared.choice.type == type) chosen = &row;
        if (chosen && !chosen->affordable && chosen->live_prepared) {
            const double price = static_cast<double>(chosen->live_prepared->price.raw()) / static_cast<double>(1 << 24);
            if (!afford(price)) return false;
            held = snapshot(); menu = held->corruption_menu(); chosen = nullptr;
            if (menu) for (const auto& row : menu->choices) if (row.prepared.choice.type == type) chosen = &row;
        }
        const bool ready = chosen && chosen->live_prepared && chosen->affordable && chosen->units_satisfied && chosen->missions_satisfied
            && chosen->planets_satisfied;
        if (!ready && chosen)
            std::cerr << "  " << planet_name << ": affordable=" << chosen->affordable << " units=" << chosen->units_satisfied
                << " (" << chosen->available_units << ") missions=" << chosen->missions_satisfied << " planets=" << chosen->planets_satisfied << '\n';
        expect(ready, "the corruption choice can be executed at " + std::string(planet_name));
        if (!ready) return false;
        submit(gc::ExecutePreparedAbility{*chosen->live_prepared});
        return true;
    }
};

// `tiny`: the space missions win by themselves (missions_overlay) and the walk goes on through Act I; otherwise the stock
// piracy mission runs for two minutes.
void story_walk(bool tiny) {
    const Overlay folder{std::filesystem::current_path() / ("story-walk-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))};
    const Installed installed(tiny ? missions_overlay(folder) : base_mounts());
    const auto plan = installed.plan();
    const auto services = must(cp::prepare_live_campaign_services(*installed.files, installed.loaded.catalog, installed.data, installed.types, plan, "Normal_Default"));
    auto root = must(cp::CampaignRoot::create(plan, services));
    const auto space = must(cp::prepare_stock_space_entry(*installed.files, installed.loaded.catalog, installed.data, installed.types, *root.plan()));
    must(cp::configure_live_campaign_conflicts(root, *installed.files, installed.loaded.catalog, installed.data, installed.types, space));
    eawr::platform::ThreadWorkerAdapter executor(1);
    gc::SeatId human{};
    for (const auto& seat : installed.options.seats) if (seat.kind == gc::SeatKind::human) human = seat.seat_id;
    Walk walk(*root.game(), human, installed.player_of(plan, "Underworld"), executor);
    for (const auto& location : plan.locations()) if (location.planet) walk.planets.emplace(location.original_type, location.planet->id);
    for (const auto& binding : plan.type_bindings()) walk.types.emplace(binding.original_type, binding.id);
    walk.market_items = must(cp::load_black_market_item_names(*installed.files));
    const auto report = [&] {
        for (const auto& line : walk.refused) std::cerr << "  refused: " << line << '\n';
        for (const auto& line : walk.battles) std::cerr << "  " << line << '\n';
    };
    using Type = gc::corruption_fixture::Type;

    // Mission 1 (land, played as won), then the tutorial asks for a Saboteur.
    if (!walk.event("UNDERWORLD_CORRUPTION_TUTORIAL_TASK_TEXT_00")) return report();
    walk.submit(gc::ProductionCommand{walk.planets.at("Ryloth"), walk.types.at("Underworld_Saboteur_Team"), gc::ProductionAction::buy,
        gc::ProductionDomain::ground});
    if (!walk.event("BUILD_A_SABOTEUR_00") || !walk.event("UNDERWORLD_CORRUPTION_TUTORIAL_TASK_TEXT_01")) return report();
    // Honoghr: intimidation needs Urai Fen (anywhere: unit requirements pool the owner's units, WGCH-49); its land mission is
    // played as won.
    if (!walk.send("Underworld_Saboteur", "Honoghr_Story")) return report();
    if (!walk.corrupt(Type::intimidation, "Honoghr_Story")) return report();
    if (!walk.event("CORRUPT_HONOGHR_M01A") || !walk.event("CORRUPTION_TUT_PLAYER_CLOSES_MISSION_END_SCREEN")
        || !walk.event("UNDERWORLD_CORRUPTION_TUTORIAL_TASK_TEXT_20")) return report();
    // Shola: racketeering needs three Disruptor mercenaries, and uses them up.
    for (int i = 0; i < 3; ++i)
        walk.submit(gc::ProductionCommand{walk.planets.at("Ryloth"), walk.types.at("Underworld_Disruptor_Merc_Squad"),
            gc::ProductionAction::buy, gc::ProductionDomain::ground});
    if (!walk.until([&] { return walk.holders("Underworld_Disruptor_Merc").size() >= 3; }, 20000, "three Disruptor squads are built")
        || !walk.build_saboteur()) return report();
    if (!walk.send("Underworld_Saboteur", "Shola") || !walk.corrupt(Type::racketeering, "Shola")) return report();
    if (!walk.event("CORRUPT_SHOLA_FOR_TUT") || !walk.event("UNDERWORLD_CORRUPTION_TUTORIAL_TASK_TEXT_50")) return report();
    // Mandalore: piracy needs Tyber Zann, and is a space mission.
    if (!walk.build_saboteur() || !walk.send("Underworld_Saboteur", "Mandalore_Story")) return report();
    if (!walk.corrupt(Type::piracy, "Mandalore_Story")) return report();
    if (!walk.until([&] { return walk.game.battle() != nullptr; }, 3000, "the piracy mission battle starts")) return report();
    const auto seen = [&](std::string_view type) { return std::find(walk.presented.begin(), walk.presented.end(), type) != walk.presented.end(); };
    if (!tiny) {
        walk.until([&] { return walk.battle_ticks > 3600 || walk.game.battle() == nullptr; }, 5000, "two minutes of the piracy mission");
        expect(walk.game.battle() != nullptr && walk.game.battle()->story_world().victory_waits == 0,
            "the stock piracy mission runs with its plot and leaves ordinary victory to the battle");
        expect(seen("ADD_OBJECTIVE"), "the piracy mission's objectives appear");
        return report();
    }
    if (!walk.until([&] { return walk.result.has_value(); }, 3000, "the piracy mission ends")) return report();
    expect(walk.result->winner == walk.player, "the piracy mission is won");
    if (!walk.event("CORRUPT_MANDALORE_FOR_TUT") || !walk.event("UNDERWORLD_REVEAL_YAVIN", 40000)) return report();
    // Yavin: the Tyber's fleet enters and the mission's LINK_TACTICAL starts the story battle.
    if (!walk.send("Tyber_Zann_Passenger", "Yavin")) {
        if (!walk.game.battle()) return report();
    }
    if (!walk.until([&] { return walk.reached("UNDERWORLD_ACTI_M02_START") && walk.game.battle() != nullptr; }, 3000,
            "the Yavin mission's battle starts")) return report();
    if (!walk.event("UNDERWORLD_MISSION_TWO_COMPLETED", 3000) || !walk.event("UP_M02_END_SCREEN", 600)) return report();
    // The black market tutorial: Kuat corrupted with the black market, then Tyber Zann alone at Kuat buys the Disruptor tech.
    if (!walk.event("UNDERWORLD_BLACK_MARKET_TUTORIAL_TASK_TEXT_00", 40000) || !walk.build_saboteur()
        || !walk.send("Underworld_Saboteur", "Kuat") || !walk.corrupt(Type::black_market, "Kuat")
        || !walk.event("CORRUPT_KUAT_FOR_BM_TUT") || !walk.event("UNDERWORLD_BLACK_MARKET_TUTORIAL_TASK_TEXT_01")) return report();
    // Tyber's arrival event is perpetual (it re-arms when it fires), so the walk waits on the purchase instead.
    if (!walk.send("Tyber_Zann_Passenger", "Kuat") || !walk.buy("Kuat", "Disruptor_Tech") || !walk.event("TYBER_ENTERS_BLACK_MARKET", 600)
        || !walk.event("BUY_DISRUPTOR_TECH", 600)) return report();
    if (!walk.event("UNDERWORLD_TASK_MESSAGE_SALEUCAMI_CORRUPT", 40000) || !walk.build_saboteur()
        || !walk.send("Underworld_Saboteur", "Saleucami") || !walk.corrupt(Type::intimidation, "Saleucami")
        || !walk.event("CORRUPT_SALEUCAMI_INTIMIDATION")) return report();
    if (!walk.event("UNDERWORLD_SABOTAGE_TUTORIAL_ACTI_TASK_TEXT_01", 40000) || !walk.build_saboteur()
        || !walk.send("Underworld_Saboteur", "Saleucami") || !walk.sabotage("Saleucami", "Hutt_Ground_Base_Shield")
        || !walk.event("UNDERWORLD_SABOTAGE_TUTORIAL_ACTI_TASK_COMPLETED", 3000)) return report();
    // Mission 3: Urai Fen lands on Saleucami; the landing starts the mission (WST-118), played as won (WST-116).
    if (!walk.event("FLASH_SALEUCAMI_FOR_MISSION_03", 40000) || !walk.send("Urai_Fen", "Saleucami")) return report();
    if (const auto urai = walk.holders("Urai_Fen"); !urai.empty()) walk.submit(gc::LandFleet{urai.front().id, walk.planets.at("Saleucami")});
    if (!walk.event("UNDERWORLD_ACTI_M03_START", 600) || !walk.event("UNDERWORLD_MISSION_03_COMPLETED", 600)
        || !walk.event("GIVE_SALEUCAMI_TO_UNDERWORLD", 600)) return report();
    // Mission 4: Tyber Zann lands on Hypori.
    if (!walk.event("UNDERWORLD_REVEAL_HYPORI", 40000) || !walk.send("Tyber_Zann_Passenger", "Hypori")) return report();
    if (const auto tyber = walk.holders("Tyber_Zann_Passenger"); !tyber.empty()) walk.submit(gc::LandFleet{tyber.front().id, walk.planets.at("Hypori")});
    if (!walk.event("UNDERWORLD_ACTI_M04_START", 600) || !walk.event("UNDERWORLD_MISSION_FOUR_COMPLETED", 600)
        || !walk.event("GIVE_HYPORI_TO_UNDERWORLD", 600)) return report();

    // Act II. The sabotage tutorial: a Saboteur alone reaches Dathomir; sabotage needs a corrupted planet (WGCH-77), so it
    // corrupts Dathomir (racketeering), and a second one sabotages the long-range scanner.
    if (!walk.event("UNDERWORLD_SABOTAGE_TUTORIAL_TASK_TEXT_00", 60000) || !walk.build_saboteur()
        || !walk.send("Underworld_Saboteur", "Dathomir") || !walk.event("SABOTEUR_GETS_TO_DATHOMIR", 600)
        || !walk.corrupt(Type::racketeering, "Dathomir")
        || !walk.until([&] { return walk.corruption("Dathomir") != Type::none; }, 3000, "Dathomir is corrupted")
        || !walk.build_saboteur() || !walk.send("Underworld_Saboteur", "Dathomir")
        || !walk.sabotage("Dathomir", "Empire_Orbital_Long_Range_Scanner")
        || !walk.event("UNDERWORLD_SABOTAGE_TUTORIAL_TASK_COMPLETED", 3000)) return report();
    // Mission 6: Tyber Zann and Urai Fen, alone in one fleet, enter Dathomir.
    if (!walk.event("A02M06_STORY_DIALOG_BEGIN", 60000)) return report();
    if (const auto tyber = walk.holders("Tyber_Zann_Passenger"); tyber.empty()
        || !walk.gather({"Tyber_Zann_Passenger", "Urai_Fen"}, walk.planet_name(tyber.front().planet))) return report();
    if (!walk.send("Tyber_Zann_Passenger", "Dathomir")) return report();
    if (!walk.event("UNDERWORLD_ACTII_M06_START", 600)
        || !walk.event("UNDERWORLD_MISSION_SIX_COMPLETED", 600)) return report();
    // Mission 7: Tyber Zann lands on Bespin.
    if (!walk.event("UNDERWORLD_MISSION_07_REVEAL_BESPIN", 60000) || !walk.send("Tyber_Zann_Passenger", "Bespin_Story")) return report();
    if (const auto tyber = walk.holders("Tyber_Zann_Passenger"); !tyber.empty()) walk.submit(gc::LandFleet{tyber.front().id, walk.planets.at("Bespin_Story")});
    if (!walk.event("UNDERWORLD_ACTII_M07_START", 600) || !walk.event("UNDERWORLD_MISSION_07_COMPLETED", 600)) return report();
    // Mission 9 (space): Tyber Zann enters Carida.
    if (!walk.event("UNDERWORLD_MISSION_09_REVEAL_CARIDA", 60000) || !walk.send("Tyber_Zann_Passenger", "Carida")) return report();
    if (!walk.until([&] { return walk.reached("UNDERWORLD_ACTII_M09_START") && walk.game.battle() != nullptr; }, 3000,
            "the Carida mission's battle starts") || !walk.event("UNDERWORLD_MISSION_09_COMPLETED", 3000)) return report();
    // The old Tyber Zann is removed (REMOVE_UNIT, WST-119) and Tyber with the Peacebringer takes his place.
    if (!walk.event("SPAWN_NEW_TYBER_WITH_PEACEBRINGER", 3000)) return report();
    expect(walk.holders("Tyber_Zann_Passenger").empty() && !walk.holders("Tyber_Zann").empty(),
        "WST-40/119: the old Tyber Zann is removed with his transport; the new one is on the map");

    // Act III. Mission 11: Tyber Zann, Urai Fen and Silri, alone in one fleet, enter Coruscant.
    if (!walk.event("UNDERWORLD_A03M11_INTRO_DIALOG_08B", 80000)) return report();
    if (const auto tyber = walk.holders("Tyber_Zann"); tyber.empty()
        || !walk.gather({"Tyber_Zann", "Urai_Fen", "Silri"}, walk.planet_name(tyber.front().planet))) return report();
    if (!walk.send("Tyber_Zann", "Coruscant") || !walk.event("UNDERWORLD_ACTII_M11_START", 600)
        || !walk.event("UNDERWORLD_MISSION_11_COMPLETED", 600)) return report();
    // Mission 12 (space): Tyber Zann enters Kuat; winning it wins the campaign.
    if (!walk.event("STORY_DIALOG_ACTIII_MISSION_12", 80000) || !walk.send("Tyber_Zann", "Kuat")) return report();
    if (!walk.until([&] { return walk.reached("UNDERWORLD_ACTII_M12_START") && walk.game.battle() != nullptr; }, 3000,
            "the Kuat mission's battle starts") || !walk.event("UNDERWORLD_MISSION_12_COMPLETED", 3000)
        || !walk.event("UNDERWORLD_WINS_THE_GAME", 600)) return report();
    report();
}

// A stock space mission played for two minutes with its own plot and script: Tyber Zann's company starts at the mission's
// planet (the overlay) and goes up into orbit, and the campaign's main plot is replaced by the mission's LINK_TACTICAL with
// the parameters the installed plot gives its start event.
struct MissionCase { std::string_view label, start_event, planet, team; };
void stock_mission(const MissionCase& mission) {
    const Overlay folder{std::filesystem::current_path() / ("stock-mission-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))};
    std::filesystem::create_directories(folder.directory / "xml");
    {
        const auto plain = std::make_shared<const eawr::vfs::Vfs>(must(eawr::vfs::Vfs::mount(base_mounts())));
        auto campaigns = read_text(*plain, "data/xml/campaigns_underworld_story.xml");
        const std::string ryloth = "Underworld, Ryloth, Tyber_Zann_Team_No_Peacebringer";
        const auto at = campaigns.find(ryloth);
        if (at == std::string::npos) throw std::runtime_error("Tyber's starting force is not where the test expects it");
        campaigns.replace(at, ryloth.size(), "Underworld, " + std::string(mission.planet) + ", " + std::string(mission.team));
        write_text(folder.directory / "xml" / "campaigns_underworld_story.xml", campaigns);
        const auto stock = read_text(*plain, "data/xml/story_campaign_underworld.xml");
        const auto begin = stock.find("<Event Name=\"" + std::string(mission.start_event) + "\">");
        const auto end = begin == std::string::npos ? begin : stock.find("</Event>", begin);
        if (end == std::string::npos) throw std::runtime_error(std::string(mission.label) + ": the start event is not in the installed plot");
        const auto body = stock.substr(begin, end - begin);
        std::vector<std::string> params;
        for (int slot = 1; slot <= 14; ++slot) {
            const auto open = "<Reward_Param" + std::to_string(slot) + ">";
            const auto from = body.find(open);
            std::string value;
            if (from != std::string::npos) value = body.substr(from + open.size(), body.find('<', from + open.size()) - from - open.size());
            params.push_back(value);
        }
        write_text(folder.directory / "xml" / "story_campaign_underworld.xml", "<?xml version=\"1.0\" ?>\n<Story>\n"
            + event("Test_Start_Mission", "STORY_ELAPSED", {"1"}, "LINK_TACTICAL", params) + "</Story>\n");
    }
    auto layered = base_mounts();
    layered.insert(layered.begin(), {"stock-mission-overlay", folder.directory, "data", {}});
    const Installed installed(layered);
    const auto plan = installed.plan();
    const auto services = must(cp::prepare_live_campaign_services(*installed.files, installed.loaded.catalog, installed.data, installed.types, plan, "Normal_Default"));
    auto root = must(cp::CampaignRoot::create(plan, services));
    const auto space = must(cp::prepare_stock_space_entry(*installed.files, installed.loaded.catalog, installed.data, installed.types, *root.plan()));
    must(cp::configure_live_campaign_conflicts(root, *installed.files, installed.loaded.catalog, installed.data, installed.types, space));
    auto* game = root.game();
    const auto underworld = installed.player_of(plan, "Underworld");
    eawr::platform::ThreadWorkerAdapter executor(1);
    gc::TypeId team{};
    for (const auto& binding : plan.type_bindings()) if (binding.original_type == mission.team) team = binding.id;
    eawr::sim::EntityId tyber{};
    for (const auto& object : game->galaxy().snapshot()->actor_records())
        if (!object.dead && object.owner == underworld && object.original_type == team) tyber = object.id;
    if (!tyber) throw std::runtime_error(std::string(mission.label) + ": Tyber's company is not at the mission planet");
    gc::SeatId human{};
    for (const auto& seat : installed.options.seats) if (seat.kind == gc::SeatKind::human) human = seat.seat_id;
    must(game->submit({{game->completed_tick(), human, 1}, gc::LaunchFromSurface{{tyber}, 0, 0}}));
    std::vector<std::string> presented, problems;
    bool battled{};
    for (int i = 0; i < 6000; ++i) {
        const auto tick = must(game->step(executor));
        for (const auto& command : tick.battle_presentation)
            if (command.verb == cp::verb_story_presentation && !command.arguments.empty())
                if (const auto* type = std::get_if<std::string>(&command.arguments[0].data)) presented.push_back(*type);
        for (const auto& row : tick.diagnostics)
            if (row.severity == eawr::core::Severity::error && std::find(problems.begin(), problems.end(), row.message) == problems.end())
                problems.push_back(row.message);
        for (const auto& row : tick.battle_scripts) // a script error stops its thread: the mission would stall
            if (row.code == eawr::script::authoritative::codes::script_error && std::find(problems.begin(), problems.end(), row.message) == problems.end())
                problems.push_back(row.message);
        if (const auto* battle = game->battle()) {
            battled = true;
            if (battle->completed_tick() > 3600) break;
        }
        if (tick.result) break;
    }
    expect(battled, std::string(mission.label) + ": the mission's battle is entered");
    expect(std::find(presented.begin(), presented.end(), "ADD_OBJECTIVE") != presented.end(),
        std::string(mission.label) + ": the mission's objectives appear");
    expect(problems.empty(), std::string(mission.label) + ": two minutes of the mission raise no error");
    for (const auto& line : problems) std::cerr << "  " << mission.label << ": " << line << '\n';
}
} // namespace

int main(int argc, char** argv) {
    try {
        const std::string only = argc > 1 ? argv[1] : "";
        if (only.empty()) { story_battle(true); story_battle(false); }
        if (only.empty() || only == "walk") story_walk(true);
        if (only.empty()) story_walk(false);
        if (only.empty() || only == "missions") {
            stock_mission({"Mission 2 (Yavin)", "Underworld_ActI_M02_Start", "Yavin", "Tyber_Zann_Team_No_Peacebringer"});
            stock_mission({"Mission 9 (Carida)", "Underworld_ActII_M09_Start", "Carida", "Tyber_Zann_Team_No_Peacebringer"});
            stock_mission({"Mission 12 (Kuat)", "Underworld_ActII_M12_Start", "Kuat", "Tyber_Zann_Team"});
        }
    } catch (const std::exception& error) { std::cerr << "FAIL: " << error.what() << '\n'; return 1; }
    return galactic_test::failures ? 1 : 0;
}
