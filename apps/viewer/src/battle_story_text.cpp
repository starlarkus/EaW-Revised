#include "battle_story_text.hpp"

#include <godot_cpp/classes/canvas_layer.hpp>
#include <godot_cpp/classes/label.hpp>
#include <godot_cpp/classes/v_box_container.hpp>
#include <godot_cpp/variant/color.hpp>
#include <godot_cpp/variant/string.hpp>

namespace eawr::presentation::godot_backend {
namespace {
void clear(godot::VBoxContainer& column) {
    for (int i = column.get_child_count() - 1; i >= 0; --i) {
        auto* child = column.get_child(i);
        column.remove_child(child);
        child->queue_free();
    }
}
void add_label(godot::VBoxContainer& column, const std::string& text, const godot::Color& colour) {
    auto* label = memnew(godot::Label);
    label->set_text(godot::String::utf8(text.c_str()));
    label->add_theme_color_override("font_color", colour);
    label->add_theme_color_override("font_outline_color", godot::Color(0, 0, 0));
    label->add_theme_constant_override("outline_size", 4);
    label->set_autowrap_mode(godot::TextServer::AUTOWRAP_WORD_SMART);
    label->set_custom_minimum_size(godot::Vector2(520, 0));
    label->set_mouse_filter(godot::Control::MOUSE_FILTER_IGNORE);
    column.add_child(label);
}
} // namespace

void BattleStoryText::apply(const sim::galactic::story::PresentationEvent& event) { static_cast<void>(model_.apply(event)); }

void BattleStoryText::service(godot::Node& host, const std::function<std::string(const std::string&)>& resolve, const double seconds) {
    if (!layer_) {
        layer_ = memnew(godot::CanvasLayer);
        layer_->set_layer(30);
        host.add_child(layer_);
        objectives_ = memnew(godot::VBoxContainer);
        objectives_->set_position(godot::Vector2(24, 96));
        objectives_->set_mouse_filter(godot::Control::MOUSE_FILTER_IGNORE);
        layer_->add_child(objectives_);
        lines_ = memnew(godot::VBoxContainer);
        lines_->set_position(godot::Vector2(24, 360));
        lines_->set_mouse_filter(godot::Control::MOUSE_FILTER_IGNORE);
        layer_->add_child(lines_);
    }
    model_.advance(seconds);
    std::string signature;
    if (model_.objectives_visible()) for (const auto& row : model_.objectives())
        signature += "O" + std::to_string(row.number) + ":" + std::to_string(static_cast<int>(row.status)) + ":" + row.text_id + ";";
    for (const auto& line : model_.lines()) signature += "L" + std::to_string(line.identity) + ";";
    if (signature == drawn_) return;
    drawn_ = std::move(signature);
    clear(*objectives_);
    clear(*lines_);
    using Status = sim::galactic::story::ObjectiveStatus;
    if (model_.objectives_visible()) for (const auto& row : model_.objectives()) {
        const auto colour = row.status == Status::complete ? godot::Color(0.4F, 0.9F, 0.4F)
            : row.status == Status::failed ? godot::Color(0.9F, 0.35F, 0.35F) : godot::Color(1, 1, 1);
        add_label(*objectives_, std::to_string(row.number) + ". " + resolve(row.text_id), colour);
    }
    for (const auto& line : model_.lines()) add_label(*lines_, resolve(line.text_id), godot::Color(1, 0.95F, 0.7F));
}

} // namespace eawr::presentation::godot_backend
