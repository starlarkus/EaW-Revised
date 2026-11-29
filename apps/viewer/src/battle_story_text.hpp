#pragma once

#include "galactic/story_text_layout.hpp"
#include "galactic/story_text_state.hpp"
#include "ui/tactical_hud.hpp"
#include "eawr/presentation/ui/layout.hpp"
#include "eawr/sim/galactic/story_goals.hpp"

#include <functional>
#include <string>

namespace godot { class CanvasLayer; class Control; class Node; class VBoxContainer; }

namespace eawr::presentation::godot_backend {

// A story battle's objectives and screen text (WST-47/48), the battle twin of the galactic StoryTextWidget: it mirrors the
// events the campaign's battle feed publishes and owns no battle state. The screen text rows follow WGP-207/208 with the
// tactical HUD's tutorial text look; the objective list is placeholder chrome (plain labels down the left, scaled with the
// window). Text ids are resolved by the caller; a missing id shows as itself.
class BattleStoryText final {
public:
    void apply(const sim::galactic::story::PresentationEvent& event);
    // What the rows need from the battle view this frame.
    struct Frame final {
        const TacticalHud::StoryTextLook* look{}; // null: the rows are not drawn
        presentation::ui::ReferenceSpace space;
        bool cinematic{};
        const viewer::galactic::StoryTextColours* colours{};
    };
    // Counts the timed lines down and redraws when the list, the lines or the frame's size changed. The overlay is built on
    // `host` once.
    void service(godot::Node& host, const std::function<std::string(const std::string&)>& resolve, double seconds, const Frame& frame);

private:
    viewer::galactic::StoryTextState model_;
    std::string drawn_;
    godot::CanvasLayer* layer_{};
    godot::VBoxContainer* objectives_{};
    godot::Control* rows_{};
    godot::Control* back_{};
};

} // namespace eawr::presentation::godot_backend
