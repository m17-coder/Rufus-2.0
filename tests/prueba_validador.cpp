#include "rufus/core/validador.hpp"

#include <iostream>

// =============================================================================
// PRUEBA BASE — PROPIEDAD DE INTEGRANTE B (Fase B1)
// =============================================================================

int main() {
    rufus::DispositivoUsb usb;
    usb.nombre = "sdb";
    usb.ruta_dispositivo = "/dev/sdb";
    usb.tamano_bytes = 16ULL * rufus::kGiB;
    usb.identidad_verificada = true;
    usb.capacidad_conocida = true;
    usb.extraible_conocido = true;
    usb.extraible = true;

    rufus::InfoImagen iso;
    iso.ruta = "/tmp/alpine-trampa-4gb.iso";
    iso.nombre_archivo = "alpine-trampa-4gb.iso";
    iso.tipo = rufus::TipoImagen::Iso9660;
    iso.tamano_total_bytes = 4600ULL * rufus::kMiB;
    iso.tamano_extraible_bytes = 4600ULL * rufus::kMiB;
    iso.ruta_archivo_mayor = "payload_grande.bin";
    iso.tamano_archivo_mayor = 4400ULL * rufus::kMiB;
    iso.tiene_archivo_mayor_4gib = true;
    iso.soporta_bios = true;
    iso.soporta_uefi = true;
    iso.es_diseno_alpine = true;

    rufus::ConfiguracionFormato cfg;
    cfg.modo = rufus::ModoEscritura::Iso;
    cfg.sistema_archivos = rufus::TipoSistemaArchivos::Fat32;

    const auto bloqueado = rufus::ValidadorConfiguracion::validar(usb, iso, cfg, true);
    if (bloqueado.es_valido || bloqueado.fat32_permitido) {
        std::cerr << "Error: FAT32 debio bloquearse con archivo > 4 GiB.\n";
        return 1;
    }

    cfg.sistema_archivos = rufus::TipoSistemaArchivos::Ntfs;
    const auto permitido = rufus::ValidadorConfiguracion::validar(usb, iso, cfg, true);
    if (!permitido.es_valido || permitido.bytes_particion_esp == 0) {
        std::cerr << "Error: NTFS debio permitirse con particion ESP.\n";
        return 1;
    }

    std::cout << "prueba_validador (stub base): OK\n";
    return 0;
}
