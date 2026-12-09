#pragma once

#include "rufus/core/tipos.hpp"

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace rufus {

enum class RolParticion {
    ArranqueBios, // GPT EF02 (1 MiB) para GRUB BIOS sobre GPT
    SistemaEfi,   // FAT32 ESP (GPT C12A7328... o MBR 0xEF / 0x0C)
    DatosFat32,   // Particion principal FAT32
    DatosNtfs,    // Particion principal NTFS
};

struct EspecificacionParticion {
    RolParticion rol = RolParticion::DatosFat32;
    uint64_t lba_inicio = 0;
    uint64_t lba_fin = 0; // inclusivo
    bool arrancable_mbr = false;
    std::string nombre_gpt;
};

struct PlanParticion {
    EsquemaParticion esquema = EsquemaParticion::Gpt;
    std::vector<EspecificacionParticion> particiones;
};

class Particionador {
public:
    [[nodiscard]] static bool construir_plan(
        uint64_t bytes_dispositivo,
        const ConfiguracionFormato& config,
        uint64_t bytes_esp,
        PlanParticion& plan_salida,
        std::string& error_salida);

    [[nodiscard]] static bool aplicar_plan(
        int fd_disco,
        uint64_t bytes_dispositivo,
        const PlanParticion& plan,
        const std::atomic<bool>& bandera_cancelar,
        std::string& error_salida,
        const CallbackLog& al_registrar = nullptr);

    [[nodiscard]] static bool verificar_plan(
        int fd_disco,
        uint64_t bytes_dispositivo,
        const PlanParticion& plan,
        std::string& error_salida);
};

} // namespace rufus
