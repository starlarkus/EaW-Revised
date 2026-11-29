#include "battle_story_text.hpp"

#include <godot_cpp/classes/canvas_layer.hpp>
#include <godot_cpp/classes/color_rect.hpp>
#include <godot_cpp/classes/label.hpp>
#include <godot_cpp/classes/text_paragraph.hpp>
#include <godot_cpp/classes/text_server.hpp>
#include <godot_cpp/classes/texture_rect.hpp>
#include <godot_cpp/classes/v_box_container.hpp>
#include <godot_cpp/variant/color.hpp>
#include <godot_cpp/variant/string.hpp>

#include <algorithm>

namespace eawr::presentation::godot_backend {
namespace {
// The objective list's placeholder column, in reference units (UI-L1) so it keeps its place as the window changes size.
constexpr float column_units = 420.0F;
constexpr float margin_units = 24.0F;

void clear(godot::Control& parent) {
    for (int i = parent.get_child_count() - 1; i >= 0; --i) {
        auto* child = parent.get_child(i);
        parent.remove_child(child);
        child->queue_free();
    }
}
godot::Label* add_label(godot::Control& parent, const godot::String& text, const godot::Color& colour) {
    auto* label = memnew(godot::Label);
    label->set_text(text);
    label->add_theme_color_override("font_color", colour);
    label->set_mouse_filter(godot::Control::MOUSE_FILTER_IGNORE);
    parent.add_child(label);
    return label;
}
} // namespace

void BattleStoryText::apply(const sim::galactic::story::PresentationEvent& event) { static_cast<void>(model_.apply(event)); }

void BattleStoryText::service(godot::Node& host, const std::function<std::string(const std::string&)>& resolve, const double seconds,
                              const Frame& frame) {
    if (!layer_) {
        layer_ = memnew(godot::CanvasLayer);
        layer_->set_layer(30);
        host.add_child(layer_);
        objectives_ = memnew(godot::VBoxContainer);
        objectives_->set_mouse_filter(godot::Control::MOUSE_FILTER_IGNORE);
        layer_->add_child(objectives_);
        rows_ = memnew(godot::Control);
        rows_->set_mouse_filter(godot::Control::MOUSE_FILTER_IGNORE);
        layer_->add_child(rows_);
    }
    // WGP-207: the backing is the look's blank texture in its colour, or a plain dark panel of the same opacity.
    if (!back_ && frame.look) {
        if (frame.look->back.is_valid()) {
            auto* rect = memnew(godot::TextureRect);
            rect->set_texture(frame.look->back);
            rect->set_expand_mode(godot::TextureRect::EXPAND_IGNORE_SIZE);
            rect->set_stretch_mode(godot::TextureRect::STRETCH_SCALE);
            rect->set_modulate(frame.look->back_colour);
            back_ = rect;
        } else {
            auto* rect = memnew(godot::ColorRect);
            rect->set_color(godot::Color(0, 0, 0, frame.look->back_colour.a));
            back_ = rect;
        }
        back_->set_mouse_filter(godot::Control::MOUSE_FILTER_IGNORE);
        back_->hide();
        layer_->add_child(back_);
        layer_->move_child(back_, 0);
    }
    model_.advance(seconds);
    const auto width = frame.space.viewport.width, height = frame.space.viewport.height;
    std::string signature = std::to_string(width) + "x" + std::to_string(height) + (frame.cinematic ? "c;" : ";");
    if (model_.objectives_visible()) for (const auto& row : model_.objectives())
        signature += "O" + std::to_string(row.number) + ":" + std::to_string(static_cast<int>(row.status)) + ":" + row.text_id + ";";
    for (const auto& line : model_.lines()) signature += "L" + std::to_string(line.identity) + ";";
    if (signature == drawn_) return;
    drawn_ = std::move(signature);
    clear(*objectives_);
    clear(*rows_);
    const auto scale = static_cast<float>(frame.space.scale);
    const auto font_height = presentation::ui::font_screen_height(frame.space);
    const auto column = column_units * scale, margin = margin_units * scale;
    objectives_->set_position({margin, 4.0F * margin});
    objectives_->set_size({column, 0.0F});
    using Status = sim::galactic::story::ObjectiveStatus;
    if (model_.objectives_visible()) for (const auto& row : model_.objectives()) {
        const auto colour = row.status == Status::complete ? godot::Color(0.5F, 0.5F, 0.5F)
            : row.status == Status::failed ? godot::Color(1.0F, 0.0F, 0.0F) : godot::Color(1, 1, 1);
        auto* label = add_label(*objectives_, godot::String::utf8((std::to_string(row.number) + ". " + resolve(row.text_id)).c_str()), colour);
        label->add_theme_color_override("font_outline_color", godot::Color(0, 0, 0));
        label->add_theme_constant_override("outline_size", 1);
        label->add_theme_font_size_override("font_size", std::max(1, presentation::ui::font_pixel_height(8, font_height)));
        label->set_autowrap_mode(godot::TextServer::AUTOWRAP_WORD_SMART);
        label->set_custom_minimum_size({column, 0});
    }
    if (!frame.look || !(frame.space.scale > 0.0)) {
        if (back_) back_->hide();
        return;
    }
    const auto& look = *frame.look;
    const viewer::galactic::StoryTextMetrics metrics{look.line_height, look.back_width};
    const int pixels = std::max(1, presentation::ui::font_pixel_height(look.face.point_size, font_height));
    const auto wrap = viewer::galactic::story_text_placement(metrics, frame.space.scale, width, frame.cinematic, 0).wrap;
    std::vector<godot::Label*> placed;
    for (const auto& line : model_.lines()) {
        const auto rgb = frame.colours ? frame.colours->of(line) : std::nullopt;
        const auto colour = rgb ? godot::Color((*rgb)[0] / 255.0F, (*rgb)[1] / 255.0F, (*rgb)[2] / 255.0F) : godot::Color(1, 1, 1);
        const auto text = godot::String::utf8(resolve(line.text_id).c_str());
        godot::Ref<godot::TextParagraph> paragraph;
        paragraph.instantiate();
        paragraph->set_width(static_cast<float>(wrap));
        paragraph->set_break_flags(godot::TextServer::BREAK_MANDATORY | godot::TextServer::BREAK_WORD_BOUND
            | godot::TextServer::BREAK_ADAPTIVE);
        paragraph->add_string(text, look.font, pixels);
        for (int i = 0; i < paragraph->get_line_count(); ++i) {
            const auto range = paragraph->get_line_range(i);
            auto wrapped = text.substr(range.x, range.y - range.x);
            while (wrapped.ends_with("\n") || wrapped.ends_with("\r")) wrapped = wrapped.substr(0, wrapped.length() - 1);
            auto* label = add_label(*rows_, wrapped, colour);
            label->add_theme_font_override("font", look.font);
            label->add_theme_font_size_override("font_size", pixels);
            if (look.outline) {
                label->add_theme_color_override("font_outline_color", godot::Color(0, 0, 0));
                label->add_theme_constant_override("outline_size", 1);
            }
            label->set_vertical_alignment(godot::VERTICAL_ALIGNMENT_CENTER);
            placed.push_back(label);
        }
    }
    const auto at = viewer::galactic::story_text_placement(metrics, frame.space.scale, width, frame.cinematic, placed.size());
    for (std::size_t index = 0; index < placed.size(); ++index) {
        placed[index]->set_position({static_cast<float>(at.left),
            static_cast<float>(at.first_centre + at.step * static_cast<double>(index) - at.step / 2.0)});
        placed[index]->set_size({static_cast<float>(at.wrap), static_cast<float>(at.step)});
    }
    if (back_) {
        back_->set_position({static_cast<float>(at.back_left), static_cast<float>(at.back_top)});
        back_->set_size({static_cast<float>(at.back_width), static_cast<float>(at.back_height)});
        back_->set_visible(!placed.empty());
    }
}

} // namespace eawr::presentation::godot_backend
