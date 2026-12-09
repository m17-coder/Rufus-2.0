#include "rufus/core/escritor_bruto.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <signal.h>
#include <string>
#include <sys/resource.h>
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

bool pwrite_todo(int fd, const void* datos, size_t len, uint64_t off) {
    const auto* p = static_cast<const uint8_t*>(datos);
    size_t hecho = 0;
    while (hecho < len) {
        ssize_t n = ::pwrite(fd, p + hecho, len - hecho, static_cast<off_t>(off + hecho));
        if (n <= 0) return false;
        hecho += static_cast<size_t>(n);
    }
    return true;
}

void probar_escritura_y_corrupcion_multibloque() {
    constexpr size_t kTamImg = 9U * 1024U * 1024U + 512U;
    constexpr size_t kTamDest = 12U * 1024U * 1024U;

    FILE* img = std::tmpfile();
    FILE* dst = std::tmpfile();
    verificar(img != nullptr && dst != nullptr, "creacion de temporales");
    if (!img || !dst) {
        if (img) std::fclose(img);
        if (dst) std::fclose(dst);
        return;
    }

    std::vector<uint8_t> datos(kTamImg);
    for (size_t i = 0; i < datos.size(); ++i) {
        datos[i] = static_cast<uint8_t>((i * 29U + 13U) & 0xFFU);
    }
    verificar(pwrite_todo(fileno(img), datos.data(), datos.size(), 0), "llenar imagen");
    verificar(::ftruncate(fileno(dst), static_cast<off_t>(kTamDest)) == 0, "dimensionar destino");

    std::atomic<bool> cancelar{false};
    std::string err;
    bool vio_sync = false;

    verificar(rufus::EscritorBruto::escribir_imagen(
                  fileno(img), fileno(dst), kTamImg, cancelar, err,
                  [&](const rufus::ActualizacionProgreso& a) {
                      if (a.etapa == rufus::EtapaOperacion::Sincronizando &&
                          a.estado == rufus::EstadoEtapa::Completada) {
                          vio_sync = true;
                      }
                  }),
              "Escritura multibloque fallo: " + err);
    verificar(vio_sync, "Debe reportar sincronizacion completada");

    verificar(rufus::EscritorBruto::verificar_imagen(fileno(img), fileno(dst), kTamImg, cancelar, err),
              "Verificacion multibloque fallo: " + err);

    const size_t offsets[3] = {19U, 4U * 1024U * 1024U + 777U, kTamImg - 1U};
    for (size_t off : offsets) {
        uint8_t malo = static_cast<uint8_t>(datos[off] ^ 0xA5U);
        verificar(pwrite_todo(fileno(dst), &malo, 1, off), "corromper byte");
        err.clear();
        verificar(!rufus::EscritorBruto::verificar_imagen(fileno(img), fileno(dst), kTamImg, cancelar, err),
                  "Debe detectar corrupcion en offset " + std::to_string(off));
        verificar(err.find(std::to_string(off)) != std::string::npos,
                  "Error debe indicar offset exacto: " + err);
        verificar(pwrite_todo(fileno(dst), &datos[off], 1, off), "restaurar byte");
        verificar(rufus::EscritorBruto::verificar_imagen(fileno(img), fileno(dst), kTamImg, cancelar, err),
                  "Debe pasar al restaurar byte");
    }

    std::fclose(dst);
    std::fclose(img);
}

void probar_cancelacion_y_limites() {
    constexpr size_t kTam = 12U * 1024U * 1024U;
    FILE* img = std::tmpfile();
    FILE* dst = std::tmpfile();
    verificar(::ftruncate(fileno(img), static_cast<off_t>(kTam)) == 0, "img");
    verificar(::ftruncate(fileno(dst), static_cast<off_t>(kTam)) == 0, "dst");

    std::atomic<bool> cancelar{false};
    std::string err;
    uint64_t ultimo = 0;
    const bool ok = rufus::EscritorBruto::escribir_imagen(
        fileno(img), fileno(dst), kTam, cancelar, err,
        [&](const rufus::ActualizacionProgreso& a) {
            ultimo = a.bytes_procesados;
            if (a.bytes_procesados >= 4ULL * rufus::kMiB) {
                cancelar.store(true);
            }
        });
    verificar(!ok && ultimo < kTam, "Cancelacion controlada debe detener la escritura");

    // Rechazo de aliasing origen == destino y tamano 0
    cancelar.store(false);
    verificar(!rufus::EscritorBruto::escribir_imagen(fileno(img), fileno(img), kTam, cancelar, err),
              "Debe rechazar origen == destino");
    verificar(!rufus::EscritorBruto::escribir_imagen(fileno(img), fileno(dst), 0, cancelar, err),
              "Debe rechazar tamano 0");

    std::fclose(dst);
    std::fclose(img);
}

} // namespace

int main() {
    probar_escritura_y_corrupcion_multibloque();
    probar_cancelacion_y_limites();

    if (g_fallos > 0) {
        std::cerr << "prueba_escritor_bruto: " << g_fallos << " fallo(s).\n";
        return EXIT_FAILURE;
    }
    std::cout << "prueba_escritor_bruto: todas las pruebas pasaron correctamente.\n";
    return EXIT_SUCCESS;
}
