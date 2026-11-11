#pragma once
#include "DialogueModel.h"
#include <memory>

namespace dg::preview {
struct Session {
    std::shared_ptr<const DialogueSnapshot> snapshot;
    float distance{2.f};
    bool open{true},leaving{};
    // Ended with grip: not greeted again until the player leaves its radius.
    bool dismissed{};
};
// Fictional scene data. Ownership/selection uses the production reducer;
// only native scene execution and gaze are simulated. One conversation exists
// at a time, with the NPC the player looks at. No game, INI or save-file access.
class Model {
public:
    Model();
    void reset();
    void focus(int index);
    void look(int index);
    int looked() const {return looked_;}
    bool select(int index,Selection selection);
    bool skip(int index,SkipRequest request);
    void finishReply();
    void dismiss(int index);
    void distance(int index,float meters);
    const Session& session(int index) const {return sessions_.at(index);}
    int focused() const;
    int speaking() const;
    unsigned selections() const {return selections_;}
private:
    void update();
    void stage(int index,Stage value);
    void close(int index);
    void open(int index);
    int index(SessionId id) const;
    ConversationState controls_;
    std::array<Session,2> sessions_;
    SessionId nextId_{1};
    int looked_{0};
    unsigned selections_{};
};
}
