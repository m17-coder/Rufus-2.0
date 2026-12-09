#pragma once

#include "rufus/core/tipos.hpp"

#include <ftxui/component/component.hpp>

#include <functional>

namespace rufus::ui {

// =============================================================================
// CONTRATO ASIGNADO A INTEGRANTE B (Fase B2)
// Archivo de implementacion: src/ui/vista_resultado.cpp
// =============================================================================
// Crea la pantalla de resultado final en FTXUI:
// - Muestra exito SOLO si estado == Exito && sincronizado && verificado.
// - En error o cancelacion, detalla el motivo e indica explicitamente que la USB
//   quedo incompleta / no utilizable.
ftxui::Component crear_vista_resultado(
    std::function<ResultadoOperacion()> obtener_resultado,
    std::function<void()> al_volver_inicio,
    std::function<void()> al_salir);

} // namespace rufus::ui
