#pragma once

#include <ftxui/component/component.hpp>

#include <functional>
#include <string>

namespace rufus::ui {

// =============================================================================
// CONTRATO ASIGNADO A INTEGRANTE B (Fase B2)
// Archivo de implementacion: src/ui/explorador_archivos.cpp
// =============================================================================
// Crea un selector/explorador interactivo en FTXUI filtrado a .iso, .img y .raw.
ftxui::Component crear_modal_explorador_archivos(
    const std::string& directorio_inicial,
    std::function<void(const std::string& ruta_seleccionada)> al_seleccionar,
    std::function<void()> al_cancelar);

} // namespace rufus::ui
