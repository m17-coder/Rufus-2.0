#include "rufus/core/descriptor_unico.hpp"
#include "rufus/core/extractor_iso.hpp"
#include "rufus/core/formateador.hpp"
#include "rufus/core/particionador.hpp"

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

int g_fallos = 0;

void verificar(bool cond, const std::string& msg) {
    if (!cond) {
        std::cerr << "[FALLO] " << msg << "\n";
        ++g_fallos;
    }
}

void probar_ocho_esquemas_particion(const std::string& dir_tmp) {
    const uint64_t bytes_disco = 1024ULL * rufus::kMiB;
    const uint64_t bytes_esp = 128ULL * rufus::kMiB;
    const std::string ruta_disco = dir_tmp + "/disco_part.img";

    const rufus::EsquemaParticion esquemas[2] = {rufus::EsquemaParticion::Mbr, rufus::EsquemaParticion::Gpt};
    const rufus::DestinoArranque arranques[2] = {rufus::DestinoArranque::Bios, rufus::DestinoArranque::Uefi};
    const rufus::TipoSistemaArchivos sistemas[2] = {
        rufus::TipoSistemaArchivos::Fat32, rufus::TipoSistemaArchivos::Ntfs};

    std::atomic<bool> cancelar{false};

    for (auto esq : esquemas) {
        for (auto arr : arranques) {
            for (auto fs : sistemas) {
                rufus::ConfiguracionFormato cfg;
                cfg.modo = rufus::ModoEscritura::Iso;
                cfg.esquema_particion = esq;
                cfg.destino_arranque = arr;
                cfg.sistema_archivos = fs;

                rufus::PlanParticion plan;
                std::string err;
                const std::string etiq = std::string(rufus::a_texto(esq)) + "/" +
                                         rufus::a_texto(arr) + "/" + rufus::a_texto(fs);

                verificar(rufus::Particionador::construir_plan(bytes_disco, cfg, bytes_esp, plan, err),
                          "construir_plan fallo en " + etiq + ": " + err);

                rufus::DescriptorUnico fd(::open(ruta_disco.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0600));
                verificar(fd.es_valido() && ::ftruncate(fd.obtener(), static_cast<off_t>(bytes_disco)) == 0,
                          "crear disco virtual " + etiq);

                verificar(rufus::Particionador::aplicar_plan(fd.obtener(), bytes_disco, plan, cancelar, err),
                          "aplicar_plan fallo en " + etiq + ": " + err);
                verificar(rufus::Particionador::verificar_plan(fd.obtener(), bytes_disco, plan, err),
                          "verificar_plan fallo en " + etiq + ": " + err);

                uint8_t malo = 0xFFU;
                const uint64_t off_corrupcion = (esq == rufus::EsquemaParticion::Mbr) ? 450ULL : 512ULL;
                verificar(::pwrite(fd.obtener(), &malo, 1, static_cast<off_t>(off_corrupcion)) == 1,
                          "corromper byte tabla");
                verificar(!rufus::Particionador::verificar_plan(fd.obtener(), bytes_disco, plan, err),
                          "verificar_plan debe detectar corrupcion en " + etiq);
            }
        }
    }

    ::unlink(ruta_disco.c_str());
}

void probar_formateador_fat32_propio(const std::string& dir_tmp) {
    const std::string ruta_part = dir_tmp + "/part_fat32.img";
    const uint64_t bytes_part = 128ULL * rufus::kMiB;

    {
        rufus::DescriptorUnico fd(::open(ruta_part.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0600));
        verificar(fd.es_valido() && ::ftruncate(fd.obtener(), static_cast<off_t>(bytes_part)) == 0,
                  "crear particion FAT32 128 MiB");
    }

    std::atomic<bool> cancelar{false};
    std::string err;
    verificar(rufus::Formateador::formatear_fat32(ruta_part, "mi_usb_2026", 0,
                                                  rufus::TipoFormato::Rapido, cancelar, err),
              "Formateo FAT32 rapido fallo: " + err);

    {
        rufus::DescriptorUnico fd(::open(ruta_part.c_str(), O_RDONLY));
        uint8_t bpb[512]{};
        verificar(::pread(fd.obtener(), bpb, sizeof(bpb), 0) == 512, "leer BPB");
        verificar(std::memcmp(bpb + 71, "MI_USB_2026", 11) == 0, "etiqueta FAT32 incorrecta");
        verificar(std::memcmp(bpb + 82, "FAT32   ", 8) == 0, "firma FAT32 incorrecta");
        verificar(bpb[510] == 0x55U && bpb[511] == 0xAAU, "firma 0x55AA ausente");
    }

    verificar(!rufus::Formateador::formatear_fat32(ruta_part, "MALCLUS", 32768U,
                                                   rufus::TipoFormato::Rapido, cancelar, err),
              "Cluster 32 KiB en 128 MiB debe rechazarse");

    std::atomic<bool> cancelar_comp{false};
    const bool ok_comp = rufus::Formateador::formatear_fat32(
        ruta_part, "COMPLETO", 0, rufus::TipoFormato::Completo, cancelar_comp, err,
        [&](const rufus::ActualizacionProgreso& a) {
            if (a.bytes_procesados >= 8ULL * rufus::kMiB) {
                cancelar_comp.store(true);
            }
        });
    verificar(!ok_comp, "Cancelacion durante formato completo debe abortar limpiamente");

    ::unlink(ruta_part.c_str());
}

void probar_extraccion_multi_extent(const std::string& dir_tmp) {
    const std::string ruta_iso = dir_tmp + "/multi_ext.iso";
    const std::string dir_sal = dir_tmp + "/extraido";
    std::filesystem::create_directories(dir_sal);

    constexpr uint64_t kBloque = 2048ULL;
    const size_t len1 = 6 * kBloque;
    const size_t len2 = 3 * kBloque + 333;
    std::vector<uint8_t> ext1(len1);
    std::vector<uint8_t> ext2(len2);
    for (size_t i = 0; i < ext1.size(); ++i) ext1[i] = static_cast<uint8_t>((i * 7U + 1U) & 0xFFU);
    for (size_t i = 0; i < ext2.size(); ++i) ext2[i] = static_cast<uint8_t>((i * 13U + 5U) & 0xFFU);

    {
        rufus::DescriptorUnico fd(::open(ruta_iso.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0600));
        verificar(::ftruncate(fd.obtener(), static_cast<off_t>(40ULL * kBloque)) == 0, "iso multi");
        verificar(::pwrite(fd.obtener(), ext1.data(), ext1.size(), static_cast<off_t>(10ULL * kBloque)) ==
                      static_cast<ssize_t>(ext1.size()),
                  "ext1");
        verificar(::pwrite(fd.obtener(), ext2.data(), ext2.size(), static_cast<off_t>(25ULL * kBloque)) ==
                      static_cast<ssize_t>(ext2.size()),
                  "ext2");
    }

    rufus::EntradaArchivoIso dir_ent;
    dir_ent.ruta = "carpeta";
    dir_ent.es_directorio = true;

    rufus::EntradaArchivoIso arch_ent;
    arch_ent.ruta = "carpeta/unido_multi_extent.bin";
    arch_ent.es_directorio = false;
    arch_ent.tamano_total = ext1.size() + ext2.size();
    arch_ent.extensiones = {{10ULL, ext1.size()}, {25ULL, ext2.size()}};

    std::atomic<bool> cancelar{false};
    std::string err;
    verificar(rufus::ExtractorIso::extraer_todo(ruta_iso, {dir_ent, arch_ent}, dir_sal, cancelar, err),
              "ExtractorIso multi-extent fallo: " + err);

    std::ifstream in(dir_sal + "/carpeta/unido_multi_extent.bin", std::ios::binary);
    std::vector<uint8_t> actual((std::istreambuf_iterator<char>(in)),
                                std::istreambuf_iterator<char>());
    std::vector<uint8_t> esperado;
    esperado.insert(esperado.end(), ext1.begin(), ext1.end());
    esperado.insert(esperado.end(), ext2.begin(), ext2.end());
    verificar(actual == esperado, "Bytes extraidos deben coincidir exactamente con ambos extents");

    std::error_code ec;
    std::filesystem::remove_all(dir_sal, ec);
    ::unlink(ruta_iso.c_str());
}

} // namespace

int main() {
    char plantilla[] = "/tmp/rufus-part-fat-XXXXXX";
    if (::mkdtemp(plantilla) == nullptr) {
        std::cerr << "No se pudo crear directorio temporal.\n";
        return EXIT_FAILURE;
    }
    const std::string dir_tmp(plantilla);

    probar_ocho_esquemas_particion(dir_tmp);
    probar_formateador_fat32_propio(dir_tmp);
    probar_extraccion_multi_extent(dir_tmp);

    ::rmdir(dir_tmp.c_str());

    if (g_fallos > 0) {
        std::cerr << "prueba_particion_fat32: " << g_fallos << " fallo(s).\n";
        return EXIT_FAILURE;
    }
    std::cout << "prueba_particion_fat32: todas las pruebas (MBR/GPT, FAT32 propio, multi-extent) pasaron.\n";
    return EXIT_SUCCESS;
}
