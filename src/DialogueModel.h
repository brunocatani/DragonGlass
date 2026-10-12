#pragma once
#include "ConversationState.h"
#include <array>
#include <string>
#include <vector>

namespace dg {
struct Choice {
    std::uint32_t infoId{}, nativeOption{};
    std::string text, prompt;
    bool enabled{true}, said{};
    std::uint32_t challenge{};
    std::int32_t challengeResult{-1};
};
struct DialogueSnapshot {
    Conversation conversation;
    std::string name, spokenText;
    std::vector<Choice> choices;
    std::array<float,3> npcPosition{}, playerPosition{};
    float worldUnitsPerMeter{};
};
}
