#include "rufus/core/validador.hpp"

// =============================================================================
// STUB INICIAL — PROPIEDAD DE INTEGRANTE B (Fase B1)
// Este stub mantiene el proyecto compilable para Integrante A.
// Integrante B reemplazara esta implementacion en la rama feat/integrante-b.
// =============================================================================

namespace rufus {

uint64_t ValidadorConfiguracion::calcular_bytes_esp_ntfs(const InfoImagen& imagen) noexcept {
    // Opcion B: 512 MiB para ISOs Alpine (cubre Alpine 3.21..3.25+ cargador + apks/modloop/apkovl),
    // 64 MiB para otras ISOs.
    return imagen.es_diseno_alpine ? (512ULL * kMiB) : (64ULL * kMiB);
}

std::vector<uint32_t> ValidadorConfiguracion::tamanos_cluster_validos(
    TipoSistemaArchivos fs,
    uint64_t /*bytes_particion*/) {
    if (fs == TipoSistemaArchivos::Fat32) {
        return {0U, 4096U, 8192U, 16384U, 32768U};
    }
    return {0U, 4096U, 8192U, 16384U, 32768U, 65536U};
}

std::string ValidadorConfiguracion::sanitizar_etiqueta_volumen(
    const std::string& etiqueta_cruda,
    TipoSistemaArchivos fs) {
    const size_t max_len = (fs == TipoSistemaArchivos::Fat32) ? 11U : 32U;
    std::string salida;
    salida.reserve(max_len);
    for (unsigned char ch : etiqueta_cruda) {
        if (salida.size() >= max_len) {
            break;
        }
        if (ch >= 32 && ch <= 126) {
            if (fs == TipoSistemaArchivos::Fat32 && ch >= 'a' && ch <= 'z') {
                ch = static_cast<unsigned char>(ch - 'a' + 'A');
            }
            salida.push_back(static_cast<char>(ch));
        }
    }
    return salida.empty() ? "RUFUS_USB" : salida;
}

ResultadoValidacion ValidadorConfiguracion::validar(
    const std::optional<DispositivoUsb>& dispositivo,
    const std::optional<InfoImagen>& imagen,
    const ConfiguracionFormato& config,
    bool es_root) {
    ResultadoValidacion res;
    res.tamanos_cluster_validos = tamanos_cluster_validos(
        config.sistema_archivos, dispositivo ? dispositivo->tamano_bytes : 0ULL);

    if (!es_root) {
        res.motivo_bloqueo = "Se requieren privilegios de superusuario (ejecute con sudo).";
        return res;
    }
    if (!dispositivo || !dispositivo->es_usb_seleccionable()) {
        res.motivo_bloqueo = "Seleccione una memoria USB valida y segura.";
        return res;
    }
    if (!imagen || !imagen->es_valida()) {
        res.motivo_bloqueo = "Seleccione una imagen de sistema operativo valida (.iso, .img, .raw).";
        return res;
    }

    res.modo_bruto_permitido = true;
    res.modo_iso_permitido = (imagen->tipo == TipoImagen::Iso9660);

    if (config.modo == ModoEscritura::Bruto) {
        res.bytes_requeridos_dispositivo = imagen->tamano_total_bytes;
        if (imagen->tamano_total_bytes > dispositivo->tamano_bytes) {
            res.motivo_bloqueo = "Capacidad insuficiente en la USB para la imagen seleccionada.";
            return res;
        }
        res.es_valido = true;
        return res;
    }

    if (!res.modo_iso_permitido) {
        res.motivo_bloqueo = "La imagen seleccionada solo admite Escritura en bruto (Raw).";
        return res;
    }

    if (imagen->tiene_archivo_mayor_4gib) {
        res.fat32_permitido = false;
        if (config.sistema_archivos == TipoSistemaArchivos::Fat32) {
            res.motivo_bloqueo =
                "FAT32 bloqueado: la imagen contiene un archivo > 4 GiB (" +
                imagen->ruta_archivo_mayor + ", " + formatear_bytes(imagen->tamano_archivo_mayor) +
                "). Seleccione NTFS.";
            return res;
        }
    }

    if (config.sistema_archivos == TipoSistemaArchivos::Ntfs) {
        res.bytes_particion_esp = calcular_bytes_esp_ntfs(*imagen);
    }
    res.bytes_requeridos_dispositivo =
        imagen->tamano_extraible_bytes + res.bytes_particion_esp + (64ULL * kMiB);
    if (res.bytes_requeridos_dispositivo > dispositivo->tamano_bytes) {
        res.motivo_bloqueo = "Capacidad insuficiente en la USB para el contenido y particiones.";
        return res;
    }

    res.es_valido = true;
    return res;
}

} // namespace rufus
