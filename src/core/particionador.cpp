#include "rufus/core/particionador.hpp"
#include "rufus/core/descriptor_unico.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace rufus {

namespace {

constexpr uint64_t kSectoresAlineacion = 2048ULL; // 1 MiB
constexpr uint32_t kCantidadEntradasGpt = 128U;
constexpr uint32_t kTamanoEntradaGpt = 128U;
constexpr uint64_t kSectoresEntradasGpt =
    (kCantidadEntradasGpt * kTamanoEntradaGpt) / kTamanoSector; // 32

// GUIDs estandar de tipos de particion GPT (formato mixed-endian en disco).
constexpr uint8_t kGuidSistemaEfi[16] = {
    0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11,
    0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B,
};
constexpr uint8_t kGuidDatosBasicos[16] = {
    0xA2, 0xA0, 0xD0, 0xEB, 0xE5, 0xB9, 0x33, 0x44,
    0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7,
};
constexpr uint8_t kGuidArranqueBios[16] = {
    0x48, 0x61, 0x68, 0x21, 0x49, 0x64, 0x6F, 0x6E,
    0x74, 0x4E, 0x65, 0x65, 0x64, 0x45, 0x46, 0x49,
};

void escribir_u32(uint8_t* buf, size_t off, uint32_t val) noexcept {
    buf[off] = static_cast<uint8_t>(val & 0xFFU);
    buf[off + 1] = static_cast<uint8_t>((val >> 8U) & 0xFFU);
    buf[off + 2] = static_cast<uint8_t>((val >> 16U) & 0xFFU);
    buf[off + 3] = static_cast<uint8_t>((val >> 24U) & 0xFFU);
}

void escribir_u64(uint8_t* buf, size_t off, uint64_t val) noexcept {
    escribir_u32(buf, off, static_cast<uint32_t>(val & 0xFFFFFFFFULL));
    escribir_u32(buf, off + 4, static_cast<uint32_t>(val >> 32U));
}

uint32_t leer_u32(const uint8_t* buf, size_t off) noexcept {
    return static_cast<uint32_t>(buf[off]) |
           (static_cast<uint32_t>(buf[off + 1]) << 8U) |
           (static_cast<uint32_t>(buf[off + 2]) << 16U) |
           (static_cast<uint32_t>(buf[off + 3]) << 24U);
}

uint64_t leer_u64(const uint8_t* buf, size_t off) noexcept {
    return static_cast<uint64_t>(leer_u32(buf, off)) |
           (static_cast<uint64_t>(leer_u32(buf, off + 4)) << 32U);
}

uint32_t crc32_bytes(const uint8_t* buf, size_t len) noexcept {
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t i = 0; i < len; ++i) {
        crc ^= buf[i];
        for (int b = 0; b < 8; ++b) {
            uint32_t mascara = static_cast<uint32_t>(-static_cast<int32_t>(crc & 1U));
            crc = (crc >> 1U) ^ (0xEDB88320U & mascara);
        }
    }
    return ~crc;
}

bool pwrite_completo(int fd, const uint8_t* buf, size_t len, uint64_t off, std::string& err_salida) {
    size_t escrito = 0;
    while (escrito < len) {
        ssize_t n = ::pwrite(fd, buf + escrito, len - escrito, static_cast<off_t>(off + escrito));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            int e = (n == 0) ? EIO : errno;
            err_salida = std::string("Error escribiendo tabla de particiones: ") + std::strerror(e);
            return false;
        }
        escrito += static_cast<size_t>(n);
    }
    return true;
}

bool pread_completo(int fd, uint8_t* buf, size_t len, uint64_t off, std::string& err_salida) {
    size_t leido = 0;
    while (leido < len) {
        ssize_t n = ::pread(fd, buf + leido, len - leido, static_cast<off_t>(off + leido));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            int e = (n == 0) ? EIO : errno;
            err_salida = std::string("Error leyendo tabla de particiones: ") + std::strerror(e);
            return false;
        }
        leido += static_cast<size_t>(n);
    }
    return true;
}

bool crear_guid_aleatorio(uint8_t guid[16], std::string& err_salida) {
    DescriptorUnico fd(::open("/dev/urandom", O_RDONLY | O_CLOEXEC));
    if (!fd.es_valido()) {
        err_salida = std::string("No se pudo abrir /dev/urandom: ") + std::strerror(errno);
        return false;
    }
    uint8_t crudo[16];
    size_t leido = 0;
    while (leido < sizeof(crudo)) {
        ssize_t n = ::read(fd.obtener(), crudo + leido, sizeof(crudo) - leido);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            err_salida = "Error leyendo bytes aleatorios para GUID.";
            return false;
        }
        leido += static_cast<size_t>(n);
    }
    crudo[6] = static_cast<uint8_t>((crudo[6] & 0x0FU) | 0x40U);
    crudo[8] = static_cast<uint8_t>((crudo[8] & 0x3FU) | 0x80U);

    guid[0] = crudo[3];
    guid[1] = crudo[2];
    guid[2] = crudo[1];
    guid[3] = crudo[0];
    guid[4] = crudo[5];
    guid[5] = crudo[4];
    guid[6] = crudo[7];
    guid[7] = crudo[6];
    std::memcpy(guid + 8, crudo + 8, 8);
    return true;
}

const uint8_t* guid_tipo_para_rol(RolParticion rol) noexcept {
    switch (rol) {
        case RolParticion::ArranqueBios: return kGuidArranqueBios;
        case RolParticion::SistemaEfi:   return kGuidSistemaEfi;
        case RolParticion::DatosFat32:   return kGuidDatosBasicos;
        case RolParticion::DatosNtfs:    return kGuidDatosBasicos;
    }
    return kGuidDatosBasicos;
}

uint8_t tipo_mbr_para_particion(const EspecificacionParticion& esp) noexcept {
    switch (esp.rol) {
        case RolParticion::SistemaEfi:
            // FAT32 arrancable en BIOS usa 0x0C; ESP UEFI pura usa 0xEF.
            return esp.arrancable_mbr ? 0x0CU : 0xEFU;
        case RolParticion::DatosFat32:
            return 0x0CU; // FAT32 LBA
        case RolParticion::DatosNtfs:
            return 0x07U; // NTFS/exFAT
        case RolParticion::ArranqueBios:
            return 0x00U;
    }
    return 0x0CU;
}

void escribir_cabecera_gpt(uint8_t sector[512],
                           uint64_t lba_actual,
                           uint64_t lba_respaldo,
                           uint64_t lba_entradas,
                           uint64_t ultimo_lba_usable,
                           uint32_t crc_entradas,
                           const uint8_t guid_disco[16]) noexcept {
    std::memset(sector, 0, 512);
    std::memcpy(sector, "EFI PART", 8);
    escribir_u32(sector, 8, 0x00010000U);
    escribir_u32(sector, 12, 92U);
    escribir_u64(sector, 24, lba_actual);
    escribir_u64(sector, 32, lba_respaldo);
    escribir_u64(sector, 40, 34ULL);
    escribir_u64(sector, 48, ultimo_lba_usable);
    std::memcpy(sector + 56, guid_disco, 16);
    escribir_u64(sector, 72, lba_entradas);
    escribir_u32(sector, 80, kCantidadEntradasGpt);
    escribir_u32(sector, 84, kTamanoEntradaGpt);
    escribir_u32(sector, 88, crc_entradas);
    escribir_u32(sector, 16, crc32_bytes(sector, 92));
}

bool verificar_sector_cabecera_gpt(const uint8_t sector[512],
                                   uint64_t actual_esperado,
                                   uint64_t respaldo_esperado,
                                   uint64_t lba_entradas_esperado,
                                   uint32_t crc_entradas_esperado) noexcept {
    if (std::memcmp(sector, "EFI PART", 8) != 0) {
        return false;
    }
    uint8_t copia[92];
    std::memcpy(copia, sector, 92);
    std::memset(copia + 16, 0, 4);
    if (crc32_bytes(copia, 92) != leer_u32(sector, 16)) {
        return false;
    }
    return leer_u64(sector, 24) == actual_esperado &&
           leer_u64(sector, 32) == respaldo_esperado &&
           leer_u64(sector, 72) == lba_entradas_esperado &&
           leer_u32(sector, 80) == kCantidadEntradasGpt &&
           leer_u32(sector, 84) == kTamanoEntradaGpt &&
           leer_u32(sector, 88) == crc_entradas_esperado;
}

} // namespace

bool Particionador::construir_plan(uint64_t bytes_dispositivo,
                                   const ConfiguracionFormato& config,
                                   uint64_t bytes_esp,
                                   PlanParticion& plan_salida,
                                   std::string& error_salida) {
    plan_salida = PlanParticion{};
    plan_salida.esquema = config.esquema_particion;

    if (bytes_dispositivo < 68ULL * kMiB || (bytes_dispositivo % kTamanoSector) != 0) {
        error_salida = "Capacidad del dispositivo invalida o demasiado pequena para particionar.";
        return false;
    }

    const uint64_t total_sectores = bytes_dispositivo / kTamanoSector;
    uint64_t ultimo_alineado = 0;

    if (config.esquema_particion == EsquemaParticion::Gpt) {
        if (total_sectores <= kSectoresEntradasGpt + 1ULL + kSectoresAlineacion) {
            error_salida = "El dispositivo es demasiado pequeno para una tabla GPT.";
            return false;
        }
        const uint64_t limite_fin =
            ((total_sectores - kSectoresEntradasGpt - 1ULL) / kSectoresAlineacion) *
            kSectoresAlineacion;
        if (limite_fin <= kSectoresAlineacion) {
            error_salida = "Sin espacio utilizable para particiones GPT.";
            return false;
        }
        ultimo_alineado = limite_fin - 1ULL;
    } else {
        // MBR usa campos LBA de 32 bits (hasta 2 TiB).
        const uint64_t sectores_tope =
            std::min<uint64_t>(total_sectores, static_cast<uint64_t>(UINT32_MAX));
        const uint64_t limite_fin = (sectores_tope / kSectoresAlineacion) * kSectoresAlineacion;
        if (limite_fin <= kSectoresAlineacion) {
            error_salida = "Sin espacio utilizable para particiones MBR.";
            return false;
        }
        ultimo_alineado = limite_fin - 1ULL;
    }

    uint64_t cursor = kSectoresAlineacion; // Inicio alineado a 1 MiB (LBA 2048)

    if (config.esquema_particion == EsquemaParticion::Gpt) {
        // GPT + BIOS requiere particion BIOS Boot (EF02, 1 MiB) para core.img de GRUB.
        if (config.destino_arranque == DestinoArranque::Bios) {
            EspecificacionParticion bios_boot;
            bios_boot.rol = RolParticion::ArranqueBios;
            bios_boot.lba_inicio = cursor;
            bios_boot.lba_fin = cursor + kSectoresAlineacion - 1ULL;
            bios_boot.nombre_gpt = "BIOS Boot";
            plan_salida.particiones.push_back(bios_boot);
            cursor = bios_boot.lba_fin + 1ULL;
        }

        if (config.sistema_archivos == TipoSistemaArchivos::Fat32) {
            EspecificacionParticion p;
            p.rol = (config.destino_arranque == DestinoArranque::Uefi)
                        ? RolParticion::SistemaEfi
                        : RolParticion::DatosFat32;
            p.lba_inicio = cursor;
            p.lba_fin = ultimo_alineado;
            p.nombre_gpt =
                (config.destino_arranque == DestinoArranque::Uefi) ? "EFI System" : "Rufus FAT32";
            if (p.lba_fin <= p.lba_inicio + (64ULL * kSectoresAlineacion)) {
                error_salida = "Espacio insuficiente para crear particion FAT32 valida.";
                return false;
            }
            plan_salida.particiones.push_back(p);
        } else {
            // NTFS: estrategia dual (particion ESP/Boot FAT32 + particion principal NTFS).
            const uint64_t esp_efectiva = std::max<uint64_t>(bytes_esp, 64ULL * kMiB);
            const uint64_t sectores_esp =
                ((esp_efectiva + kMiB - 1ULL) / kMiB) * kSectoresAlineacion;
            if (cursor + sectores_esp + (64ULL * kSectoresAlineacion) > ultimo_alineado) {
                error_salida = "Capacidad insuficiente para particion ESP FAT32 + particion NTFS.";
                return false;
            }
            EspecificacionParticion esp;
            esp.rol = RolParticion::SistemaEfi;
            esp.lba_inicio = cursor;
            esp.lba_fin = cursor + sectores_esp - 1ULL;
            esp.nombre_gpt =
                (config.destino_arranque == DestinoArranque::Uefi) ? "EFI System" : "Rufus Boot";
            plan_salida.particiones.push_back(esp);
            cursor = esp.lba_fin + 1ULL;

            EspecificacionParticion ntfs;
            ntfs.rol = RolParticion::DatosNtfs;
            ntfs.lba_inicio = cursor;
            ntfs.lba_fin = ultimo_alineado;
            ntfs.nombre_gpt = "Rufus NTFS";
            plan_salida.particiones.push_back(ntfs);
        }
        return true;
    }

    // Distribucion MBR
    if (config.sistema_archivos == TipoSistemaArchivos::Fat32) {
        EspecificacionParticion p;
        p.rol = (config.destino_arranque == DestinoArranque::Uefi)
                    ? RolParticion::SistemaEfi
                    : RolParticion::DatosFat32;
        p.lba_inicio = cursor;
        p.lba_fin = ultimo_alineado;
        p.arrancable_mbr = (config.destino_arranque == DestinoArranque::Bios);
        if (p.lba_fin <= p.lba_inicio + (64ULL * kSectoresAlineacion)) {
            error_salida = "Espacio insuficiente para particion FAT32 MBR.";
            return false;
        }
        plan_salida.particiones.push_back(p);
    } else {
        // MBR + NTFS: Boot/ESP FAT32 + particion principal NTFS.
        const uint64_t esp_efectiva = std::max<uint64_t>(bytes_esp, 64ULL * kMiB);
        const uint64_t sectores_esp =
            ((esp_efectiva + kMiB - 1ULL) / kMiB) * kSectoresAlineacion;
        if (cursor + sectores_esp + (64ULL * kSectoresAlineacion) > ultimo_alineado) {
            error_salida = "Capacidad insuficiente para particion Boot/ESP + NTFS en MBR.";
            return false;
        }

        EspecificacionParticion esp;
        esp.rol = RolParticion::SistemaEfi;
        esp.lba_inicio = cursor;
        esp.lba_fin = cursor + sectores_esp - 1ULL;
        esp.arrancable_mbr = (config.destino_arranque == DestinoArranque::Bios);
        plan_salida.particiones.push_back(esp);
        cursor = esp.lba_fin + 1ULL;

        EspecificacionParticion ntfs;
        ntfs.rol = RolParticion::DatosNtfs;
        ntfs.lba_inicio = cursor;
        ntfs.lba_fin = ultimo_alineado;
        ntfs.arrancable_mbr = false;
        plan_salida.particiones.push_back(ntfs);
    }

    return true;
}

bool Particionador::aplicar_plan(int fd_disco,
                                 uint64_t bytes_dispositivo,
                                 const PlanParticion& plan,
                                 const std::atomic<bool>& bandera_cancelar,
                                 std::string& error_salida,
                                 const CallbackLog& al_registrar) {
    if (plan.particiones.empty()) {
        error_salida = "Plan de particionado vacio.";
        return false;
    }
    if (bandera_cancelar.load(std::memory_order_relaxed)) {
        error_salida = "Operacion cancelada antes de particionar.";
        return false;
    }

    const uint64_t total_sectores = bytes_dispositivo / kTamanoSector;

    // Borrar primeros 2 MiB y ultimo 1 MiB para eliminar firmas antiguas MBR/GPT/superbloques.
    if (al_registrar) {
        al_registrar("Limpiando cabeceras previas del disco (primeros 2 MiB y ultimo 1 MiB)...");
    }
    std::vector<uint8_t> ceros(1U * 1024U * 1024U, 0);
    const size_t limpieza_inicio = static_cast<size_t>(std::min<uint64_t>(2ULL * kMiB, bytes_dispositivo));
    for (size_t off = 0; off < limpieza_inicio; off += ceros.size()) {
        if (bandera_cancelar.load(std::memory_order_relaxed)) {
            error_salida = "Operacion cancelada durante la limpieza de cabeceras.";
            return false;
        }
        size_t bloque = std::min(ceros.size(), limpieza_inicio - off);
        if (!pwrite_completo(fd_disco, ceros.data(), bloque, off, error_salida)) {
            return false;
        }
    }
    if (bytes_dispositivo > kMiB) {
        if (!pwrite_completo(fd_disco, ceros.data(), ceros.size(), bytes_dispositivo - kMiB, error_salida)) {
            return false;
        }
    }

    if (plan.esquema == EsquemaParticion::Mbr) {
        if (plan.particiones.size() > 4) {
            error_salida = "MBR soporta maximo 4 particiones primarias.";
            return false;
        }
        if (al_registrar) {
            al_registrar("Escribiendo tabla de particiones MBR (" +
                         std::to_string(plan.particiones.size()) + " particion(es))...");
        }
        uint8_t mbr[512]{};
        uint8_t firma_guid[16];
        if (!crear_guid_aleatorio(firma_guid, error_salida)) {
            return false;
        }
        std::memcpy(mbr + 440, firma_guid, 4);

        for (size_t i = 0; i < plan.particiones.size(); ++i) {
            const auto& esp = plan.particiones[i];
            const uint64_t cantidad = esp.lba_fin - esp.lba_inicio + 1ULL;
            if (esp.lba_inicio > UINT32_MAX || cantidad > UINT32_MAX) {
                error_salida = "Particion excede el limite LBA de 32 bits de MBR.";
                return false;
            }
            uint8_t* pe = mbr + 446 + i * 16;
            pe[0] = esp.arrancable_mbr ? 0x80U : 0x00U;
            pe[1] = 0xFEU;
            pe[2] = 0xFFU;
            pe[3] = 0xFFU;
            pe[4] = tipo_mbr_para_particion(esp);
            pe[5] = 0xFEU;
            pe[6] = 0xFFU;
            pe[7] = 0xFFU;
            escribir_u32(pe, 8, static_cast<uint32_t>(esp.lba_inicio));
            escribir_u32(pe, 12, static_cast<uint32_t>(cantidad));
        }
        mbr[510] = 0x55U;
        mbr[511] = 0xAAU;

        if (!pwrite_completo(fd_disco, mbr, sizeof(mbr), 0, error_salida)) {
            return false;
        }
    } else {
        // GPT con MBR protector + cabeceras/tablas primaria y de respaldo.
        if (al_registrar) {
            al_registrar("Escribiendo tabla de particiones GPT (" +
                         std::to_string(plan.particiones.size()) +
                         " particion(es), respaldo al final del disco)...");
        }
        uint8_t pmbr[512]{};
        uint8_t* pe = pmbr + 446;
        pe[1] = 0x00U;
        pe[2] = 0x02U;
        pe[3] = 0x00U;
        pe[4] = 0xEEU;
        pe[5] = 0xFFU;
        pe[6] = 0xFFU;
        pe[7] = 0xFFU;
        escribir_u32(pe, 8, 1U);
        const uint32_t longitud_protegida =
            (total_sectores - 1ULL > UINT32_MAX) ? UINT32_MAX
                                                 : static_cast<uint32_t>(total_sectores - 1ULL);
        escribir_u32(pe, 12, longitud_protegida);
        pmbr[510] = 0x55U;
        pmbr[511] = 0xAAU;

        uint8_t guid_disco[16];
        if (!crear_guid_aleatorio(guid_disco, error_salida)) {
            return false;
        }

        std::vector<uint8_t> entradas(kCantidadEntradasGpt * kTamanoEntradaGpt, 0);
        for (size_t i = 0; i < plan.particiones.size(); ++i) {
            const auto& esp = plan.particiones[i];
            uint8_t* ent = entradas.data() + i * kTamanoEntradaGpt;
            std::memcpy(ent, guid_tipo_para_rol(esp.rol), 16);
            if (!crear_guid_aleatorio(ent + 16, error_salida)) {
                return false;
            }
            escribir_u64(ent, 32, esp.lba_inicio);
            escribir_u64(ent, 40, esp.lba_fin);
            const size_t nlen = std::min<size_t>(esp.nombre_gpt.size(), 35U);
            for (size_t c = 0; c < nlen; ++c) {
                ent[56 + c * 2] = static_cast<uint8_t>(esp.nombre_gpt[c]);
                ent[56 + c * 2 + 1] = 0;
            }
        }

        const uint32_t crc_entradas = crc32_bytes(entradas.data(), entradas.size());
        const uint64_t ultimo_usable = total_sectores - kSectoresEntradasGpt - 2ULL;
        const uint64_t lba_entradas_respaldo = total_sectores - kSectoresEntradasGpt - 1ULL;

        uint8_t cab_primaria[512];
        uint8_t cab_respaldo[512];
        escribir_cabecera_gpt(cab_primaria, 1ULL, total_sectores - 1ULL, 2ULL,
                              ultimo_usable, crc_entradas, guid_disco);
        escribir_cabecera_gpt(cab_respaldo, total_sectores - 1ULL, 1ULL, lba_entradas_respaldo,
                              ultimo_usable, crc_entradas, guid_disco);

        if (!pwrite_completo(fd_disco, pmbr, sizeof(pmbr), 0, error_salida) ||
            !pwrite_completo(fd_disco, cab_primaria, sizeof(cab_primaria), kTamanoSector, error_salida) ||
            !pwrite_completo(fd_disco, entradas.data(), entradas.size(),
                             2ULL * kTamanoSector, error_salida) ||
            !pwrite_completo(fd_disco, entradas.data(), entradas.size(),
                             lba_entradas_respaldo * kTamanoSector, error_salida) ||
            !pwrite_completo(fd_disco, cab_respaldo, sizeof(cab_respaldo),
                             (total_sectores - 1ULL) * kTamanoSector, error_salida)) {
            return false;
        }
    }

    if (::fsync(fd_disco) != 0) {
        error_salida = std::string("fsync() tras escribir tabla de particiones fallo: ") +
                       std::strerror(errno);
        return false;
    }
    return true;
}

bool Particionador::verificar_plan(int fd_disco,
                                   uint64_t bytes_dispositivo,
                                   const PlanParticion& plan,
                                   std::string& error_salida) {
    struct stat st{};
    if (::fstat(fd_disco, &st) == 0 && S_ISBLK(st.st_mode)) {
        (void)::ioctl(fd_disco, BLKFLSBUF);
    }
    (void)::posix_fadvise(fd_disco, 0, 0, POSIX_FADV_DONTNEED);

    const uint64_t total_sectores = bytes_dispositivo / kTamanoSector;
    uint8_t mbr[512];
    if (!pread_completo(fd_disco, mbr, sizeof(mbr), 0, error_salida)) {
        return false;
    }
    if (mbr[510] != 0x55U || mbr[511] != 0xAAU) {
        error_salida = "Verificacion de particiones fallida: firma MBR 0x55AA ausente.";
        return false;
    }

    if (plan.esquema == EsquemaParticion::Mbr) {
        for (size_t i = 0; i < plan.particiones.size(); ++i) {
            const auto& esp = plan.particiones[i];
            const uint8_t* pe = mbr + 446 + i * 16;
            const uint8_t tipo_esperado = tipo_mbr_para_particion(esp);
            const uint32_t inicio_esperado = static_cast<uint32_t>(esp.lba_inicio);
            const uint32_t cantidad_esperada =
                static_cast<uint32_t>(esp.lba_fin - esp.lba_inicio + 1ULL);
            if (pe[4] != tipo_esperado ||
                leer_u32(pe, 8) != inicio_esperado ||
                leer_u32(pe, 12) != cantidad_esperada) {
                error_salida = "Verificacion MBR fallida: particion " + std::to_string(i + 1) +
                               " no coincide con el plan.";
                return false;
            }
        }
        return true;
    }

    // Verificacion GPT completa (primaria + respaldo + CRC32).
    if (mbr[446 + 4] != 0xEEU) {
        error_salida = "Verificacion GPT fallida: MBR protector (0xEE) ausente.";
        return false;
    }

    uint8_t cab_primaria[512];
    uint8_t cab_respaldo[512];
    std::vector<uint8_t> entradas_primarias(kCantidadEntradasGpt * kTamanoEntradaGpt);
    std::vector<uint8_t> entradas_respaldo(kCantidadEntradasGpt * kTamanoEntradaGpt);
    const uint64_t lba_entradas_respaldo = total_sectores - kSectoresEntradasGpt - 1ULL;

    if (!pread_completo(fd_disco, cab_primaria, sizeof(cab_primaria), kTamanoSector, error_salida) ||
        !pread_completo(fd_disco, entradas_primarias.data(), entradas_primarias.size(),
                        2ULL * kTamanoSector, error_salida) ||
        !pread_completo(fd_disco, entradas_respaldo.data(), entradas_respaldo.size(),
                        lba_entradas_respaldo * kTamanoSector, error_salida) ||
        !pread_completo(fd_disco, cab_respaldo, sizeof(cab_respaldo),
                        (total_sectores - 1ULL) * kTamanoSector, error_salida)) {
        return false;
    }

    if (entradas_primarias != entradas_respaldo) {
        error_salida =
            "Verificacion GPT fallida: la tabla de entradas de respaldo difiere de la primaria.";
        return false;
    }
    const uint32_t crc_entradas = crc32_bytes(entradas_primarias.data(), entradas_primarias.size());
    if (!verificar_sector_cabecera_gpt(cab_primaria, 1ULL, total_sectores - 1ULL, 2ULL, crc_entradas) ||
        !verificar_sector_cabecera_gpt(cab_respaldo, total_sectores - 1ULL, 1ULL,
                                       lba_entradas_respaldo, crc_entradas)) {
        error_salida =
            "Verificacion GPT fallida: cabeceras primaria o de respaldo invalidas (CRC/LBA).";
        return false;
    }

    for (size_t i = 0; i < plan.particiones.size(); ++i) {
        const auto& esp = plan.particiones[i];
        const uint8_t* ent = entradas_primarias.data() + i * kTamanoEntradaGpt;
        if (std::memcmp(ent, guid_tipo_para_rol(esp.rol), 16) != 0 ||
            leer_u64(ent, 32) != esp.lba_inicio ||
            leer_u64(ent, 40) != esp.lba_fin) {
            error_salida = "Verificacion GPT fallida: particion " + std::to_string(i + 1) +
                           " no coincide con el plan.";
            return false;
        }
    }
    return true;
}

} // namespace rufus
