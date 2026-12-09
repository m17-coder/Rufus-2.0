#include "rufus/core/gestor_dispositivos.hpp"

#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace {

int g_fallos = 0;

void verificar(bool condicion, const std::string& mensaje) {
    if (!condicion) {
        std::cerr << "[FALLO] " << mensaje << "\n";
        ++g_fallos;
    }
}

rufus::DispositivoUsb crear_usb_valido() {
    rufus::DispositivoUsb d;
    d.nombre = "sdb";
    d.ruta_dispositivo = "/dev/sdb";
    d.ruta_sysfs =
        "/sys/devices/pci0000:00/0000:00:14.0/usb1/1-2/1-2:1.0/host0/target0:0:0/0:0:0:0/block/sdb";
    d.fabricante = "Kingston";
    d.modelo = "DataTraveler 3.0";
    d.serie = "ABC123456";
    d.numero_mayor = 8;
    d.numero_menor = 16;
    d.tamano_bytes = 16ULL * rufus::kGiB;
    d.tamano_sector_logico = 512;
    d.identidad_verificada = true;
    d.capacidad_conocida = true;
    d.extraible_conocido = true;
    d.extraible = true;
    d.transporte_usb = true;
    return d;
}

void probar_decodificacion_octal() {
    verificar(rufus::GestorDispositivos::decodificar_escapes_octales("/media/user/MI\\040USB") ==
                  "/media/user/MI USB",
              "Fallo decodificacion octal de espacio");
    verificar(rufus::GestorDispositivos::decodificar_escapes_octales("/mnt/a\\011b\\134c") ==
                  "/mnt/a\tb\\c",
              "Fallo decodificacion octal de tab/barra");
    verificar(rufus::GestorDispositivos::decodificar_escapes_octales("/mnt/ruta\\999texto") ==
                  "/mnt/ruta\\999texto",
              "Secuencia no octal debe permanecer intacta");
}

void probar_puntos_montaje_criticos() {
    verificar(rufus::GestorDispositivos::es_punto_montaje_critico("/"), "/ debe ser critico");
    verificar(rufus::GestorDispositivos::es_punto_montaje_critico("/boot"), "/boot debe ser critico");
    verificar(rufus::GestorDispositivos::es_punto_montaje_critico("/boot/efi"), "/boot/efi debe ser critico");
    verificar(rufus::GestorDispositivos::es_punto_montaje_critico("/home"), "/home debe ser critico");
    verificar(rufus::GestorDispositivos::es_punto_montaje_critico("/home/pablo"), "/home/pablo debe ser critico");
    verificar(rufus::GestorDispositivos::es_punto_montaje_critico("/usr"), "/usr debe ser critico");
    verificar(rufus::GestorDispositivos::es_punto_montaje_critico("/var/lib"), "/var/lib debe ser critico");

    verificar(!rufus::GestorDispositivos::es_punto_montaje_critico("/media/pablo/ALPINE"),
              "/media no debe ser critico");
    verificar(!rufus::GestorDispositivos::es_punto_montaje_critico("/mnt/usb"),
              "/mnt no debe ser critico");
    verificar(!rufus::GestorDispositivos::es_punto_montaje_critico("/bootbackup"),
              "/bootbackup no debe coincidir con /boot");
    verificar(!rufus::GestorDispositivos::es_punto_montaje_critico("/homeless"),
              "/homeless no debe coincidir con /home");
}

void probar_analisis_mountinfo() {
    const std::string muestra =
        "22 1 0:20 / /sys rw,nosuid,nodev,noexec,relatime shared:2 - sysfs sysfs rw\n"
        "28 1 8:2 / / rw,relatime shared:1 - ext4 /dev/sda2 rw\n"
        "55 28 8:1 / /boot/efi rw,relatime shared:30 - vfat /dev/sda1 rw\n"
        "99 28 8:17 / /media/pablo/MI\\040USB rw,nosuid,nodev - vfat /dev/sdb1 rw\n";

    std::vector<rufus::EntradaMontaje> entradas;
    verificar(rufus::GestorDispositivos::analizar_mountinfo(muestra, entradas),
              "mountinfo valido debe analizarse");
    verificar(entradas.size() == 3, "Pseudo-fs (major=0) debe omitirse dejando 3 entradas");
    if (entradas.size() == 3) {
        verificar(entradas[0].numero_mayor == 8 && entradas[0].numero_menor == 2 &&
                      entradas[0].punto_montaje == "/",
                  "Entrada 0 incorrecta");
        verificar(entradas[1].punto_montaje == "/boot/efi", "Entrada 1 incorrecta");
        verificar(entradas[2].punto_montaje == "/media/pablo/MI USB",
                  "Entrada 2 con espacio octal incorrecta");
    }

    verificar(!rufus::GestorDispositivos::analizar_mountinfo("linea_invalida\n", entradas),
              "mountinfo malformado debe fallar de forma conservadora");
}

void probar_analisis_swaps() {
    const std::string muestra =
        "Filename\t\t\t\tType\t\tSize\t\tUsed\t\tPriority\n"
        "/dev/sda3                               partition\t8388604\t\t0\t\t-2\n"
        "/swap\\040file                           file\t\t2097148\t\t0\t\t-3\n";

    std::vector<std::string> swaps;
    verificar(rufus::GestorDispositivos::analizar_swaps(muestra, swaps),
              "/proc/swaps valido debe analizarse");
    verificar(swaps.size() == 2 && swaps[0] == "/dev/sda3" && swaps[1] == "/swap file",
              "Entradas de swap incorrectas");

    const std::string solo_cabecera = "Filename\tType\tSize\tUsed\tPriority\n";
    verificar(rufus::GestorDispositivos::analizar_swaps(solo_cabecera, swaps) && swaps.empty(),
              "/proc/swaps sin entradas debe retornar vacio");
    verificar(!rufus::GestorDispositivos::analizar_swaps("", swaps),
              "/proc/swaps vacio debe fallar");
}

void probar_clasificacion_dispositivos() {
    auto usb = crear_usb_valido();
    rufus::GestorDispositivos::clasificar_dispositivo(usb);
    verificar(usb.es_usb_seleccionable(), "USB extraible limpia debe ser seleccionable");

    auto usb_montada = crear_usb_valido();
    usb_montada.montado = true;
    usb_montada.puntos_montaje = {"/media/pablo/ALPINE"};
    usb_montada.disco_sistema = false;
    rufus::GestorDispositivos::clasificar_dispositivo(usb_montada);
    verificar(usb_montada.es_usb_seleccionable(),
              "USB extraible con montaje de usuario debe ser seleccionable para umount2");

    auto disco_sis = crear_usb_valido();
    disco_sis.disco_sistema = true;
    rufus::GestorDispositivos::clasificar_dispositivo(disco_sis);
    verificar(!disco_sis.es_usb_seleccionable(), "Disco del sistema debe rechazarse");

    auto disco_swap = crear_usb_valido();
    disco_swap.tiene_swap = true;
    rufus::GestorDispositivos::clasificar_dispositivo(disco_swap);
    verificar(!disco_swap.es_usb_seleccionable(), "Disco con swap activa debe rechazarse");

    auto interno = crear_usb_valido();
    interno.extraible = false;
    rufus::GestorDispositivos::clasificar_dispositivo(interno);
    verificar(!interno.es_usb_seleccionable(), "Disco interno no extraible debe rechazarse");

    auto virtual_loop = crear_usb_valido();
    virtual_loop.nombre = "loop0";
    virtual_loop.ruta_dispositivo = "/dev/loop0";
    rufus::GestorDispositivos::clasificar_dispositivo(virtual_loop);
    verificar(!virtual_loop.es_usb_seleccionable(), "Dispositivo virtual loop debe rechazarse");
}

void probar_identidad_fisica_y_rutas() {
    const auto a = crear_usb_valido();
    auto b = crear_usb_valido();
    verificar(rufus::GestorDispositivos::misma_identidad_fisica(a, b),
              "Identidades iguales deben coincidir");

    b.serie = "OTRA_SERIE";
    verificar(!rufus::GestorDispositivos::misma_identidad_fisica(a, b),
              "Serie distinta debe fallar");

    std::string nombre;
    std::string err;
    verificar(!rufus::GestorDispositivos::validar_ruta_disco_completo("/tmp/falso.img", nombre, err),
              "Ruta fuera de /dev debe rechazarse");
    verificar(!rufus::GestorDispositivos::validar_ruta_disco_completo("/dev/disk/by-id/x", nombre, err),
              "Subruta dentro de /dev debe rechazarse");
}

void probar_enumeracion_real_solo_lectura() {
    std::string err;
    const auto seleccionables =
        rufus::GestorDispositivos::listar_dispositivos(/*solo_seleccionables=*/true, &err);
    verificar(err.empty(), "listar_dispositivos fallo: " + err);
    for (const auto& d : seleccionables) {
        verificar(!d.disco_sistema && !d.tiene_swap && d.extraible && d.identidad_verificada,
                  "Dispositivo seleccionable incumple invariantes: " + d.ruta_dispositivo);
    }
}

} // namespace

int main() {
    probar_decodificacion_octal();
    probar_puntos_montaje_criticos();
    probar_analisis_mountinfo();
    probar_analisis_swaps();
    probar_clasificacion_dispositivos();
    probar_identidad_fisica_y_rutas();
    probar_enumeracion_real_solo_lectura();

    if (g_fallos > 0) {
        std::cerr << "prueba_gestor_dispositivos: " << g_fallos << " fallo(s).\n";
        return EXIT_FAILURE;
    }
    std::cout << "prueba_gestor_dispositivos: todas las pruebas pasaron correctamente.\n";
    return EXIT_SUCCESS;
}
