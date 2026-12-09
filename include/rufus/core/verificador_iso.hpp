#pragma once

#include "rufus/core/particionador.hpp"
#include "rufus/core/tipos.hpp"

#include <atomic>
#include <string>
#include <vector>

namespace rufus {

class VerificadorIso {
public:
    // Verifica en 3 capas tras fsync() + BLKFLSBUF:
    // 1. Tabla de particiones en disco (MBR/GPT).
    // 2. Firma/formato de sistema de archivos y montaje en solo lectura.
    // 3. Estructuras de arranque y archivos copiados contra la ISO (incl. > 4 GiB).
    [[nodiscard]] static bool verificar_todo(
        const DispositivoUsb& dispositivo,
        const PlanParticion& plan,
        const std::vector<std::string>& rutas_particiones,
        const std::string& ruta_iso,
        const std::vector<EntradaArchivoIso>& entradas,
        const InfoImagen& imagen,
        const ConfiguracionFormato& config,
        const std::atomic<bool>& bandera_cancelar,
        std::string& error_salida,
        const CallbackProgreso& al_progresar = nullptr,
        const CallbackLog& al_registrar = nullptr);
};

} // namespace rufus
