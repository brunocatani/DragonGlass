#pragma once
#include "DialogueModel.h"
#include <RPS_UI_Framework/Framework.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>

namespace dg {
// RPS accepts textures at least 640 x 480. Keep the approved logical layout
// and physical aspect unchanged while rendering it into a supported texture.
inline constexpr unsigned panelLayoutWidth=1120, panelLayoutHeight=400;
inline constexpr unsigned panelPixelWidth=1344, panelPixelHeight=480;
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
    std::optional<SkipRequest> takeSkip() noexcept;
    static void RPSUI_CALL render(const rpsui::api::framework::PanelRenderFrame*,void*) noexcept;
    [[nodiscard]] bool failed() const noexcept {return failed_.load();}
    // Game thread sets, render thread reads. Rows accept input only when opaque,
    // so a panel fading in or out can never confirm a response.
    void setOpacity(float value) noexcept {opacity_.store(value,std::memory_order_release);}
private:
    struct Graphics;
    std::unique_ptr<Graphics> graphics_;
    std::atomic<std::shared_ptr<const DialogueSnapshot>> snapshot_;
    std::mutex commandMutex_;
    std::optional<Selection> selection_;
    std::optional<SkipRequest> skip_;
    std::atomic_bool failed_{};
    std::atomic<float> opacity_{1.f};
};
}
