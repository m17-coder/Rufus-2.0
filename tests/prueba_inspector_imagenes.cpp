#include "rufus/core/descriptor_unico.hpp"
#include "rufus/core/inspector_imagenes.hpp"
#include "rufus/core/validador.hpp"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

constexpr uint64_t kBloque = 2048ULL;
int g_fallos = 0;

void verificar(bool cond, const std::string& msg) {
    if (!cond) {
        std::cerr << "[FALLO] " << msg << "\n";
        ++g_fallos;
    }
}

void escribir_u16_le(uint8_t* p, size_t off, uint16_t v) {
    p[off] = static_cast<uint8_t>(v & 0xFFU);
    p[off + 1] = static_cast<uint8_t>((v >> 8U) & 0xFFU);
}

void escribir_u32_le(uint8_t* p, size_t off, uint32_t v) {
    p[off] = static_cast<uint8_t>(v & 0xFFU);
    p[off + 1] = static_cast<uint8_t>((v >> 8U) & 0xFFU);
    p[off + 2] = static_cast<uint8_t>((v >> 16U) & 0xFFU);
    p[off + 3] = static_cast<uint8_t>((v >> 24U) & 0xFFU);
}

void escribir_u32_ambos(uint8_t* p, size_t off, uint32_t v) {
    escribir_u32_le(p, off, v);
    p[off + 4] = static_cast<uint8_t>((v >> 24U) & 0xFFU);
    p[off + 5] = static_cast<uint8_t>((v >> 16U) & 0xFFU);
    p[off + 6] = static_cast<uint8_t>((v >> 8U) & 0xFFU);
    p[off + 7] = static_cast<uint8_t>(v & 0xFFU);
}

void escribir_u16_ambos(uint8_t* p, size_t off, uint16_t v) {
    escribir_u16_le(p, off, v);
    p[off + 2] = static_cast<uint8_t>((v >> 8U) & 0xFFU);
    p[off + 3] = static_cast<uint8_t>(v & 0xFFU);
}

void escribir_u64_le(uint8_t* p, size_t off, uint64_t v) {
    escribir_u32_le(p, off, static_cast<uint32_t>(v & 0xFFFFFFFFULL));
    escribir_u32_le(p, off + 4, static_cast<uint32_t>(v >> 32U));
}

bool pwrite_todo(int fd, const void* datos, size_t len, uint64_t off) {
    const auto* ptr = static_cast<const uint8_t*>(datos);
    size_t hecho = 0;
    while (hecho < len) {
        ssize_t n = ::pwrite(fd, ptr + hecho, len - hecho, static_cast<off_t>(off + hecho));
        if (n <= 0) return false;
        hecho += static_cast<size_t>(n);
    }
    return true;
}

std::vector<uint8_t> crear_registro_dir(uint32_t lba,
                                        uint32_t longitud,
                                        uint8_t banderas,
                                        const std::string& nombre_iso,
                                        const std::vector<uint8_t>& su = {}) {
    const size_t nlen = nombre_iso.size();
    const size_t relleno = (nlen % 2U == 0U) ? 1U : 0U;
    size_t rec_len = 33U + nlen + relleno + su.size();
    if (rec_len % 2U != 0U) ++rec_len;
    std::vector<uint8_t> rec(rec_len, 0);
    rec[0] = static_cast<uint8_t>(rec_len);
    escribir_u32_ambos(rec.data(), 2, lba);
    escribir_u32_ambos(rec.data(), 10, longitud);
    rec[25] = banderas;
    escribir_u16_ambos(rec.data(), 28, 1);
    rec[32] = static_cast<uint8_t>(nlen);
    std::memcpy(rec.data() + 33, nombre_iso.data(), nlen);
    if (!su.empty()) {
        std::memcpy(rec.data() + 33 + nlen + relleno, su.data(), su.size());
    }
    return rec;
}

std::vector<uint8_t> crear_rr_nm(const std::string& nombre) {
    std::vector<uint8_t> su(5 + nombre.size(), 0);
    su[0] = 'N';
    su[1] = 'M';
    su[2] = static_cast<uint8_t>(su.size());
    su[3] = 1;
    su[4] = 0;
    std::memcpy(su.data() + 5, nombre.data(), nombre.size());
    return su;
}

std::vector<uint8_t> crear_susp_sp() {
    return {'S', 'P', 7, 1, 0xBE, 0xEF, 0};
}

void agregar_registro(std::vector<uint8_t>& sector, const std::vector<uint8_t>& rec) {
    size_t pos = 0;
    while (pos < sector.size() && sector[pos] != 0) {
        pos += sector[pos];
    }
    if (pos + rec.size() <= sector.size()) {
        std::memcpy(sector.data() + pos, rec.data(), rec.size());
    }
}

std::string a_utf16be(const std::string& ascii) {
    std::string salida;
    salida.reserve(ascii.size() * 2);
    for (char c : ascii) {
        salida.push_back('\0');
        salida.push_back(c);
    }
    return salida;
}

// Prueba 1: ISO 9660 Nivel 3 dispersa de 4.6 GiB con payload_grande.bin en 2 extents (~4.4 GiB),
// Rock Ridge NM, El Torito BIOS + UEFI, MBR hibrido y diseno Alpine.
void probar_iso_nivel3_multi_extent(const std::string& dir_tmp) {
    const std::string ruta = dir_tmp + "/alpine-trampa-4gb.iso";
    rufus::DescriptorUnico fd(::open(ruta.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0600));
    verificar(fd.es_valido(), "No se pudo crear ISO sintetica de 4.6 GiB");
    if (!fd.es_valido()) return;

    const uint32_t ext1_lba = 32;
    const uint32_t ext1_len = 4294965248U;
    const uint32_t ext2_lba = ext1_lba + (ext1_len / 2048U);
    const uint32_t ext2_len = 429498777U;
    const uint64_t tamano_esperado = static_cast<uint64_t>(ext1_len) + ext2_len;
    const uint64_t tamano_iso =
        static_cast<uint64_t>(ext2_lba) * kBloque + ext2_len + (64ULL * kBloque);

    verificar(::ftruncate(fd.obtener(), static_cast<off_t>(tamano_iso)) == 0,
              "ftruncate ISO dispersa 4.6 GiB");

    uint8_t mbr[512]{};
    mbr[446 + 4] = 0x17;
    escribir_u32_le(mbr, 446 + 12, 100000);
    mbr[510] = 0x55;
    mbr[511] = 0xAA;
    verificar(pwrite_todo(fd.obtener(), mbr, sizeof(mbr), 0), "escribir MBR hibrido");

    uint8_t pvd[kBloque]{};
    pvd[0] = 0x01;
    std::memcpy(pvd + 1, "CD001", 5);
    pvd[6] = 0x01;
    std::memset(pvd + 40, ' ', 32);
    std::memcpy(pvd + 40, "ALPINE_TRAMPA", 13);
    escribir_u16_ambos(pvd, 128, 2048);
    auto reg_raiz = crear_registro_dir(20, 2048, 0x02, std::string(1, '\0'));
    std::memcpy(pvd + 156, reg_raiz.data(), reg_raiz.size());
    verificar(pwrite_todo(fd.obtener(), pvd, sizeof(pvd), 16ULL * kBloque), "escribir PVD");

    uint8_t el_torito[kBloque]{};
    el_torito[0] = 0x00;
    std::memcpy(el_torito + 1, "CD001", 5);
    el_torito[6] = 0x01;
    std::memcpy(el_torito + 7, "EL TORITO SPECIFICATION", 23);
    escribir_u32_le(el_torito, 71, 18U);
    verificar(pwrite_todo(fd.obtener(), el_torito, sizeof(el_torito), 17ULL * kBloque),
              "escribir El Torito");

    uint8_t cat[kBloque]{};
    cat[0] = 0x01;
    cat[1] = 0x00;
    cat[30] = 0x55;
    cat[31] = 0xAA;
    uint16_t suma = 0;
    for (size_t i = 0; i < 32; i += 2) {
        if (i == 28) continue;
        suma = static_cast<uint16_t>(suma + static_cast<uint16_t>(cat[i] | (cat[i + 1] << 8U)));
    }
    escribir_u16_le(cat, 28, static_cast<uint16_t>(0U - suma));
    cat[32] = 0x88; // BIOS arrancable
    cat[64] = 0x91; // Seccion final UEFI
    cat[65] = 0xEF;
    escribir_u16_le(cat, 66, 1);
    cat[96] = 0x88; // UEFI arrancable
    verificar(pwrite_todo(fd.obtener(), cat, sizeof(cat), 18ULL * kBloque), "escribir catalogo");

    uint8_t term[kBloque]{};
    term[0] = 0xFF;
    std::memcpy(term + 1, "CD001", 5);
    term[6] = 0x01;
    verificar(pwrite_todo(fd.obtener(), term, sizeof(term), 19ULL * kBloque), "escribir terminador");

    std::vector<uint8_t> sec_raiz(kBloque, 0);
    agregar_registro(sec_raiz, crear_registro_dir(20, 2048, 0x02, std::string(1, '\0'), crear_susp_sp()));
    agregar_registro(sec_raiz, crear_registro_dir(20, 2048, 0x02, std::string(1, '\1')));
    agregar_registro(sec_raiz,
                     crear_registro_dir(ext1_lba, ext1_len, 0x80, "PAYLOAD_.BIN;1",
                                        crear_rr_nm("payload_grande.bin")));
    agregar_registro(sec_raiz,
                     crear_registro_dir(ext2_lba, ext2_len, 0x00, "PAYLOAD_.BIN;1",
                                        crear_rr_nm("payload_grande.bin")));
    agregar_registro(sec_raiz,
                     crear_registro_dir(26, 4096, 0x00, "DEMO.TGZ;1",
                                        crear_rr_nm("demo.apkovl.tar.gz")));
    agregar_registro(sec_raiz, crear_registro_dir(21, 2048, 0x02, "BOOT", crear_rr_nm("boot")));
    agregar_registro(sec_raiz, crear_registro_dir(22, 2048, 0x02, "APKS", crear_rr_nm("apks")));
    agregar_registro(sec_raiz, crear_registro_dir(23, 2048, 0x02, "EFI", crear_rr_nm("efi")));
    verificar(pwrite_todo(fd.obtener(), sec_raiz.data(), sec_raiz.size(), 20ULL * kBloque), "raiz");

    std::vector<uint8_t> sec_boot(kBloque, 0);
    agregar_registro(sec_boot, crear_registro_dir(21, 2048, 0x02, std::string(1, '\0')));
    agregar_registro(sec_boot, crear_registro_dir(27, 8192, 0x00, "MODLOOP.;1", crear_rr_nm("modloop-lts")));
    verificar(pwrite_todo(fd.obtener(), sec_boot.data(), sec_boot.size(), 21ULL * kBloque), "boot");

    std::vector<uint8_t> sec_apks(kBloque, 0);
    agregar_registro(sec_apks, crear_registro_dir(22, 2048, 0x02, std::string(1, '\0')));
    verificar(pwrite_todo(fd.obtener(), sec_apks.data(), sec_apks.size(), 22ULL * kBloque), "apks");

    std::vector<uint8_t> sec_efi(kBloque, 0);
    agregar_registro(sec_efi, crear_registro_dir(23, 2048, 0x02, std::string(1, '\0')));
    agregar_registro(sec_efi, crear_registro_dir(24, 2048, 0x02, "BOOT", crear_rr_nm("boot")));
    verificar(pwrite_todo(fd.obtener(), sec_efi.data(), sec_efi.size(), 23ULL * kBloque), "efi");

    std::vector<uint8_t> sec_efi_boot(kBloque, 0);
    agregar_registro(sec_efi_boot, crear_registro_dir(24, 2048, 0x02, std::string(1, '\0')));
    agregar_registro(sec_efi_boot,
                     crear_registro_dir(29, 2048, 0x00, "BOOTX64.EFI;1", crear_rr_nm("bootx64.efi")));
    verificar(pwrite_todo(fd.obtener(), sec_efi_boot.data(), sec_efi_boot.size(), 24ULL * kBloque),
              "efi/boot");

    fd.reiniciar();

    std::vector<rufus::EntradaArchivoIso> entradas;
    const auto info = rufus::InspectorImagenes::inspeccionar(ruta, &entradas);

    verificar(info.es_valida(), "ISO sintetica Nivel 3 debe ser valida: " + info.mensaje_error);
    verificar(info.tipo == rufus::TipoImagen::Iso9660, "Tipo debe ser Iso9660");
    verificar(info.soporta_bios && info.soporta_uefi && info.es_hibrida && info.es_diseno_alpine,
              "Indicadores BIOS/UEFI/Hibrida/Alpine incompletos");
    verificar(info.ruta_archivo_mayor == "payload_grande.bin", "Archivo mayor incorrecto");
    verificar(info.tamano_archivo_mayor == tamano_esperado,
              "Tamano de payload_grande.bin debe sumar ambos extents");
    verificar(info.tiene_archivo_mayor_4gib, "Debe marcar archivo > 4 GiB");

    rufus::DispositivoUsb usb;
    usb.nombre = "sdb";
    usb.ruta_dispositivo = "/dev/sdb";
    usb.tamano_bytes = 16ULL * rufus::kGiB;
    usb.identidad_verificada = true;
    usb.capacidad_conocida = true;
    usb.extraible_conocido = true;
    usb.extraible = true;

    rufus::ConfiguracionFormato cfg;
    cfg.modo = rufus::ModoEscritura::Iso;
    cfg.sistema_archivos = rufus::TipoSistemaArchivos::Fat32;
    const auto v_fat = rufus::ValidadorConfiguracion::validar(usb, info, cfg, true);
    verificar(!v_fat.es_valido && !v_fat.fat32_permitido, "FAT32 debe bloquearse > 4 GiB");

    cfg.sistema_archivos = rufus::TipoSistemaArchivos::Ntfs;
    const auto v_ntfs = rufus::ValidadorConfiguracion::validar(usb, info, cfg, true);
    verificar(v_ntfs.es_valido, "NTFS debe permitirse > 4 GiB: " + v_ntfs.motivo_bloqueo);

    ::unlink(ruta.c_str());
}

// Prueba 2: ISO solo Joliet (UTF-16BE) y prueba 3: imagen .img GPT + casos de error.
void probar_joliet_raw_y_errores(const std::string& dir_tmp) {
    const std::string ruta_j = dir_tmp + "/joliet.iso";
    {
        rufus::DescriptorUnico fd(::open(ruta_j.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0600));
        verificar(::ftruncate(fd.obtener(), static_cast<off_t>(32ULL * kBloque)) == 0, "joliet");
        uint8_t pvd[kBloque]{};
        pvd[0] = 0x01;
        std::memcpy(pvd + 1, "CD001", 5);
        pvd[6] = 0x01;
        escribir_u16_ambos(pvd, 128, 2048);
        auto r = crear_registro_dir(20, 2048, 0x02, std::string(1, '\0'));
        std::memcpy(pvd + 156, r.data(), r.size());
        verificar(pwrite_todo(fd.obtener(), pvd, sizeof(pvd), 16ULL * kBloque), "pvd");

        uint8_t svd[kBloque]{};
        svd[0] = 0x02;
        std::memcpy(svd + 1, "CD001", 5);
        svd[6] = 0x01;
        svd[88] = '%';
        svd[89] = '/';
        svd[90] = 'E';
        escribir_u16_ambos(svd, 128, 2048);
        auto jr = crear_registro_dir(21, 2048, 0x02, std::string(1, '\0'));
        std::memcpy(svd + 156, jr.data(), jr.size());
        verificar(pwrite_todo(fd.obtener(), svd, sizeof(svd), 17ULL * kBloque), "svd");

        std::vector<uint8_t> sec_j(kBloque, 0);
        agregar_registro(sec_j, crear_registro_dir(21, 2048, 0x02, std::string(1, '\0')));
        agregar_registro(sec_j, crear_registro_dir(25, 4096, 0x00, a_utf16be("ArchivoLargo.bin;1")));
        verificar(pwrite_todo(fd.obtener(), sec_j.data(), sec_j.size(), 21ULL * kBloque), "jroot");
    }
    const auto info_j = rufus::InspectorImagenes::inspeccionar(ruta_j);
    verificar(info_j.es_valida() && info_j.ruta_archivo_mayor == "ArchivoLargo.bin",
              "Decodificacion Joliet UTF-16BE fallo");
    ::unlink(ruta_j.c_str());

    const std::string ruta_img = dir_tmp + "/disco.img";
    {
        rufus::DescriptorUnico fd(::open(ruta_img.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0600));
        verificar(::ftruncate(fd.obtener(), static_cast<off_t>(64ULL * 512ULL)) == 0, "img");
        uint8_t gpt[512]{};
        std::memcpy(gpt, "EFI PART", 8);
        escribir_u64_le(gpt, 72, 2);
        escribir_u32_le(gpt, 80, 4);
        escribir_u32_le(gpt, 84, 128);
        verificar(pwrite_todo(fd.obtener(), gpt, sizeof(gpt), 512), "gpt");
    }
    const auto info_img = rufus::InspectorImagenes::inspeccionar(ruta_img);
    verificar(info_img.es_valida() && info_img.tipo == rufus::TipoImagen::DiscoBruto,
              "Imagen .img debe detectarse como DiscoBruto");
    ::unlink(ruta_img.c_str());

    const auto inexistente = rufus::InspectorImagenes::inspeccionar(dir_tmp + "/no_existe.iso");
    verificar(!inexistente.es_valida(), "Archivo inexistente debe fallar");
}

} // namespace

int main() {
    char plantilla[] = "/tmp/rufus-iso-test-XXXXXX";
    if (::mkdtemp(plantilla) == nullptr) {
        std::cerr << "No se pudo crear directorio temporal.\n";
        return EXIT_FAILURE;
    }
    const std::string dir_tmp(plantilla);

    probar_iso_nivel3_multi_extent(dir_tmp);
    probar_joliet_raw_y_errores(dir_tmp);

    ::rmdir(dir_tmp.c_str());

    if (g_fallos > 0) {
        std::cerr << "prueba_inspector_imagenes: " << g_fallos << " fallo(s).\n";
        return EXIT_FAILURE;
    }
    std::cout << "prueba_inspector_imagenes: todas las pruebas (incl. ISO 9660 Nivel 3 > 4 GiB) pasaron.\n";
    return EXIT_SUCCESS;
}
