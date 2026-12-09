#pragma once

#include "rufus/core/tipos.hpp"

#include <atomic>
#include <string>

namespace rufus {

class CargadorArranque {
public:
    // Instala las estructuras de arranque reales requeridas por BIOS o UEFI.
    [[nodiscard]] static bool instalar(
        const std::string& ruta_disco,
        const std::string& dir_montaje_arranque,
        const std::string& dir_montaje_datos,
        const InfoImagen& imagen,
        const ConfiguracionFormato& config,
        const std::atomic<bool>& bandera_cancelar,
        std::string& error_salida,
        const CallbackLog& al_registrar = nullptr);
};

} // namespace rufus
