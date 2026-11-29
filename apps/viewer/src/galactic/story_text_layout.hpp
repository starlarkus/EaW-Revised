#pragma once

#include "story_text_state.hpp"

#include "eawr/core/text.hpp"
#include "eawr/data/tag_trace.hpp"
#include "eawr/data/xml.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace eawr::viewer::galactic {

// WGP-208: a screen text line's colour, as 8-bit red, green and blue. A line names one of the game constants' text colours
// by its style word (none: the speech colour); an authored colour replaces the red, green and blue of that.
struct StoryTextColours final {
    using Rgb = std::array<std::uint8_t, 3>;
    std::optional<Rgb> speech, hint, system, task; // absent when the game constants do not author it

    [[nodiscard]] static StoryTextColours load(const data::XmlNode& constants) {
        StoryTextColours out;
        const auto read = [&](std::string_view tag) -> std::optional<Rgb> {
            const data::XmlNode* found{};
            for (const auto& child : constants.children)
                if (core::iequals(child.name, tag)) found = &child;
            if (!found) return std::nullopt;
            const auto channels = StoryTextState::colour(core::trim_view(found->raw_text, core::xml_whitespace));
            if (!channels) return std::nullopt;
            data::tag_trace::used(found);
            return channel_bytes(*channels);
        };
        out.speech = read("Speech_Text_Color");
        out.hint = read("Hint_Text_Color");
        out.system = read("System_Text_Color");
        out.task = read("Task_Text_Color");
        return out;
    }

    // The line's colour, or nothing when neither the line nor the constants give one (the caller draws its default).
    [[nodiscard]] std::optional<Rgb> of(const StoryTextState::Line& line) const {
        std::optional<Rgb> base = speech;
        switch (line.style) {
        case StoryTextState::Style::hint: base = hint; break;
        case StoryTextState::Style::system: base = system; break;
        case StoryTextState::Style::task: base = task; break;
        case StoryTextState::Style::plain: break;
        }
        if (line.colour) return channel_bytes(*line.colour);
        return base;
    }

private:
    // Each channel is taken as a whole number and kept to its low eight bits, as a byte cast keeps them.
    [[nodiscard]] static Rgb channel_bytes(const std::array<float, 3>& channels) {
        Rgb out{};
        for (std::size_t i = 0; i < out.size(); ++i)
            out[i] = static_cast<std::uint8_t>(static_cast<std::int64_t>(channels[i]) & 0xff);
        return out;
    }
};

// WGP-207: where a story's screen text lines sit, the same on the galaxy map and in a battle. The lines run down from the
// screen's top-left corner, one row per wrapped line, over one dark backing panel that is as high as the rows. Sizes are in
// the reference units of UI-L1 (`scale` screen pixels each); the line height and the panel width come from the command
// bar's tutorial text components (their authored sizes), so a mod that changes them moves the text the same way.
struct StoryTextMetrics final {
    double line_height{}; // the tutorial text component's height: the distance between two rows
    double back_width{};  // the tutorial text backing component's width
};

struct StoryTextPlacement final {
    double left{};         // screen pixels from the left edge to each row's text
    double first_centre{}; // screen pixels from the top edge to the first row's vertical centre
    double step{};         // screen pixels from one row's centre to the next
    double wrap{};         // screen pixels: the widest a row may be before the text wraps to the next one
    double back_left{}, back_top{}, back_width{}, back_height{}; // the backing panel; no height without rows
};

// `cinematic`: while a cinematic holds the screen the rows and the panel span the whole screen width instead of the panel's
// authored width. `screen_width` is in screen pixels.
[[nodiscard]] inline StoryTextPlacement story_text_placement(const StoryTextMetrics& metrics, double scale, double screen_width,
                                                             bool cinematic, std::size_t rows) noexcept {
    StoryTextPlacement out;
    if (!(scale > 0.0)) return out;
    constexpr double inset = 5.0, drop = 10.0;           // reference units from the corner to the first row
    constexpr double wrap_margin = 9.0, back_extra = 5.0; // reference units
    constexpr double back_shift = 3.0, back_pad = 4.0;    // screen pixels
    const double width_units = cinematic ? screen_width / scale : metrics.back_width;
    out.left = std::round(inset * scale);
    out.first_centre = std::floor(drop * scale) + 0.5;
    out.step = metrics.line_height * scale;
    out.wrap = std::max(0.0, (width_units - wrap_margin) * scale);
    if (rows == 0) return out;
    out.back_left = back_shift;
    out.back_width = (cinematic ? width_units : metrics.back_width + back_extra) * scale;
    out.back_height = static_cast<double>(rows) * out.step + back_pad;
    out.back_top = (drop - metrics.line_height / 2.0) * scale - back_pad / 2.0;
    return out;
}

} // namespace eawr::viewer::galactic
