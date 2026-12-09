#include "rufus/ui/explorador_archivos.hpp"

#include <ftxui/dom/elements.hpp>

// =============================================================================
// STUB INICIAL — PROPIEDAD DE INTEGRANTE B (Fase B2)
// =============================================================================

namespace rufus::ui {

ftxui::Component crear_modal_explorador_archivos(
    const std::string& directorio_inicial,
    std::function<void(const std::string&)> al_seleccionar,
    std::function<void()> al_cancelar) {
    auto ruta = std::make_shared<std::string>(directorio_inicial);
    auto entrada = ftxui::Input(ruta.get(), "Ruta a .iso/.img/.raw");
    auto btn_ok = ftxui::Button("Seleccionar", [ruta, al_seleccionar] {
        if (al_seleccionar) {
            al_seleccionar(*ruta);
        }
    });
    auto btn_cancelar = ftxui::Button("Cancelar", [al_cancelar] {
        if (al_cancelar) {
            al_cancelar();
        }
    });
    auto contenedor = ftxui::Container::Vertical({
        entrada,
        ftxui::Container::Horizontal({btn_ok, btn_cancelar}),
    });
    return ftxui::Renderer(contenedor, [=] {
        return ftxui::vbox({
                   ftxui::text("Selector de imagen (stub Integrante B)") | ftxui::bold,
                   ftxui::separator(),
                   entrada->Render(),
                   ftxui::hbox({btn_ok->Render(), ftxui::text(" "), btn_cancelar->Render()}),
               }) |
               ftxui::border;
    });
}

} // namespace rufus::ui
