#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace rufus {

constexpr uint64_t kTamanoSector = 512ULL;
constexpr uint64_t kKiB = 1024ULL;
constexpr uint64_t kMiB = 1024ULL * kKiB;
constexpr uint64_t kGiB = 1024ULL * kMiB;
constexpr uint64_t kMaxArchivoFat32 = 0xFFFFFFFFULL; // 4 GiB - 1 byte

enum class ModoEscritura {
    Bruto,
    Iso,
};

enum class EsquemaParticion {
    Mbr,
    Gpt,
};

enum class DestinoArranque {
    Bios,
    Uefi,
};

enum class TipoSistemaArchivos {
    Fat32,
    Ntfs,
};

enum class TipoFormato {
    Rapido,
    Completo,
};

enum class TipoImagen {
    Desconocido,
    Iso9660,
    DiscoBruto,
};

enum class EtapaOperacion {
    Desmontando,
    Particionando,
    Formateando,
    Copiando,
    ConfigurandoArranque,
    Sincronizando,
    Verificando,
};

enum class EstadoEtapa {
    Pendiente,
    EnProgreso,
    Completada,
    Omitida,
    Fallida,
    Cancelada,
};

enum class ResultadoEstado {
    Exito,
    Fallido,
    Cancelado,
};

// Informacion fisica y de seguridad de un dispositivo de bloque en Linux.
struct DispositivoUsb {
    std::string nombre;           // ej. "sdb"
    std::string ruta_dispositivo; // ej. "/dev/sdb"
    std::string ruta_sysfs;       // ruta canonica "/sys/devices/..."
    std::string fabricante;       // ej. "Kingston" o "N/D"
    std::string modelo;           // ej. "DataTraveler 3.0" o "N/D"
    std::string serie;            // numero de serie o "N/D"

    unsigned int numero_mayor = 0;
    unsigned int numero_menor = 0;
    uint64_t tamano_bytes = 0;
    uint32_t tamano_sector_logico = 512;

    bool identidad_verificada = false;
    bool capacidad_conocida = false;
    bool extraible_conocido = false;
    bool extraible = false;
    bool transporte_usb = false;

    bool fallo_comprobacion_montaje = false;
    bool fallo_comprobacion_swap = false;
    bool montado = false;
    bool tiene_swap = false;
    bool disco_sistema = false;

    std::vector<std::string> particiones;      // ej. {"/dev/sdb1", "/dev/sdb2"}
    std::vector<std::string> puntos_montaje;   // puntos de montaje activos
    std::string motivo_rechazo;                // vacio si es candidato USB seleccionable

    [[nodiscard]] bool es_usb_seleccionable() const noexcept {
        return motivo_rechazo.empty();
    }
};

// Fragmento (extent) individual dentro de una imagen ISO 9660.
struct ExtensionIso {
    uint64_t lba = 0;
    uint64_t longitud_bytes = 0;
};

// Entrada de archivo o directorio dentro de la ISO (con soporte multi-extent > 4 GiB).
struct EntradaArchivoIso {
    std::string ruta;        // ruta relativa normalizada, ej. "payload_grande.bin"
    bool es_directorio = false;
    uint64_t tamano_total = 0; // suma de todas las extensiones (ISO 9660 Nivel 3)
    std::vector<ExtensionIso> extensiones;
};

// Metadatos y compatibilidad detectada para una imagen .iso, .img o .raw.
struct InfoImagen {
    std::string ruta;
    std::string nombre_archivo;
    TipoImagen tipo = TipoImagen::Desconocido;

    uint64_t tamano_total_bytes = 0;
    uint64_t tamano_extraible_bytes = 0;
    uint64_t tamano_archivo_mayor = 0;
    std::string ruta_archivo_mayor;
    uint64_t cantidad_archivos = 0;

    bool tiene_archivo_mayor_4gib = false;
    bool soporta_bios = false;
    bool soporta_uefi = false;
    bool es_hibrida = false;
    bool es_diseno_alpine = false;

    std::string id_volumen;
    std::string mensaje_error;

    [[nodiscard]] bool es_valida() const noexcept {
        return mensaje_error.empty() && tipo != TipoImagen::Desconocido && tamano_total_bytes > 0;
    }
};

// Opciones seleccionadas por el usuario en el panel central de configuracion.
struct ConfiguracionFormato {
    ModoEscritura modo = ModoEscritura::Iso;
    EsquemaParticion esquema_particion = EsquemaParticion::Gpt;
    DestinoArranque destino_arranque = DestinoArranque::Uefi;
    TipoSistemaArchivos sistema_archivos = TipoSistemaArchivos::Fat32;
    std::string etiqueta_volumen = "RUFUS_USB";
    uint32_t tamano_cluster_bytes = 0; // 0 = Por defecto (Auto)
    TipoFormato tipo_formato = TipoFormato::Rapido;
};

// Resultado de la validacion dinamica en tiempo real.
struct ResultadoValidacion {
    bool es_valido = false;
    std::string motivo_bloqueo;
    std::vector<std::string> advertencias;

    bool modo_bruto_permitido = false;
    bool modo_iso_permitido = false;
    bool fat32_permitido = true;
    bool ntfs_permitido = true;
    bool bios_permitido = true;
    bool uefi_permitido = true;
    bool mbr_permitido = true;
    bool gpt_permitido = true;

    // 0 representa "Auto", seguido de los tamanos explicitos validos en bytes.
    std::vector<uint32_t> tamanos_cluster_validos;
    uint64_t bytes_requeridos_dispositivo = 0;
    uint64_t bytes_particion_esp = 0; // distinto de 0 en estrategia dual para NTFS
};

// Evento de avance enviado desde los motores hacia el ejecutor y la TUI.
struct ActualizacionProgreso {
    EtapaOperacion etapa = EtapaOperacion::Desmontando;
    EstadoEtapa estado = EstadoEtapa::EnProgreso;
    double progreso_etapa = 0.0; // 0.0 .. 1.0
    double progreso_total = 0.0; // 0.0 .. 1.0
    uint64_t bytes_procesados = 0;
    uint64_t bytes_totales = 0;
    double velocidad_mibs = 0.0;
    std::string mensaje;
};

// Resumen final de la preparacion del USB.
struct ResultadoOperacion {
    ResultadoEstado estado = ResultadoEstado::Fallido;
    bool usb_incompleta = true;
    bool sincronizado = false;
    bool verificado = false;
    double segundos_transcurridos = 0.0;
    std::string resumen;
    std::string detalle_error;
};

using CallbackProgreso = std::function<void(const ActualizacionProgreso&)>;
using CallbackLog = std::function<void(const std::string&)>;

std::string formatear_bytes(uint64_t bytes);
const char* etiqueta_etapa(EtapaOperacion etapa) noexcept;
const char* a_texto(ModoEscritura modo) noexcept;
const char* a_texto(EsquemaParticion esquema) noexcept;
const char* a_texto(DestinoArranque destino) noexcept;
const char* a_texto(TipoSistemaArchivos fs) noexcept;
const char* a_texto(TipoFormato formato) noexcept;

} // namespace rufus
