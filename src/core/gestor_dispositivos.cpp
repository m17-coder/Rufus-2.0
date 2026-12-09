#include "rufus/core/gestor_dispositivos.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <linux/fs.h>
#include <sstream>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <thread>
#include <unistd.h>

namespace rufus {

namespace {

struct NumeroDispositivo {
    unsigned int mayor = 0;
    unsigned int menor = 0;
};

std::string recortar_espacios(const std::string& s) {
    size_t inicio = 0;
    while (inicio < s.size() && std::isspace(static_cast<unsigned char>(s[inicio])) != 0) {
        ++inicio;
    }
    size_t fin = s.size();
    while (fin > inicio && std::isspace(static_cast<unsigned char>(s[fin - 1])) != 0) {
        --fin;
    }
    return s.substr(inicio, fin - inicio);
}

bool leer_primera_linea(const std::string& ruta, std::string& salida) {
    std::ifstream entrada(ruta);
    if (!entrada.is_open()) {
        return false;
    }
    if (!std::getline(entrada, salida)) {
        return false;
    }
    if (!salida.empty() && salida.back() == '\r') {
        salida.pop_back();
    }
    return true;
}

bool leer_archivo_completo(const std::string& ruta, std::string& salida) {
    std::ifstream entrada(ruta);
    if (!entrada.is_open()) {
        return false;
    }
    std::ostringstream ss;
    ss << entrada.rdbuf();
    if (entrada.bad()) {
        return false;
    }
    salida = ss.str();
    return true;
}

bool leer_uint64_archivo(const std::string& ruta, uint64_t& valor_salida) {
    std::string texto;
    if (!leer_primera_linea(ruta, texto)) {
        return false;
    }
    texto = recortar_espacios(texto);
    if (texto.empty()) {
        return false;
    }
    char* fin = nullptr;
    errno = 0;
    unsigned long long analizado = std::strtoull(texto.c_str(), &fin, 10);
    if (errno != 0 || fin == texto.c_str() || *fin != '\0') {
        return false;
    }
    valor_salida = static_cast<uint64_t>(analizado);
    return true;
}

bool leer_numero_dispositivo(const std::string& ruta, NumeroDispositivo& salida) {
    std::string texto;
    if (!leer_primera_linea(ruta, texto)) {
        return false;
    }
    char extra = '\0';
    if (std::sscanf(texto.c_str(), "%u:%u%c", &salida.mayor, &salida.menor, &extra) != 2) {
        return false;
    }
    return true;
}

bool ruta_canonica(const std::string& ruta, std::string& salida) {
    char buf[PATH_MAX];
    if (::realpath(ruta.c_str(), buf) == nullptr) {
        return false;
    }
    salida.assign(buf);
    return true;
}

std::string leer_texto_opcional_sysfs(const std::string& ruta) {
    std::string texto;
    if (!leer_primera_linea(ruta, texto)) {
        return "";
    }
    return recortar_espacios(texto);
}

// Sube por los directorios ancestros en sysfs buscando atributos USB (serial, manufacturer, product).
std::string leer_atributo_ancestro_usb(const std::string& ruta_sysfs,
                                       const std::string& nombre_atributo) {
    std::string actual = ruta_sysfs;
    for (int profundidad = 0; profundidad < 8; ++profundidad) {
        const size_t barra = actual.rfind('/');
        if (barra == std::string::npos || barra == 0) {
            break;
        }
        actual = actual.substr(0, barra);
        if (::access((actual + "/idVendor").c_str(), F_OK) == 0) {
            std::string val = leer_texto_opcional_sysfs(actual + "/" + nombre_atributo);
            if (!val.empty()) {
                return val;
            }
        }
    }
    return "";
}

bool ruta_es_dispositivo_o_hijo(const std::string& candidata, const std::string& sysfs_disco) {
    if (candidata.size() < sysfs_disco.size()) {
        return false;
    }
    if (candidata.compare(0, sysfs_disco.size(), sysfs_disco) != 0) {
        return false;
    }
    return candidata.size() == sysfs_disco.size() || candidata[sysfs_disco.size()] == '/';
}

// Devuelve: 1 si (mayor:menor) pertenece o depende de sysfs_disco (via particiones o slaves),
//           0 si no tiene relacion,
//          -1 ante error (enfoque conservador).
int dispositivo_bloque_usa_disco(unsigned int mayor,
                                 unsigned int menor,
                                 const std::string& sysfs_disco,
                                 std::vector<NumeroDispositivo>& visitados,
                                 size_t profundidad) {
    if (mayor == 0) {
        return 0;
    }
    if (profundidad >= 32 || visitados.size() >= 64) {
        return -1;
    }
    for (const auto& v : visitados) {
        if (v.mayor == mayor && v.menor == menor) {
            return 0;
        }
    }
    visitados.push_back(NumeroDispositivo{mayor, menor});

    const std::string enlace =
        "/sys/dev/block/" + std::to_string(mayor) + ":" + std::to_string(menor);
    std::string ruta_real;
    if (!ruta_canonica(enlace, ruta_real)) {
        return -1;
    }
    if (ruta_es_dispositivo_o_hijo(ruta_real, sysfs_disco)) {
        return 1;
    }

    const std::string ruta_slaves = ruta_real + "/slaves";
    DIR* dir = ::opendir(ruta_slaves.c_str());
    if (dir == nullptr) {
        if (errno == ENOENT || errno == ENOTDIR) {
            return 0;
        }
        return -1;
    }

    int resultado = 0;
    while (struct dirent* entrada = ::readdir(dir)) {
        if (entrada->d_name[0] == '.') {
            continue;
        }
        std::string esclavo_real;
        NumeroDispositivo num_esclavo;
        if (!ruta_canonica(ruta_slaves + "/" + entrada->d_name, esclavo_real) ||
            !leer_numero_dispositivo(esclavo_real + "/dev", num_esclavo)) {
            resultado = -1;
            break;
        }
        resultado = dispositivo_bloque_usa_disco(
            num_esclavo.mayor, num_esclavo.menor, sysfs_disco, visitados, profundidad + 1);
        if (resultado != 0) {
            break;
        }
    }

    if (::closedir(dir) != 0 && resultado == 0) {
        resultado = -1;
    }
    return resultado;
}

bool es_nombre_virtual_o_no_apto(const std::string& nombre) {
    auto empieza_con = [&](const char* prefijo) {
        return nombre.rfind(prefijo, 0) == 0;
    };
    return empieza_con("loop") || empieza_con("ram") || empieza_con("zram") ||
           empieza_con("dm-") || empieza_con("md") || empieza_con("sr") ||
           empieza_con("fd") || empieza_con("nbd");
}

int rango_ordenamiento(const DispositivoUsb& d) {
    if (d.es_usb_seleccionable()) {
        return 0;
    }
    if (es_nombre_virtual_o_no_apto(d.nombre)) {
        return 2;
    }
    return 1;
}

std::string ruta_nodo_particion(const std::string& nombre_disco, size_t indice_base1) {
    const bool termina_en_digito =
        !nombre_disco.empty() &&
        std::isdigit(static_cast<unsigned char>(nombre_disco.back())) != 0;
    return "/dev/" + nombre_disco + (termina_en_digito ? "p" : "") + std::to_string(indice_base1);
}

void enumerar_particiones_hijas(const std::string& nombre_disco,
                                const std::string& dir_sysfs_bloque,
                                std::vector<std::string>& particiones_salida) {
    DIR* dir = ::opendir(dir_sysfs_bloque.c_str());
    if (dir == nullptr) {
        return;
    }
    while (struct dirent* entrada = ::readdir(dir)) {
        if (entrada->d_name[0] == '.') {
            continue;
        }
        std::string hijo(entrada->d_name);
        if (hijo.rfind(nombre_disco, 0) != 0 || hijo == nombre_disco) {
            continue;
        }
        const std::string marcador_part = dir_sysfs_bloque + "/" + hijo + "/partition";
        if (::access(marcador_part.c_str(), F_OK) == 0) {
            particiones_salida.push_back("/dev/" + hijo);
        }
    }
    ::closedir(dir);
    std::sort(particiones_salida.begin(), particiones_salida.end());
}

} // namespace

bool GestorDispositivos::tiene_privilegios_root() noexcept {
    return ::geteuid() == 0;
}

std::string GestorDispositivos::decodificar_escapes_octales(const std::string& texto) {
    std::string salida;
    salida.reserve(texto.size());
    for (size_t i = 0; i < texto.size();) {
        if (texto[i] == '\\' && i + 3 < texto.size() &&
            texto[i + 1] >= '0' && texto[i + 1] <= '7' &&
            texto[i + 2] >= '0' && texto[i + 2] <= '7' &&
            texto[i + 3] >= '0' && texto[i + 3] <= '7') {
            int val = (texto[i + 1] - '0') * 64 +
                      (texto[i + 2] - '0') * 8 +
                      (texto[i + 3] - '0');
            salida.push_back(static_cast<char>(val));
            i += 4;
        } else {
            salida.push_back(texto[i]);
            ++i;
        }
    }
    return salida;
}

bool GestorDispositivos::es_punto_montaje_critico(const std::string& mp) {
    if (mp.empty()) {
        return false;
    }
    if (mp == "/") {
        return true;
    }
    static const char* const kPrefijosCriticos[] = {
        "/boot", "/home", "/usr", "/var", "/etc",
        "/lib", "/lib64", "/opt", "/root", "/snap", "/nix",
    };
    for (const char* prefijo : kPrefijosCriticos) {
        const size_t len = std::strlen(prefijo);
        if (mp == prefijo || (mp.size() > len && mp.compare(0, len, prefijo) == 0 && mp[len] == '/')) {
            return true;
        }
    }
    return false;
}

bool GestorDispositivos::analizar_mountinfo(const std::string& contenido,
                                            std::vector<EntradaMontaje>& entradas_salida) {
    entradas_salida.clear();
    std::istringstream iss(contenido);
    std::string linea;
    while (std::getline(iss, linea)) {
        if (linea.empty()) {
            continue;
        }
        std::istringstream ls(linea);
        unsigned int id_montaje = 0;
        unsigned int id_padre = 0;
        std::string may_men;
        std::string raiz;
        std::string punto_montaje;
        if (!(ls >> id_montaje >> id_padre >> may_men >> raiz >> punto_montaje)) {
            return false;
        }
        unsigned int mayor = 0;
        unsigned int menor = 0;
        char extra = '\0';
        if (std::sscanf(may_men.c_str(), "%u:%u%c", &mayor, &menor, &extra) != 2) {
            return false;
        }
        if (mayor == 0) {
            continue;
        }
        EntradaMontaje entrada;
        entrada.numero_mayor = mayor;
        entrada.numero_menor = menor;
        entrada.raiz = decodificar_escapes_octales(raiz);
        entrada.punto_montaje = decodificar_escapes_octales(punto_montaje);
        entradas_salida.push_back(std::move(entrada));
    }
    return true;
}

bool GestorDispositivos::analizar_swaps(const std::string& contenido,
                                        std::vector<std::string>& dispositivos_swap_salida) {
    dispositivos_swap_salida.clear();
    std::istringstream iss(contenido);
    std::string linea;
    bool primera_linea = true;
    while (std::getline(iss, linea)) {
        if (primera_linea) {
            primera_linea = false;
            // La cabecera oficial de /proc/swaps comienza con "Filename".
            if (linea.rfind("Filename", 0) != 0) {
                return false;
            }
            continue;
        }
        std::istringstream ls(linea);
        std::string nombre_archivo;
        if (!(ls >> nombre_archivo)) {
            continue;
        }
        dispositivos_swap_salida.push_back(decodificar_escapes_octales(nombre_archivo));
    }
    return !primera_linea;
}

bool GestorDispositivos::misma_identidad_fisica(const DispositivoUsb& a,
                                                const DispositivoUsb& b) noexcept {
    return a.identidad_verificada && b.identidad_verificada &&
           a.numero_mayor == b.numero_mayor &&
           a.numero_menor == b.numero_menor &&
           a.tamano_bytes == b.tamano_bytes &&
           a.extraible == b.extraible &&
           a.ruta_sysfs == b.ruta_sysfs &&
           a.modelo == b.modelo &&
           a.serie == b.serie;
}

void GestorDispositivos::clasificar_dispositivo(DispositivoUsb& info) {
    info.motivo_rechazo.clear();

    if (!info.identidad_verificada) {
        info.motivo_rechazo = "Identidad del dispositivo no comprobable";
        return;
    }
    if (!info.capacidad_conocida || info.tamano_bytes == 0) {
        info.motivo_rechazo = "Capacidad del dispositivo no comprobable";
        return;
    }
    if (!info.extraible_conocido) {
        info.motivo_rechazo = "Extraibilidad del dispositivo no comprobable";
        return;
    }
    if (info.fallo_comprobacion_montaje) {
        info.motivo_rechazo = "No se pudieron comprobar los puntos de montaje";
        return;
    }
    if (info.fallo_comprobacion_swap) {
        info.motivo_rechazo = "No se pudo comprobar el estado de swap";
        return;
    }
    if (info.tiene_swap) {
        info.motivo_rechazo = "Disco del sistema: contiene swap activa";
        return;
    }
    if (info.disco_sistema) {
        info.motivo_rechazo = "Disco del sistema (contiene montaje critico: /, /boot, /home...)";
        return;
    }
    if (es_nombre_virtual_o_no_apto(info.nombre)) {
        info.motivo_rechazo = "Dispositivo virtual o no apto como destino USB";
        return;
    }
    if (!info.extraible) {
        info.motivo_rechazo = "Dispositivo no extraible (disco interno)";
        return;
    }
}

DispositivoUsb GestorDispositivos::inspeccionar_disco(const std::string& nombre_disco) {
    DispositivoUsb info;
    info.nombre = nombre_disco;
    info.ruta_dispositivo = "/dev/" + nombre_disco;
    info.fabricante = "N/D";
    info.modelo = "N/D";
    info.serie = "N/D";

    const std::string sysfs_bloque = "/sys/block/" + nombre_disco;
    if (!ruta_canonica(sysfs_bloque, info.ruta_sysfs)) {
        info.fallo_comprobacion_montaje = true;
        clasificar_dispositivo(info);
        return info;
    }

    info.transporte_usb = (info.ruta_sysfs.find("/usb") != std::string::npos);

    NumeroDispositivo num_sysfs;
    if (!leer_numero_dispositivo(sysfs_bloque + "/dev", num_sysfs)) {
        info.fallo_comprobacion_montaje = true;
        clasificar_dispositivo(info);
        return info;
    }
    info.numero_mayor = num_sysfs.mayor;
    info.numero_menor = num_sysfs.menor;

    // Datos de identificacion: primero device/* y luego respaldo en ancestros USB.
    std::string fab = leer_texto_opcional_sysfs(sysfs_bloque + "/device/vendor");
    if (fab.empty() && info.transporte_usb) {
        fab = leer_atributo_ancestro_usb(info.ruta_sysfs, "manufacturer");
    }
    if (!fab.empty()) {
        info.fabricante = fab;
    }

    std::string mod = leer_texto_opcional_sysfs(sysfs_bloque + "/device/model");
    if (mod.empty() && info.transporte_usb) {
        mod = leer_atributo_ancestro_usb(info.ruta_sysfs, "product");
    }
    if (!mod.empty()) {
        info.modelo = mod;
    }

    std::string ser = leer_texto_opcional_sysfs(sysfs_bloque + "/device/serial");
    if (ser.empty() && info.transporte_usb) {
        ser = leer_atributo_ancestro_usb(info.ruta_sysfs, "serial");
    }
    if (!ser.empty()) {
        info.serie = ser;
    }

    // Verificar correspondencia entre /dev/<nombre> y major:minor de sysfs.
    struct stat st_dev{};
    if (::lstat(info.ruta_dispositivo.c_str(), &st_dev) == 0 &&
        S_ISBLK(st_dev.st_mode) &&
        major(st_dev.st_rdev) == info.numero_mayor &&
        minor(st_dev.st_rdev) == info.numero_menor) {
        info.identidad_verificada = true;
    }

    uint64_t sectores = 0;
    if (leer_uint64_archivo(sysfs_bloque + "/size", sectores) &&
        sectores > 0 && sectores <= (UINT64_MAX / kTamanoSector)) {
        info.tamano_bytes = sectores * kTamanoSector;
        info.capacidad_conocida = true;
    }

    uint64_t bloque_logico = 0;
    if (leer_uint64_archivo(sysfs_bloque + "/queue/logical_block_size", bloque_logico) &&
        bloque_logico > 0 && bloque_logico <= 65536ULL) {
        info.tamano_sector_logico = static_cast<uint32_t>(bloque_logico);
    }

    uint64_t val_extraible = 0;
    if (leer_uint64_archivo(sysfs_bloque + "/removable", val_extraible) && val_extraible <= 1) {
        info.extraible = (val_extraible == 1);
        info.extraible_conocido = true;
    }

    enumerar_particiones_hijas(nombre_disco, sysfs_bloque, info.particiones);

    // Inspeccionar /proc/self/mountinfo
    std::string texto_mountinfo;
    std::vector<EntradaMontaje> entradas_montaje;
    if (!leer_archivo_completo("/proc/self/mountinfo", texto_mountinfo) ||
        !analizar_mountinfo(texto_mountinfo, entradas_montaje)) {
        info.fallo_comprobacion_montaje = true;
    } else {
        for (const auto& ent : entradas_montaje) {
            std::vector<NumeroDispositivo> visitados;
            const int coincide = dispositivo_bloque_usa_disco(
                ent.numero_mayor, ent.numero_menor, info.ruta_sysfs, visitados, 0);
            if (coincide < 0) {
                info.fallo_comprobacion_montaje = true;
                break;
            }
            if (coincide == 1) {
                info.montado = true;
                if (std::find(info.puntos_montaje.begin(), info.puntos_montaje.end(),
                              ent.punto_montaje) == info.puntos_montaje.end()) {
                    info.puntos_montaje.push_back(ent.punto_montaje);
                }
                if (es_punto_montaje_critico(ent.punto_montaje)) {
                    info.disco_sistema = true;
                }
            }
        }
    }

    // Inspeccionar /proc/swaps (tanto particiones swap como archivos swap).
    std::string texto_swaps;
    std::vector<std::string> rutas_swap;
    if (!leer_archivo_completo("/proc/swaps", texto_swaps) ||
        !analizar_swaps(texto_swaps, rutas_swap)) {
        info.fallo_comprobacion_swap = true;
    } else {
        for (const auto& rs : rutas_swap) {
            struct stat st_sw{};
            if (::stat(rs.c_str(), &st_sw) != 0) {
                if (errno != ENOENT) {
                    info.fallo_comprobacion_swap = true;
                    break;
                }
                continue;
            }
            const dev_t dev_respaldo = S_ISBLK(st_sw.st_mode) ? st_sw.st_rdev : st_sw.st_dev;
            if (major(dev_respaldo) == 0) {
                continue;
            }
            std::vector<NumeroDispositivo> visitados;
            const int coincide = dispositivo_bloque_usa_disco(
                major(dev_respaldo), minor(dev_respaldo), info.ruta_sysfs, visitados, 0);
            if (coincide < 0) {
                info.fallo_comprobacion_swap = true;
                break;
            }
            if (coincide == 1) {
                info.tiene_swap = true;
                info.disco_sistema = true;
            }
        }
    }

    clasificar_dispositivo(info);
    return info;
}

std::vector<DispositivoUsb> GestorDispositivos::listar_dispositivos(bool solo_seleccionables,
                                                                    std::string* error_salida) {
    std::vector<DispositivoUsb> dispositivos;
    DIR* dir = ::opendir("/sys/block");
    if (dir == nullptr) {
        if (error_salida != nullptr) {
            *error_salida = std::string("No se pudo abrir /sys/block: ") + std::strerror(errno);
        }
        return dispositivos;
    }

    while (struct dirent* entrada = ::readdir(dir)) {
        if (entrada->d_name[0] == '.') {
            continue;
        }
        DispositivoUsb info = inspeccionar_disco(entrada->d_name);
        if (solo_seleccionables && !info.es_usb_seleccionable()) {
            continue;
        }
        dispositivos.push_back(std::move(info));
    }
    ::closedir(dir);

    std::sort(dispositivos.begin(), dispositivos.end(),
              [](const DispositivoUsb& a, const DispositivoUsb& b) {
                  const int ra = rango_ordenamiento(a);
                  const int rb = rango_ordenamiento(b);
                  if (ra != rb) {
                      return ra < rb;
                  }
                  return a.nombre < b.nombre;
              });

    return dispositivos;
}

bool GestorDispositivos::validar_ruta_disco_completo(const std::string& ruta_dispositivo,
                                                     std::string& nombre_disco_salida,
                                                     std::string& error_salida) {
    const std::string prefijo = "/dev/";
    if (ruta_dispositivo.rfind(prefijo, 0) != 0) {
        error_salida = "El destino debe ser una ruta /dev/<disco>.";
        return false;
    }
    const std::string cola = ruta_dispositivo.substr(prefijo.size());
    if (cola.empty() || cola.find('/') != std::string::npos) {
        error_salida = "Debe indicar el disco completo (ej. /dev/sdb), no una subruta.";
        return false;
    }

    struct stat st{};
    if (::lstat(ruta_dispositivo.c_str(), &st) != 0) {
        error_salida = "No se pudo inspeccionar " + ruta_dispositivo + ": " + std::strerror(errno);
        return false;
    }
    if (!S_ISBLK(st.st_mode)) {
        error_salida = ruta_dispositivo + " no es un dispositivo de bloque valido.";
        return false;
    }

    const std::string ruta_part = "/sys/dev/block/" +
                                  std::to_string(major(st.st_rdev)) + ":" +
                                  std::to_string(minor(st.st_rdev)) + "/partition";
    if (::access(ruta_part.c_str(), F_OK) == 0) {
        error_salida = ruta_dispositivo + " es una particion; seleccione el disco completo.";
        return false;
    }
    if (errno != ENOENT) {
        error_salida = "No se pudo comprobar si " + ruta_dispositivo + " es una particion: " +
                       std::strerror(errno);
        return false;
    }

    nombre_disco_salida = cola;
    return true;
}

bool GestorDispositivos::desmontar_dispositivo(const DispositivoUsb& esperado,
                                               std::string& error_salida,
                                               const CallbackLog& log) {
    if (!tiene_privilegios_root()) {
        error_salida = "Se requieren privilegios root para desmontar particiones.";
        return false;
    }

    DispositivoUsb actual;
    if (!revalidar_dispositivo(esperado, actual, error_salida, /*exigir_desmontado=*/false)) {
        return false;
    }

    if (!actual.montado || actual.puntos_montaje.empty()) {
        if (log) {
            log("Dispositivo " + actual.ruta_dispositivo + " sin particiones montadas.");
        }
        return true;
    }

    // Ordenar del montaje mas profundo al mas superficial para desmontar submontajes primero.
    std::vector<std::string> objetivos = actual.puntos_montaje;
    std::sort(objetivos.begin(), objetivos.end(), [](const std::string& a, const std::string& b) {
        if (a.size() != b.size()) {
            return a.size() > b.size();
        }
        return a > b;
    });

    for (const auto& mp : objetivos) {
        if (es_punto_montaje_critico(mp)) {
            error_salida = "Abortado por seguridad: intento de desmontar ruta critica del sistema (" +
                           mp + ").";
            return false;
        }
        if (log) {
            log("Desmontando " + mp + " (umount2)...");
        }

        bool desmontado = false;
        int ultimo_err = 0;
        for (int intento = 0; intento < 3; ++intento) {
            if (::umount2(mp.c_str(), 0) == 0) {
                desmontado = true;
                break;
            }
            ultimo_err = errno;
            if (ultimo_err == EINVAL || ultimo_err == ENOENT) {
                desmontado = true;
                break;
            }
            if (ultimo_err == EBUSY && intento < 2) {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                continue;
            }
            break;
        }

        if (!desmontado) {
            if (ultimo_err == EBUSY) {
                error_salida = "No se pudo desmontar '" + mp +
                               "': el volumen esta ocupado por otro proceso (EBUSY). "
                               "Cierre archivos o terminales abiertas en la USB.";
            } else {
                error_salida = "umount2() fallo sobre '" + mp + "': " + std::strerror(ultimo_err);
            }
            return false;
        }
    }

    // Confirmar que no quede ninguna particion montada.
    DispositivoUsb posterior;
    if (!revalidar_dispositivo(esperado, posterior, error_salida, /*exigir_desmontado=*/true)) {
        return false;
    }
    if (log) {
        log("Todas las particiones de " + posterior.ruta_dispositivo + " fueron desmontadas.");
    }
    return true;
}

bool GestorDispositivos::revalidar_dispositivo(const DispositivoUsb& esperado,
                                               DispositivoUsb& verificado_salida,
                                               std::string& error_salida,
                                               bool exigir_desmontado) {
    DispositivoUsb actual = inspeccionar_disco(esperado.nombre);

    if (!actual.es_usb_seleccionable()) {
        error_salida = "Revalidacion fallida para " + esperado.ruta_dispositivo + ": " +
                       actual.motivo_rechazo;
        return false;
    }
    if (!misma_identidad_fisica(esperado, actual)) {
        error_salida = "La identidad fisica de " + esperado.ruta_dispositivo +
                       " cambio antes de escribir (modelo/serie/capacidad/major:minor).";
        return false;
    }
    if (exigir_desmontado && actual.montado) {
        error_salida = "El dispositivo " + esperado.ruta_dispositivo +
                       " aun tiene particiones montadas; no se escribira.";
        return false;
    }

    struct stat st_ruta{};
    if (::lstat(esperado.ruta_dispositivo.c_str(), &st_ruta) != 0 ||
        !S_ISBLK(st_ruta.st_mode) ||
        major(st_ruta.st_rdev) != actual.numero_mayor ||
        minor(st_ruta.st_rdev) != actual.numero_menor) {
        error_salida = "La ruta " + esperado.ruta_dispositivo +
                       " ya no corresponde al nodo de bloque validado.";
        return false;
    }

    verificado_salida = std::move(actual);
    return true;
}

bool GestorDispositivos::validar_descriptor_abierto(int fd,
                                                    const DispositivoUsb& esperado,
                                                    std::string& error_salida,
                                                    bool exigir_desmontado) {
    struct stat st_abierto{};
    if (::fstat(fd, &st_abierto) != 0) {
        error_salida = std::string("fstat() fallo sobre el descriptor abierto: ") +
                       std::strerror(errno);
        return false;
    }
    if (!S_ISBLK(st_abierto.st_mode) ||
        major(st_abierto.st_rdev) != esperado.numero_mayor ||
        minor(st_abierto.st_rdev) != esperado.numero_menor) {
        error_salida = "El descriptor abierto no coincide con el dispositivo fisico validado.";
        return false;
    }

    uint64_t bytes_disp = 0;
    if (::ioctl(fd, BLKGETSIZE64, &bytes_disp) != 0) {
        error_salida = std::string("ioctl(BLKGETSIZE64) fallo: ") + std::strerror(errno);
        return false;
    }
    if (bytes_disp != esperado.tamano_bytes) {
        error_salida = "La capacidad reportada por el kernel cambio inesperadamente.";
        return false;
    }

    int sector_logico = 0;
    if (::ioctl(fd, BLKSSZGET, &sector_logico) != 0) {
        error_salida = std::string("ioctl(BLKSSZGET) fallo: ") + std::strerror(errno);
        return false;
    }
    if (sector_logico != static_cast<int>(kTamanoSector)) {
        error_salida = "Solo se admiten dispositivos con sectores logicos de 512 bytes (obtenido: " +
                       std::to_string(sector_logico) + ").";
        return false;
    }

    DispositivoUsb actual;
    if (!revalidar_dispositivo(esperado, actual, error_salida, exigir_desmontado)) {
        return false;
    }
    if (major(st_abierto.st_rdev) != actual.numero_mayor ||
        minor(st_abierto.st_rdev) != actual.numero_menor) {
        error_salida = "Inconsistencia TOCTOU en el descriptor del dispositivo.";
        return false;
    }
    return true;
}

DescriptorUnico GestorDispositivos::abrir_exclusivo(const DispositivoUsb& esperado,
                                                    DispositivoUsb& verificado_salida,
                                                    std::string& error_salida) {
    if (!tiene_privilegios_root()) {
        error_salida = "Se requieren privilegios root para abrir " + esperado.ruta_dispositivo +
                       " en modo exclusivo.";
        return DescriptorUnico{};
    }

    if (!revalidar_dispositivo(esperado, verificado_salida, error_salida, /*exigir_desmontado=*/true)) {
        return DescriptorUnico{};
    }

    int fd_crudo = ::open(verificado_salida.ruta_dispositivo.c_str(),
                          O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_EXCL);
    if (fd_crudo < 0) {
        const int err = errno;
        if (err == EBUSY) {
            error_salida = "No se pudo obtener acceso exclusivo (O_EXCL) a " +
                           verificado_salida.ruta_dispositivo + ": dispositivo en uso (EBUSY).";
        } else if (err == EACCES || err == EPERM) {
            error_salida = "Permiso denegado al abrir " + verificado_salida.ruta_dispositivo +
                           " (verifique privilegios root).";
        } else {
            error_salida = "No se pudo abrir " + verificado_salida.ruta_dispositivo + ": " +
                           std::strerror(err);
        }
        return DescriptorUnico{};
    }

    DescriptorUnico fd(fd_crudo);
    if (!validar_descriptor_abierto(fd.obtener(), verificado_salida, error_salida,
                                    /*exigir_desmontado=*/true)) {
        return DescriptorUnico{};
    }
    return fd;
}

bool GestorDispositivos::releer_tabla_particiones(int fd_disco,
                                                  const std::string& nombre_disco,
                                                  size_t cantidad_particiones_esperadas,
                                                  std::vector<std::string>& rutas_particiones_salida,
                                                  std::string& error_salida,
                                                  int tiempo_espera_ms) {
    rutas_particiones_salida.clear();

    if (::fsync(fd_disco) != 0) {
        error_salida = std::string("fsync() antes de recargar particiones fallo: ") +
                       std::strerror(errno);
        return false;
    }

    bool recargada = false;
    int ultimo_err = 0;
    for (int intento = 0; intento < 5; ++intento) {
        if (::ioctl(fd_disco, BLKRRPART) == 0) {
            recargada = true;
            break;
        }
        ultimo_err = errno;
        if (ultimo_err == EBUSY && intento < 4) {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            continue;
        }
        break;
    }

    if (!recargada) {
        error_salida = std::string("ioctl(BLKRRPART) fallo al recargar tabla de particiones: ") +
                       std::strerror(ultimo_err);
        return false;
    }

    std::vector<std::string> rutas_esperadas;
    rutas_esperadas.reserve(cantidad_particiones_esperadas);
    for (size_t i = 1; i <= cantidad_particiones_esperadas; ++i) {
        rutas_esperadas.push_back(ruta_nodo_particion(nombre_disco, i));
    }

    const auto limite = std::chrono::steady_clock::now() + std::chrono::milliseconds(tiempo_espera_ms);
    for (;;) {
        bool todas_listas = true;
        for (const auto& p : rutas_esperadas) {
            struct stat st{};
            if (::lstat(p.c_str(), &st) != 0 || !S_ISBLK(st.st_mode)) {
                todas_listas = false;
                break;
            }
        }
        if (todas_listas) {
            rutas_particiones_salida = std::move(rutas_esperadas);
            return true;
        }
        if (std::chrono::steady_clock::now() >= limite) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    error_salida = "Tiempo de espera agotado esperando los nodos de particion tras BLKRRPART.";
    return false;
}

} // namespace rufus
