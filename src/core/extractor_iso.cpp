#include "rufus/core/extractor_iso.hpp"
#include "rufus/core/descriptor_unico.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace rufus {

namespace {

constexpr uint64_t kBloqueIso = 2048ULL;
constexpr size_t kBloqueCopia = 4U * 1024U * 1024U; // 4 MiB

std::string a_minusculas_ascii(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

bool es_ruta_relativa_segura(const std::string& rel) {
    if (rel.empty() || rel.front() == '/') {
        return false;
    }
    std::filesystem::path p(rel);
    for (const auto& parte : p) {
        if (parte == "..") {
            return false;
        }
    }
    return true;
}

bool pread_completo(int fd,
                    uint8_t* buf,
                    size_t len,
                    uint64_t offset,
                    const std::atomic<bool>& bandera_cancelar,
                    std::string& error_salida) {
    size_t leido = 0;
    while (leido < len) {
        if (bandera_cancelar.load(std::memory_order_relaxed)) {
            error_salida = "Operacion cancelada durante la lectura de la ISO.";
            return false;
        }
        ssize_t n = ::pread(fd, buf + leido, len - leido, static_cast<off_t>(offset + leido));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            int e = (n == 0) ? EIO : errno;
            error_salida = std::string("Error leyendo datos de la ISO: ") + std::strerror(e);
            return false;
        }
        leido += static_cast<size_t>(n);
    }
    return true;
}

bool write_completo(int fd,
                    const uint8_t* buf,
                    size_t len,
                    const std::atomic<bool>& bandera_cancelar,
                    std::string& error_salida) {
    size_t escrito = 0;
    while (escrito < len) {
        if (bandera_cancelar.load(std::memory_order_relaxed)) {
            error_salida = "Operacion cancelada durante la extraccion de archivos.";
            return false;
        }
        ssize_t n = ::write(fd, buf + escrito, len - escrito);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            int e = (n == 0) ? EIO : errno;
            if (e == ENODEV || e == ENXIO) {
                error_salida = "Dispositivo USB desconectado repentinamente durante la copia de archivos.";
            } else if (e == ENOSPC) {
                error_salida = "Sin espacio disponible en la particion destino durante la extraccion.";
            } else if (e == EFBIG) {
                error_salida = "Archivo excede el limite maximo permitido por el sistema de archivos (EFBIG).";
            } else {
                error_salida = std::string("Error escribiendo archivo extraido: ") + std::strerror(e);
            }
            return false;
        }
        escrito += static_cast<size_t>(n);
    }
    return true;
}

bool extraer_lista_entradas(const std::string& ruta_iso,
                            const std::vector<EntradaArchivoIso>& entradas,
                            const std::string& dir_montaje_destino,
                            const std::atomic<bool>& bandera_cancelar,
                            std::string& error_salida,
                            const CallbackProgreso& al_progresar,
                            const CallbackLog& al_registrar) {
    DescriptorUnico fd_iso(::open(ruta_iso.c_str(), O_RDONLY | O_CLOEXEC));
    if (!fd_iso.es_valido()) {
        error_salida = "No se pudo abrir la ISO '" + ruta_iso + "': " + std::strerror(errno);
        return false;
    }

    uint64_t bytes_totales = 0;
    size_t total_archivos = 0;
    for (const auto& e : entradas) {
        if (!e.es_directorio) {
            bytes_totales += e.tamano_total;
            ++total_archivos;
        }
    }

    if (al_registrar) {
        al_registrar("Extrayendo " + std::to_string(total_archivos) + " archivos (" +
                     formatear_bytes(bytes_totales) + ") hacia " + dir_montaje_destino + "...");
    }

    namespace fs = std::filesystem;
    std::error_code ec;

    // 1. Crear primero la estructura de directorios.
    for (const auto& e : entradas) {
        if (bandera_cancelar.load(std::memory_order_relaxed)) {
            error_salida = "Operacion cancelada al crear directorios.";
            return false;
        }
        if (!e.es_directorio) continue;
        if (!es_ruta_relativa_segura(e.ruta)) {
            error_salida = "Ruta insegura detectada en la ISO: " + e.ruta;
            return false;
        }
        fs::create_directories(fs::path(dir_montaje_destino) / e.ruta, ec);
        if (ec) {
            error_salida = "No se pudo crear directorio '" + e.ruta + "': " + ec.message();
            return false;
        }
    }

    // 2. Copiar archivos concatenando todos sus extents ISO 9660 Nivel 3.
    std::vector<uint8_t> bufer(kBloqueCopia);
    const auto inicio = std::chrono::steady_clock::now();
    uint64_t copiado_total = 0;

    for (const auto& e : entradas) {
        if (e.es_directorio) continue;
        if (bandera_cancelar.load(std::memory_order_relaxed)) {
            error_salida = "Operacion cancelada durante la copia de archivos.";
            return false;
        }
        if (!es_ruta_relativa_segura(e.ruta)) {
            error_salida = "Ruta de archivo insegura en la ISO: " + e.ruta;
            return false;
        }

        const fs::path ruta_dst = fs::path(dir_montaje_destino) / e.ruta;
        fs::create_directories(ruta_dst.parent_path(), ec);
        if (ec) {
            error_salida = "No se pudo crear directorio padre para '" + e.ruta + "': " + ec.message();
            return false;
        }

        if (e.extensiones.size() > 1 && al_registrar) {
            al_registrar("Extrayendo archivo multi-extent (> 4 GiB): " + e.ruta + " (" +
                         formatear_bytes(e.tamano_total) + ", " +
                         std::to_string(e.extensiones.size()) + " extents)...");
        }

        DescriptorUnico fd_dst(::open(ruta_dst.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644));
        if (!fd_dst.es_valido()) {
            error_salida = "No se pudo crear archivo destino '" + e.ruta + "': " +
                           std::strerror(errno);
            return false;
        }

        uint64_t escrito_archivo = 0;
        for (const auto& ext : e.extensiones) {
            const uint64_t base_ext = ext.lba * kBloqueIso;
            uint64_t hecho_ext = 0;
            while (hecho_ext < ext.longitud_bytes) {
                const size_t bloque = static_cast<size_t>(
                    std::min<uint64_t>(ext.longitud_bytes - hecho_ext, kBloqueCopia));

                if (!pread_completo(fd_iso.obtener(), bufer.data(), bloque,
                                    base_ext + hecho_ext, bandera_cancelar, error_salida)) {
                    return false;
                }
                if (!write_completo(fd_dst.obtener(), bufer.data(), bloque,
                                    bandera_cancelar, error_salida)) {
                    return false;
                }

                hecho_ext += bloque;
                escrito_archivo += bloque;
                copiado_total += bloque;

                if (al_progresar && bytes_totales > 0) {
                    const double transcurrido =
                        std::chrono::duration<double>(std::chrono::steady_clock::now() - inicio)
                            .count();
                    ActualizacionProgreso act;
                    act.etapa = EtapaOperacion::Copiando;
                    act.estado = EstadoEtapa::EnProgreso;
                    act.progreso_etapa =
                        static_cast<double>(copiado_total) / static_cast<double>(bytes_totales);
                    act.bytes_procesados = copiado_total;
                    act.bytes_totales = bytes_totales;
                    act.velocidad_mibs = (transcurrido > 0.001)
                                             ? (static_cast<double>(copiado_total) /
                                                static_cast<double>(kMiB) / transcurrido)
                                             : 0.0;
                    act.mensaje = "Copiando " + e.ruta + " (" + formatear_bytes(copiado_total) +
                                  " / " + formatear_bytes(bytes_totales) + ")";
                    al_progresar(act);
                }
            }
        }

        if (escrito_archivo != e.tamano_total) {
            error_salida = "Tamano inconsistente al extraer '" + e.ruta + "'.";
            return false;
        }

        if (e.tamano_total >= 64ULL * kMiB) {
            if (::fsync(fd_dst.obtener()) != 0) {
                error_salida = "fsync() fallo sobre archivo grande '" + e.ruta + "': " +
                               std::strerror(errno);
                return false;
            }
        }
        if (fd_dst.cerrar_verificado() != 0) {
            error_salida = "Error cerrando archivo extraido '" + e.ruta + "': " +
                           std::strerror(errno);
            return false;
        }
    }

    if (al_progresar) {
        ActualizacionProgreso act;
        act.etapa = EtapaOperacion::Copiando;
        act.estado = EstadoEtapa::Completada;
        act.progreso_etapa = 1.0;
        act.bytes_procesados = bytes_totales;
        act.bytes_totales = bytes_totales;
        act.mensaje = "Extraccion de archivos completada.";
        al_progresar(act);
    }
    return true;
}

bool pertenece_subconjunto_alpine(const std::string& ruta, bool es_dir, uint64_t bytes) {
    if (!es_dir && bytes > 512ULL * kMiB) {
        return false; // Nunca replicar archivos enormes (>512 MiB) en la ESP FAT32
    }
    const std::string rm = a_minusculas_ascii(ruta);
    if (rm == "boot" || rm.rfind("boot/", 0) == 0 ||
        rm == "apks" || rm.rfind("apks/", 0) == 0 ||
        rm == "efi" || rm.rfind("efi/", 0) == 0 ||
        rm == ".alpine-release") {
        return true;
    }
    constexpr std::string_view kSufijoApkovl = ".apkovl.tar.gz";
    if (rm.find('/') == std::string::npos &&
        rm.size() > kSufijoApkovl.size() &&
        rm.compare(rm.size() - kSufijoApkovl.size(), kSufijoApkovl.size(), kSufijoApkovl) == 0) {
        return true;
    }
    return false;
}

} // namespace

bool ExtractorIso::extraer_todo(const std::string& ruta_iso,
                                const std::vector<EntradaArchivoIso>& entradas,
                                const std::string& directorio_montaje_destino,
                                const std::atomic<bool>& bandera_cancelar,
                                std::string& error_salida,
                                const CallbackProgreso& al_progresar,
                                const CallbackLog& al_registrar) {
    return extraer_lista_entradas(ruta_iso, entradas, directorio_montaje_destino,
                                  bandera_cancelar, error_salida, al_progresar, al_registrar);
}

bool ExtractorIso::extraer_subconjunto_arranque_alpine(
    const std::string& ruta_iso,
    const std::vector<EntradaArchivoIso>& entradas,
    const std::string& directorio_montaje_esp,
    const std::atomic<bool>& bandera_cancelar,
    std::string& error_salida,
    const CallbackLog& al_registrar) {
    std::vector<EntradaArchivoIso> subconjunto;
    for (const auto& e : entradas) {
        if (pertenece_subconjunto_alpine(e.ruta, e.es_directorio, e.tamano_total)) {
            subconjunto.push_back(e);
        }
    }
    if (subconjunto.empty()) {
        return true;
    }
    if (al_registrar) {
        al_registrar("Estrategia Opcion B (NTFS + Alpine): replicando soporte de arranque/overlay "
                     "en particion FAT32 ESP/Boot...");
    }
    return extraer_lista_entradas(ruta_iso, subconjunto, directorio_montaje_esp,
                                  bandera_cancelar, error_salida, nullptr, al_registrar);
}

} // namespace rufus
