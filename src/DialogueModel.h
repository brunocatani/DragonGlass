#pragma once
#include "ConversationState.h"
#include <array>
#include <string>
#include <vector>

namespace dg {
struct Choice {
    // nativeOption is the engine slot (0-3) the response is submitted through.
    // An XDI scene lists every player INFO; extendedIndex is its XDI option ID
    // (the value XDI_Result globals receive), -1 for a native four-slot choice.
    std::uint32_t infoId{}, nativeOption{};
    std::int32_t extendedIndex{-1};
    std::string text, prompt;
    bool enabled{true}, said{};
    std::uint32_t challenge{};
    std::int32_t challengeResult{-1};
};
struct DialogueSnapshot {
    Conversation conversation;
    std::uint64_t speechKey{};
    std::string name, spokenText;
    std::vector<Choice> choices;
    std::array<float,3> npcPosition{}, playerPosition{};
    float worldUnitsPerMeter{};
};
struct SkipRequest {
    SessionId session{};
    std::uint64_t revision{},speechKey{};
};
}
