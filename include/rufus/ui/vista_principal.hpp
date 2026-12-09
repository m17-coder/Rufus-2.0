#pragma once

#include "rufus/ui/estado_app.hpp"

#include <ftxui/component/component.hpp>
#include <functional>

namespace rufus::ui {

ftxui::Component crear_vista_principal(
    EstadoApp& estado,
    std::function<void()> al_abrir_explorador,
    std::function<void()> al_solicitar_inicio,
    std::function<void()> al_salir);

} // namespace rufus::ui
