#pragma once

#include "rufus/core/descriptor_unico.hpp"
#include "rufus/core/tipos.hpp"

#include <string>
#include <vector>

namespace rufus {

struct EntradaMontaje {
    unsigned int numero_mayor = 0;
    unsigned int numero_menor = 0;
    std::string raiz;
    std::string punto_montaje;
};

class GestorDispositivos {
public:
    // Verificacion obligatoria de privilegios root (geteuid() == 0).
    [[nodiscard]] static bool tiene_privilegios_root() noexcept;

    // Enumera los dispositivos de bloque en /sys/block ordenados: candidatos USB primero,
    // discos fisicos rechazados en medio y dispositivos virtuales al final.
    [[nodiscard]] static std::vector<DispositivoUsb> listar_dispositivos(
        bool solo_seleccionables = false,
        std::string* error_salida = nullptr);

    // Inspecciona un disco completo (ej. "sdb").
    [[nodiscard]] static DispositivoUsb inspeccionar_disco(const std::string& nombre_disco);

    // Valida que una ruta "/dev/<nombre>" sea un disco de bloque completo (no particion).
    [[nodiscard]] static bool validar_ruta_disco_completo(const std::string& ruta_dispositivo,
                                                          std::string& nombre_disco_salida,
                                                          std::string& error_salida);

    // Desmonta con umount2() todos los montajes de usuario de la USB seleccionada.
    // Aborta inmediatamente si detecta montajes criticos del sistema o swap activa.
    [[nodiscard]] static bool desmontar_dispositivo(const DispositivoUsb& esperado,
                                                    std::string& error_salida,
                                                    const CallbackLog& log = nullptr);

    // Revalida la identidad fisica del dispositivo antes de escribir.
    [[nodiscard]] static bool revalidar_dispositivo(const DispositivoUsb& esperado,
                                                    DispositivoUsb& verificado_salida,
                                                    std::string& error_salida,
                                                    bool exigir_desmontado = true);

    // Revalida (exigiendo 0 montajes), abre con O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_EXCL
    // y comprueba el descriptor mediante fstat + BLKGETSIZE64 + BLKSSZGET.
    [[nodiscard]] static DescriptorUnico abrir_exclusivo(const DispositivoUsb& esperado,
                                                         DispositivoUsb& verificado_salida,
                                                         std::string& error_salida);

    // Valida que un descriptor ya abierto siga correspondiendo al disco fisico esperado.
    [[nodiscard]] static bool validar_descriptor_abierto(int fd,
                                                         const DispositivoUsb& esperado,
                                                         std::string& error_salida,
                                                         bool exigir_desmontado = true);

    // Ejecuta fsync() + ioctl(BLKRRPART) y espera a que el kernel exponga las particiones.
    [[nodiscard]] static bool releer_tabla_particiones(int fd_disco,
                                                       const std::string& nombre_disco,
                                                       size_t cantidad_particiones_esperadas,
                                                       std::vector<std::string>& rutas_particiones_salida,
                                                       std::string& error_salida,
                                                       int tiempo_espera_ms = 5000);

    // Utilidades puras expuestas para pruebas unitarias sin USB fisica.
    [[nodiscard]] static std::string decodificar_escapes_octales(const std::string& texto);
    [[nodiscard]] static bool es_punto_montaje_critico(const std::string& punto_montaje);
    [[nodiscard]] static bool analizar_mountinfo(const std::string& contenido,
                                                 std::vector<EntradaMontaje>& entradas_salida);
    [[nodiscard]] static bool analizar_swaps(const std::string& contenido,
                                             std::vector<std::string>& dispositivos_swap_salida);
    [[nodiscard]] static bool misma_identidad_fisica(const DispositivoUsb& a,
                                                     const DispositivoUsb& b) noexcept;
    static void clasificar_dispositivo(DispositivoUsb& info);
};

} // namespace rufus
