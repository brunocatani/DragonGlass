#pragma once

#include <cstdint>
#include <optional>

namespace dg {
using SessionId = std::uint64_t;

// Game-thread state. UI commands carry both the session and its choice revision;
// retaining a panel never grants permission to dispatch an old engine choice.
struct Selection {
    SessionId session{};
    std::uint64_t revision{};
    std::uint32_t option{};
};

enum class Stage { Waiting, Speaking, Suspended, Ended };

struct Conversation {
    SessionId id{};
    std::uint32_t actorId{}, sceneId{}, actionId{};
    std::int32_t phase{-1};
    std::uint64_t revision{1};
    Stage stage{Stage::Suspended};
    bool valid{true};
};

struct Handoff {
    SessionId suspend{}, resume{};
    bool operator==(const Handoff&) const = default;
};

class ConversationState final {
public:
    [[nodiscard]] SessionId active() const noexcept { return active_; }
    [[nodiscard]] SessionId focused() const noexcept { return focused_; }

    void focus(SessionId id) noexcept { focused_ = id; }

    // Speaking is an in-flight native exchange. Focus/input move immediately,
    // but native ownership transfers only once the current exchange is quiescent.
    [[nodiscard]] std::optional<Handoff> next(const Conversation* current,
        const Conversation* desired) const noexcept
    {
        const auto target = desired && desired->valid && desired->stage != Stage::Ended &&
            desired->id == focused_ ? desired->id : 0;
        if (target == active_) return std::nullopt;
        if (current && current->id == active_ && current->valid && current->stage == Stage::Speaking)
            return std::nullopt;
        return Handoff{active_, target};
    }

    // Commit only after the native adapter confirms both halves of the handoff.
    // On a failed resume the caller commits {old,0}; the old session remains
    // suspended and no stale scene is advertised as active.
    bool commit(Handoff applied) noexcept
    {
        if (applied.suspend != active_) return false;
        active_ = applied.resume;
        pending_.reset();
        return true;
    }

    [[nodiscard]] bool select(const Conversation& conversation, Selection value) noexcept
    {
        if (!conversation.valid || conversation.stage != Stage::Waiting ||
            value.session != conversation.id || value.revision != conversation.revision ||
            value.session != focused_ || value.session != active_ || pending_) return false;
        pending_ = value;
        return true;
    }

    [[nodiscard]] std::optional<Selection> take(const Conversation& conversation) noexcept
    {
        auto value = pending_;
        pending_.reset();
        if (!value || !conversation.valid || conversation.stage != Stage::Waiting ||
            value->session != active_ || value->session != focused_ ||
            value->session != conversation.id || value->revision != conversation.revision)
            return std::nullopt;
        return value;
    }

    void forget(SessionId id) noexcept
    {
        if (id == active_) active_ = 0;
        if (id == focused_) focused_ = 0;
        if (pending_ && pending_->session == id) pending_.reset();
    }
    void reset() noexcept { *this = {}; }

private:
    SessionId active_{}, focused_{};
    std::optional<Selection> pending_;
};
}
