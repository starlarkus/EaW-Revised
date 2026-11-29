#pragma once

#include "galactic/story_text_state.hpp"
#include "eawr/sim/galactic/story_goals.hpp"

#include <functional>
#include <string>

namespace godot { class CanvasLayer; class Node; class VBoxContainer; }

namespace eawr::presentation::godot_backend {

// A story battle's objectives and screen text (WST-47/48), the battle twin of the galactic StoryTextWidget: it mirrors the
// events the campaign's battle feed publishes, owns no battle state and draws plain labels in fixed corners (placeholder
// chrome, like the galactic one). Text ids are resolved by the caller; a missing id shows as itself.
class BattleStoryText final {
public:
    void apply(const sim::galactic::story::PresentationEvent& event);
    // Counts the timed lines down and redraws when the list or the lines changed. The overlay is built on `host` once.
    void service(godot::Node& host, const std::function<std::string(const std::string&)>& resolve, double seconds);

private:
    viewer::galactic::StoryTextState model_;
    std::string drawn_;
    godot::CanvasLayer* layer_{};
    godot::VBoxContainer* objectives_{};
    godot::VBoxContainer* lines_{};
};

} // namespace eawr::presentation::godot_backend
