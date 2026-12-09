#include "rufus/core/inspector_imagenes.hpp"

#include <iostream>
#include <vector>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Uso: rufus_sonda_imagenes <ruta_a_imagen.iso|.img|.raw>\n";
        return 1;
    }

    std::vector<rufus::EntradaArchivoIso> entradas;
    const auto info = rufus::InspectorImagenes::inspeccionar(argv[1], &entradas);
    if (!info.es_valida()) {
        std::cerr << "Error inspeccionando imagen: " << info.mensaje_error << "\n";
        return 1;
    }

    std::cout << "Archivo           : " << info.nombre_archivo << "\n";
    std::cout << "Tipo              : "
              << (info.tipo == rufus::TipoImagen::Iso9660 ? "ISO 9660" : "Imagen Raw (.img/.raw)")
              << "\n";
    if (!info.id_volumen.empty()) {
        std::cout << "Volumen           : " << info.id_volumen << "\n";
    }
    std::cout << "Tamano total      : " << rufus::formatear_bytes(info.tamano_total_bytes)
              << " (" << info.tamano_total_bytes << " bytes)\n";
    std::cout << "Contenido extraib.: " << rufus::formatear_bytes(info.tamano_extraible_bytes)
              << " (" << info.cantidad_archivos << " archivos)\n";
    std::cout << "Archivo mas grande: " << info.ruta_archivo_mayor << " ("
              << rufus::formatear_bytes(info.tamano_archivo_mayor) << ", "
              << info.tamano_archivo_mayor << " bytes)\n";
    std::cout << "Alerta > 4 GiB    : "
              << (info.tiene_archivo_mayor_4gib ? "SI (requiere NTFS)" : "NO") << "\n";
    std::cout << "Compatibilidad    : "
              << (info.soporta_bios ? "[BIOS] " : "")
              << (info.soporta_uefi ? "[UEFI] " : "")
              << (info.es_hibrida ? "[HIBRIDA] " : "")
              << (info.es_diseno_alpine ? "[ALPINE]" : "")
              << "\n";

    for (const auto& e : entradas) {
        if (!e.es_directorio && e.extensiones.size() > 1) {
            std::cout << "  Multi-extent    : " << e.ruta << " -> "
                      << e.extensiones.size() << " extents, total "
                      << rufus::formatear_bytes(e.tamano_total) << "\n";
        }
    }
    return 0;
}
