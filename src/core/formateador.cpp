#include "rufus/core/formateador.hpp"
#include "rufus/core/descriptor_unico.hpp"
#include "rufus/core/validador.hpp"
#include "utilidades_sistema.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace rufus {

namespace {

constexpr uint16_t kSectoresReservadosFat = 32U;
constexpr uint8_t kCantidadTablasFat = 2U;
constexpr uint32_t kMinClustersFat32 = 65525U;
constexpr uint32_t kMaxClustersFat32 = 0x0FFFFFF5U;
constexpr uint32_t kFinCadenaFat = 0x0FFFFFFFU;
constexpr size_t kBloqueCeros = 4U * 1024U * 1024U;

struct GeometriaFat32 {
    uint32_t total_sectores = 0;
    uint32_t sectores_fat = 0;
    uint32_t clusters = 0;
    uint32_t sectores_por_cluster = 0;
    uint32_t sector_inicio_datos = 0;
};

void escribir_u16(uint8_t* p, size_t off, uint16_t v) noexcept {
    p[off] = static_cast<uint8_t>(v & 0xFFU);
    p[off + 1] = static_cast<uint8_t>((v >> 8U) & 0xFFU);
}

void escribir_u32(uint8_t* p, size_t off, uint32_t v) noexcept {
    p[off] = static_cast<uint8_t>(v & 0xFFU);
    p[off + 1] = static_cast<uint8_t>((v >> 8U) & 0xFFU);
    p[off + 2] = static_cast<uint8_t>((v >> 16U) & 0xFFU);
    p[off + 3] = static_cast<uint8_t>((v >> 24U) & 0xFFU);
}

bool pwrite_completo(int fd,
                     const uint8_t* buf,
                     size_t len,
                     uint64_t off,
                     const std::atomic<bool>& bandera_cancelar,
                     std::string& err_salida) {
    size_t escrito = 0;
    while (escrito < len) {
        if (bandera_cancelar.load(std::memory_order_relaxed)) {
            err_salida = "Operacion cancelada durante el formateo FAT32.";
            return false;
        }
        ssize_t n = ::pwrite(fd, buf + escrito, len - escrito, static_cast<off_t>(off + escrito));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            int e = (n == 0) ? EIO : errno;
            err_salida = std::string("Error escribiendo FAT32: ") + std::strerror(e);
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
            err_salida = std::string("Error verificando FAT32: ") + std::strerror(e);
            return false;
        }
        leido += static_cast<size_t>(n);
    }
    return true;
}

uint32_t leer_serie_aleatoria() {
    DescriptorUnico fd(::open("/dev/urandom", O_RDONLY | O_CLOEXEC));
    uint32_t val = 0x2026C0DEU;
    if (fd.es_valido()) {
        if (::read(fd.obtener(), &val, sizeof(val)) != static_cast<ssize_t>(sizeof(val))) {
            val = 0x2026C0DEU;
        }
    }
    return val;
}

bool calcular_fat32_para_spc(uint64_t total_sectores, uint32_t spc, GeometriaFat32& geom) {
    if (total_sectores > UINT32_MAX || spc == 0 || spc > 64 || (spc & (spc - 1U)) != 0) {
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
        const uint64_t sectores_datos = total_sectores - sobrecarga;
        clusters = sectores_datos / spc;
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

    if (clusters < kMinClustersFat32 || clusters > kMaxClustersFat32 || sectores_fat > UINT32_MAX) {
        return false;
    }

    geom.total_sectores = static_cast<uint32_t>(total_sectores);
    geom.sectores_fat = static_cast<uint32_t>(sectores_fat);
    geom.clusters = static_cast<uint32_t>(clusters);
    geom.sectores_por_cluster = spc;
    geom.sector_inicio_datos =
        kSectoresReservadosFat + static_cast<uint32_t>(kCantidadTablasFat) * geom.sectores_fat;
    return true;
}

bool elegir_geometria_fat32(uint64_t bytes_particion,
                            uint32_t cluster_solicitado,
                            GeometriaFat32& geom,
                            std::string& error_salida) {
    const uint64_t total_sectores = bytes_particion / kTamanoSector;
    if (cluster_solicitado > 0) {
        if ((cluster_solicitado % kTamanoSector) != 0) {
            error_salida = "El tamano de cluster FAT32 debe ser multiplo de 512 bytes.";
            return false;
        }
        const uint32_t spc = static_cast<uint32_t>(cluster_solicitado / kTamanoSector);
        if (!calcular_fat32_para_spc(total_sectores, spc, geom)) {
            error_salida = "El tamano de cluster (" + std::to_string(cluster_solicitado) +
                           " B) no es geometricamente valido para FAT32 en una particion de " +
                           formatear_bytes(bytes_particion) + ".";
            return false;
        }
        return true;
    }

    uint32_t spc_auto = 32U;
    if (bytes_particion <= 128ULL * kMiB) {
        spc_auto = 1U;
    } else if (bytes_particion <= 256ULL * kMiB) {
        spc_auto = 2U;
    } else if (bytes_particion <= 8ULL * kGiB) {
        spc_auto = 8U;
    } else if (bytes_particion <= 16ULL * kGiB) {
        spc_auto = 16U;
    } else {
        spc_auto = 32U;
    }

    while (spc_auto >= 1U) {
        if (calcular_fat32_para_spc(total_sectores, spc_auto, geom)) {
            return true;
        }
        if (spc_auto == 1U) {
            break;
        }
        spc_auto /= 2U;
    }

    error_salida = "La particion (" + formatear_bytes(bytes_particion) +
                   ") esta fuera del rango valido de FAT32.";
    return false;
}

void construir_etiqueta_fat11(const std::string& cruda, char salida[11]) {
    const std::string limpia =
        ValidadorConfiguracion::sanitizar_etiqueta_volumen(cruda, TipoSistemaArchivos::Fat32);
    std::memset(salida, ' ', 11);
    const size_t n = std::min<size_t>(limpia.size(), 11U);
    for (size_t i = 0; i < n; ++i) {
        char c = limpia[i];
        if (std::strchr("\"*+,./:;<=>?[\\]|", c) != nullptr) {
            c = '_';
        }
        salida[i] = c;
    }
}

bool obtener_bytes_destino(int fd, uint64_t& bytes_salida, std::string& error_salida) {
    struct stat st{};
    if (::fstat(fd, &st) != 0) {
        error_salida = std::string("fstat() fallo en particion: ") + std::strerror(errno);
        return false;
    }
    if (S_ISBLK(st.st_mode)) {
        uint64_t blk = 0;
        if (::ioctl(fd, BLKGETSIZE64, &blk) != 0) {
            error_salida = std::string("BLKGETSIZE64 fallo en particion: ") + std::strerror(errno);
            return false;
        }
        bytes_salida = blk;
        return true;
    }
    if (S_ISREG(st.st_mode)) {
        bytes_salida = static_cast<uint64_t>(st.st_size);
        return true;
    }
    error_salida = "Destino de formateo no es un bloque ni archivo regular.";
    return false;
}

} // namespace

bool Formateador::formatear_fat32(const std::string& ruta_particion,
                                  const std::string& etiqueta_volumen,
                                  uint32_t tamano_cluster_bytes,
                                  TipoFormato tipo_formato,
                                  const std::atomic<bool>& bandera_cancelar,
                                  std::string& error_salida,
                                  const CallbackProgreso& al_progresar,
                                  const CallbackLog& al_registrar) {
    DescriptorUnico fd(::open(ruta_particion.c_str(), O_RDWR | O_CLOEXEC | O_NOFOLLOW));
    if (!fd.es_valido()) {
        error_salida = "No se pudo abrir " + ruta_particion + " para formatear FAT32: " +
                       std::strerror(errno);
        return false;
    }

    uint64_t bytes_particion = 0;
    if (!obtener_bytes_destino(fd.obtener(), bytes_particion, error_salida)) {
        return false;
    }

    GeometriaFat32 geom;
    if (!elegir_geometria_fat32(bytes_particion, tamano_cluster_bytes, geom, error_salida)) {
        return false;
    }

    char etiqueta11[11];
    construir_etiqueta_fat11(etiqueta_volumen, etiqueta11);

    if (al_registrar) {
        al_registrar("Formateando " + ruta_particion + " como FAT32 propio (etiqueta='" +
                     std::string(etiqueta11, 11) + "', cluster=" +
                     std::to_string(geom.sectores_por_cluster * kTamanoSector) + " B, modo=" +
                     a_texto(tipo_formato) + ")...");
    }

    const uint64_t bytes_cluster = static_cast<uint64_t>(geom.sectores_por_cluster) * kTamanoSector;
    const uint64_t fin_metadatos =
        static_cast<uint64_t>(geom.sector_inicio_datos) * kTamanoSector + bytes_cluster;

    // Formato completo pone a cero toda la particion; formato rapido limpia metadatos y raiz.
    const uint64_t total_limpieza =
        (tipo_formato == TipoFormato::Completo) ? bytes_particion : fin_metadatos;
    std::vector<uint8_t> ceros(kBloqueCeros, 0);
    const auto inicio = std::chrono::steady_clock::now();

    for (uint64_t off = 0; off < total_limpieza;) {
        const size_t bloque =
            static_cast<size_t>(std::min<uint64_t>(total_limpieza - off, kBloqueCeros));
        if (!pwrite_completo(fd.obtener(), ceros.data(), bloque, off, bandera_cancelar, error_salida)) {
            return false;
        }
        off += bloque;
        if (al_progresar) {
            const double transcurrido =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - inicio).count();
            ActualizacionProgreso act;
            act.etapa = EtapaOperacion::Formateando;
            act.estado = EstadoEtapa::EnProgreso;
            act.progreso_etapa =
                0.85 * (static_cast<double>(off) / static_cast<double>(total_limpieza));
            act.bytes_procesados = off;
            act.bytes_totales = total_limpieza;
            act.velocidad_mibs = (transcurrido > 0.001)
                                     ? (static_cast<double>(off) / static_cast<double>(kMiB) / transcurrido)
                                     : 0.0;
            act.mensaje = (tipo_formato == TipoFormato::Completo)
                              ? ("Formato completo FAT32: " + formatear_bytes(off) + " / " +
                                 formatear_bytes(total_limpieza))
                              : "Inicializando estructuras FAT32...";
            al_progresar(act);
        }
    }

    const uint32_t serie_volumen = leer_serie_aleatoria();

    // Sector de arranque (BPB) y copia de respaldo (sector 6).
    uint8_t bpb[512]{};
    static const uint8_t kSaltoOem[11] = {
        0xEB, 0x58, 0x90, 'M', 'S', 'D', 'O', 'S', '5', '.', '0',
    };
    std::memcpy(bpb, kSaltoOem, sizeof(kSaltoOem));
    escribir_u16(bpb, 11, static_cast<uint16_t>(kTamanoSector));
    bpb[13] = static_cast<uint8_t>(geom.sectores_por_cluster);
    escribir_u16(bpb, 14, kSectoresReservadosFat);
    bpb[16] = kCantidadTablasFat;
    bpb[21] = 0xF8U;
    escribir_u16(bpb, 24, 63U);
    escribir_u16(bpb, 26, 255U);
    escribir_u32(bpb, 28, 2048U);
    escribir_u32(bpb, 32, geom.total_sectores);
    escribir_u32(bpb, 36, geom.sectores_fat);
    escribir_u32(bpb, 44, 2U); // Cluster raiz = 2
    escribir_u16(bpb, 48, 1U); // Sector FSInfo = 1
    escribir_u16(bpb, 50, 6U); // Sector BPB respaldo = 6
    bpb[64] = 0x80U;
    bpb[66] = 0x29U;
    escribir_u32(bpb, 67, serie_volumen);
    std::memcpy(bpb + 71, etiqueta11, 11);
    std::memcpy(bpb + 82, "FAT32   ", 8);
    bpb[510] = 0x55U;
    bpb[511] = 0xAAU;

    // Sector FSInfo (sector 1) y respaldo (sector 7).
    uint8_t fsinfo[512]{};
    escribir_u32(fsinfo, 0, 0x41615252U);
    escribir_u32(fsinfo, 484, 0x61417272U);
    escribir_u32(fsinfo, 488, geom.clusters - 1U);
    escribir_u32(fsinfo, 492, 3U);
    escribir_u32(fsinfo, 508, 0xAA550000U);

    if (!pwrite_completo(fd.obtener(), bpb, sizeof(bpb), 0, bandera_cancelar, error_salida) ||
        !pwrite_completo(fd.obtener(), fsinfo, sizeof(fsinfo), 1ULL * kTamanoSector,
                         bandera_cancelar, error_salida) ||
        !pwrite_completo(fd.obtener(), bpb, sizeof(bpb), 6ULL * kTamanoSector,
                         bandera_cancelar, error_salida) ||
        !pwrite_completo(fd.obtener(), fsinfo, sizeof(fsinfo), 7ULL * kTamanoSector,
                         bandera_cancelar, error_salida)) {
        return false;
    }

    // Cabecera de FAT1 y FAT2 (el resto ya quedo en cero arriba).
    uint8_t cabeza_fat[512]{};
    escribir_u32(cabeza_fat, 0, 0x0FFFFFF8U);
    escribir_u32(cabeza_fat, 4, kFinCadenaFat);
    escribir_u32(cabeza_fat, 8, kFinCadenaFat); // Cluster 2 = fin de directorio raiz
    for (uint8_t copia = 0; copia < kCantidadTablasFat; ++copia) {
        const uint64_t off_fat =
            (static_cast<uint64_t>(kSectoresReservadosFat) +
             static_cast<uint64_t>(copia) * geom.sectores_fat) *
            kTamanoSector;
        if (!pwrite_completo(fd.obtener(), cabeza_fat, sizeof(cabeza_fat),
                             off_fat, bandera_cancelar, error_salida)) {
            return false;
        }
    }

    // Entrada de etiqueta de volumen en el directorio raiz (cluster 2).
    uint8_t entrada_etiqueta[32]{};
    std::memcpy(entrada_etiqueta, etiqueta11, 11);
    entrada_etiqueta[11] = 0x08U;
    const uint64_t off_raiz = static_cast<uint64_t>(geom.sector_inicio_datos) * kTamanoSector;
    if (!pwrite_completo(fd.obtener(), entrada_etiqueta, sizeof(entrada_etiqueta),
                         off_raiz, bandera_cancelar, error_salida)) {
        return false;
    }

    if (::fsync(fd.obtener()) != 0) {
        error_salida = std::string("fsync() fallo al finalizar formateo FAT32: ") +
                       std::strerror(errno);
        return false;
    }

    // Verificacion inmediata del BPB escrito.
    uint8_t bpb_verif[512];
    if (!pread_completo(fd.obtener(), bpb_verif, sizeof(bpb_verif), 0, error_salida) ||
        std::memcmp(bpb_verif, bpb, sizeof(bpb)) != 0) {
        error_salida = "Verificacion inmediata del sector de arranque FAT32 fallo.";
        return false;
    }

    if (al_progresar) {
        ActualizacionProgreso act;
        act.etapa = EtapaOperacion::Formateando;
        act.estado = EstadoEtapa::Completada;
        act.progreso_etapa = 1.0;
        act.mensaje = "Particion FAT32 formateada correctamente.";
        al_progresar(act);
    }
    return true;
}

bool Formateador::formatear_ntfs(const std::string& ruta_particion,
                                 const std::string& etiqueta_volumen,
                                 uint32_t tamano_cluster_bytes,
                                 TipoFormato tipo_formato,
                                 const std::atomic<bool>& bandera_cancelar,
                                 std::string& error_salida,
                                 const CallbackProgreso& al_progresar,
                                 const CallbackLog& al_registrar) {
    const std::string etiqueta_limpia =
        ValidadorConfiguracion::sanitizar_etiqueta_volumen(etiqueta_volumen, TipoSistemaArchivos::Ntfs);

    std::vector<std::string> cmd = {"mkfs.ntfs"};
    if (tipo_formato == TipoFormato::Rapido) {
        cmd.push_back("-f");
    }
    cmd.push_back("-L");
    cmd.push_back(etiqueta_limpia);
    if (tamano_cluster_bytes > 0) {
        cmd.push_back("-c");
        cmd.push_back(std::to_string(tamano_cluster_bytes));
    }
    cmd.push_back(ruta_particion);

    if (al_registrar) {
        al_registrar("Formateando " + ruta_particion + " como NTFS (etiqueta='" + etiqueta_limpia +
                     "', modo=" + a_texto(tipo_formato) + ")...");
    }
    if (al_progresar) {
        ActualizacionProgreso act;
        act.etapa = EtapaOperacion::Formateando;
        act.estado = EstadoEtapa::EnProgreso;
        act.progreso_etapa = 0.2;
        act.mensaje = "Formateando particion NTFS (" + std::string(a_texto(tipo_formato)) + ")...";
        al_progresar(act);
    }

    int rc = -1;
    std::string salida;
    if (!detalle::ejecutar_subproceso_cancelable(cmd, bandera_cancelar, rc, salida,
                                                 error_salida, al_registrar)) {
        return false;
    }

    if (al_progresar) {
        ActualizacionProgreso act;
        act.etapa = EtapaOperacion::Formateando;
        act.estado = EstadoEtapa::Completada;
        act.progreso_etapa = 1.0;
        act.mensaje = "Particion NTFS formateada correctamente.";
        al_progresar(act);
    }
    return true;
}

} // namespace rufus
