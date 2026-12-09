#include "rufus/core/tipos.hpp"

#include <cstdio>

namespace rufus {

std::string formatear_bytes(uint64_t bytes) {
    const char* unidad = "B";
    double valor = static_cast<double>(bytes);

    if (bytes >= kGiB) {
        valor /= static_cast<double>(kGiB);
        unidad = "GiB";
    } else if (bytes >= kMiB) {
        valor /= static_cast<double>(kMiB);
        unidad = "MiB";
    } else if (bytes >= kKiB) {
        valor /= static_cast<double>(kKiB);
        unidad = "KiB";
    }

    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.2f %s", valor, unidad);
    return std::string(buf);
}

const char* etiqueta_etapa(EtapaOperacion etapa) noexcept {
    switch (etapa) {
        case EtapaOperacion::Desmontando:          return "Desmontando";
        case EtapaOperacion::Particionando:        return "Particionando";
        case EtapaOperacion::Formateando:          return "Formateando";
        case EtapaOperacion::Copiando:             return "Copiando";
        case EtapaOperacion::ConfigurandoArranque: return "Configurando arranque";
        case EtapaOperacion::Sincronizando:        return "Sincronizando";
        case EtapaOperacion::Verificando:          return "Verificando";
    }
    return "Desconocido";
}

const char* a_texto(ModoEscritura modo) noexcept {
    return (modo == ModoEscritura::Bruto) ? "Escritura en bruto (Raw)" : "Preparacion desde ISO";
}

const char* a_texto(EsquemaParticion esquema) noexcept {
    return (esquema == EsquemaParticion::Mbr) ? "MBR" : "GPT";
}

const char* a_texto(DestinoArranque destino) noexcept {
    return (destino == DestinoArranque::Bios) ? "BIOS" : "UEFI";
}

const char* a_texto(TipoSistemaArchivos fs) noexcept {
    return (fs == TipoSistemaArchivos::Fat32) ? "FAT32" : "NTFS";
}

const char* a_texto(TipoFormato formato) noexcept {
    return (formato == TipoFormato::Rapido) ? "Rapido" : "Completo";
}

} // namespace rufus
