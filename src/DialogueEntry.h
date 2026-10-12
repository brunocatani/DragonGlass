#pragma once
#include <cstdint>

namespace dg {
// A speaker's scene is only an entry candidate. Native manager startup must
// continue until the PLAYER is attached and DG has presented that exact scene.
// In particular, UI-provider readiness alone never transfers scene ownership.
constexpr bool ownsNativeDialogueUpdate(bool providerReady,std::uint32_t playerScene,
    std::uint32_t presentedScene) noexcept {
    return providerReady && playerScene!=0 && playerScene==presentedScene;
}
// Startup owns an actor/scene pair, never the global dialogue manager. A quest
// or manual interaction replacing either identity immediately ends that lease.
constexpr bool ownsDialogueEntry(std::uint32_t actor,std::uint32_t scene,
    std::uint32_t speaker,std::uint32_t playerScene) noexcept {
    return actor && scene && (!speaker || speaker==actor) && (!playerScene || playerScene==scene);
}
constexpr bool entryExpired(std::uint64_t elapsedMilliseconds,bool speaking) noexcept {
    return elapsedMilliseconds>=10000 && !speaking;
}
// A parked scene can be reasserted on the player after DG detached its speaker.
// This is not an active exchange. Only DG's parked identity, with no native or
// pending presentation owner, may be detached without executing a scene exit.
constexpr bool detachedParkedContext(std::uint32_t playerScene,bool ownedPause,
    std::uint32_t speaker,bool managerActive,std::uint32_t presentedScene,bool starting) noexcept {
    return playerScene && ownedPause && !speaker && !managerActive && !presentedScene && !starting;
}
}
