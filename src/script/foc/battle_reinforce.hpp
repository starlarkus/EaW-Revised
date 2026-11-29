#pragma once

// TL-25: Reinforce_Unit, the battle native the stock spawn library (PGSpawnUnits) calls to bring units in. The battle
// scheduler pins reinforce_module in its manifest and runs it before every script, as it does DiscreteDistribution.

#include "eawr/core/result.hpp"
#include "eawr/script/authoritative/scheduler.hpp"

#include <string_view>

namespace eawr::script::foc::reinforce {

inline constexpr std::string_view reinforce_module = "EAWR/Battle/Reinforce.lua";

// Reinforce_Unit(type, position, player[, temporary[, obey_zones]]): at least three arguments, a script error otherwise.
// With a position the units are created there as Spawn_Unit creates them, and the call answers a finished block whose
// Result() is their list. With a Boolean in place of the position (the original's reinforcement-pool-only form) it answers
// nothing.
inline constexpr std::string_view reinforce_source = R"LUA(
function Reinforce_Unit(...)
    if arg.n < 3 then
        error("Reinforce_Unit -- Invalid number of parameters.")
    end
    if type(arg[2]) == "boolean" then
        return
    end
    local units = Spawn_Unit(arg[1], arg[2], arg[3])
    local block = {}
    block.IsFinished = function() return true end
    block.Result = function() return units end
    return block
end
)LUA";

inline constexpr std::string_view lua_defined_globals[] = {"Reinforce_Unit"};

[[nodiscard]] inline core::Result<void> register_reinforce(script::authoritative::ScriptScheduler& scheduler) {
    return scheduler.register_prelude(reinforce_module);
}

} // namespace eawr::script::foc::reinforce
