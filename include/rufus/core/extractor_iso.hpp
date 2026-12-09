#pragma once

#include "rufus/core/tipos.hpp"

#include <atomic>
#include <string>
#include <vector>

namespace rufus {

class ExtractorIso {
public:
    // Extrae todas las entradas (incluidos archivos multi-extent > 4 GiB) desde
    // la ISO hacia directorio_montaje_destino.
    [[nodiscard]] static bool extraer_todo(
        const std::string& ruta_iso,
        const std::vector<EntradaArchivoIso>& entradas,
        const std::string& directorio_montaje_destino,
        const std::atomic<bool>& bandera_cancelar,
        std::string& error_salida,
        const CallbackProgreso& al_progresar = nullptr,
        const CallbackLog& al_registrar = nullptr);

    // Replica unicamente los archivos pequenos de arranque Alpine (boot/, apks/,
    // efi/, .alpine-release, *.apkovl.tar.gz) hacia la particion FAT32 ESP/Boot (Opcion B).
    [[nodiscard]] static bool extraer_subconjunto_arranque_alpine(
        const std::string& ruta_iso,
        const std::vector<EntradaArchivoIso>& entradas,
        const std::string& directorio_montaje_esp,
        const std::atomic<bool>& bandera_cancelar,
        std::string& error_salida,
        const CallbackLog& al_registrar = nullptr);
};

} // namespace rufus
