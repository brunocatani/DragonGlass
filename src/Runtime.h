#pragma once
#include <cstdint>
namespace F4SE { class SerializationInterface; }
namespace dg {
struct PanelSettings;
void configurePanel(const PanelSettings& settings);
bool startRuntime();
void beginLoad() noexcept;
void finishLoad(bool success) noexcept;
void beforeSave() noexcept;
void afterSave() noexcept;
void save(const F4SE::SerializationInterface*);
void load(const F4SE::SerializationInterface*);
}
