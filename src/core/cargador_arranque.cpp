#include "rufus/core/cargador_arranque.hpp"
#include "utilidades_sistema.hpp"

#include <cctype>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace rufus {

namespace {

namespace fs = std::filesystem;

std::string a_minusculas_ascii(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

// Busca una ruta sin distinguir mayusculas/minusculas (util en montajes FAT32/NTFS).
bool buscar_archivo_insensible(const fs::path& base,
                               const std::vector<std::string>& componentes,
                               fs::path& salida) {
    fs::path actual = base;
    for (const auto& objetivo : componentes) {
        const std::string obj_min = a_minusculas_ascii(objetivo);
        bool encontrado = false;
        std::error_code ec;
        if (!fs::exists(actual, ec) || !fs::is_directory(actual, ec)) {
            return false;
        }
        for (const auto& ent : fs::directory_iterator(actual, ec)) {
            if (a_minusculas_ascii(ent.path().filename().string()) == obj_min) {
                actual = ent.path();
                encontrado = true;
                break;
            }
        }
        if (!encontrado) {
            return false;
        }
    }
    salida = actual;
    return true;
}

bool asegurar_grub_cfg(const std::string& dir_montaje_arranque,
                       const InfoImagen& imagen,
                       std::string& error_salida,
                       const CallbackLog& al_registrar) {
    fs::path cfg_existente;
    if (buscar_archivo_insensible(dir_montaje_arranque, {"boot", "grub", "grub.cfg"}, cfg_existente)) {
        if (al_registrar) {
            al_registrar("Usando configuracion GRUB existente de la ISO: " + cfg_existente.string());
        }
        return true;
    }

    // Buscar automaticamente kernel vmlinuz* e initramfs*/initrd* en /boot.
    std::string nombre_kernel;
    std::string nombre_initrd;
    std::error_code ec;
    fs::path dir_boot = fs::path(dir_montaje_arranque) / "boot";
    if (fs::exists(dir_boot, ec) && fs::is_directory(dir_boot, ec)) {
        for (const auto& ent : fs::directory_iterator(dir_boot, ec)) {
            if (!ent.is_regular_file(ec)) continue;
            const std::string fn = ent.path().filename().string();
            const std::string fn_min = a_minusculas_ascii(fn);
            if (nombre_kernel.empty() && fn_min.rfind("vmlinuz", 0) == 0) {
                nombre_kernel = fn;
            } else if (nombre_initrd.empty() &&
                       (fn_min.rfind("initramfs", 0) == 0 || fn_min.rfind("initrd", 0) == 0)) {
                nombre_initrd = fn;
            }
        }
    }

    if (nombre_kernel.empty()) {
        return true;
    }

    fs::path dir_grub = dir_boot / "grub";
    fs::create_directories(dir_grub, ec);
    if (ec) {
        error_salida = "No se pudo crear directorio /boot/grub: " + ec.message();
        return false;
    }

    fs::path ruta_cfg = dir_grub / "grub.cfg";
    std::ofstream salida(ruta_cfg);
    if (!salida.is_open()) {
        error_salida = "No se pudo escribir " + ruta_cfg.string();
        return false;
    }

    const std::string args_kernel = imagen.es_diseno_alpine
                                        ? "modules=loop,squashfs,sd-mod,usb-storage quiet"
                                        : "quiet";
    salida << "set timeout=3\n"
           << "set default=0\n\n"
           << "menuentry \"Arrancar " << imagen.nombre_archivo << "\" {\n"
           << "    search --no-floppy --file --set=root /boot/" << nombre_kernel << "\n"
           << "    linux /boot/" << nombre_kernel << " " << args_kernel << "\n";
    if (!nombre_initrd.empty()) {
        salida << "    initrd /boot/" << nombre_initrd << "\n";
    }
    salida << "}\n";
    salida.close();

    if (!salida) {
        error_salida = "Error al guardar " + ruta_cfg.string();
        return false;
    }
    if (al_registrar) {
        al_registrar("Generado /boot/grub/grub.cfg para kernel /boot/" + nombre_kernel);
    }
    return true;
}

bool instalar_binario_grub_efi(const std::string& dir_montaje_esp,
                               const std::atomic<bool>& bandera_cancelar,
                               std::string& error_salida,
                               const CallbackLog& al_registrar) {
    std::error_code ec;
    fs::path dir_efi_boot = fs::path(dir_montaje_esp) / "EFI" / "BOOT";
    fs::create_directories(dir_efi_boot, ec);
    if (ec) {
        error_salida = "No se pudo crear EFI/BOOT en la particion ESP: " + ec.message();
        return false;
    }

    // Configuracion temprana embebida en BOOTX64.EFI para localizar grub.cfg en FAT32 o NTFS.
    char plantilla_early[] = "/tmp/rufus2-early-XXXXXX";
    int fd_early = ::mkstemp(plantilla_early);
    if (fd_early < 0) {
        error_salida = "No se pudo crear archivo temporal early.cfg para grub-mkimage.";
        return false;
    }
    const std::string ruta_early(plantilla_early);
    const std::string contenido_early =
        "search --no-floppy --file --set=root /boot/grub/grub.cfg\n"
        "set prefix=($root)/boot/grub\n"
        "configfile ($root)/boot/grub/grub.cfg\n";
    ssize_t esc = ::write(fd_early, contenido_early.data(), contenido_early.size());
    ::close(fd_early);
    if (esc != static_cast<ssize_t>(contenido_early.size())) {
        ::unlink(ruta_early.c_str());
        error_salida = "Error escribiendo early.cfg temporal.";
        return false;
    }

    fs::path salida_efi = dir_efi_boot / "BOOTX64.EFI";
    if (al_registrar) {
        al_registrar("Generando cargador UEFI con soporte FAT32/NTFS (grub-mkimage -> " +
                     salida_efi.string() + ")...");
    }

    std::vector<std::string> cmd = {
        "grub-mkimage",
        "-O", "x86_64-efi",
        "-d", "/usr/lib/grub/x86_64-efi",
        "-c", ruta_early,
        "-p", "/boot/grub",
        "-o", salida_efi.string(),
        "part_gpt", "part_msdos", "fat", "ntfs", "iso9660",
        "search", "search_fs_file", "search_label", "search_fs_uuid",
        "normal", "configfile", "linux", "initrd", "echo", "test",
        "all_video", "gfxterm", "chain", "boot",
    };

    int rc = -1;
    std::string capturada;
    const bool ok = detalle::ejecutar_subproceso_cancelable(
        cmd, bandera_cancelar, rc, capturada, error_salida, al_registrar);
    ::unlink(ruta_early.c_str());
    return ok;
}

bool instalar_grub_bios(const std::string& ruta_disco,
                        const std::string& dir_montaje_arranque,
                        const std::atomic<bool>& bandera_cancelar,
                        std::string& error_salida,
                        const CallbackLog& al_registrar) {
    if (al_registrar) {
        al_registrar("Instalando cargador GRUB2 BIOS (i386-pc) en " + ruta_disco +
                     " con directorio de arranque " + dir_montaje_arranque + "/boot...");
    }

    std::vector<std::string> cmd = {
        "grub-install",
        "--target=i386-pc",
        "--directory=/usr/lib/grub/i386-pc",
        "--boot-directory=" + dir_montaje_arranque + "/boot",
        "--modules=part_gpt part_msdos fat ntfs search search_fs_file normal configfile linux initrd",
        "--recheck",
        "--force",
        ruta_disco,
    };

    int rc = -1;
    std::string capturada;
    return detalle::ejecutar_subproceso_cancelable(
        cmd, bandera_cancelar, rc, capturada, error_salida, al_registrar);
}

} // namespace

bool CargadorArranque::instalar(const std::string& ruta_disco,
                                const std::string& dir_montaje_arranque,
                                const std::string& dir_montaje_datos,
                                const InfoImagen& imagen,
                                const ConfiguracionFormato& config,
                                const std::atomic<bool>& bandera_cancelar,
                                std::string& error_salida,
                                const CallbackLog& al_registrar) {
    if (bandera_cancelar.load(std::memory_order_relaxed)) {
        error_salida = "Operacion cancelada antes de configurar el arranque.";
        return false;
    }

    if (!asegurar_grub_cfg(dir_montaje_arranque, imagen, error_salida, al_registrar)) {
        return false;
    }
    if (dir_montaje_datos != dir_montaje_arranque) {
        std::string ignorado;
        (void)asegurar_grub_cfg(dir_montaje_datos, imagen, ignorado, nullptr);
    }

    if (config.destino_arranque == DestinoArranque::Uefi) {
        // En UEFI + NTFS instalamos GRUB2 EFI con soporte FAT32+NTFS integrado.
        // En UEFI + FAT32 conservamos EFI/BOOT/BOOTX64.EFI nativo de la ISO si existe.
        fs::path efi_nativo;
        const bool tiene_efi_nativo =
            buscar_archivo_insensible(dir_montaje_arranque, {"EFI", "BOOT", "BOOTX64.EFI"}, efi_nativo);

        if (config.sistema_archivos == TipoSistemaArchivos::Ntfs || !tiene_efi_nativo) {
            if (!instalar_binario_grub_efi(dir_montaje_arranque, bandera_cancelar,
                                           error_salida, al_registrar)) {
                return false;
            }
        } else if (al_registrar) {
            al_registrar("Cargador UEFI nativo de la ISO verificado en: " + efi_nativo.string());
        }
        return true;
    }

    // BIOS (soporta MBR y GPT mediante particion BIOS Boot EF02, sobre FAT32 o NTFS).
    return instalar_grub_bios(ruta_disco, dir_montaje_arranque, bandera_cancelar,
                              error_salida, al_registrar);
}

} // namespace rufus
