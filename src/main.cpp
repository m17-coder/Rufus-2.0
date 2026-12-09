#include "rufus/core/gestor_dispositivos.hpp"
#include "rufus/ui/estado_app.hpp"
#include "rufus/ui/explorador_archivos.hpp"
#include "rufus/ui/modal_confirmacion.hpp"
#include "rufus/ui/vista_principal.hpp"
#include "rufus/ui/vista_progreso.hpp"
#include "rufus/ui/vista_resultado.hpp"

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <ftxui/component/component.hpp>
#include <ftxui/component/screen_interactive.hpp>
#include <iostream>
#include <string>

namespace {

void mostrar_uso() {
    std::cout << "Uso:\n"
              << "  sudo ./rufus2 [--image /ruta/a/imagen.iso]\n"
              << "  ./rufus2 --readonly-ui [--image /ruta/a/imagen.iso]  (solo vista previa sin root)\n";
}

} // namespace

int main(int argc, char** argv) {
    bool modo_solo_lectura = false;
    std::string imagen_precargada;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
            mostrar_uso();
            return EXIT_SUCCESS;
        }
        if (std::strcmp(argv[i], "--readonly-ui") == 0) {
            modo_solo_lectura = true;
            continue;
        }
        if (std::strcmp(argv[i], "--image") == 0 && i + 1 < argc) {
            imagen_precargada = argv[++i];
            continue;
        }
        std::cerr << "Argumento no reconocido: " << argv[i] << "\n";
        mostrar_uso();
        return EXIT_FAILURE;
    }

    const bool es_root = rufus::GestorDispositivos::tiene_privilegios_root();
    if (!es_root && !modo_solo_lectura) {
        std::cerr << "Error: Rufus 2.0 requiere privilegios de superusuario (root) para "
                     "desmontar, particionar, formatear y escribir dispositivos USB.\n"
                  << "Ejecute: sudo " << argv[0] << "\n"
                  << "(Para abrir la TUI en modo solo lectura sin privilegios, use: "
                  << argv[0] << " --readonly-ui)\n";
        return EXIT_FAILURE;
    }

    rufus::ui::EstadoApp estado;
    estado.es_root = es_root;
    estado.refrescar_dispositivos();
    if (!imagen_precargada.empty()) {
        estado.cargar_imagen(imagen_precargada);
    }

    auto pantalla = ftxui::ScreenInteractive::Fullscreen();

    auto iniciar_operacion = [&]() {
        estado.sincronizar_y_validar();
        const auto disp = estado.dispositivo_seleccionado();
        if (!estado.validacion.es_valido || !disp || !estado.imagen_actual) {
            estado.establecer_pantalla(rufus::ui::PantallaActiva::Principal);
            return;
        }

        estado.establecer_pantalla(rufus::ui::PantallaActiva::Progreso);
        estado.ejecutor.iniciar(*disp, *estado.imagen_actual, estado.config, [&]() {
            pantalla.Post([&]() {
                const auto snap = estado.ejecutor.instantanea();
                if (snap.finalizada && estado.pantalla() == rufus::ui::PantallaActiva::Progreso) {
                    estado.establecer_pantalla(rufus::ui::PantallaActiva::Resultado);
                }
            });
            pantalla.PostEvent(ftxui::Event::Custom);
        });
    };

    const std::string dir_inicial = std::filesystem::current_path().string();

    auto vista_principal = rufus::ui::crear_vista_principal(
        estado,
        /*al_abrir_explorador=*/[&] {
            estado.establecer_pantalla(rufus::ui::PantallaActiva::ExploradorArchivos);
        },
        /*al_solicitar_inicio=*/[&] {
            estado.establecer_pantalla(rufus::ui::PantallaActiva::ModalConfirmacion);
        },
        /*al_salir=*/[&] {
            pantalla.Exit();
        });

    auto explorador = rufus::ui::crear_modal_explorador_archivos(
        dir_inicial,
        /*al_seleccionar=*/[&](const std::string& seleccionada) {
            estado.cargar_imagen(seleccionada);
            estado.establecer_pantalla(rufus::ui::PantallaActiva::Principal);
        },
        /*al_cancelar=*/[&] {
            estado.establecer_pantalla(rufus::ui::PantallaActiva::Principal);
        });

    auto modal_confirm = rufus::ui::crear_modal_confirmacion(
        /*obtener_datos=*/[&] {
            rufus::ui::DatosModalConfirmacion datos;
            if (auto disp = estado.dispositivo_seleccionado()) {
                datos.dispositivo = *disp;
            }
            if (estado.imagen_actual) {
                datos.imagen = *estado.imagen_actual;
            }
            datos.config = estado.config;
            datos.validacion = estado.validacion;
            return datos;
        },
        /*al_confirmar=*/iniciar_operacion,
        /*al_cancelar=*/[&] {
            estado.establecer_pantalla(rufus::ui::PantallaActiva::Principal);
        });

    auto vista_progreso = rufus::ui::crear_vista_progreso(
        estado,
        /*al_solicitar_cancelacion=*/[&] {
            estado.ejecutor.solicitar_cancelacion();
            pantalla.PostEvent(ftxui::Event::Custom);
        });

    auto vista_resultado = rufus::ui::crear_vista_resultado(
        /*obtener_resultado=*/[&] {
            return estado.ejecutor.instantanea().resultado;
        },
        /*al_volver_inicio=*/[&] {
            estado.ejecutor.esperar();
            estado.refrescar_dispositivos();
            estado.establecer_pantalla(rufus::ui::PantallaActiva::Principal);
        },
        /*al_salir=*/[&] {
            estado.ejecutor.esperar();
            pantalla.Exit();
        });

    auto raiz = ftxui::Container::Tab(
        {
            vista_principal,
            ftxui::Renderer(explorador, [&] {
                return explorador->Render() | ftxui::center;
            }),
            ftxui::Renderer(modal_confirm, [&] {
                return modal_confirm->Render() | ftxui::center;
            }),
            vista_progreso,
            ftxui::Renderer(vista_resultado, [&] {
                return vista_resultado->Render() | ftxui::center;
            }),
        },
        &estado.pestana_activa);

    pantalla.Loop(raiz);
    estado.ejecutor.solicitar_cancelacion();
    estado.ejecutor.esperar();
    return EXIT_SUCCESS;
}
