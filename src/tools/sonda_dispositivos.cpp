#include "rufus/core/gestor_dispositivos.hpp"

#include <iomanip>
#include <iostream>

int main() {
    std::cout << "Privilegios root: "
              << (rufus::GestorDispositivos::tiene_privilegios_root()
                      ? "SI (euid=0)"
                      : "NO (ejecute con sudo)")
              << "\n\n";

    std::string err;
    const auto dispositivos =
        rufus::GestorDispositivos::listar_dispositivos(/*solo_seleccionables=*/false, &err);
    if (!err.empty()) {
        std::cerr << "Error listando dispositivos: " << err << "\n";
        return 1;
    }

    std::cout << std::left
              << std::setw(12) << "DISPOSITIVO"
              << std::setw(12) << "CAPACIDAD"
              << std::setw(18) << "MODELO"
              << std::setw(14) << "SERIE"
              << std::setw(10) << "MONTADO"
              << "ESTADO\n";
    std::cout << std::string(95, '-') << "\n";

    for (const auto& d : dispositivos) {
        std::string cap = d.capacidad_conocida ? rufus::formatear_bytes(d.tamano_bytes) : "N/D";
        std::string mnt = d.montado ? "SI" : "NO";
        std::string estado = d.es_usb_seleccionable()
                                 ? (d.montado ? "CANDIDATO USB (se desmontara)" : "CANDIDATO USB")
                                 : ("RECHAZADO: " + d.motivo_rechazo);

        std::cout << std::left
                  << std::setw(12) << d.ruta_dispositivo
                  << std::setw(12) << cap
                  << std::setw(18) << d.modelo.substr(0, 17)
                  << std::setw(14) << d.serie.substr(0, 13)
                  << std::setw(10) << mnt
                  << estado << "\n";
    }
    return 0;
}
