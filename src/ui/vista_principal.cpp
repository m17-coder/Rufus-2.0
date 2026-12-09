#include "rufus/ui/vista_principal.hpp"

#include <ftxui/component/event.hpp>
#include <ftxui/dom/elements.hpp>

#include <string>
#include <vector>

namespace rufus::ui {

ftxui::Component crear_vista_principal(
    EstadoApp& estado,
    std::function<void()> al_abrir_explorador,
    std::function<void()> al_solicitar_inicio,
    std::function<void()> al_salir) {
    using namespace ftxui;

    // --- Panel superior izquierdo: Lista de USB + Refrescar ---
    MenuOption opt_menu_usb;
    opt_menu_usb.on_change = [&estado] { estado.sincronizar_y_validar(); };
    auto menu_usb = Menu(&estado.entradas_menu_dispositivos, &estado.indice_dispositivo, opt_menu_usb);
    auto btn_refrescar = Button("Refrescar", [&estado] { estado.refrescar_dispositivos(); });

    // --- Panel superior derecho: Ruta de imagen + Cargar + Examinar ---
    InputOption opt_entrada_img;
    opt_entrada_img.on_enter = [&estado] { estado.cargar_imagen(estado.entrada_ruta_imagen); };
    auto entrada_img = Input(&estado.entrada_ruta_imagen, "/ruta/a/imagen.iso|.img|.raw", opt_entrada_img);
    auto btn_cargar = Button("Cargar", [&estado] { estado.cargar_imagen(estado.entrada_ruta_imagen); });
    auto btn_examinar = Button("Examinar...", [al_abrir_explorador] {
        if (al_abrir_explorador) {
            al_abrir_explorador();
        }
    });

    // --- Panel central: Selector de modo y opciones ISO ---
    static const std::vector<std::string> kOpcionesModo = {
        "Preparacion desde ISO",
        "Escritura en bruto (Raw)",
    };
    static const std::vector<std::string> kOpcionesEsquema = {"GPT", "MBR"};
    static const std::vector<std::string> kOpcionesArranque = {"UEFI", "BIOS"};
    static const std::vector<std::string> kOpcionesFs = {"FAT32", "NTFS"};
    static const std::vector<std::string> kOpcionesFormato = {"Rapido", "Completo"};

    auto selector_modo_base = Toggle(&kOpcionesModo, &estado.indice_modo);
    auto selector_modo = CatchEvent(selector_modo_base, [&estado, selector_modo_base](Event e) {
        const int antes = estado.indice_modo;
        const bool manejado = selector_modo_base->OnEvent(e);
        if (estado.indice_modo != antes) {
            estado.sincronizar_y_validar();
        }
        return manejado;
    });

    auto crear_toggle_iso = [&](const std::vector<std::string>* opciones, int* indice) {
        auto t = Toggle(opciones, indice);
        return CatchEvent(t, [&estado, t, indice](Event e) {
            if (estado.indice_modo == 1) {
                return false; // Bloqueado en modo Escritura en bruto (Raw)
            }
            const int antes = *indice;
            const bool manejado = t->OnEvent(e);
            if (*indice != antes) {
                estado.sincronizar_y_validar();
            }
            return manejado;
        });
    };

    auto selector_esquema = crear_toggle_iso(&kOpcionesEsquema, &estado.indice_esquema);
    auto selector_arranque = crear_toggle_iso(&kOpcionesArranque, &estado.indice_arranque);
    auto selector_fs = crear_toggle_iso(&kOpcionesFs, &estado.indice_fs);
    auto selector_formato = crear_toggle_iso(&kOpcionesFormato, &estado.indice_formato);

    auto entrada_etiqueta_base = Input(&estado.config.etiqueta_volumen, "Etiqueta");
    auto entrada_etiqueta = CatchEvent(entrada_etiqueta_base, [&estado, entrada_etiqueta_base](Event e) {
        if (estado.indice_modo == 1) {
            return false; // Bloqueado en modo Raw
        }
        const bool manejado = entrada_etiqueta_base->OnEvent(e);
        estado.sincronizar_y_validar();
        return manejado;
    });

    auto desplegable_cluster_base = Dropdown(&estado.etiquetas_cluster, &estado.indice_cluster);
    auto desplegable_cluster =
        CatchEvent(desplegable_cluster_base, [&estado, desplegable_cluster_base](Event e) {
            if (estado.indice_modo == 1) {
                return false; // Bloqueado en modo Raw
            }
            const int antes = estado.indice_cluster;
            const bool manejado = desplegable_cluster_base->OnEvent(e);
            if (estado.indice_cluster != antes) {
                estado.sincronizar_y_validar();
            }
            return manejado;
        });

    // --- Barra inferior: Botones de accion ---
    auto btn_iniciar = Button("  Iniciar  ", [&estado, al_solicitar_inicio] {
        estado.sincronizar_y_validar();
        if (estado.validacion.es_valido && al_solicitar_inicio) {
            al_solicitar_inicio();
        }
    });
    auto btn_salir = Button(" Salir ", [al_salir] {
        if (al_salir) {
            al_salir();
        }
    });

    auto cont_sup_izq = Container::Vertical({menu_usb, btn_refrescar});
    auto cont_sup_der = Container::Vertical({
        entrada_img,
        Container::Horizontal({btn_cargar, btn_examinar}),
    });
    auto cont_opciones_iso = Container::Vertical({
        selector_esquema,
        selector_arranque,
        selector_fs,
        entrada_etiqueta,
        desplegable_cluster,
        selector_formato,
    });
    auto cont_inferior = Container::Horizontal({btn_iniciar, btn_salir});

    auto cont_raiz = Container::Vertical({
        Container::Horizontal({cont_sup_izq, cont_sup_der}),
        selector_modo,
        cont_opciones_iso,
        cont_inferior,
    });

    return Renderer(cont_raiz, [=, &estado] {
        const bool es_bruto = (estado.config.modo == ModoEscritura::Bruto);

        // --- Cabecera ---
        auto insignia_root = estado.es_root
                                 ? text(" [ROOT OK] ") | bold | color(Color::Green)
                                 : text(" [SIN ROOT] ") | bold | color(Color::Red);
        auto cabecera = hbox({
            text(" RUFUS 2.0 ") | bold | inverted | color(Color::Cyan),
            text(" Preparador de Memorias USB Booteables (Linux / C++20) ") | bold,
            filler(),
            insignia_root,
        });

        // --- Panel 1: Dispositivo USB ---
        Elements detalles_usb;
        if (auto disp = estado.dispositivo_seleccionado()) {
            detalles_usb.push_back(text("Ruta      : " + disp->ruta_dispositivo +
                                        " (" + std::to_string(disp->numero_mayor) + ":" +
                                        std::to_string(disp->numero_menor) + ")"));
            detalles_usb.push_back(text("Modelo    : " + disp->fabricante + " / " + disp->modelo));
            detalles_usb.push_back(text("Serie     : " + disp->serie));
            detalles_usb.push_back(text("Capacidad : " + formatear_bytes(disp->tamano_bytes)));
            if (disp->montado) {
                std::string puntos;
                for (size_t i = 0; i < disp->puntos_montaje.size(); ++i) {
                    if (i > 0) puntos += ", ";
                    puntos += disp->puntos_montaje[i];
                }
                detalles_usb.push_back(
                    text("Montado   : " + puntos + " (se desmontara con umount2)") |
                    color(Color::Yellow));
            } else {
                detalles_usb.push_back(text("Montado   : No (listo)") | color(Color::Green));
            }
        } else {
            detalles_usb.push_back(
                text("No se detectaron memorias USB extraibles.") | color(Color::Yellow));
            detalles_usb.push_back(
                text("Discos del sistema protegidos/excluidos: " +
                     std::to_string(estado.cantidad_discos_protegidos)) |
                dim);
            if (!estado.error_dispositivos.empty()) {
                detalles_usb.push_back(
                    text("Error: " + estado.error_dispositivos) | color(Color::Red));
            }
        }

        auto panel_usb = window(
            text(" 1. Dispositivo USB ") | bold | color(Color::Cyan),
            vbox({
                estado.entradas_menu_dispositivos.empty()
                    ? text(" (Sin dispositivos USB disponibles)") | dim
                    : menu_usb->Render() | size(HEIGHT, LESS_THAN, 5),
                separator(),
                vbox(std::move(detalles_usb)),
                filler(),
                hbox({btn_refrescar->Render()}),
            })) |
            flex;

        // --- Panel 2: Imagen de Sistema Operativo ---
        Elements detalles_img;
        if (estado.imagen_actual.has_value()) {
            const auto& img = *estado.imagen_actual;
            if (!img.es_valida()) {
                detalles_img.push_back(text("Imagen invalida:") | bold | color(Color::Red));
                detalles_img.push_back(paragraph(img.mensaje_error) | color(Color::Red));
            } else {
                detalles_img.push_back(
                    text("Nombre   : " + img.nombre_archivo +
                         (img.tipo == TipoImagen::Iso9660 ? " (ISO 9660)" : " (Raw)")));
                detalles_img.push_back(text("Tamano   : " + formatear_bytes(img.tamano_total_bytes)));
                detalles_img.push_back(text("Mayor    : " + img.ruta_archivo_mayor + " (" +
                                            formatear_bytes(img.tamano_archivo_mayor) + ")"));
                Elements insignias;
                if (img.soporta_uefi) {
                    insignias.push_back(text(" [UEFI] ") | bold | color(Color::Green));
                }
                if (img.soporta_bios) {
                    insignias.push_back(text(" [BIOS] ") | bold | color(Color::Cyan));
                }
                if (img.es_hibrida) {
                    insignias.push_back(text(" [HIBRIDA] ") | color(Color::BlueLight));
                }
                if (img.es_diseno_alpine) {
                    insignias.push_back(text(" [ALPINE] ") | color(Color::MagentaLight));
                }
                if (img.tiene_archivo_mayor_4gib) {
                    insignias.push_back(text(" [> 4 GiB!] ") | bold | color(Color::Red));
                }
                if (insignias.empty()) {
                    insignias.push_back(
                        text(" [Sin firma de arranque detectada] ") | color(Color::Yellow));
                }
                detalles_img.push_back(hbox(std::move(insignias)));
                if (img.tiene_archivo_mayor_4gib) {
                    detalles_img.push_back(
                        text("Alerta: archivo > 4 GiB detectado (FAT32 bloqueado; use NTFS).") |
                        bold | color(Color::Red));
                }
            }
        } else {
            detalles_img.push_back(text("Ninguna imagen seleccionada.") | dim);
            detalles_img.push_back(
                text("Ingrese la ruta o pulse [Examinar...] para elegir .iso/.img/.raw.") | dim);
        }

        auto panel_img = window(
            text(" 2. Imagen de Sistema Operativo ") | bold | color(Color::Cyan),
            vbox({
                hbox({text("Ruta: "), entrada_img->Render() | flex}),
                hbox({btn_cargar->Render(), text(" "), btn_examinar->Render()}),
                separator(),
                vbox(std::move(detalles_img)),
                filler(),
            })) |
            flex;

        // --- Panel 3: Configuracion ---
        auto iso_izq = vbox({
            hbox({text("Esquema particion : ") | size(WIDTH, EQUAL, 20), selector_esquema->Render()}),
            hbox({text("Destino arranque  : ") | size(WIDTH, EQUAL, 20), selector_arranque->Render()}),
            hbox({
                text("Sistema archivos  : ") | size(WIDTH, EQUAL, 20),
                selector_fs->Render(),
                (!es_bruto && !estado.validacion.fat32_permitido)
                    ? text("  (FAT32 bloqueado > 4 GiB)") | bold | color(Color::Red)
                    : text(""),
            }),
        }) | flex;

        auto iso_der = vbox({
            hbox({text("Etiqueta volumen  : ") | size(WIDTH, EQUAL, 20),
                  entrada_etiqueta->Render() | size(WIDTH, LESS_THAN, 24)}),
            hbox({text("Tamano de cluster : ") | size(WIDTH, EQUAL, 20),
                  desplegable_cluster->Render()}),
            hbox({text("Tipo de formato   : ") | size(WIDTH, EQUAL, 20), selector_formato->Render()}),
        }) | flex;

        Element rejilla_iso = hbox({iso_izq, separator(), iso_der});
        if (es_bruto) {
            rejilla_iso = vbox({
                text("Opciones de particionado y formato DESHABILITADAS en modo Escritura en bruto (Raw):") |
                    color(Color::Yellow),
                rejilla_iso | dim | color(Color::GrayDark),
            });
        }

        auto panel_cfg = window(
            text(" 3. Configuracion de Preparacion ") | bold | color(Color::Cyan),
            vbox({
                hbox({text("Modo de grabacion : ") | bold, selector_modo->Render()}),
                separator(),
                rejilla_iso,
            }));

        // --- Barra inferior: Estado, Validacion y Accion ---
        Elements lineas_estado;
        if (estado.validacion.es_valido) {
            std::string msg_ok =
                "LISTO: Configuracion valida (" + std::string(a_texto(estado.config.modo)) + ")";
            if (estado.config.modo == ModoEscritura::Iso &&
                estado.config.sistema_archivos == TipoSistemaArchivos::Ntfs) {
                msg_ok += " — Estrategia NTFS: ESP FAT32 (" +
                          formatear_bytes(estado.validacion.bytes_particion_esp) +
                          ") + Datos NTFS";
            }
            lineas_estado.push_back(text("[OK] " + msg_ok) | bold | color(Color::Green));
        } else {
            lineas_estado.push_back(
                paragraph("[BLOQUEADO] " + estado.validacion.motivo_bloqueo) |
                bold | color(Color::Red));
        }
        for (const auto& adv : estado.validacion.advertencias) {
            lineas_estado.push_back(text("[AVISO] " + adv) | color(Color::Yellow));
        }

        Element el_iniciar = btn_iniciar->Render();
        if (estado.validacion.es_valido) {
            el_iniciar = el_iniciar | bold | color(Color::Green);
        } else {
            el_iniciar = el_iniciar | dim | color(Color::GrayDark);
        }

        auto barra_inferior = window(
            text(" Estado, Validacion y Accion ") | bold | color(Color::Cyan),
            hbox({
                vbox(std::move(lineas_estado)) | flex,
                separator(),
                hbox({el_iniciar, text(" "), btn_salir->Render()}) | center,
            }));

        return vbox({
            cabecera,
            separator(),
            hbox({panel_usb, panel_img}) | size(HEIGHT, GREATER_THAN, 11),
            panel_cfg,
            barra_inferior,
            text(" Tab/Flechas: navegar | Enter: seleccionar/cargar | Ctrl+C: salir") | dim,
        });
    });
}

} // namespace rufus::ui
