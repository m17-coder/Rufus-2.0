#pragma once

#include "rufus/core/tipos.hpp"

#include <atomic>
#include <cstdint>
#include <string>

namespace rufus {

class EscritorBruto {
public:
    // Escribe fd_imagen (bytes_imagen) al inicio de fd_dispositivo en bloques de 4 MiB,
    // con drenaje progresivo y fsync() final, soportando cancelacion controlada.
    [[nodiscard]] static bool escribir_imagen(
        int fd_imagen,
        int fd_dispositivo,
        uint64_t bytes_imagen,
        const std::atomic<bool>& bandera_cancelar,
        std::string& error_salida,
        const CallbackProgreso& al_progresar = nullptr,
        const CallbackLog& al_registrar = nullptr);

    // Invalida cache del bloque (BLKFLSBUF + POSIX_FADV_DONTNEED) y compara
    // byte a byte contra la imagen original reportando el offset exacto si falla.
    [[nodiscard]] static bool verificar_imagen(
        int fd_imagen,
        int fd_dispositivo,
        uint64_t bytes_imagen,
        const std::atomic<bool>& bandera_cancelar,
        std::string& error_salida,
        const CallbackProgreso& al_progresar = nullptr,
        const CallbackLog& al_registrar = nullptr);
};

} // namespace rufus
