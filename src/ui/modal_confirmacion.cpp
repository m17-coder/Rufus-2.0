#include "rufus/ui/modal_confirmacion.hpp"

#include <ftxui/dom/elements.hpp>

// =============================================================================
// STUB INICIAL — PROPIEDAD DE INTEGRANTE B (Fase B2)
// =============================================================================

namespace rufus::ui {

ftxui::Component crear_modal_confirmacion(
    std::function<DatosModalConfirmacion()> obtener_datos,
    std::function<void()> al_confirmar,
    std::function<void()> al_cancelar) {
    auto texto_escrito = std::make_shared<std::string>();
    auto entrada = ftxui::Input(texto_escrito.get(), "Escriba BORRAR");
    auto btn_confirmar = ftxui::Button("Confirmar", [texto_escrito, al_confirmar] {
        if (*texto_escrito == "BORRAR" && al_confirmar) {
            texto_escrito->clear();
            al_confirmar();
        }
    });
    auto btn_cancelar = ftxui::Button("Cancelar", [texto_escrito, al_cancelar] {
        texto_escrito->clear();
        if (al_cancelar) {
            al_cancelar();
        }
    });
    auto contenedor = ftxui::Container::Vertical({
        entrada,
        ftxui::Container::Horizontal({btn_confirmar, btn_cancelar}),
    });
    return ftxui::Renderer(contenedor, [=] {
        const auto datos = obtener_datos ? obtener_datos() : DatosModalConfirmacion{};
        const bool listo = (*texto_escrito == "BORRAR");
        return ftxui::vbox({
                   ftxui::text("ADVERTENCIA: SE BORRARA TODO EL DISPOSITIVO") |
                       ftxui::bold | ftxui::color(ftxui::Color::Red),
                   ftxui::separator(),
                   ftxui::text("Dispositivo: " + datos.dispositivo.ruta_dispositivo),
                   ftxui::text("Imagen     : " + datos.imagen.nombre_archivo),
                   ftxui::text("Escriba exactamente BORRAR para habilitar [Confirmar]:"),
                   entrada->Render(),
                   ftxui::hbox({
                       btn_confirmar->Render() |
                           (listo ? ftxui::color(ftxui::Color::Red) : ftxui::dim),
                       ftxui::text(" "),
                       btn_cancelar->Render(),
                   }),
               }) |
               ftxui::border;
    });
}

} // namespace rufus::ui
