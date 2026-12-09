#include "rufus/core/inspector_imagenes.hpp"
#include "rufus/core/descriptor_unico.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <set>
#include <string>
#include <sys/stat.h>
#include <tuple>
#include <unistd.h>
#include <utility>
#include <vector>

namespace rufus {

namespace {

constexpr uint64_t kBloqueIso = 2048ULL;
constexpr size_t kMaxDescriptoresVolumen = 64;
constexpr size_t kMaxProfundidadRecursion = 64;
constexpr size_t kMaxProfundidadContinuacion = 8;

uint16_t leer_u16_le(const uint8_t* p, size_t off) noexcept {
    return static_cast<uint16_t>(p[off]) |
           static_cast<uint16_t>(static_cast<uint16_t>(p[off + 1]) << 8U);
}

uint32_t leer_u32_le(const uint8_t* p, size_t off) noexcept {
    return static_cast<uint32_t>(p[off]) |
           (static_cast<uint32_t>(p[off + 1]) << 8U) |
           (static_cast<uint32_t>(p[off + 2]) << 16U) |
           (static_cast<uint32_t>(p[off + 3]) << 24U);
}

uint64_t leer_u64_le(const uint8_t* p, size_t off) noexcept {
    return static_cast<uint64_t>(leer_u32_le(p, off)) |
           (static_cast<uint64_t>(leer_u32_le(p, off + 4)) << 32U);
}

bool pread_completo(int fd, uint8_t* buf, size_t len, uint64_t offset) noexcept {
    size_t leido = 0;
    while (leido < len) {
        ssize_t n = ::pread(fd, buf + leido, len - leido, static_cast<off_t>(offset + leido));
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return false;
        }
        leido += static_cast<size_t>(n);
    }
    return true;
}

std::string a_minusculas_ascii(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

std::string recortar_espacios_derecha(const uint8_t* datos, size_t len) {
    while (len > 0 && (datos[len - 1] == ' ' || datos[len - 1] == '\0')) {
        --len;
    }
    return std::string(reinterpret_cast<const char*>(datos), len);
}

std::string extraer_nombre_base(const std::string& ruta) {
    const size_t pos = ruta.find_last_of('/');
    return (pos == std::string::npos) ? ruta : ruta.substr(pos + 1);
}

std::string extraer_extension_minuscula(const std::string& nombre_archivo) {
    const size_t punto = nombre_archivo.find_last_of('.');
    if (punto == std::string::npos) {
        return "";
    }
    return a_minusculas_ascii(nombre_archivo.substr(punto));
}

// Decodifica nombres Joliet UCS-2BE (UTF-16BE) a UTF-8.
std::string decodificar_utf16be(const uint8_t* datos, size_t bytes) {
    std::string salida;
    salida.reserve(bytes / 2);
    for (size_t i = 0; i + 1 < bytes; i += 2) {
        const uint16_t cp =
            static_cast<uint16_t>((static_cast<uint16_t>(datos[i]) << 8U) | datos[i + 1]);
        if (cp == 0) {
            break;
        }
        if (cp < 0x80U) {
            salida.push_back(static_cast<char>(cp));
        } else if (cp < 0x800U) {
            salida.push_back(static_cast<char>(0xC0U | (cp >> 6U)));
            salida.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
        } else {
            salida.push_back(static_cast<char>(0xE0U | (cp >> 12U)));
            salida.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
            salida.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
        }
    }
    return salida;
}

std::string quitar_sufijo_version_iso(std::string nombre) {
    const size_t pc = nombre.find(';');
    if (pc != std::string::npos) {
        nombre.erase(pc);
    }
    if (!nombre.empty() && nombre.back() == '.') {
        nombre.pop_back();
    }
    return nombre;
}

struct RegistroDirectorioRaiz {
    bool valido = false;
    uint32_t lba = 0;
    uint32_t tamano = 0;
};

struct ResultadoSusp {
    bool tiene_sp = false;
    uint8_t salto_sp = 0;
    bool tiene_nombre_rr = false;
    std::string nombre_rr;
    bool es_enlace_simbolico = false;
};

// Analiza el area System Use (SUSP / Rock Ridge: SP, NM, PX y bloques de continuacion CE).
void analizar_area_susp(int fd,
                        uint64_t tamano_archivo,
                        uint32_t tamano_bloque,
                        const uint8_t* area,
                        size_t longitud_area,
                        uint8_t bytes_salto,
                        ResultadoSusp& salida,
                        size_t profundidad) {
    if (profundidad >= kMaxProfundidadContinuacion || bytes_salto >= longitud_area) {
        return;
    }

    bool tiene_ce = false;
    uint32_t ce_lba = 0;
    uint32_t ce_offset = 0;
    uint32_t ce_len = 0;

    size_t pos = bytes_salto;
    while (pos + 4 <= longitud_area) {
        const uint8_t s0 = area[pos];
        const uint8_t s1 = area[pos + 1];
        const uint8_t len = area[pos + 2];
        if (len < 4 || pos + len > longitud_area) {
            break;
        }

        if (s0 == 'S' && s1 == 'T') {
            break;
        }
        if (s0 == 'S' && s1 == 'P' && len >= 7 && area[pos + 4] == 0xBE && area[pos + 5] == 0xEF) {
            salida.tiene_sp = true;
            salida.salto_sp = area[pos + 6];
        } else if (s0 == 'N' && s1 == 'M' && len >= 5) {
            const uint8_t banderas_nm = area[pos + 4];
            if ((banderas_nm & 0x06U) == 0U) { // ignorar CURRENT (0x02) y PARENT (0x04)
                salida.tiene_nombre_rr = true;
                salida.nombre_rr.append(reinterpret_cast<const char*>(area + pos + 5), len - 5);
            }
        } else if (s0 == 'P' && s1 == 'X' && len >= 12) {
            const uint32_t modo = leer_u32_le(area, pos + 4);
            if ((modo & 0170000U) == 0120000U) { // S_IFLNK
                salida.es_enlace_simbolico = true;
            }
        } else if (s0 == 'C' && s1 == 'E' && len >= 28) {
            tiene_ce = true;
            ce_lba = leer_u32_le(area, pos + 4);
            ce_offset = leer_u32_le(area, pos + 12);
            ce_len = leer_u32_le(area, pos + 20);
        }

        pos += len;
    }

    if (tiene_ce && ce_len > 0 && ce_len <= 65536U) {
        const uint64_t off_abs = static_cast<uint64_t>(ce_lba) * tamano_bloque + ce_offset;
        if (off_abs <= tamano_archivo && ce_len <= tamano_archivo - off_abs) {
            std::vector<uint8_t> cont(ce_len);
            if (pread_completo(fd, cont.data(), cont.size(), off_abs)) {
                analizar_area_susp(fd, tamano_archivo, tamano_bloque,
                                   cont.data(), cont.size(), 0, salida, profundidad + 1);
            }
        }
    }
}

bool detectar_rock_ridge_en_raiz(int fd,
                                 uint64_t tamano_archivo,
                                 uint32_t tamano_bloque,
                                 const RegistroDirectorioRaiz& raiz,
                                 uint8_t& salto_susp_salida) {
    salto_susp_salida = 0;
    if (!raiz.valido || raiz.tamano < 34) {
        return false;
    }
    const uint64_t off_raiz = static_cast<uint64_t>(raiz.lba) * tamano_bloque;
    const size_t len_lectura = std::min<uint64_t>(raiz.tamano, tamano_bloque);
    if (off_raiz > tamano_archivo || len_lectura > tamano_archivo - off_raiz) {
        return false;
    }

    std::vector<uint8_t> sector(len_lectura);
    if (!pread_completo(fd, sector.data(), sector.size(), off_raiz)) {
        return false;
    }

    size_t pos = 0;
    int revisados = 0;
    while (pos < sector.size() && revisados < 16) {
        const uint8_t rec_len = sector[pos];
        if (rec_len == 0 || rec_len < 34 || pos + rec_len > sector.size()) {
            break;
        }
        const uint8_t name_len = sector[pos + 32];
        const size_t su_off = 33U + name_len + ((name_len % 2U == 0U) ? 1U : 0U);
        if (su_off < rec_len) {
            ResultadoSusp susp;
            analizar_area_susp(fd, tamano_archivo, tamano_bloque,
                               sector.data() + pos + su_off, rec_len - su_off,
                               0, susp, 0);
            if (susp.tiene_sp) {
                salto_susp_salida = susp.salto_sp;
                return true;
            }
            if (susp.tiene_nombre_rr) {
                return true;
            }
        }
        pos += rec_len;
        ++revisados;
    }
    return false;
}

// Analiza el Boot Catalog de El Torito para detectar soporte BIOS (0x00) y UEFI (0xEF).
void analizar_catalogo_el_torito(int fd,
                                 uint64_t tamano_archivo,
                                 uint32_t tamano_bloque,
                                 uint32_t lba_catalogo,
                                 InfoImagen& info) {
    const uint64_t off_cat = static_cast<uint64_t>(lba_catalogo) * tamano_bloque;
    if (off_cat > tamano_archivo || tamano_bloque > tamano_archivo - off_cat) {
        return;
    }

    std::vector<uint8_t> catalogo(tamano_bloque);
    if (!pread_completo(fd, catalogo.data(), catalogo.size(), off_cat)) {
        return;
    }

    // Entrada 0: Validation Entry (32 bytes)
    const uint8_t* val = catalogo.data();
    if (val[0] != 0x01U || val[30] != 0x55U || val[31] != 0xAAU) {
        return;
    }
    uint16_t suma = 0;
    for (size_t i = 0; i < 32; i += 2) {
        suma = static_cast<uint16_t>(suma + leer_u16_le(val, i));
    }
    if (suma != 0U) {
        return;
    }

    const uint8_t plataforma_inicial = val[1];
    // Entrada 1: Entrada inicial / por defecto
    const uint8_t* ent_defecto = catalogo.data() + 32;
    if (ent_defecto[0] == 0x88U) {
        if (plataforma_inicial == 0x00U) {
            info.soporta_bios = true;
        } else if (plataforma_inicial == 0xEFU) {
            info.soporta_uefi = true;
        }
    }

    // Secciones adicionales del catalogo El Torito
    const size_t max_entradas = tamano_bloque / 32U;
    size_t idx = 2;
    while (idx < max_entradas) {
        const uint8_t* cab = catalogo.data() + idx * 32U;
        const uint8_t id_cab = cab[0];
        if (id_cab != 0x90U && id_cab != 0x91U) {
            break;
        }
        const uint8_t plataforma_sec = cab[1];
        const uint16_t cant_sec = leer_u16_le(cab, 2);
        ++idx;

        for (uint16_t e = 0; e < cant_sec && idx < max_entradas; ++e, ++idx) {
            const uint8_t* ent_sec = catalogo.data() + idx * 32U;
            if (ent_sec[0] == 0x88U) {
                if (plataforma_sec == 0x00U) {
                    info.soporta_bios = true;
                } else if (plataforma_sec == 0xEFU) {
                    info.soporta_uefi = true;
                }
            }
            while ((ent_sec[1] & 0x20U) != 0U && idx + 1 < max_entradas) {
                ++idx;
                ent_sec = catalogo.data() + idx * 32U;
                if (ent_sec[0] != 0x44U) {
                    --idx;
                    break;
                }
            }
        }

        if (id_cab == 0x91U) {
            break; // Ultima seccion
        }
    }
}

void inspeccionar_cabeceras_hibridas(int fd, uint64_t tamano_archivo, InfoImagen& info) {
    if (tamano_archivo < 1024ULL) {
        return;
    }
    uint8_t cabeza[1024];
    if (!pread_completo(fd, cabeza, sizeof(cabeza), 0)) {
        return;
    }

    if (cabeza[510] == 0x55U && cabeza[511] == 0xAAU) {
        for (size_t i = 0; i < 4; ++i) {
            const uint8_t* pe = cabeza + 446 + i * 16;
            const uint8_t tipo = pe[4];
            const uint32_t sectores = leer_u32_le(pe, 12);
            if (tipo != 0x00U && sectores > 0U) {
                info.es_hibrida = true;
                if (tipo == 0xEFU) {
                    info.soporta_uefi = true;
                }
            }
        }
    }

    if (std::memcmp(cabeza + 512, "EFI PART", 8) == 0) {
        info.es_hibrida = true;
    }
}

struct ContextoRecorrido {
    int fd = -1;
    uint64_t tamano_archivo = 0;
    uint32_t tamano_bloque = static_cast<uint32_t>(kBloqueIso);
    bool usar_joliet = false;
    bool usar_rock_ridge = false;
    uint8_t salto_susp = 0;
    std::set<std::pair<uint32_t, uint32_t>> directorios_visitados;
    std::vector<EntradaArchivoIso> entradas;
    std::string error;
};

bool recorrer_directorio_iso(ContextoRecorrido& ctx,
                             uint32_t lba_dir,
                             uint32_t tamano_dir,
                             const std::string& prefijo_ruta,
                             size_t profundidad) {
    if (profundidad >= kMaxProfundidadRecursion) {
        ctx.error = "Profundidad de directorios ISO excedida (posible estructura corrupta).";
        return false;
    }
    if (tamano_dir == 0) {
        return true;
    }
    if (tamano_dir > 64ULL * kMiB) {
        ctx.error = "Directorio ISO demasiado grande o corrupto.";
        return false;
    }

    const auto clave = std::make_pair(lba_dir, tamano_dir);
    if (!ctx.directorios_visitados.insert(clave).second) {
        return true; // Evitar ciclos en ISOs malformadas
    }

    const uint64_t off_dir = static_cast<uint64_t>(lba_dir) * ctx.tamano_bloque;
    if (off_dir > ctx.tamano_archivo || tamano_dir > ctx.tamano_archivo - off_dir) {
        ctx.error = "Extent de directorio ISO fuera de los limites del archivo.";
        return false;
    }

    std::vector<uint8_t> buf(tamano_dir);
    if (!pread_completo(ctx.fd, buf.data(), buf.size(), off_dir)) {
        ctx.error = "Error leyendo directorio ISO.";
        return false;
    }

    std::vector<std::tuple<uint32_t, uint32_t, std::string>> subdirectorios;
    bool tiene_pendiente = false;
    EntradaArchivoIso pendiente;
    std::string id_crudo_pendiente;

    size_t pos = 0;
    while (pos < buf.size()) {
        const uint8_t rec_len = buf[pos];
        if (rec_len == 0) {
            // ISO 9660: longitud 0 rellena hasta el siguiente bloque logico.
            pos = ((pos / ctx.tamano_bloque) + 1U) * ctx.tamano_bloque;
            continue;
        }
        if (rec_len < 34 || pos + rec_len > buf.size()) {
            ctx.error = "Registro de directorio ISO corrupto o truncado.";
            return false;
        }

        const uint8_t* rec = buf.data() + pos;
        const uint32_t ext_lba = leer_u32_le(rec, 2);
        const uint32_t ext_len = leer_u32_le(rec, 10);
        const uint8_t banderas = rec[25];
        const uint8_t name_len = rec[32];

        if (33U + name_len > rec_len) {
            ctx.error = "Longitud de nombre invalida en registro ISO.";
            return false;
        }

        const bool es_punto = (name_len == 1U && (rec[33] == 0x00U || rec[33] == 0x01U));
        if (es_punto) {
            pos += rec_len;
            continue;
        }

        const bool es_dir = (banderas & 0x02U) != 0U;
        const bool es_multi_extent = (banderas & 0x80U) != 0U;

        std::string id_iso_crudo = quitar_sufijo_version_iso(
            ctx.usar_joliet
                ? decodificar_utf16be(rec + 33, name_len)
                : std::string(reinterpret_cast<const char*>(rec + 33), name_len));

        std::string nombre_entrada;
        bool es_symlink = false;

        if (ctx.usar_joliet) {
            nombre_entrada = id_iso_crudo;
        } else {
            if (ctx.usar_rock_ridge) {
                const size_t su_off = 33U + name_len + ((name_len % 2U == 0U) ? 1U : 0U);
                if (su_off < rec_len) {
                    ResultadoSusp susp;
                    analizar_area_susp(ctx.fd, ctx.tamano_archivo, ctx.tamano_bloque,
                                       rec + su_off, rec_len - su_off,
                                       ctx.salto_susp, susp, 0);
                    if (susp.tiene_nombre_rr && !susp.nombre_rr.empty()) {
                        nombre_entrada = std::move(susp.nombre_rr);
                    }
                    es_symlink = susp.es_enlace_simbolico;
                }
            }
            if (nombre_entrada.empty()) {
                nombre_entrada = id_iso_crudo;
            }
        }

        pos += rec_len;

        if (nombre_entrada.empty() || nombre_entrada == "." || nombre_entrada == "..") {
            continue;
        }

        const std::string ruta_completa =
            prefijo_ruta.empty() ? nombre_entrada : (prefijo_ruta + "/" + nombre_entrada);

        if (es_dir) {
            if (tiene_pendiente) {
                ctx.error = "Secuencia multi-extent ISO incompleta antes de un directorio.";
                return false;
            }
            EntradaArchivoIso dir_ent;
            dir_ent.ruta = ruta_completa;
            dir_ent.es_directorio = true;
            ctx.entradas.push_back(std::move(dir_ent));
            subdirectorios.emplace_back(ext_lba, ext_len, ruta_completa);
            continue;
        }

        if (es_symlink && ext_len == 0) {
            continue;
        }

        const uint64_t off_bytes_ext = static_cast<uint64_t>(ext_lba) * ctx.tamano_bloque;
        if (ext_len > 0 && (off_bytes_ext > ctx.tamano_archivo ||
                            ext_len > ctx.tamano_archivo - off_bytes_ext)) {
            ctx.error = "Archivo ISO truncado: el extent de '" + ruta_completa +
                        "' excede el tamano real de la imagen.";
            return false;
        }

        if (tiene_pendiente) {
            // Continuacion ISO 9660 Nivel 3 multi-extent (ECMA-119 seccion 9.1.6).
            if (pendiente.ruta != ruta_completa && id_crudo_pendiente != id_iso_crudo) {
                ctx.error = "Secuencia multi-extent ISO inconsistente ('" + pendiente.ruta +
                            "' seguido de '" + ruta_completa + "').";
                return false;
            }
            pendiente.extensiones.push_back(ExtensionIso{ext_lba, ext_len});
            pendiente.tamano_total += ext_len;
            if (!es_multi_extent) {
                ctx.entradas.push_back(std::move(pendiente));
                pendiente = EntradaArchivoIso{};
                id_crudo_pendiente.clear();
                tiene_pendiente = false;
            }
        } else {
            EntradaArchivoIso ent_archivo;
            ent_archivo.ruta = ruta_completa;
            ent_archivo.es_directorio = false;
            ent_archivo.tamano_total = ext_len;
            ent_archivo.extensiones.push_back(ExtensionIso{ext_lba, ext_len});

            if (es_multi_extent) {
                pendiente = std::move(ent_archivo);
                id_crudo_pendiente = std::move(id_iso_crudo);
                tiene_pendiente = true;
            } else {
                ctx.entradas.push_back(std::move(ent_archivo));
            }
        }
    }

    if (tiene_pendiente) {
        ctx.error = "Secuencia multi-extent ISO sin registro final para '" + pendiente.ruta + "'.";
        return false;
    }

    for (const auto& [sub_lba, sub_tam, sub_ruta] : subdirectorios) {
        if (!recorrer_directorio_iso(ctx, sub_lba, sub_tam, sub_ruta, profundidad + 1)) {
            return false;
        }
    }
    return true;
}

bool inspeccionar_imagen_bruta(int fd, uint64_t tamano_archivo, InfoImagen& info) {
    info.tipo = TipoImagen::DiscoBruto;
    info.tamano_extraible_bytes = tamano_archivo;
    info.tamano_archivo_mayor = tamano_archivo;
    info.ruta_archivo_mayor = info.nombre_archivo;
    info.cantidad_archivos = 1;
    info.es_hibrida = true;

    if (tamano_archivo >= 512ULL) {
        uint8_t mbr[512];
        if (pread_completo(fd, mbr, sizeof(mbr), 0) && mbr[510] == 0x55U && mbr[511] == 0xAAU) {
            bool tiene_codigo_arranque = false;
            for (size_t i = 0; i < 440; ++i) {
                if (mbr[i] != 0) {
                    tiene_codigo_arranque = true;
                    break;
                }
            }
            for (size_t i = 0; i < 4; ++i) {
                const uint8_t* pe = mbr + 446 + i * 16;
                if (pe[0] == 0x80U && pe[4] != 0x00U) {
                    info.soporta_bios = true;
                }
                if (pe[4] == 0xEFU) {
                    info.soporta_uefi = true;
                }
            }
            if (tiene_codigo_arranque) {
                info.soporta_bios = true;
            }
        }
    }

    // Revisar cabecera GPT + particion ESP.
    if (tamano_archivo >= 34ULL * 512ULL) {
        uint8_t cab_gpt[512];
        if (pread_completo(fd, cab_gpt, sizeof(cab_gpt), 512ULL) &&
            std::memcmp(cab_gpt, "EFI PART", 8) == 0) {
            const uint64_t lba_entradas = leer_u64_le(cab_gpt, 72);
            const uint32_t cant_entradas = std::min<uint32_t>(leer_u32_le(cab_gpt, 80), 128U);
            const uint32_t tam_entrada = leer_u32_le(cab_gpt, 84);
            if (tam_entrada == 128U && cant_entradas > 0) {
                const uint64_t off_entradas = lba_entradas * 512ULL;
                const size_t bytes_tabla = static_cast<size_t>(cant_entradas) * tam_entrada;
                if (off_entradas <= tamano_archivo && bytes_tabla <= tamano_archivo - off_entradas) {
                    static const uint8_t kGuidEsp[16] = {
                        0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11,
                        0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B,
                    };
                    std::vector<uint8_t> tabla(bytes_tabla);
                    if (pread_completo(fd, tabla.data(), tabla.size(), off_entradas)) {
                        for (uint32_t i = 0; i < cant_entradas; ++i) {
                            if (std::memcmp(tabla.data() + i * 128U, kGuidEsp, 16) == 0) {
                                info.soporta_uefi = true;
                                break;
                            }
                        }
                    }
                }
            }
        }
    }
    return true;
}

} // namespace

InfoImagen InspectorImagenes::inspeccionar(const std::string& ruta_imagen,
                                           std::vector<EntradaArchivoIso>* entradas_salida) {
    InfoImagen info;
    info.ruta = ruta_imagen;
    info.nombre_archivo = extraer_nombre_base(ruta_imagen);

    if (entradas_salida != nullptr) {
        entradas_salida->clear();
    }

    if (ruta_imagen.empty()) {
        info.mensaje_error = "La ruta de la imagen esta vacia.";
        return info;
    }

    DescriptorUnico fd(::open(ruta_imagen.c_str(), O_RDONLY | O_CLOEXEC));
    if (!fd.es_valido()) {
        info.mensaje_error = "No se pudo abrir la imagen '" + ruta_imagen + "': " +
                             std::strerror(errno);
        return info;
    }

    struct stat st{};
    if (::fstat(fd.obtener(), &st) != 0) {
        info.mensaje_error =
            "No se pudo inspeccionar la imagen: " + std::string(std::strerror(errno));
        return info;
    }
    if (!S_ISREG(st.st_mode)) {
        info.mensaje_error = "La ruta seleccionada no es un archivo regular.";
        return info;
    }
    if (st.st_size <= 0) {
        info.mensaje_error = "El archivo de imagen esta vacio (0 bytes).";
        return info;
    }
    info.tamano_total_bytes = static_cast<uint64_t>(st.st_size);

    const std::string ext = extraer_extension_minuscula(info.nombre_archivo);

    // Intentar leer descriptores de volumen ISO 9660 desde el sector 16 (32 KiB).
    bool tiene_pvd = false;
    RegistroDirectorioRaiz raiz_pvd;
    RegistroDirectorioRaiz raiz_joliet;
    bool tiene_el_torito = false;
    uint32_t lba_catalogo_arranque = 0;
    uint32_t tamano_bloque = static_cast<uint32_t>(kBloqueIso);

    if (info.tamano_total_bytes >= (17ULL * kBloqueIso)) {
        uint8_t sector[kBloqueIso];
        for (size_t i = 0; i < kMaxDescriptoresVolumen; ++i) {
            const uint64_t off = (16ULL + i) * kBloqueIso;
            if (off + kBloqueIso > info.tamano_total_bytes) {
                break;
            }
            if (!pread_completo(fd.obtener(), sector, sizeof(sector), off)) {
                break;
            }
            if (std::memcmp(sector + 1, "CD001", 5) != 0) {
                break;
            }

            const uint8_t tipo_vd = sector[0];
            if (tipo_vd == 0xFFU) {
                break; // Terminador de descriptores
            }
            if (tipo_vd == 0x01U && !tiene_pvd) {
                tiene_pvd = true;
                info.id_volumen = recortar_espacios_derecha(sector + 40, 32);
                const uint16_t lbs = leer_u16_le(sector, 128);
                if (lbs == 2048U || lbs == 1024U || lbs == 512U) {
                    tamano_bloque = lbs;
                }
                if (sector[156] >= 34U) {
                    raiz_pvd.valido = true;
                    raiz_pvd.lba = leer_u32_le(sector + 156, 2);
                    raiz_pvd.tamano = leer_u32_le(sector + 156, 10);
                }
            } else if (tipo_vd == 0x02U && !raiz_joliet.valido) {
                // Secuencias de escape Joliet: %/@ (nivel 1), %/C (nivel 2), %/E (nivel 3).
                if (sector[88] == '%' && sector[89] == '/' &&
                    (sector[90] == '@' || sector[90] == 'C' || sector[90] == 'E')) {
                    if (sector[156] >= 34U) {
                        raiz_joliet.valido = true;
                        raiz_joliet.lba = leer_u32_le(sector + 156, 2);
                        raiz_joliet.tamano = leer_u32_le(sector + 156, 10);
                    }
                }
            } else if (tipo_vd == 0x00U && !tiene_el_torito) {
                if (std::memcmp(sector + 7, "EL TORITO SPECIFICATION", 23) == 0) {
                    tiene_el_torito = true;
                    lba_catalogo_arranque = leer_u32_le(sector, 71);
                }
            }
        }
    }

    if (tiene_pvd) {
        info.tipo = TipoImagen::Iso9660;
        inspeccionar_cabeceras_hibridas(fd.obtener(), info.tamano_total_bytes, info);
        if (tiene_el_torito) {
            analizar_catalogo_el_torito(fd.obtener(), info.tamano_total_bytes, tamano_bloque,
                                        lba_catalogo_arranque, info);
        }

        if (!raiz_pvd.valido && !raiz_joliet.valido) {
            info.mensaje_error = "La imagen ISO 9660 no contiene un directorio raiz valido.";
            return info;
        }

        uint8_t salto_susp = 0;
        const bool tiene_rr = detectar_rock_ridge_en_raiz(
            fd.obtener(), info.tamano_total_bytes, tamano_bloque, raiz_pvd, salto_susp);

        ContextoRecorrido ctx;
        ctx.fd = fd.obtener();
        ctx.tamano_archivo = info.tamano_total_bytes;
        ctx.tamano_bloque = tamano_bloque;
        if (tiene_rr) {
            ctx.usar_rock_ridge = true;
            ctx.usar_joliet = false;
            ctx.salto_susp = salto_susp;
        } else if (raiz_joliet.valido) {
            ctx.usar_joliet = true;
            ctx.usar_rock_ridge = false;
        }

        const RegistroDirectorioRaiz& raiz_elegida = ctx.usar_joliet ? raiz_joliet : raiz_pvd;
        if (!recorrer_directorio_iso(ctx, raiz_elegida.lba, raiz_elegida.tamano, "", 0)) {
            info.mensaje_error = ctx.error;
            return info;
        }

        bool vio_apks = false;
        bool vio_alpine_release = false;
        bool vio_modloop = false;

        for (const auto& ent : ctx.entradas) {
            const std::string ruta_min = a_minusculas_ascii(ent.ruta);
            if (ent.es_directorio) {
                if (ruta_min == "apks") {
                    vio_apks = true;
                }
                continue;
            }

            ++info.cantidad_archivos;
            info.tamano_extraible_bytes += ent.tamano_total;
            if (ent.tamano_total > info.tamano_archivo_mayor) {
                info.tamano_archivo_mayor = ent.tamano_total;
                info.ruta_archivo_mayor = ent.ruta;
            }

            if (ruta_min == "efi/boot/bootx64.efi" || ruta_min == "efi/boot/bootia32.efi") {
                info.soporta_uefi = true;
            }
            if (ruta_min == "boot/syslinux/isolinux.bin" ||
                ruta_min == "isolinux/isolinux.bin" ||
                ruta_min == "boot/grub/eltorito.img" ||
                ruta_min.rfind("boot/grub/i386-pc/", 0) == 0) {
                info.soporta_bios = true;
            }
            if (ruta_min == ".alpine-release") {
                vio_alpine_release = true;
            }
            if (ruta_min.rfind("apks/", 0) == 0) {
                vio_apks = true;
            }
            if (ruta_min.rfind("boot/modloop-", 0) == 0) {
                vio_modloop = true;
            }
        }

        info.tiene_archivo_mayor_4gib = (info.tamano_archivo_mayor > kMaxArchivoFat32);
        info.es_diseno_alpine = (vio_apks || vio_alpine_release) && vio_modloop;

        if (entradas_salida != nullptr) {
            *entradas_salida = std::move(ctx.entradas);
        }
        return info;
    }

    if (ext == ".img" || ext == ".raw") {
        inspeccionar_imagen_bruta(fd.obtener(), info.tamano_total_bytes, info);
        return info;
    }

    info.mensaje_error =
        "Imagen no admitida: el archivo no contiene una cabecera ISO 9660 valida ni es .img/.raw.";
    return info;
}

} // namespace rufus
