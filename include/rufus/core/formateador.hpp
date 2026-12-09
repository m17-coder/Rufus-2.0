#pragma once

#include "rufus/core/tipos.hpp"

#include <atomic>
#include <cstdint>
#include <string>

namespace rufus {

class Formateador {
public:
    // Formateador FAT32 propio (heredado y extendido de Usb_booteable).
    [[nodiscard]] static bool formatear_fat32(
        const std::string& ruta_particion,
        const std::string& etiqueta_volumen,
        uint32_t tamano_cluster_bytes,
        TipoFormato tipo_formato,
        const std::atomic<bool>& bandera_cancelar,
        std::string& error_salida,
        const CallbackProgreso& al_progresar = nullptr,
        const CallbackLog& al_registrar = nullptr);

    // Formateador NTFS real mediante mkfs.ntfs (sin shell, con cancelacion controlada).
    [[nodiscard]] static bool formatear_ntfs(
        const std::string& ruta_particion,
        const std::string& etiqueta_volumen,
        uint32_t tamano_cluster_bytes,
        TipoFormato tipo_formato,
        const std::atomic<bool>& bandera_cancelar,
        std::string& error_salida,
        const CallbackProgreso& al_progresar = nullptr,
        const CallbackLog& al_registrar = nullptr);
};

} // namespace rufus
