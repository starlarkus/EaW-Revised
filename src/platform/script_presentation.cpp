#include "script_presentation.hpp"

#include "eawr/campaign/game_session.hpp"
#include "eawr/core/from_chars.hpp"
#include "eawr/platform/story_request.hpp"
#include "eawr/script/authoritative/letter_box.hpp"
#include "eawr/script/authoritative/story_presentation.hpp"
#include "eawr/script/foc/tactical_ai.hpp"

#include <cctype>
#include <cmath>
#include <string>
#include <system_error>
#include <variant>

namespace eawr::platform::script_presentation {

std::vector<LiveLetterboxRequest> letterbox(std::span<const script::authoritative::ScriptCommand> commands, const std::uint64_t tick) {
    std::vector<LiveLetterboxRequest> made;
    for (const auto& command : commands) {
        if (command.verb != script::authoritative::verb_tactical_letter_box || command.arguments.size() != 2) continue;
        const auto* direction = std::get_if<std::string>(&command.arguments[0].data);
        const auto* text = std::get_if<std::string>(&command.arguments[1].data);
        if (!direction || !text) continue;
        double seconds{};
        const auto parsed = eawr::core::from_chars(text->data(), text->data() + text->size(), seconds);
        if (parsed.ec != std::errc{} || parsed.ptr != text->data() + text->size() || !std::isfinite(seconds) || seconds < 0.0) continue;
        made.push_back({tick, *direction == "in", seconds});
    }
    return made;
}

std::vector<LiveStoryRequest> story(std::span<const script::authoritative::ScriptCommand> commands, const std::uint64_t tick) {
    std::vector<LiveStoryRequest> made;
    for (const auto& command : commands) {
        if (!script::authoritative::is_story_verb(command.verb)) continue;
        if (auto request = parse_story_command(command)) made.push_back({tick, std::move(*request)});
    }
    return made;
}

std::vector<LiveStoryPresentationRequest> lock_controls(std::span<const script::authoritative::ScriptCommand> commands,
    const std::uint64_t tick) {
    std::vector<LiveStoryPresentationRequest> made;
    for (const auto& command : commands) {
        if (command.verb != script::foc::verb_lock_controls || command.arguments.size() != 1) continue;
        if (const auto* flag = std::get_if<bool>(&command.arguments[0].data))
            made.push_back({LiveStoryPresentationRequest::Kind::lock_controls, tick, *flag});
    }
    return made;
}

std::vector<LivePresentationCall> calls(std::span<const script::authoritative::ScriptCommand> commands, const std::uint64_t tick) {
    std::vector<LivePresentationCall> made;
    for (const auto& command : commands) {
        if (command.verb != script::foc::verb_presentation_call || command.arguments.empty()) continue;
        LivePresentationCall call;
        call.tick = tick;
        bool readable = true;
        for (std::size_t at = 0; at < command.arguments.size() && readable; ++at) {
            const auto* word = std::get_if<std::string>(&command.arguments[at].data);
            if (word == nullptr) { readable = false; break; }
            if (at == 0) call.name = *word; else call.arguments.push_back(*word);
        }
        if (readable) made.push_back(std::move(call));
    }
    return made;
}

std::vector<LiveStoryPresentationRequest> story_battle(std::span<const script::authoritative::ScriptCommand> commands,
    std::optional<sim::galactic::story::Goals>& goals, const std::uint64_t tick) {
    namespace st = sim::galactic::story;
    st::FakePresentationSink sink;
    for (const auto& command : commands) {
        if (command.verb != campaign::verb_story_presentation || command.arguments.empty()) continue;
        std::vector<std::string> words;
        for (const auto& argument : command.arguments) {
            const auto* word = std::get_if<std::string>(&argument.data);
            std::string text = word ? *word : std::string{};
            while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.erase(text.begin());
            while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.pop_back();
            words.push_back(std::move(text));
        }
        const auto& type = words.front();
        const auto param = [&words](const std::size_t slot) { return slot + 1 < words.size() ? words[slot + 1] : std::string{}; };
        if (param(0).empty()) continue;
        if (type == "SCREEN_TEXT" || type == "MULTIMEDIA") {
            std::vector<std::string> text;
            for (std::size_t slot = 0; slot < 7; ++slot) text.push_back(param(slot));
            sink.receive({st::Player{}, st::ConsumerRequest{st::Consumer::text, "SCREEN_TEXT", std::move(text)}});
            continue;
        }
        st::ObjectiveReward reward;
        if (type == "ADD_OBJECTIVE") { reward.action = st::ObjectiveAction::add; reward.objective.text_id = param(0); }
        else if (type == "REMOVE_OBJECTIVE") { reward.action = st::ObjectiveAction::remove; reward.identity = param(0); }
        else if (type == "OBJECTIVE_COMPLETE") { reward.action = st::ObjectiveAction::complete; reward.identity = param(0); }
        else if (type == "OBJECTIVE_FAILED") { reward.action = st::ObjectiveAction::fail; reward.identity = param(0); }
        else continue;
        if (!goals) goals.emplace(st::Player{});
        static_cast<void>(goals->apply(reward, sink));
    }
    std::vector<LiveStoryPresentationRequest> made;
    for (auto& event : sink.events) made.push_back({LiveStoryPresentationRequest::Kind::story, tick, false, std::move(event)});
    return made;
}

} // namespace eawr::platform::script_presentation
