#pragma once

#include "rufus/core/tipos.hpp"

#include <ftxui/component/component.hpp>

#include <functional>

namespace rufus::ui {

// =============================================================================
// CONTRATO ASIGNADO A INTEGRANTE B (Fase B2)
// Archivo de implementacion: src/ui/modal_confirmacion.cpp
// =============================================================================
struct DatosModalConfirmacion {
    DispositivoUsb dispositivo;
    InfoImagen imagen;
    ConfiguracionFormato config;
    ResultadoValidacion validacion;
};

// Crea el modal de confirmacion destructiva en FTXUI:
// - Muestra resumen final (dispositivo, modelo/serie/capacidad, imagen y config).
// - Advierte explicitamente que se sobrescribira todo el contenido del USB.
// - Exige escribir exactamente "BORRAR" antes de habilitar [Confirmar].
// - Boton [Cancelar] siempre disponible.
ftxui::Component crear_modal_confirmacion(
    std::function<DatosModalConfirmacion()> obtener_datos,
    std::function<void()> al_confirmar,
    std::function<void()> al_cancelar);

} // namespace rufus::ui
