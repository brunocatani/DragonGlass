#pragma once
#include "DialogueModel.h"
#include "PanelSettings.h"
#include <RPS_UI_Framework/Framework.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>

namespace dg {
// The panel's layout and shape. RPS UI picks the texture's resolution in the
// game; the desktop preview and tests render the layout at 1.2 pixels a unit.
inline constexpr unsigned panelLayoutWidth=1120, panelLayoutHeight=400;
inline constexpr unsigned panelPixelWidth=1344, panelPixelHeight=480;
// RPS UI owns the panel's ImGui context and renders it. The game thread owns
// registration and immutable snapshots; only the setup and draw callbacks
// touch the render-thread state. Destroy only after the framework's safe
// retirement returns Ok.
class DialoguePanel final {
public:
    DialoguePanel();
    ~DialoguePanel();
    DialoguePanel(const DialoguePanel&)=delete;
    DialoguePanel& operator=(const DialoguePanel&)=delete;
    void publish(std::shared_ptr<const DialogueSnapshot> value) noexcept;
    std::optional<Selection> takeSelection() noexcept;
    std::optional<SkipRequest> takeSkip() noexcept;
    static void RPSUI_CALL setup(const rpsui::api::framework::PanelSetup*,void*) noexcept;
    static void RPSUI_CALL draw(const rpsui::api::framework::PanelDrawFrame*,void*) noexcept;
    // Fills the drawing part of a registration: sizes, ImGui build, callbacks
    // and this panel as their user data. The caller sets identity, physical
    // size, flags and sort order.
    void describe(rpsui::api::framework::PanelRegistration& registration) noexcept;
    [[nodiscard]] bool failed() const noexcept {return failed_.load();}
    // Game thread sets, render thread reads. Rows accept input only when opaque,
    // so a panel fading in or out can never confirm a response.
    void setOpacity(float value) noexcept {opacity_.store(value,std::memory_order_release);}
    // Game thread sets, render thread reads. The choice gaze control highlights, or -1;
    // the pointer's hover replaces it while the pointer is on the panel.
    void setHighlight(int index) noexcept {highlight_.store(index,std::memory_order_release);}
    void setStyle(PanelStyle value) noexcept {style_.store(value,std::memory_order_release);}
    void setTheme(PanelTheme value) noexcept {theme_.store(value,std::memory_order_release);}
private:
    struct Graphics;
    std::unique_ptr<Graphics> graphics_;
    std::atomic<std::shared_ptr<const DialogueSnapshot>> snapshot_;
    std::mutex commandMutex_;
    std::optional<Selection> selection_;
    std::optional<SkipRequest> skip_;
    std::atomic_bool failed_{};
    std::atomic<float> opacity_{1.f};
    std::atomic<int> highlight_{-1};
    std::atomic<PanelStyle> style_{PanelStyle::PipBoy};
    std::atomic<PanelTheme> theme_{PanelTheme::NewVegas};
};
}
