#include "rufus/core/verificador_iso.hpp"
#include "rufus/core/descriptor_unico.hpp"
#include "utilidades_sistema.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace rufus {

namespace {

constexpr uint64_t kBloqueIso = 2048ULL;
constexpr size_t kBloqueVerificacion = 4U * 1024U * 1024U; // 4 MiB

namespace fs = std::filesystem;

std::string a_minusculas_ascii(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

bool buscar_archivo_insensible(const fs::path& base,
                               const std::vector<std::string>& componentes,
                               fs::path& salida) {
    fs::path actual = base;
    for (const auto& objetivo : componentes) {
        const std::string obj_min = a_minusculas_ascii(objetivo);
        bool encontrado = false;
        std::error_code ec;
        if (!fs::exists(actual, ec) || !fs::is_directory(actual, ec)) {
            return false;
        }
        for (const auto& ent : fs::directory_iterator(actual, ec)) {
            if (a_minusculas_ascii(ent.path().filename().string()) == obj_min) {
                actual = ent.path();
                encontrado = true;
                break;
            }
        }
        if (!encontrado) {
            return false;
        }
    }
    salida = actual;
    return true;
}

bool pread_completo(int fd,
                    uint8_t* buf,
                    size_t len,
                    uint64_t off,
                    const std::atomic<bool>& bandera_cancelar,
                    std::string& err_salida) {
    size_t leido = 0;
    while (leido < len) {
        if (bandera_cancelar.load(std::memory_order_relaxed)) {
            err_salida = "Operacion cancelada durante la verificacion.";
            return false;
        }
        ssize_t n = ::pread(fd, buf + leido, len - leido, static_cast<off_t>(off + leido));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            int e = (n == 0) ? EIO : errno;
            if (e == ENODEV || e == ENXIO) {
                err_salida = "Dispositivo USB desconectado durante la verificacion.";
            } else {
                err_salida = std::string("Error leyendo datos en verificacion: ") + std::strerror(e);
            }
            return false;
        }
        leido += static_cast<size_t>(n);
    }
    return true;
}

bool verificar_firma_fs_particion(const std::string& ruta_part,
                                  TipoSistemaArchivos fs_esperado,
                                  const std::atomic<bool>& bandera_cancelar,
                                  std::string& error_salida) {
    DescriptorUnico fd(::open(ruta_part.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW));
    if (!fd.es_valido()) {
        error_salida = "No se pudo abrir particion " + ruta_part + " para verificar formato: " +
                       std::strerror(errno);
        return false;
    }
    struct stat st{};
    if (::fstat(fd.obtener(), &st) == 0 && S_ISBLK(st.st_mode)) {
        (void)::ioctl(fd.obtener(), BLKFLSBUF);
    }
    (void)::posix_fadvise(fd.obtener(), 0, 0, POSIX_FADV_DONTNEED);

    uint8_t sector[512];
    if (!pread_completo(fd.obtener(), sector, sizeof(sector), 0, bandera_cancelar, error_salida)) {
        return false;
    }

    if (sector[510] != 0x55U || sector[511] != 0xAAU) {
        error_salida = "Firma de sector de arranque (0x55AA) ausente en " + ruta_part;
        return false;
    }

    if (fs_esperado == TipoSistemaArchivos::Fat32) {
        if (std::memcmp(sector + 82, "FAT32   ", 8) != 0) {
            error_salida = "Firma de sistema de archivos FAT32 invalida en " + ruta_part;
            return false;
        }
    } else {
        if (std::memcmp(sector + 3, "NTFS    ", 8) != 0) {
            error_salida = "Firma de sistema de archivos NTFS invalida en " + ruta_part;
            return false;
        }
    }
    return true;
}

} // namespace

bool VerificadorIso::verificar_todo(const DispositivoUsb& dispositivo,
                                    const PlanParticion& plan,
                                    const std::vector<std::string>& rutas_particiones,
                                    const std::string& ruta_iso,
                                    const std::vector<EntradaArchivoIso>& entradas,
                                    const InfoImagen& /*imagen*/,
                                    const ConfiguracionFormato& config,
                                    const std::atomic<bool>& bandera_cancelar,
                                    std::string& error_salida,
                                    const CallbackProgreso& al_progresar,
                                    const CallbackLog& al_registrar) {
    if (rutas_particiones.size() != plan.particiones.size()) {
        error_salida = "El numero de nodos de particion no coincide con el plan.";
        return false;
    }

    // -------------------------------------------------------------------------
    // CAPA 1: Verificacion de tabla de particiones en disco (tras BLKFLSBUF)
    // -------------------------------------------------------------------------
    if (al_registrar) {
        al_registrar("[Verificacion 1/3] Comprobando tabla de particiones en " +
                     dispositivo.ruta_dispositivo + "...");
    }
    {
        DescriptorUnico fd_disco(
            ::open(dispositivo.ruta_dispositivo.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW));
        if (!fd_disco.es_valido()) {
            error_salida = "No se pudo reabrir " + dispositivo.ruta_dispositivo +
                           " para verificar particiones: " + std::strerror(errno);
            return false;
        }
        if (!Particionador::verificar_plan(fd_disco.obtener(), dispositivo.tamano_bytes,
                                           plan, error_salida)) {
            return false;
        }
    }

    std::string ruta_part_arranque;
    std::string ruta_part_datos;
    const TipoSistemaArchivos fs_datos = config.sistema_archivos;

    // -------------------------------------------------------------------------
    // CAPA 2: Firmas de sistema de archivos y montaje en solo lectura
    // -------------------------------------------------------------------------
    if (al_registrar) {
        al_registrar("[Verificacion 2/3] Comprobando firmas de sistema de archivos y montaje solo lectura...");
    }
    for (size_t i = 0; i < plan.particiones.size(); ++i) {
        const auto rol = plan.particiones[i].rol;
        const auto& rpart = rutas_particiones[i];
        if (rol == RolParticion::ArranqueBios) {
            continue;
        }
        if (rol == RolParticion::SistemaEfi) {
            if (!verificar_firma_fs_particion(rpart, TipoSistemaArchivos::Fat32,
                                              bandera_cancelar, error_salida)) {
                return false;
            }
            ruta_part_arranque = rpart;
            if (config.sistema_archivos == TipoSistemaArchivos::Fat32) {
                ruta_part_datos = rpart;
            }
        } else if (rol == RolParticion::DatosFat32) {
            if (!verificar_firma_fs_particion(rpart, TipoSistemaArchivos::Fat32,
                                              bandera_cancelar, error_salida)) {
                return false;
            }
            ruta_part_arranque = rpart;
            ruta_part_datos = rpart;
        } else if (rol == RolParticion::DatosNtfs) {
            if (!verificar_firma_fs_particion(rpart, TipoSistemaArchivos::Ntfs,
                                              bandera_cancelar, error_salida)) {
                return false;
            }
            ruta_part_datos = rpart;
        }
    }

    if (ruta_part_datos.empty() || ruta_part_arranque.empty()) {
        error_salida = "No se pudieron identificar las particiones de arranque y datos para verificar.";
        return false;
    }

    detalle::MontajeSeguro montaje_arranque;
    detalle::MontajeSeguro montaje_datos;

    if (!montaje_arranque.montar_particion(ruta_part_arranque, TipoSistemaArchivos::Fat32,
                                           /*solo_lectura=*/true, bandera_cancelar,
                                           error_salida, al_registrar)) {
        return false;
    }

    std::string dir_raiz_datos = montaje_arranque.ruta();
    if (ruta_part_datos != ruta_part_arranque) {
        if (!montaje_datos.montar_particion(ruta_part_datos, fs_datos,
                                            /*solo_lectura=*/true, bandera_cancelar,
                                            error_salida, al_registrar)) {
            return false;
        }
        dir_raiz_datos = montaje_datos.ruta();
    }

    // -------------------------------------------------------------------------
    // CAPA 3: Estructuras de arranque y comparacion byte a byte de archivos
    // -------------------------------------------------------------------------
    if (al_registrar) {
        al_registrar("[Verificacion 3/3] Comprobando cargador de arranque e integridad de archivos copiados...");
    }

    if (config.destino_arranque == DestinoArranque::Uefi) {
        fs::path bin_efi;
        if (!buscar_archivo_insensible(montaje_arranque.ruta(), {"EFI", "BOOT", "BOOTX64.EFI"}, bin_efi)) {
            error_salida =
                "Verificacion de arranque UEFI fallida: no existe EFI/BOOT/BOOTX64.EFI en la particion ESP.";
            return false;
        }
        std::error_code ec;
        if (fs::file_size(bin_efi, ec) == 0 || ec) {
            error_salida = "Verificacion de arranque UEFI fallida: BOOTX64.EFI esta vacio o ilegible.";
            return false;
        }
    } else {
        fs::path nucleo_grub;
        fs::path cfg_grub;
        if (!buscar_archivo_insensible(montaje_arranque.ruta(),
                                       {"boot", "grub", "i386-pc", "core.img"}, nucleo_grub) ||
            !buscar_archivo_insensible(montaje_arranque.ruta(),
                                       {"boot", "grub", "grub.cfg"}, cfg_grub)) {
            error_salida =
                "Verificacion de arranque BIOS fallida: falta boot/grub/i386-pc/core.img o boot/grub/grub.cfg.";
            return false;
        }
    }

    DescriptorUnico fd_iso(::open(ruta_iso.c_str(), O_RDONLY | O_CLOEXEC));
    if (!fd_iso.es_valido()) {
        error_salida = "No se pudo abrir la ISO original para verificar archivos: " +
                       std::string(std::strerror(errno));
        return false;
    }

    uint64_t bytes_totales = 0;
    for (const auto& e : entradas) {
        if (!e.es_directorio) {
            bytes_totales += e.tamano_total;
        }
    }

    std::vector<uint8_t> bufer_esperado(kBloqueVerificacion);
    std::vector<uint8_t> bufer_actual(kBloqueVerificacion);
    const auto inicio = std::chrono::steady_clock::now();
    uint64_t verificado_total = 0;

    for (const auto& e : entradas) {
        if (e.es_directorio) continue;
        if (bandera_cancelar.load(std::memory_order_relaxed)) {
            error_salida = "Operacion cancelada durante la verificacion de archivos.";
            return false;
        }

        const fs::path archivo_destino = fs::path(dir_raiz_datos) / e.ruta;
        DescriptorUnico fd_dst(::open(archivo_destino.c_str(), O_RDONLY | O_CLOEXEC));
        if (!fd_dst.es_valido()) {
            error_salida = "Archivo faltante o ilegible en la USB: '" + e.ruta + "': " +
                           std::strerror(errno);
            return false;
        }

        struct stat st{};
        if (::fstat(fd_dst.obtener(), &st) != 0 || !S_ISREG(st.st_mode)) {
            error_salida = "Entrada invalida en la USB para '" + e.ruta + "'.";
            return false;
        }
        if (static_cast<uint64_t>(st.st_size) != e.tamano_total) {
            char msg[256];
            std::snprintf(msg, sizeof(msg),
                          "Tamano distinto en '%s' (esperado %" PRIu64 " B, en USB %" PRIu64 " B).",
                          e.ruta.c_str(), e.tamano_total, static_cast<uint64_t>(st.st_size));
            error_salida.assign(msg);
            return false;
        }

        (void)::posix_fadvise(fd_dst.obtener(), 0, 0, POSIX_FADV_SEQUENTIAL);
        uint64_t off_archivo = 0;

        for (const auto& ext : e.extensiones) {
            const uint64_t base_ext = ext.lba * kBloqueIso;
            uint64_t hecho_ext = 0;

            while (hecho_ext < ext.longitud_bytes) {
                const size_t bloque = static_cast<size_t>(
                    std::min<uint64_t>(ext.longitud_bytes - hecho_ext, kBloqueVerificacion));

                if (!pread_completo(fd_iso.obtener(), bufer_esperado.data(), bloque,
                                    base_ext + hecho_ext, bandera_cancelar, error_salida) ||
                    !pread_completo(fd_dst.obtener(), bufer_actual.data(), bloque,
                                    off_archivo, bandera_cancelar, error_salida)) {
                    return false;
                }

                if (std::memcmp(bufer_esperado.data(), bufer_actual.data(), bloque) != 0) {
                    size_t dif = 0;
                    while (dif < bloque && bufer_esperado[dif] == bufer_actual[dif]) {
                        ++dif;
                    }
                    char msg[256];
                    std::snprintf(msg, sizeof(msg),
                                  "Corrupcion detectada en '%s' en el byte %" PRIu64
                                  " (ISO 0x%02x, USB 0x%02x).",
                                  e.ruta.c_str(), off_archivo + dif,
                                  bufer_esperado[dif], bufer_actual[dif]);
                    error_salida.assign(msg);
                    return false;
                }

                hecho_ext += bloque;
                off_archivo += bloque;
                verificado_total += bloque;

                if (al_progresar && bytes_totales > 0) {
                    const double transcurrido =
                        std::chrono::duration<double>(std::chrono::steady_clock::now() - inicio)
                            .count();
                    ActualizacionProgreso act;
                    act.etapa = EtapaOperacion::Verificando;
                    act.estado = EstadoEtapa::EnProgreso;
                    act.progreso_etapa =
                        static_cast<double>(verificado_total) / static_cast<double>(bytes_totales);
                    act.bytes_procesados = verificado_total;
                    act.bytes_totales = bytes_totales;
                    act.velocidad_mibs = (transcurrido > 0.001)
                                             ? (static_cast<double>(verificado_total) /
                                                static_cast<double>(kMiB) / transcurrido)
                                             : 0.0;
                    act.mensaje = "Verificando " + e.ruta + " (" + formatear_bytes(verificado_total) +
                                  " / " + formatear_bytes(bytes_totales) + ")";
                    al_progresar(act);
                }
            }
        }

        (void)::posix_fadvise(fd_dst.obtener(), 0, 0, POSIX_FADV_DONTNEED);
    }

    std::string err_desm;
    if (montaje_datos.esta_montado() && !montaje_datos.sincronizar_y_desmontar(err_desm)) {
        error_salida = err_desm;
        return false;
    }
    if (montaje_arranque.esta_montado() && !montaje_arranque.sincronizar_y_desmontar(err_desm)) {
        error_salida = err_desm;
        return false;
    }

    if (al_progresar) {
        ActualizacionProgreso act;
        act.etapa = EtapaOperacion::Verificando;
        act.estado = EstadoEtapa::Completada;
        act.progreso_etapa = 1.0;
        act.bytes_procesados = bytes_totales;
        act.bytes_totales = bytes_totales;
        act.mensaje = "Particiones, formato, arranque y archivos verificados al 100%.";
        al_progresar(act);
    }
    return true;
}

} // namespace rufus
