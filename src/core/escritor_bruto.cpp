#include "rufus/core/escritor_bruto.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace rufus {

namespace {

constexpr size_t kTamanoBloque = 4U * 1024U * 1024U;              // 4 MiB
constexpr uint64_t kVentanaDrenaje = 32ULL * 1024ULL * 1024ULL;   // 32 MiB

std::string formatear_error_es(const char* accion, uint64_t offset, int err) {
    char buf[256];
    if (err == ENODEV || err == ENXIO) {
        std::snprintf(buf, sizeof(buf),
                      "Dispositivo desconectado repentinamente durante %s en el byte %" PRIu64
                      ": %s",
                      accion, offset, std::strerror(err));
    } else if (err == EIO) {
        std::snprintf(buf, sizeof(buf),
                      "Error de E/S (posible desconexion o sector danado) durante %s en el byte %" PRIu64
                      ": %s",
                      accion, offset, std::strerror(err));
    } else {
        std::snprintf(buf, sizeof(buf),
                      "Error durante %s en el byte %" PRIu64 ": %s",
                      accion, offset, std::strerror(err));
    }
    return std::string(buf);
}

bool pread_completo(int fd,
                    uint8_t* bufer,
                    size_t longitud,
                    uint64_t offset,
                    const std::atomic<bool>& bandera_cancelar,
                    int& err_salida,
                    bool& cancelado_salida) {
    size_t completado = 0;
    cancelado_salida = false;
    err_salida = 0;

    while (completado < longitud) {
        if (bandera_cancelar.load(std::memory_order_relaxed)) {
            cancelado_salida = true;
            return false;
        }
        ssize_t n = ::pread(fd, bufer + completado, longitud - completado,
                            static_cast<off_t>(offset + completado));
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            err_salida = (n == 0) ? EIO : errno;
            return false;
        }
        completado += static_cast<size_t>(n);
    }
    return true;
}

bool pwrite_completo(int fd,
                     const uint8_t* bufer,
                     size_t longitud,
                     uint64_t offset,
                     const std::atomic<bool>& bandera_cancelar,
                     int& err_salida,
                     bool& cancelado_salida) {
    size_t completado = 0;
    cancelado_salida = false;
    err_salida = 0;

    while (completado < longitud) {
        if (bandera_cancelar.load(std::memory_order_relaxed)) {
            cancelado_salida = true;
            return false;
        }
        ssize_t n = ::pwrite(fd, bufer + completado, longitud - completado,
                             static_cast<off_t>(offset + completado));
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            err_salida = (n == 0) ? EIO : errno;
            return false;
        }
        completado += static_cast<size_t>(n);
    }
    return true;
}

bool drenar_ventana_escritura(int fd_dispositivo, uint64_t offset, uint64_t longitud, int& err_salida) {
    err_salida = 0;
    if (longitud == 0) {
        return true;
    }
    if (::sync_file_range(fd_dispositivo,
                          static_cast<off_t>(offset),
                          static_cast<off_t>(longitud),
                          SYNC_FILE_RANGE_WAIT_BEFORE |
                              SYNC_FILE_RANGE_WRITE |
                              SYNC_FILE_RANGE_WAIT_AFTER) != 0) {
        if (errno != EINVAL && errno != ENOSYS && errno != ESPIPE) {
            err_salida = errno;
            return false;
        }
    }
    (void)::posix_fadvise(fd_dispositivo, static_cast<off_t>(offset),
                          static_cast<off_t>(longitud), POSIX_FADV_DONTNEED);
    return true;
}

bool invalidar_cache_destino(int fd_dispositivo,
                             const struct stat& st_dispositivo,
                             std::string& error_salida) {
    if (S_ISBLK(st_dispositivo.st_mode)) {
        if (::ioctl(fd_dispositivo, BLKFLSBUF) != 0 &&
            errno != EACCES && errno != EPERM && errno != ENOTTY) {
            error_salida = std::string("No se pudo invalidar la cache del bloque (BLKFLSBUF): ") +
                           std::strerror(errno);
            return false;
        }
    }
    (void)::posix_fadvise(fd_dispositivo, 0, 0, POSIX_FADV_DONTNEED);
    return true;
}

bool validar_descriptores_y_tamanos(int fd_imagen,
                                    int fd_dispositivo,
                                    uint64_t bytes_imagen,
                                    struct stat& st_imagen,
                                    struct stat& st_dispositivo,
                                    uint64_t& bytes_destino_salida,
                                    std::string& error_salida) {
    if (bytes_imagen == 0) {
        error_salida = "El tamano de imagen a escribir no puede ser 0 bytes.";
        return false;
    }
    if (::fstat(fd_imagen, &st_imagen) != 0) {
        error_salida = std::string("No se pudo inspeccionar la imagen origen: ") +
                       std::strerror(errno);
        return false;
    }
    if (!S_ISREG(st_imagen.st_mode) ||
        static_cast<uint64_t>(st_imagen.st_size) < bytes_imagen) {
        error_salida = "La imagen origen no es un archivo regular con el tamano esperado.";
        return false;
    }
    if (::fstat(fd_dispositivo, &st_dispositivo) != 0) {
        error_salida = std::string("No se pudo inspeccionar el destino: ") +
                       std::strerror(errno);
        return false;
    }
    if (!S_ISBLK(st_dispositivo.st_mode) && !S_ISREG(st_dispositivo.st_mode)) {
        error_salida = "El destino no es un dispositivo de bloque ni archivo regular.";
        return false;
    }
    if (S_ISREG(st_dispositivo.st_mode) &&
        st_imagen.st_dev == st_dispositivo.st_dev &&
        st_imagen.st_ino == st_dispositivo.st_ino) {
        error_salida = "La imagen origen y el destino no pueden ser el mismo archivo.";
        return false;
    }

    if (S_ISBLK(st_dispositivo.st_mode)) {
        uint64_t bytes_blk = 0;
        if (::ioctl(fd_dispositivo, BLKGETSIZE64, &bytes_blk) != 0) {
            error_salida = std::string("No se pudo obtener capacidad del dispositivo (BLKGETSIZE64): ") +
                           std::strerror(errno);
            return false;
        }
        bytes_destino_salida = bytes_blk;
    } else {
        bytes_destino_salida = static_cast<uint64_t>(st_dispositivo.st_size);
    }

    // Redondear al limite de sector de 512 B para dispositivos de bloque.
    const uint64_t bytes_requeridos =
        S_ISBLK(st_dispositivo.st_mode)
            ? (((bytes_imagen + kTamanoSector - 1ULL) / kTamanoSector) * kTamanoSector)
            : bytes_imagen;

    if (bytes_requeridos > bytes_destino_salida) {
        error_salida = "Capacidad insuficiente en el destino (" + formatear_bytes(bytes_destino_salida) +
                       " disponibles, se requieren " + formatear_bytes(bytes_requeridos) + ").";
        return false;
    }
    return true;
}

} // namespace

bool EscritorBruto::escribir_imagen(int fd_imagen,
                                    int fd_dispositivo,
                                    uint64_t bytes_imagen,
                                    const std::atomic<bool>& bandera_cancelar,
                                    std::string& error_salida,
                                    const CallbackProgreso& al_progresar,
                                    const CallbackLog& al_registrar) {
    struct stat st_imagen{};
    struct stat st_dispositivo{};
    uint64_t bytes_destino = 0;
    if (!validar_descriptores_y_tamanos(fd_imagen, fd_dispositivo, bytes_imagen,
                                        st_imagen, st_dispositivo, bytes_destino, error_salida)) {
        return false;
    }

    std::vector<uint8_t> bufer(kTamanoBloque);
    (void)::posix_fadvise(fd_imagen, 0, 0, POSIX_FADV_SEQUENTIAL);

    if (al_registrar) {
        al_registrar("Iniciando escritura en bruto (" + formatear_bytes(bytes_imagen) +
                     ") en bloques de 4 MiB...");
    }

    const auto inicio = std::chrono::steady_clock::now();
    uint64_t completado = 0;
    uint64_t ultimo_drenaje = 0;

    while (completado < bytes_imagen) {
        if (bandera_cancelar.load(std::memory_order_relaxed)) {
            error_salida = "Operacion cancelada por el usuario durante la escritura en bruto.";
            return false;
        }

        const uint64_t restante = bytes_imagen - completado;
        const size_t bloque_lectura =
            static_cast<size_t>(std::min<uint64_t>(restante, kTamanoBloque));

        int err_es = 0;
        bool cancelado = false;
        if (!pread_completo(fd_imagen, bufer.data(), bloque_lectura, completado,
                            bandera_cancelar, err_es, cancelado)) {
            error_salida = cancelado
                               ? "Operacion cancelada por el usuario durante la lectura de la imagen."
                               : formatear_error_es("la lectura de la imagen", completado, err_es);
            return false;
        }

        size_t bloque_escritura = bloque_lectura;
        if (S_ISBLK(st_dispositivo.st_mode) && (bloque_escritura % kTamanoSector != 0)) {
            const size_t alineado =
                ((bloque_escritura + static_cast<size_t>(kTamanoSector) - 1U) /
                 static_cast<size_t>(kTamanoSector)) *
                static_cast<size_t>(kTamanoSector);
            std::memset(bufer.data() + bloque_escritura, 0, alineado - bloque_escritura);
            bloque_escritura = alineado;
        }

        if (!pwrite_completo(fd_dispositivo, bufer.data(), bloque_escritura, completado,
                             bandera_cancelar, err_es, cancelado)) {
            error_salida = cancelado
                               ? "Operacion cancelada por el usuario durante la escritura en el USB."
                               : formatear_error_es("la escritura al dispositivo", completado, err_es);
            return false;
        }

        completado += bloque_lectura;
        if (completado - ultimo_drenaje >= kVentanaDrenaje) {
            if (!drenar_ventana_escritura(fd_dispositivo, ultimo_drenaje,
                                          completado - ultimo_drenaje, err_es)) {
                error_salida = formatear_error_es("el drenaje de escritura", completado, err_es);
                return false;
            }
            ultimo_drenaje = completado;
        }

        if (al_progresar) {
            const double transcurrido =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - inicio).count();
            ActualizacionProgreso act;
            act.etapa = EtapaOperacion::Copiando;
            act.estado = EstadoEtapa::EnProgreso;
            act.progreso_etapa = static_cast<double>(completado) / static_cast<double>(bytes_imagen);
            act.bytes_procesados = completado;
            act.bytes_totales = bytes_imagen;
            act.velocidad_mibs = (transcurrido > 0.001)
                                     ? (static_cast<double>(completado) / static_cast<double>(kMiB) /
                                        transcurrido)
                                     : 0.0;
            act.mensaje = "Escribiendo " + formatear_bytes(completado) + " / " +
                          formatear_bytes(bytes_imagen);
            al_progresar(act);
        }
    }

    if (bandera_cancelar.load(std::memory_order_relaxed)) {
        error_salida = "Operacion cancelada por el usuario antes de sincronizar.";
        return false;
    }

    if (al_registrar) {
        al_registrar("Ejecutando fsync() para vaciar caches de escritura al dispositivo...");
    }
    if (al_progresar) {
        ActualizacionProgreso act;
        act.etapa = EtapaOperacion::Sincronizando;
        act.estado = EstadoEtapa::EnProgreso;
        act.progreso_etapa = 0.5;
        act.bytes_procesados = bytes_imagen;
        act.bytes_totales = bytes_imagen;
        act.mensaje = "Sincronizando caches (fsync)...";
        al_progresar(act);
    }

    if (::fsync(fd_dispositivo) != 0) {
        error_salida = formatear_error_es("la sincronizacion (fsync)", completado, errno);
        return false;
    }
    (void)::posix_fadvise(fd_dispositivo, 0, 0, POSIX_FADV_DONTNEED);

    if (al_progresar) {
        ActualizacionProgreso act;
        act.etapa = EtapaOperacion::Sincronizando;
        act.estado = EstadoEtapa::Completada;
        act.progreso_etapa = 1.0;
        act.bytes_procesados = bytes_imagen;
        act.bytes_totales = bytes_imagen;
        act.mensaje = "Escritura sincronizada correctamente.";
        al_progresar(act);
    }
    return true;
}

bool EscritorBruto::verificar_imagen(int fd_imagen,
                                     int fd_dispositivo,
                                     uint64_t bytes_imagen,
                                     const std::atomic<bool>& bandera_cancelar,
                                     std::string& error_salida,
                                     const CallbackProgreso& al_progresar,
                                     const CallbackLog& al_registrar) {
    struct stat st_imagen{};
    struct stat st_dispositivo{};
    uint64_t bytes_destino = 0;
    if (!validar_descriptores_y_tamanos(fd_imagen, fd_dispositivo, bytes_imagen,
                                        st_imagen, st_dispositivo, bytes_destino, error_salida)) {
        return false;
    }

    if (!invalidar_cache_destino(fd_dispositivo, st_dispositivo, error_salida)) {
        return false;
    }
    (void)::posix_fadvise(fd_dispositivo, 0, 0, POSIX_FADV_SEQUENTIAL);
    (void)::posix_fadvise(fd_imagen, 0, 0, POSIX_FADV_SEQUENTIAL);

    std::vector<uint8_t> esperado(kTamanoBloque);
    std::vector<uint8_t> actual(kTamanoBloque);

    if (al_registrar) {
        al_registrar("Cache invalidada (BLKFLSBUF). Iniciando verificacion byte a byte (" +
                     formatear_bytes(bytes_imagen) + ")...");
    }

    const auto inicio = std::chrono::steady_clock::now();
    uint64_t completado = 0;
    uint64_t ultimo_desalojo = 0;

    while (completado < bytes_imagen) {
        if (bandera_cancelar.load(std::memory_order_relaxed)) {
            error_salida = "Operacion cancelada por el usuario durante la verificacion.";
            return false;
        }

        const uint64_t restante = bytes_imagen - completado;
        const size_t bloque =
            static_cast<size_t>(std::min<uint64_t>(restante, kTamanoBloque));

        int err_es = 0;
        bool cancelado = false;
        if (!pread_completo(fd_imagen, esperado.data(), bloque, completado,
                            bandera_cancelar, err_es, cancelado)) {
            error_salida = cancelado
                               ? "Operacion cancelada por el usuario durante la verificacion."
                               : formatear_error_es("la lectura de la imagen en verificacion",
                                                    completado, err_es);
            return false;
        }
        if (!pread_completo(fd_dispositivo, actual.data(), bloque, completado,
                            bandera_cancelar, err_es, cancelado)) {
            error_salida = cancelado
                               ? "Operacion cancelada por el usuario durante la verificacion."
                               : formatear_error_es("la relectura del dispositivo",
                                                    completado, err_es);
            return false;
        }

        if (std::memcmp(esperado.data(), actual.data(), bloque) != 0) {
            size_t diferencia = 0;
            while (diferencia < bloque && esperado[diferencia] == actual[diferencia]) {
                ++diferencia;
            }
            char buf[256];
            std::snprintf(buf, sizeof(buf),
                          "Verificacion fallida en el byte %" PRIu64
                          " (imagen 0x%02x, dispositivo 0x%02x).",
                          completado + diferencia, esperado[diferencia], actual[diferencia]);
            error_salida.assign(buf);
            return false;
        }

        completado += bloque;
        if (completado - ultimo_desalojo >= kVentanaDrenaje) {
            (void)::posix_fadvise(fd_dispositivo, static_cast<off_t>(ultimo_desalojo),
                                  static_cast<off_t>(completado - ultimo_desalojo),
                                  POSIX_FADV_DONTNEED);
            ultimo_desalojo = completado;
        }

        if (al_progresar) {
            const double transcurrido =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - inicio).count();
            ActualizacionProgreso act;
            act.etapa = EtapaOperacion::Verificando;
            act.estado = EstadoEtapa::EnProgreso;
            act.progreso_etapa = static_cast<double>(completado) / static_cast<double>(bytes_imagen);
            act.bytes_procesados = completado;
            act.bytes_totales = bytes_imagen;
            act.velocidad_mibs = (transcurrido > 0.001)
                                     ? (static_cast<double>(completado) / static_cast<double>(kMiB) /
                                        transcurrido)
                                     : 0.0;
            act.mensaje = "Verificando " + formatear_bytes(completado) + " / " +
                          formatear_bytes(bytes_imagen);
            al_progresar(act);
        }
    }

    (void)::posix_fadvise(fd_dispositivo, static_cast<off_t>(ultimo_desalojo),
                          static_cast<off_t>(completado - ultimo_desalojo),
                          POSIX_FADV_DONTNEED);

    if (al_progresar) {
        ActualizacionProgreso act;
        act.etapa = EtapaOperacion::Verificando;
        act.estado = EstadoEtapa::Completada;
        act.progreso_etapa = 1.0;
        act.bytes_procesados = bytes_imagen;
        act.bytes_totales = bytes_imagen;
        act.mensaje = "Verificacion byte a byte completada sin errores.";
        al_progresar(act);
    }
    return true;
}

} // namespace rufus
