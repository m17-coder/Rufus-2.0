#pragma once

#include "rufus/ui/estado_app.hpp"

#include <ftxui/component/component.hpp>
#include <functional>

namespace rufus::ui {

ftxui::Component crear_vista_progreso(
    EstadoApp& estado,
    std::function<void()> al_solicitar_cancelacion);

} // namespace rufus::ui
