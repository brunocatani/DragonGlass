#pragma once
#include "DialogueModel.h"
#include <optional>

namespace dg::native {
// Borrow engine pointers only within each game-thread call. Durable state is
// actor/scene/action identity and value snapshots, never a saved engine pointer.
struct Identity {
    std::uint32_t actorId{},sceneId{},actionId{};
    std::int32_t phase{-1};
    bool operator==(const Identity&) const = default;
};
enum class ReadStage : std::uint32_t {
    Ready, NotInitialized, Player, Manager, Speaker, Scene, Actions, Action,
    TopicInfo, SharedInfo, Response, Text, SpeechProcess, SpeechItem, SpeechResponse
};
struct ReadResult {
    ReadStage stage{ReadStage::NotInitialized};
    std::optional<DialogueSnapshot> snapshot;
};
struct Observation {
    Identity identity;
    Stage stage{Stage::Ended};
    std::array<float,3> npcPosition{},playerPosition{};
    std::uint64_t speechKey{};
    ReadStage readStage{ReadStage::Ready};
};
struct EntryDiagnostic {
    std::uint32_t playerScene{},speaker{},speakerScene{},presentedScene{};
    std::uint32_t pendingActor{},pendingScene{};
    std::uint32_t sceneFlags{};
    std::int32_t phase{-1};
    bool managerActive{},inputLayer{},vanillaMenuOpen{};
    ReadStage stage{ReadStage::NotInitialized};
    bool operator==(const EntryDiagnostic&) const = default;
};
EntryDiagnostic entryDiagnostic();
void releasePresentation(std::uint32_t sceneId) noexcept;
bool initialize() noexcept;
std::optional<Observation> observeCurrent();
std::optional<Observation> observe(const Identity& identity);
std::optional<std::uint32_t> nearbyCandidate(std::size_t& cursor,float leaveDistanceMeters);
enum class BeginResult { Ineligible, Busy, Started };
BeginResult begin(std::uint32_t actorId);
bool entryPending() noexcept;
bool completeEntry(bool providerReady,float leaveDistanceMeters);
bool serviceCurrent(const Identity& identity,bool allowInput);
std::optional<double> distanceMeters(std::uint32_t actorId);
std::uint32_t currentSceneId() noexcept;
ReadResult current();
ReadResult inspect(const Identity& identity);
bool select(const Identity& identity,std::uint32_t nativeOption,std::uint32_t expectedInfo);
bool skip(const Identity& identity,std::uint64_t expectedSpeech);
bool installHooks() noexcept;
void setPresentationReady(bool ready) noexcept;
bool suspend(const Identity& identity);
bool resume(const Identity& identity);
bool leave(const Identity& identity);
void setOwnedPause(std::uint32_t sceneId,bool paused) noexcept;
void resetOwnedPauses() noexcept;
std::uint32_t takeStopRequest() noexcept;
bool completeStop(const Identity& identity);
}
