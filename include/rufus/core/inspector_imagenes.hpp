#pragma once

#include "rufus/core/tipos.hpp"

#include <string>
#include <vector>

namespace rufus {

// Parser propio en C++ para imagenes .iso (ISO 9660 Nivel 3 multi-extent,
// Rock Ridge, Joliet, El Torito BIOS/UEFI), .img y .raw.
class InspectorImagenes {
public:
    // Inspecciona una imagen sin modificarla y opcionalmente devuelve la lista
    // completa de entradas ISO con todas sus extensiones agrupadas.
    [[nodiscard]] static InfoImagen inspeccionar(
        const std::string& ruta_imagen,
        std::vector<EntradaArchivoIso>* entradas_salida = nullptr);
};

} // namespace rufus
