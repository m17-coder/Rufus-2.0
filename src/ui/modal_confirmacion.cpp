#include "rufus/ui/modal_confirmacion.hpp"

#include <ftxui/component/event.hpp>
#include <ftxui/dom/elements.hpp>
#include <memory>
#include <string>

namespace rufus::ui {

ftxui::Component crear_modal_confirmacion(
    std::function<DatosModalConfirmacion()> obtener_datos,
    std::function<void()> al_confirmar,
    std::function<void()> al_cancelar) {
    using namespace ftxui;

    auto texto_escrito = std::make_shared<std::string>();

    auto intentar_confirmar = [texto_escrito, al_confirmar]() {
        if (*texto_escrito == "BORRAR" && al_confirmar) {
            texto_escrito->clear();
            al_confirmar();
        }
    };

    InputOption opt_input;
    opt_input.on_enter = intentar_confirmar;
    auto entrada = Input(texto_escrito.get(), "Escriba BORRAR exactamente", opt_input);

    auto btn_confirmar = Button("  Confirmar y borrar USB  ", intentar_confirmar);
    auto btn_cancelar = Button("  Cancelar  ", [texto_escrito, al_cancelar] {
        texto_escrito->clear();
        if (al_cancelar) {
            al_cancelar();
        }
    });

    auto contenedor = Container::Vertical({
        entrada,
        Container::Horizontal({btn_confirmar, btn_cancelar}),
    });

    auto vista = Renderer(contenedor, [=] {
        const auto datos = obtener_datos ? obtener_datos() : DatosModalConfirmacion{};
        const bool listo = (*texto_escrito == "BORRAR");
        const bool es_iso = (datos.config.modo == ModoEscritura::Iso);

        const std::string cluster_txt =
            (datos.config.tamano_cluster_bytes == 0)
                ? "Por defecto (Auto)"
                : (datos.config.tamano_cluster_bytes >= 1024U
                       ? (std::to_string(datos.config.tamano_cluster_bytes / 1024U) + " KiB")
                       : (std::to_string(datos.config.tamano_cluster_bytes) + " B"));

        Elements resumen = {
            text("Dispositivo : " + datos.dispositivo.ruta_dispositivo + "  (" +
                 formatear_bytes(datos.dispositivo.tamano_bytes) + ")") | bold,
            text("Identidad   : " + datos.dispositivo.fabricante + " / " +
                 datos.dispositivo.modelo + "  |  Serie: " + datos.dispositivo.serie),
        };
        if (datos.dispositivo.montado) {
            resumen.push_back(
                text("Desmontaje  : Particiones montadas se desmontaran con umount2()") |
                color(Color::Yellow));
        }

        resumen.push_back(separator());
        resumen.push_back(text("Imagen OS   : " + datos.imagen.nombre_archivo + "  (" +
                               formatear_bytes(datos.imagen.tamano_total_bytes) + ")"));
        resumen.push_back(text("Modo        : " + std::string(a_texto(datos.config.modo))));

        if (es_iso) {
            resumen.push_back(text("Particion   : " + std::string(a_texto(datos.config.esquema_particion)) +
                                   "  |  Arranque: " + std::string(a_texto(datos.config.destino_arranque)) +
                                   "  |  FS: " + std::string(a_texto(datos.config.sistema_archivos))));
            resumen.push_back(text("Formato     : " + std::string(a_texto(datos.config.tipo_formato)) +
                                   "  |  Etiqueta: " + datos.config.etiqueta_volumen +
                                   "  |  Cluster: " + cluster_txt));
            if (datos.config.sistema_archivos == TipoSistemaArchivos::Ntfs &&
                datos.validacion.bytes_particion_esp > 0) {
                resumen.push_back(
                    text("Estrategia  : Particion ESP FAT32 (" +
                         formatear_bytes(datos.validacion.bytes_particion_esp) +
                         ") + Particion principal NTFS") |
                    color(Color::Cyan));
            }
        } else {
            resumen.push_back(
                text("Estructura  : Se conservara exactamente la estructura original de la imagen.") |
                dim);
        }

        Element el_confirmar = btn_confirmar->Render();
        if (listo) {
            el_confirmar = el_confirmar | bold | color(Color::Red);
        } else {
            el_confirmar = el_confirmar | dim | color(Color::GrayDark);
        }

        return vbox({
                   text(" ADVERTENCIA DESTRUCTIVA — CONFIRMACION OBLIGATORIA ") |
                       bold | inverted | color(Color::Red),
                   separator(),
                   paragraph("SE SOBRESCRIBIRAN TODOS LOS DATOS DE " +
                             datos.dispositivo.ruta_dispositivo +
                             ". Esta accion no se puede deshacer.") |
                       bold | color(Color::Red),
                   separator(),
                   vbox(std::move(resumen)),
                   separator(),
                   text("Para continuar, escriba exactamente BORRAR en mayusculas:") | bold,
                   hbox({text("Confirmacion: "), entrada->Render() | flex}),
                   separator(),
                   hbox({
                       el_confirmar,
                       filler(),
                       btn_cancelar->Render(),
                   }),
               }) |
               border | size(WIDTH, EQUAL, 76);
    });

    return CatchEvent(vista, [texto_escrito, al_cancelar](Event e) {
        if (e == Event::Escape) {
            texto_escrito->clear();
            if (al_cancelar) {
                al_cancelar();
            }
            return true;
        }
        return false;
    });
}

} // namespace rufus::ui
