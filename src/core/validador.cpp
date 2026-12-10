#include "rufus/core/validador.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <unistd.h>
#include <vector>

namespace rufus {

namespace {

constexpr uint16_t kSectoresReservadosFat = 32U;
constexpr uint8_t kCantidadTablasFat = 2U;
constexpr uint32_t kMinClustersFat32 = 65525U;
constexpr uint32_t kMaxClustersFat32 = 0x0FFFFFF5U;

// Comprueba si un tamano de cluster (en sectores de 512 B) produce una geometria
// FAT32 valida para la particion indicada (misma convergencia que Formateador).
bool es_cluster_fat32_valido(uint64_t bytes_particion, uint32_t tamano_cluster_bytes) noexcept {
    if (tamano_cluster_bytes < kTamanoSector || tamano_cluster_bytes > 32768U ||
        (tamano_cluster_bytes % kTamanoSector) != 0) {
        return false;
    }
    const uint32_t spc = static_cast<uint32_t>(tamano_cluster_bytes / kTamanoSector);
    if (spc == 0 || (spc & (spc - 1U)) != 0) {
        return false;
    }

    const uint64_t total_sectores = bytes_particion / kTamanoSector;
    if (total_sectores > UINT32_MAX || total_sectores <= kSectoresReservadosFat + 2ULL) {
        return false;
    }

    uint64_t sectores_fat = 1;
    uint64_t prev_sectores_fat = 0;
    uint64_t clusters = 0;

    for (;;) {
        const uint64_t sobrecarga =
            kSectoresReservadosFat + static_cast<uint64_t>(kCantidadTablasFat) * sectores_fat;
        if (total_sectores <= sobrecarga) {
            return false;
        }
        clusters = (total_sectores - sobrecarga) / spc;
        const uint64_t necesarios =
            ((clusters + 2ULL) * sizeof(uint32_t) + kTamanoSector - 1ULL) / kTamanoSector;
        if (necesarios == sectores_fat) {
            break;
        }
        if (necesarios == prev_sectores_fat) {
            if (necesarios > sectores_fat) {
                sectores_fat = necesarios;
                const uint64_t ov2 =
                    kSectoresReservadosFat + static_cast<uint64_t>(kCantidadTablasFat) * sectores_fat;
                if (total_sectores <= ov2) {
                    return false;
                }
                clusters = (total_sectores - ov2) / spc;
            }
            break;
        }
        prev_sectores_fat = sectores_fat;
        sectores_fat = necesarios;
    }

    return clusters >= kMinClustersFat32 && clusters <= kMaxClustersFat32 &&
           sectores_fat <= UINT32_MAX;
}

bool existe_ejecutable_sistema(const char* nombre) noexcept {
    static const char* const kRutas[] = {
        "/usr/sbin/", "/sbin/", "/usr/bin/", "/bin/", "/usr/local/sbin/", "/usr/local/bin/",
    };
    for (const char* dir : kRutas) {
        std::string completa = std::string(dir) + nombre;
        if (::access(completa.c_str(), X_OK) == 0) {
            return true;
        }
    }
    return false;
}

} // namespace

uint64_t ValidadorConfiguracion::calcular_bytes_esp_ntfs(const InfoImagen& imagen) noexcept {
    // Opcion B: 512 MiB para ISOs Alpine (cargador + apks/modloop/apkovl),
    // 64 MiB para otras ISOs.
    return imagen.es_diseno_alpine ? (512ULL * kMiB) : (64ULL * kMiB);
}

std::vector<uint32_t> ValidadorConfiguracion::tamanos_cluster_validos(
    TipoSistemaArchivos fs,
    uint64_t bytes_particion) {
    std::vector<uint32_t> validos;
    validos.push_back(0U); // 0 = Por defecto (Auto)

    if (fs == TipoSistemaArchivos::Fat32) {
        // Si aun no hay dispositivo seleccionado, usar referencia de 16 GiB para el desplegable.
        const uint64_t tam_eval = (bytes_particion >= 64ULL * kMiB)
                                      ? bytes_particion
                                      : (16ULL * kGiB);
        static const uint32_t kCandidatosFat32[] = {
            512U, 1024U, 2048U, 4096U, 8192U, 16384U, 32768U,
        };
        for (uint32_t c : kCandidatosFat32) {
            if (es_cluster_fat32_valido(tam_eval, c)) {
                validos.push_back(c);
            }
        }
        return validos;
    }

    // NTFS admite tamanos de cluster desde 512 B hasta 64 KiB.
    static const uint32_t kCandidatosNtfs[] = {
        512U, 1024U, 2048U, 4096U, 8192U, 16384U, 32768U, 65536U,
    };
    for (uint32_t c : kCandidatosNtfs) {
        validos.push_back(c);
    }
    return validos;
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
        if (ch < 32 || ch > 126) {
            continue;
        }
        char c = static_cast<char>(ch);
        if (fs == TipoSistemaArchivos::Fat32) {
            if (c >= 'a' && c <= 'z') {
                c = static_cast<char>(c - 'a' + 'A');
            }
            // Caracteres ilegales en etiquetas FAT32 segun especificacion Microsoft FAT.
            if (std::strchr("\"*+,./:;<=>?[\\]|", c) != nullptr) {
                c = '_';
            }
        }
        salida.push_back(c);
    }

    // Recortar espacios al final.
    while (!salida.empty() && salida.back() == ' ') {
        salida.pop_back();
    }
    return salida.empty() ? "RUFUS_USB" : salida;
}

ResultadoValidacion ValidadorConfiguracion::validar(
    const std::optional<DispositivoUsb>& dispositivo,
    const std::optional<InfoImagen>& imagen,
    const ConfiguracionFormato& config,
    bool es_root) {
    ResultadoValidacion res;

    // 1. Calcular tamanos de cluster validos segun FS y capacidad disponible de particion.
    uint64_t bytes_particion_est = dispositivo ? dispositivo->tamano_bytes : (16ULL * kGiB);
    if (bytes_particion_est > 4ULL * kMiB) {
        bytes_particion_est -= 2ULL * kMiB; // Margen para cabeceras MBR/GPT
    }
    if (config.sistema_archivos == TipoSistemaArchivos::Ntfs && imagen && imagen->es_valida()) {
        const uint64_t esp = calcular_bytes_esp_ntfs(*imagen);
        if (bytes_particion_est > esp) {
            bytes_particion_est -= esp;
        }
    }
    res.tamanos_cluster_validos =
        tamanos_cluster_validos(config.sistema_archivos, bytes_particion_est);

    // 2. Permisos root obligatorios.
    if (!es_root) {
        res.motivo_bloqueo = "Se requieren privilegios de superusuario (ejecute con sudo).";
        return res;
    }

    // 3. Dispositivo USB seguro y valido.
    if (!dispositivo) {
        res.motivo_bloqueo = "No hay ninguna memoria USB extraible seleccionada.";
        return res;
    }
    if (!dispositivo->es_usb_seleccionable()) {
        res.motivo_bloqueo = "Dispositivo rechazado por seguridad: " + dispositivo->motivo_rechazo;
        return res;
    }
    if (dispositivo->montado) {
        res.advertencias.push_back(
            "La USB tiene particiones montadas; se desmontaran automaticamente con umount2().");
    }

    // 4. Imagen valida.
    if (!imagen) {
        res.motivo_bloqueo = "Seleccione una imagen de sistema operativo (.iso, .img, .raw).";
        return res;
    }
    if (!imagen->es_valida()) {
        res.motivo_bloqueo = "Imagen no admitida: " + imagen->mensaje_error;
        return res;
    }

    // 5. Capacidades de modo y archivos segun la imagen.
    res.modo_bruto_permitido = true;
    res.modo_iso_permitido = (imagen->tipo == TipoImagen::Iso9660);
    res.fat32_permitido = !imagen->tiene_archivo_mayor_4gib;
    res.ntfs_permitido = true;
    res.bios_permitido = imagen->soporta_bios;
    res.uefi_permitido = imagen->soporta_uefi;
    res.mbr_permitido = true;
    res.gpt_permitido = true;

    // 6. Validacion para modo Escritura en bruto (Raw).
    if (config.modo == ModoEscritura::Bruto) {
        res.bytes_requeridos_dispositivo = imagen->tamano_total_bytes;
        if (imagen->tamano_total_bytes > dispositivo->tamano_bytes) {
            res.motivo_bloqueo = "Capacidad insuficiente en la USB: la imagen requiere " +
                                 formatear_bytes(imagen->tamano_total_bytes) + " y el USB tiene " +
                                 formatear_bytes(dispositivo->tamano_bytes) + ".";
            return res;
        }
        if (imagen->tipo == TipoImagen::Iso9660 && !imagen->es_hibrida) {
            res.advertencias.push_back(
                "Esta ISO no parece ser hibrida; en modo Raw podria no arrancar en algunos equipos. "
                "Considere usar 'Preparacion desde ISO'.");
        }
        res.es_valido = true;
        return res;
    }

    // 7. Validacion para modo Preparacion desde ISO.
    if (!res.modo_iso_permitido) {
        res.motivo_bloqueo =
            "La imagen seleccionada (.img/.raw) solo admite el modo 'Escritura en bruto (Raw)'.";
        return res;
    }

    // 8. Compatibilidad de destino de arranque (BIOS / UEFI) — eje independiente de MBR/GPT.
    if (!imagen->soporta_bios && !imagen->soporta_uefi) {
        res.motivo_bloqueo =
            "La ISO no contiene firmas ni estructuras de arranque BIOS ni UEFI reconocibles.";
        return res;
    }
    if (config.destino_arranque == DestinoArranque::Bios && !res.bios_permitido) {
        res.motivo_bloqueo =
            "Combinacion incompatible: la imagen seleccionada solo soporta arranque UEFI, no BIOS. "
            "Cambie el destino de arranque a UEFI.";
        return res;
    }
    if (config.destino_arranque == DestinoArranque::Uefi && !res.uefi_permitido) {
        res.motivo_bloqueo =
            "Combinacion incompatible: la imagen seleccionada solo soporta arranque BIOS, no UEFI. "
            "Cambie el destino de arranque a BIOS.";
        return res;
    }

    // 9. Limite de 4 GiB por archivo en FAT32 (ISO 9660 Nivel 3 multi-extent).
    if (imagen->tiene_archivo_mayor_4gib && config.sistema_archivos == TipoSistemaArchivos::Fat32) {
        res.motivo_bloqueo =
            "FAT32 bloqueado: el archivo '" + imagen->ruta_archivo_mayor + "' mide " +
            formatear_bytes(imagen->tamano_archivo_mayor) +
            " y supera el limite de 4 GiB de FAT32. Seleccione NTFS.";
        return res;
    }

    // 10. Limite de MBR para discos > 2 TiB.
    if (config.esquema_particion == EsquemaParticion::Mbr &&
        dispositivo->tamano_bytes > (static_cast<uint64_t>(UINT32_MAX) * kTamanoSector)) {
        res.mbr_permitido = false;
        res.motivo_bloqueo =
            "MBR no soporta discos mayores a 2 TiB. Seleccione esquema GPT.";
        return res;
    }

    // 11. Verificacion de tamano de cluster seleccionado.
    if (std::find(res.tamanos_cluster_validos.begin(),
                  res.tamanos_cluster_validos.end(),
                  config.tamano_cluster_bytes) == res.tamanos_cluster_validos.end()) {
        res.motivo_bloqueo =
            "El tamano de unidad de asignacion seleccionado (" +
            std::to_string(config.tamano_cluster_bytes) +
            " B) no es valido para " + std::string(a_texto(config.sistema_archivos)) +
            " en esta capacidad.";
        return res;
    }

    // 12. Capacidad total requerida en la USB (datos + ESP dual en NTFS + sobrecarga de FS).
    if (config.sistema_archivos == TipoSistemaArchivos::Ntfs) {
        res.bytes_particion_esp = calcular_bytes_esp_ntfs(*imagen);
    }
    const uint64_t sobrecarga_fs = 64ULL * kMiB;
    const uint64_t particion_bios_gpt =
        (config.esquema_particion == EsquemaParticion::Gpt &&
         config.destino_arranque == DestinoArranque::Bios)
            ? (1ULL * kMiB)
            : 0ULL;

    res.bytes_requeridos_dispositivo =
        imagen->tamano_extraible_bytes + res.bytes_particion_esp + sobrecarga_fs + particion_bios_gpt;

    if (res.bytes_requeridos_dispositivo > dispositivo->tamano_bytes) {
        res.motivo_bloqueo = "Capacidad insuficiente en la USB: se requieren aprox. " +
                             formatear_bytes(res.bytes_requeridos_dispositivo) +
                             " y la unidad dispone de " +
                             formatear_bytes(dispositivo->tamano_bytes) + ".";
        return res;
    }

    // 13. Verificar disponibilidad de herramientas del sistema requeridas por esta configuracion.
    if (config.sistema_archivos == TipoSistemaArchivos::Ntfs &&
        !existe_ejecutable_sistema("mkfs.ntfs")) {
        res.motivo_bloqueo =
            "Falta 'mkfs.ntfs' en el sistema para formatear NTFS (instale el paquete ntfs-3g).";
        return res;
    }
    if (config.destino_arranque == DestinoArranque::Bios &&
        !existe_ejecutable_sistema("grub-install")) {
        res.motivo_bloqueo =
            "Falta 'grub-install' para instalar arranque BIOS (instale grub-pc-bin y grub2-common).";
        return res;
    }
    if (config.destino_arranque == DestinoArranque::Uefi &&
        config.sistema_archivos == TipoSistemaArchivos::Ntfs &&
        !existe_ejecutable_sistema("grub-mkimage")) {
        res.motivo_bloqueo =
            "Falta 'grub-mkimage' para generar el cargador UEFI+NTFS (instale grub-efi-amd64-bin).";
        return res;
    }

    // 14. Avisos informativos utiles (no bloqueantes).
    if (config.esquema_particion == EsquemaParticion::Gpt &&
        config.destino_arranque == DestinoArranque::Bios) {
        res.advertencias.push_back(
            "GPT + BIOS: se creara una particion BIOS Boot (EF02, 1 MiB) para GRUB2.");
    }
    if (config.esquema_particion == EsquemaParticion::Mbr &&
        config.destino_arranque == DestinoArranque::Uefi) {
        res.advertencias.push_back(
            "MBR + UEFI: compatible con firmwares UEFI estandar mediante particion ESP FAT32.");
    }

    res.es_valido = true;
    return res;
}

} // namespace rufus
