#include "rufus/core/validador.hpp"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <string>

namespace {

int g_fallos = 0;

void verificar(bool cond, const std::string& msg) {
    if (!cond) {
        std::cerr << "[FALLO] " << msg << "\n";
        ++g_fallos;
    }
}

rufus::DispositivoUsb crear_usb(uint64_t tamano_bytes) {
    rufus::DispositivoUsb d;
    d.nombre = "sdb";
    d.ruta_dispositivo = "/dev/sdb";
    d.tamano_bytes = tamano_bytes;
    d.identidad_verificada = true;
    d.capacidad_conocida = true;
    d.extraible_conocido = true;
    d.extraible = true;
    return d;
}

rufus::InfoImagen crear_iso(uint64_t total,
                            uint64_t mayor,
                            bool bios,
                            bool uefi,
                            bool alpine) {
    rufus::InfoImagen img;
    img.ruta = "/tmp/prueba.iso";
    img.nombre_archivo = "prueba.iso";
    img.tipo = rufus::TipoImagen::Iso9660;
    img.tamano_total_bytes = total;
    img.tamano_extraible_bytes = total;
    img.tamano_archivo_mayor = mayor;
    img.ruta_archivo_mayor = mayor > rufus::kMaxArchivoFat32 ? "payload_grande.bin" : "modloop-lts";
    img.tiene_archivo_mayor_4gib = (mayor > rufus::kMaxArchivoFat32);
    img.soporta_bios = bios;
    img.soporta_uefi = uefi;
    img.es_hibrida = true;
    img.es_diseno_alpine = alpine;
    return img;
}

void probar_permisos_y_faltantes() {
    auto usb = crear_usb(16ULL * rufus::kGiB);
    auto iso = crear_iso(250ULL * rufus::kMiB, 100ULL * rufus::kMiB, true, true, true);
    rufus::ConfiguracionFormato cfg;

    // Sin root -> bloqueado
    auto r1 = rufus::ValidadorConfiguracion::validar(usb, iso, cfg, /*es_root=*/false);
    verificar(!r1.es_valido && r1.motivo_bloqueo.find("sudo") != std::string::npos,
              "Debe bloquearse sin root");

    // Sin dispositivo -> bloqueado
    auto r2 = rufus::ValidadorConfiguracion::validar(std::nullopt, iso, cfg, true);
    verificar(!r2.es_valido, "Debe bloquearse sin dispositivo");

    // Dispositivo del sistema -> bloqueado
    usb.motivo_rechazo = "Disco del sistema";
    auto r3 = rufus::ValidadorConfiguracion::validar(usb, iso, cfg, true);
    verificar(!r3.es_valido, "Debe bloquearse con dispositivo rechazado");

    // Sin imagen -> bloqueado
    usb.motivo_rechazo.clear();
    auto r4 = rufus::ValidadorConfiguracion::validar(usb, std::nullopt, cfg, true);
    verificar(!r4.es_valido, "Debe bloquearse sin imagen");
}

void probar_limite_4gib_y_capacidad() {
    auto usb_16g = crear_usb(16ULL * rufus::kGiB);
    auto usb_4g = crear_usb(4ULL * rufus::kGiB);
    auto iso_46g = crear_iso(4600ULL * rufus::kMiB, 4400ULL * rufus::kMiB, true, true, true);

    rufus::ConfiguracionFormato cfg;
    cfg.modo = rufus::ModoEscritura::Iso;
    cfg.esquema_particion = rufus::EsquemaParticion::Gpt;
    cfg.destino_arranque = rufus::DestinoArranque::Uefi;
    cfg.sistema_archivos = rufus::TipoSistemaArchivos::Fat32;

    // FAT32 bloqueado por archivo > 4 GiB
    auto r_fat = rufus::ValidadorConfiguracion::validar(usb_16g, iso_46g, cfg, true);
    verificar(!r_fat.es_valido && !r_fat.fat32_permitido &&
                  r_fat.motivo_bloqueo.find("payload_grande.bin") != std::string::npos,
              "FAT32 debe bloquearse nombrando payload_grande.bin");

    // NTFS permitido en USB 16 GiB con ESP de 512 MiB (Alpine)
    cfg.sistema_archivos = rufus::TipoSistemaArchivos::Ntfs;
    auto r_ntfs = rufus::ValidadorConfiguracion::validar(usb_16g, iso_46g, cfg, true);
    verificar(r_ntfs.es_valido && r_ntfs.bytes_particion_esp == 512ULL * rufus::kMiB,
              "NTFS debe permitirse en 16 GiB con ESP 512 MiB: " + r_ntfs.motivo_bloqueo);

    // NTFS bloqueado en USB 4 GiB por capacidad insuficiente
    auto r_peq = rufus::ValidadorConfiguracion::validar(usb_4g, iso_46g, cfg, true);
    verificar(!r_peq.es_valido && r_peq.motivo_bloqueo.find("Capacidad insuficiente") != std::string::npos,
              "USB de 4 GiB debe bloquearse para ISO de 4.6 GiB");
}

void probar_ejes_independientes_y_compatibilidad_arranque() {
    auto usb = crear_usb(16ULL * rufus::kGiB);
    auto iso_hibrida = crear_iso(300ULL * rufus::kMiB, 100ULL * rufus::kMiB, true, true, true);
    auto iso_solo_uefi = crear_iso(300ULL * rufus::kMiB, 100ULL * rufus::kMiB, false, true, false);
    auto iso_solo_bios = crear_iso(300ULL * rufus::kMiB, 100ULL * rufus::kMiB, true, false, false);

    // Las 8 combinaciones de MBR/GPT x BIOS/UEFI x FAT32/NTFS deben ser validas en ISO hibrida
    const rufus::EsquemaParticion esquemas[2] = {rufus::EsquemaParticion::Mbr, rufus::EsquemaParticion::Gpt};
    const rufus::DestinoArranque destinos[2] = {rufus::DestinoArranque::Bios, rufus::DestinoArranque::Uefi};
    const rufus::TipoSistemaArchivos fss[2] = {rufus::TipoSistemaArchivos::Fat32, rufus::TipoSistemaArchivos::Ntfs};

    for (auto e : esquemas) {
        for (auto d : destinos) {
            for (auto fs : fss) {
                rufus::ConfiguracionFormato cfg;
                cfg.modo = rufus::ModoEscritura::Iso;
                cfg.esquema_particion = e;
                cfg.destino_arranque = d;
                cfg.sistema_archivos = fs;
                auto r = rufus::ValidadorConfiguracion::validar(usb, iso_hibrida, cfg, true);
                verificar(r.es_valido,
                          std::string("Combinacion valida fallo: ") + rufus::a_texto(e) + "/" +
                              rufus::a_texto(d) + "/" + rufus::a_texto(fs) + " -> " + r.motivo_bloqueo);
            }
        }
    }

    // ISO solo UEFI debe bloquear BIOS
    rufus::ConfiguracionFormato cfg_bios;
    cfg_bios.modo = rufus::ModoEscritura::Iso;
    cfg_bios.destino_arranque = rufus::DestinoArranque::Bios;
    auto r_no_bios = rufus::ValidadorConfiguracion::validar(usb, iso_solo_uefi, cfg_bios, true);
    verificar(!r_no_bios.es_valido && !r_no_bios.bios_permitido,
              "ISO solo UEFI debe bloquear destino BIOS");

    // ISO solo BIOS debe bloquear UEFI
    rufus::ConfiguracionFormato cfg_uefi;
    cfg_uefi.modo = rufus::ModoEscritura::Iso;
    cfg_uefi.destino_arranque = rufus::DestinoArranque::Uefi;
    auto r_no_uefi = rufus::ValidadorConfiguracion::validar(usb, iso_solo_bios, cfg_uefi, true);
    verificar(!r_no_uefi.es_valido && !r_no_uefi.uefi_permitido,
              "ISO solo BIOS debe bloquear destino UEFI");
}

void probar_modo_bruto_y_clusters_y_etiquetas() {
    auto usb = crear_usb(16ULL * rufus::kGiB);

    // Imagen .img -> valida en Bruto, bloqueada en ISO
    rufus::InfoImagen img_raw;
    img_raw.ruta = "/tmp/disco.img";
    img_raw.nombre_archivo = "disco.img";
    img_raw.tipo = rufus::TipoImagen::DiscoBruto;
    img_raw.tamano_total_bytes = 128ULL * rufus::kMiB;

    rufus::ConfiguracionFormato cfg;
    cfg.modo = rufus::ModoEscritura::Iso;
    verificar(!rufus::ValidadorConfiguracion::validar(usb, img_raw, cfg, true).es_valido,
              ".img debe bloquearse en modo ISO");

    cfg.modo = rufus::ModoEscritura::Bruto;
    verificar(rufus::ValidadorConfiguracion::validar(usb, img_raw, cfg, true).es_valido,
              ".img debe permitirse en modo Raw");

    // Clusters validos en particion FAT32 pequena (128 MiB): 32 KiB NO debe aparecer
    auto clus_128m = rufus::ValidadorConfiguracion::tamanos_cluster_validos(
        rufus::TipoSistemaArchivos::Fat32, 128ULL * rufus::kMiB);
    verificar(std::find(clus_128m.begin(), clus_128m.end(), 32768U) == clus_128m.end(),
              "32 KiB no debe ser valido en FAT32 de 128 MiB");
    verificar(std::find(clus_128m.begin(), clus_128m.end(), 512U) != clus_128m.end(),
              "512 B debe ser valido en FAT32 de 128 MiB");

    // Sanitizacion de etiquetas
    verificar(rufus::ValidadorConfiguracion::sanitizar_etiqueta_volumen(
                  "mi:usb/larga*2026", rufus::TipoSistemaArchivos::Fat32) == "MI_USB_LARG",
              "Sanitizacion FAT32 incorrecta");
    verificar(rufus::ValidadorConfiguracion::sanitizar_etiqueta_volumen(
                  "", rufus::TipoSistemaArchivos::Ntfs) == "RUFUS_USB",
              "Etiqueta vacia debe usar RUFUS_USB");
}

} // namespace

int main() {
    probar_permisos_y_faltantes();
    probar_limite_4gib_y_capacidad();
    probar_ejes_independientes_y_compatibilidad_arranque();
    probar_modo_bruto_y_clusters_y_etiquetas();

    if (g_fallos > 0) {
        std::cerr << "prueba_validador: " << g_fallos << " fallo(s).\n";
        return EXIT_FAILURE;
    }
    std::cout << "prueba_validador: todas las pruebas de la matriz de validacion pasaron.\n";
    return EXIT_SUCCESS;
}
