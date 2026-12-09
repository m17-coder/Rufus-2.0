#include "rufus/ui/vista_progreso.hpp"

#include <cstdio>
#include <ftxui/dom/elements.hpp>
#include <string>

namespace rufus::ui {

namespace {

ftxui::Element renderizar_fila_etapa(const EstadoEtapaTarea& st) {
    using namespace ftxui;
    const std::string etiqueta = etiqueta_etapa(st.etapa);
    switch (st.estado) {
        case EstadoEtapa::Pendiente:
            return text("  [ ] " + etiqueta) | dim;
        case EstadoEtapa::EnProgreso:
            return text("  [>] " + etiqueta + " ...") | bold | color(Color::Yellow);
        case EstadoEtapa::Completada:
            return text("  [OK] " + etiqueta) | bold | color(Color::Green);
        case EstadoEtapa::Omitida:
            return text("  [--] " + etiqueta + " (omitida en modo Raw)") | dim;
        case EstadoEtapa::Fallida:
            return text("  [X] " + etiqueta + " (FALLO)") | bold | color(Color::Red);
        case EstadoEtapa::Cancelada:
            return text("  [!] " + etiqueta + " (CANCELADA)") | bold | color(Color::Magenta);
    }
    return text("  [ ] " + etiqueta);
}

} // namespace

ftxui::Component crear_vista_progreso(
    EstadoApp& estado,
    std::function<void()> al_solicitar_cancelacion) {
    using namespace ftxui;

    auto btn_cancelar = Button("  Cancelar operacion  ", [al_solicitar_cancelacion] {
        if (al_solicitar_cancelacion) {
            al_solicitar_cancelacion();
        }
    });

    auto contenedor = Container::Horizontal({btn_cancelar});

    return Renderer(contenedor, [=, &estado] {
        const auto snap = estado.ejecutor.instantanea();
        const int pct = static_cast<int>(snap.progreso_total * 100.0 + 0.5);

        char buf_pct[64];
        if (snap.velocidad_mibs > 0.05) {
            std::snprintf(buf_pct, sizeof(buf_pct), " %3d%%  (%.1f MiB/s) ", pct, snap.velocidad_mibs);
        } else {
            std::snprintf(buf_pct, sizeof(buf_pct), " %3d%% ", pct);
        }

        Elements filas_etapas;
        for (const auto& st : snap.etapas) {
            filas_etapas.push_back(renderizar_fila_etapa(st));
        }

        Elements filas_log;
        const size_t max_visibles = 14;
        const size_t inicio_log =
            snap.registros.size() > max_visibles ? (snap.registros.size() - max_visibles) : 0;
        for (size_t i = inicio_log; i < snap.registros.size(); ++i) {
            filas_log.push_back(text(snap.registros[i]));
        }
        if (filas_log.empty()) {
            filas_log.push_back(text("Esperando eventos del motor...") | dim);
        }

        const auto disp = estado.dispositivo_seleccionado();
        const std::string etiq_disp =
            disp ? (disp->ruta_dispositivo + " (" + disp->modelo + ")") : "N/D";
        const std::string etiq_img =
            estado.imagen_actual ? estado.imagen_actual->nombre_archivo : "N/D";

        auto el_cancelar =
            snap.cancelacion_solicitada
                ? (text(" Cancelando de forma controlada... ") | bold | color(Color::Magenta))
                : (btn_cancelar->Render() | bold | color(Color::Red));

        return vbox({
            hbox({
                text(" EJECUCION EN VIVO ") | bold | inverted | color(Color::Yellow),
                text("  Destino: " + etiq_disp + "  |  Imagen: " + etiq_img) | bold,
                filler(),
                text(" NO DESCONECTE LA USB ") | bold | color(Color::Red),
            }),
            separator(),
            hbox({
                window(text(" Etapas del proceso ") | bold | color(Color::Cyan),
                       vbox(std::move(filas_etapas))) |
                    size(WIDTH, EQUAL, 38),
                window(text(" Log en vivo ") | bold | color(Color::Cyan),
                       vbox(std::move(filas_log)) | yframe) |
                    flex,
            }) | flex,
            window(text(" Progreso ") | bold | color(Color::Cyan),
                   vbox({
                       text(snap.detalle_actual) | bold,
                       hbox({
                           gauge(static_cast<float>(snap.progreso_total)) | flex | color(Color::Cyan),
                           text(buf_pct) | bold,
                       }),
                       separator(),
                       hbox({
                           text("La interfaz permanece activa. Puede cancelar de forma segura:") | dim,
                           filler(),
                           el_cancelar,
                       }),
                   })),
        });
    });
}

} // namespace rufus::ui
