#pragma once

#include "rufus/core/tipos.hpp"

#include <optional>
#include <string>
#include <vector>

namespace rufus {

// =============================================================================
// CONTRATO ASIGNADO A INTEGRANTE B (Fase B1)
// Archivo de implementacion: src/core/validador.cpp
// Pruebas unitarias        : tests/prueba_validador.cpp
// =============================================================================
class ValidadorConfiguracion {
public:
    // Evalua en tiempo real si la combinacion (dispositivo, imagen, config) es valida.
    [[nodiscard]] static ResultadoValidacion validar(
        const std::optional<DispositivoUsb>& dispositivo,
        const std::optional<InfoImagen>& imagen,
        const ConfiguracionFormato& config,
        bool es_root);

    // Devuelve los tamanos de cluster validos (0 = Auto + valores en bytes) segun
    // el sistema de archivos y la capacidad de la particion.
    [[nodiscard]] static std::vector<uint32_t> tamanos_cluster_validos(
        TipoSistemaArchivos fs,
        uint64_t bytes_particion);

    // Sanitiza la etiqueta del volumen segun las reglas de FAT32 (11 chars) o NTFS (32 chars).
    [[nodiscard]] static std::string sanitizar_etiqueta_volumen(
        const std::string& etiqueta_cruda,
        TipoSistemaArchivos fs);

    // Calcula el tamano necesario de la particion ESP/Boot para estrategia NTFS (Opcion B).
    [[nodiscard]] static uint64_t calcular_bytes_esp_ntfs(
        const InfoImagen& imagen) noexcept;
};

} // namespace rufus
