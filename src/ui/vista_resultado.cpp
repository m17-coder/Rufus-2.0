#include "rufus/ui/vista_resultado.hpp"

#include <cstdio>
#include <ftxui/dom/elements.hpp>
#include <string>

namespace rufus::ui {

ftxui::Component crear_vista_resultado(
    std::function<ResultadoOperacion()> obtener_resultado,
    std::function<void()> al_volver_inicio,
    std::function<void()> al_salir) {
    using namespace ftxui;

    auto btn_volver = Button("  Volver al panel principal  ", [al_volver_inicio] {
        if (al_volver_inicio) {
            al_volver_inicio();
        }
    });
    auto btn_salir = Button("  Salir  ", [al_salir] {
        if (al_salir) {
            al_salir();
        }
    });

    auto contenedor = Container::Horizontal({btn_volver, btn_salir});

    return Renderer(contenedor, [=] {
        const auto res = obtener_resultado ? obtener_resultado() : ResultadoOperacion{};
        const bool exito_real =
            (res.estado == ResultadoEstado::Exito) && res.sincronizado && res.verificado;
        const bool cancelado = (res.estado == ResultadoEstado::Cancelado);

        char tiempo_buf[64];
        std::snprintf(tiempo_buf, sizeof(tiempo_buf), "%.2f segundos", res.segundos_transcurridos);

        Element banner;
        if (exito_real) {
            banner = text(" PREPARACION COMPLETADA, SINCRONIZADA Y VERIFICADA ") |
                     bold | inverted | color(Color::Green);
        } else if (cancelado) {
            banner = text(" OPERACION CANCELADA — USB INCOMPLETA ") |
                     bold | inverted | color(Color::Magenta);
        } else {
            banner = text(" ERROR EN LA PREPARACION — USB INCOMPLETA ") |
                     bold | inverted | color(Color::Red);
        }

        Elements cuerpo = {
            banner,
            separator(),
            paragraph(res.resumen.empty() ? "Operacion finalizada." : res.resumen) | bold,
            text("Tiempo transcurrido : " + std::string(tiempo_buf)),
            text(std::string("Sincronizacion fsync: ") + (res.sincronizado ? "COMPLETADA" : "NO COMPLETADA")) |
                color(res.sincronizado ? Color::Green : Color::Red),
            text(std::string("Verificacion final  : ") + (res.verificado ? "APROBADA" : "NO APROBADA")) |
                color(res.verificado ? Color::Green : Color::Red),
            separator(),
        };

        if (exito_real) {
            cuerpo.push_back(
                paragraph("La memoria USB esta lista y verificada. Puede expulsarla de forma "
                          "segura y probar el arranque en BIOS/UEFI o QEMU.") |
                color(Color::Green));
        } else {
            cuerpo.push_back(
                paragraph("ATENCION: La memoria USB quedo en estado INCOMPLETO / NO UTILIZABLE. "
                          "No intente arrancar desde ella sin volver a prepararla por completo.") |
                bold | color(Color::Red));
            if (!res.detalle_error.empty()) {
                cuerpo.push_back(separator());
                cuerpo.push_back(text("Motivo detallado:") | bold);
                cuerpo.push_back(paragraph(res.detalle_error) | color(Color::Yellow));
            }
        }

        cuerpo.push_back(separator());
        cuerpo.push_back(hbox({
            btn_volver->Render() | color(Color::Cyan),
            filler(),
            btn_salir->Render(),
        }));

        return vbox(std::move(cuerpo)) | border | size(WIDTH, EQUAL, 76);
    });
}

} // namespace rufus::ui
