#pragma once

#include "rufus/core/ejecutor_tareas.hpp"
#include "rufus/core/gestor_dispositivos.hpp"
#include "rufus/core/inspector_imagenes.hpp"
#include "rufus/core/tipos.hpp"
#include "rufus/core/validador.hpp"

#include <optional>
#include <string>
#include <vector>

namespace rufus::ui {

enum class PantallaActiva : int {
    Principal = 0,
    ExploradorArchivos = 1,
    ModalConfirmacion = 2,
    Progreso = 3,
    Resultado = 4,
};

// Estado central reactivo compartido entre todas las vistas de la TUI.
struct EstadoApp {
    int pestana_activa = static_cast<int>(PantallaActiva::Principal);
    bool es_root = false;

    // Dispositivos USB
    std::vector<DispositivoUsb> dispositivos_seleccionables;
    std::vector<std::string> entradas_menu_dispositivos;
    size_t cantidad_discos_protegidos = 0;
    int indice_dispositivo = 0;
    std::string error_dispositivos;

    // Imagen seleccionada
    std::string entrada_ruta_imagen;
    std::optional<InfoImagen> imagen_actual;

    // Configuracion e indices de controles visuales FTXUI
    ConfiguracionFormato config;
    int indice_modo = 0;     // 0 = ISO, 1 = Bruto (Raw)
    int indice_esquema = 0;  // 0 = GPT, 1 = MBR
    int indice_arranque = 0; // 0 = UEFI, 1 = BIOS
    int indice_fs = 0;       // 0 = FAT32, 1 = NTFS
    int indice_cluster = 0;  // Indice dentro de validacion.tamanos_cluster_validos
    int indice_formato = 0;  // 0 = Rapido, 1 = Completo
    std::vector<std::string> etiquetas_cluster;

    // Validacion dinamica y ejecutor concurrente
    ResultadoValidacion validacion;
    EjecutorTareas ejecutor;

    void establecer_pantalla(PantallaActiva p) noexcept {
        pestana_activa = static_cast<int>(p);
    }

    [[nodiscard]] PantallaActiva pantalla() const noexcept {
        return static_cast<PantallaActiva>(pestana_activa);
    }

    [[nodiscard]] std::optional<DispositivoUsb> dispositivo_seleccionado() const {
        if (dispositivos_seleccionables.empty() ||
            indice_dispositivo < 0 ||
            static_cast<size_t>(indice_dispositivo) >= dispositivos_seleccionables.size()) {
            return std::nullopt;
        }
        return dispositivos_seleccionables[static_cast<size_t>(indice_dispositivo)];
    }

    void refrescar_dispositivos() {
        std::string ruta_previa;
        if (auto actual = dispositivo_seleccionado()) {
            ruta_previa = actual->ruta_dispositivo;
        }

        error_dispositivos.clear();
        const auto todos =
            GestorDispositivos::listar_dispositivos(/*solo_seleccionables=*/false, &error_dispositivos);
        dispositivos_seleccionables.clear();
        entradas_menu_dispositivos.clear();
        cantidad_discos_protegidos = 0;

        for (const auto& d : todos) {
            if (d.es_usb_seleccionable()) {
                dispositivos_seleccionables.push_back(d);
                std::string texto = d.ruta_dispositivo + "  " + formatear_bytes(d.tamano_bytes) +
                                    "  " + d.modelo;
                if (d.montado) {
                    texto += " [MONTADA]";
                }
                entradas_menu_dispositivos.push_back(std::move(texto));
            } else {
                ++cantidad_discos_protegidos;
            }
        }

        indice_dispositivo = 0;
        if (!ruta_previa.empty()) {
            for (size_t i = 0; i < dispositivos_seleccionables.size(); ++i) {
                if (dispositivos_seleccionables[i].ruta_dispositivo == ruta_previa) {
                    indice_dispositivo = static_cast<int>(i);
                    break;
                }
            }
        }
        sincronizar_y_validar();
    }

    void cargar_imagen(const std::string& ruta) {
        entrada_ruta_imagen = ruta;
        if (ruta.empty()) {
            imagen_actual.reset();
        } else {
            imagen_actual = InspectorImagenes::inspeccionar(ruta);
            if (imagen_actual->es_valida()) {
                if (imagen_actual->tipo == TipoImagen::DiscoBruto) {
                    indice_modo = 1; // Cambiar automaticamente a Raw para .img/.raw
                }
                if (!imagen_actual->id_volumen.empty()) {
                    config.etiqueta_volumen = ValidadorConfiguracion::sanitizar_etiqueta_volumen(
                        imagen_actual->id_volumen, config.sistema_archivos);
                }
            }
        }
        sincronizar_y_validar();
    }

    void sincronizar_y_validar() {
        config.modo = (indice_modo == 1) ? ModoEscritura::Bruto : ModoEscritura::Iso;
        config.esquema_particion = (indice_esquema == 1) ? EsquemaParticion::Mbr : EsquemaParticion::Gpt;
        config.destino_arranque = (indice_arranque == 1) ? DestinoArranque::Bios : DestinoArranque::Uefi;
        config.sistema_archivos =
            (indice_fs == 1) ? TipoSistemaArchivos::Ntfs : TipoSistemaArchivos::Fat32;
        config.tipo_formato = (indice_formato == 1) ? TipoFormato::Completo : TipoFormato::Rapido;

        auto disp = dispositivo_seleccionado();
        const uint64_t bytes_disp = disp ? disp->tamano_bytes : (16ULL * kGiB);
        const auto clusters_validos =
            ValidadorConfiguracion::tamanos_cluster_validos(config.sistema_archivos, bytes_disp);

        etiquetas_cluster.clear();
        for (uint32_t c : clusters_validos) {
            if (c == 0) {
                etiquetas_cluster.emplace_back("Por defecto (Auto)");
            } else if (c >= 1024U) {
                etiquetas_cluster.push_back(std::to_string(c / 1024U) + " KiB");
            } else {
                etiquetas_cluster.push_back(std::to_string(c) + " B");
            }
        }
        if (etiquetas_cluster.empty()) {
            etiquetas_cluster.emplace_back("Por defecto (Auto)");
        }
        if (indice_cluster < 0 || static_cast<size_t>(indice_cluster) >= clusters_validos.size()) {
            indice_cluster = 0;
        }
        config.tamano_cluster_bytes =
            clusters_validos.empty() ? 0U : clusters_validos[static_cast<size_t>(indice_cluster)];

        validacion = ValidadorConfiguracion::validar(disp, imagen_actual, config, es_root);
    }
};

} // namespace rufus::ui
