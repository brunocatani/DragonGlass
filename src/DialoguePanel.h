#pragma once
#include "DialogueModel.h"
#include "RPSUIFrameworkApi.h"
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>

namespace dg {
inline constexpr unsigned panelPixelWidth=1120, panelPixelHeight=400;
// One context per registered panel. The game thread owns registration and
// immutable snapshots; only the render callback touches the graphics state.
// Destroy only after the framework's safe retirement returns Ok.
class DialoguePanel final {
public:
    DialoguePanel();
    ~DialoguePanel();
    DialoguePanel(const DialoguePanel&)=delete;
    DialoguePanel& operator=(const DialoguePanel&)=delete;
    void publish(std::shared_ptr<const DialogueSnapshot> value) noexcept;
    std::optional<Selection> takeSelection() noexcept;
    static void RPSUI_CALL render(const rpsui::sdk::PanelRenderFrameV1*,void*) noexcept;
    [[nodiscard]] bool failed() const noexcept {return failed_.load();}
private:
    struct Graphics;
    std::unique_ptr<Graphics> graphics_;
    std::atomic<std::shared_ptr<const DialogueSnapshot>> snapshot_;
    std::mutex commandMutex_;
    std::optional<Selection> selection_;
    std::atomic_bool failed_{};
};
}
