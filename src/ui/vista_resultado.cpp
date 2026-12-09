#include "rufus/ui/vista_resultado.hpp"

#include <ftxui/dom/elements.hpp>

// =============================================================================
// STUB INICIAL — PROPIEDAD DE INTEGRANTE B (Fase B2)
// =============================================================================

namespace rufus::ui {

ftxui::Component crear_vista_resultado(
    std::function<ResultadoOperacion()> obtener_resultado,
    std::function<void()> al_volver_inicio,
    std::function<void()> al_salir) {
    auto btn_volver = ftxui::Button("Volver", [al_volver_inicio] {
        if (al_volver_inicio) {
            al_volver_inicio();
        }
    });
    auto btn_salir = ftxui::Button("Salir", [al_salir] {
        if (al_salir) {
            al_salir();
        }
    });
    auto contenedor = ftxui::Container::Horizontal({btn_volver, btn_salir});
    return ftxui::Renderer(contenedor, [=] {
        const auto res = obtener_resultado ? obtener_resultado() : ResultadoOperacion{};
        const bool ok =
            res.estado == ResultadoEstado::Exito && res.sincronizado && res.verificado;
        return ftxui::vbox({
                   ftxui::text(ok ? "PREPARACION COMPLETADA Y VERIFICADA"
                                  : "OPERACION INCOMPLETA / FALLIDA") |
                       ftxui::bold |
                       ftxui::color(ok ? ftxui::Color::Green : ftxui::Color::Red),
                   ftxui::separator(),
                   ftxui::text(res.resumen),
                   ftxui::text(ok ? "" : "ADVERTENCIA: La memoria USB quedo incompleta."),
                   ftxui::text(res.detalle_error),
                   ftxui::hbox({btn_volver->Render(), ftxui::text(" "), btn_salir->Render()}),
               }) |
               ftxui::border;
    });
}

} // namespace rufus::ui
