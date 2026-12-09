#pragma once

#include "rufus/core/tipos.hpp"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <string>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace rufus::detalle {

// Ejecuta un subproceso del sistema (sin invocar /bin/sh) capturando su salida
// y enviando SIGTERM/SIGKILL si el usuario solicita cancelar.
inline bool ejecutar_subproceso_cancelable(const std::vector<std::string>& argumentos,
                                           const std::atomic<bool>& bandera_cancelar,
                                           int& codigo_salida,
                                           std::string& salida_capturada,
                                           std::string& error_salida,
                                           const CallbackLog& al_registrar = nullptr) {
    codigo_salida = -1;
    salida_capturada.clear();
    if (argumentos.empty()) {
        error_salida = "Lista de argumentos vacia para subproceso.";
        return false;
    }

    int tuberia[2];
    if (::pipe2(tuberia, O_CLOEXEC) != 0) {
        error_salida = std::string("pipe2() fallo: ") + std::strerror(errno);
        return false;
    }

    pid_t pid = ::fork();
    if (pid < 0) {
        int err = errno;
        ::close(tuberia[0]);
        ::close(tuberia[1]);
        error_salida = std::string("fork() fallo: ") + std::strerror(err);
        return false;
    }

    if (pid == 0) {
        // Proceso hijo: redirige stdout y stderr a la tuberia y stdin a /dev/null.
        ::close(tuberia[0]);
        ::dup2(tuberia[1], STDOUT_FILENO);
        ::dup2(tuberia[1], STDERR_FILENO);
        ::close(tuberia[1]);

        int devnull = ::open("/dev/null", O_RDONLY);
        if (devnull >= 0) {
            ::dup2(devnull, STDIN_FILENO);
            ::close(devnull);
        }

        std::vector<char*> argv;
        argv.reserve(argumentos.size() + 1);
        for (const auto& s : argumentos) {
            argv.push_back(const_cast<char*>(s.c_str()));
        }
        argv.push_back(nullptr);

        ::execvp(argv[0], argv.data());
        ::_exit(127);
    }

    // Proceso padre: lectura no bloqueante mientras supervisa cancelacion.
    ::close(tuberia[1]);
    int banderas = ::fcntl(tuberia[0], F_GETFL, 0);
    if (banderas >= 0) {
        (void)::fcntl(tuberia[0], F_SETFL, banderas | O_NONBLOCK);
    }

    bool sigterm_enviado = false;
    bool tuberia_abierta = true;
    std::string bufer_linea;

    auto vaciar_tuberia = [&]() {
        char buf[1024];
        for (;;) {
            ssize_t n = ::read(tuberia[0], buf, sizeof(buf));
            if (n > 0) {
                salida_capturada.append(buf, static_cast<size_t>(n));
                if (al_registrar) {
                    bufer_linea.append(buf, static_cast<size_t>(n));
                    size_t nl = 0;
                    while ((nl = bufer_linea.find('\n')) != std::string::npos) {
                        std::string linea = bufer_linea.substr(0, nl);
                        if (!linea.empty() && linea.back() == '\r') {
                            linea.pop_back();
                        }
                        if (!linea.empty()) {
                            al_registrar("  [" + argumentos[0] + "] " + linea);
                        }
                        bufer_linea.erase(0, nl + 1);
                    }
                }
            } else if (n == 0) {
                tuberia_abierta = false;
                break;
            } else {
                if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
                    break;
                }
                tuberia_abierta = false;
                break;
            }
        }
    };

    int estado = 0;
    auto instante_sigterm = std::chrono::steady_clock::now();
    for (;;) {
        if (tuberia_abierta) {
            struct pollfd pfd{};
            pfd.fd = tuberia[0];
            pfd.events = POLLIN;
            (void)::poll(&pfd, 1, 100);
            vaciar_tuberia();
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }

        if (bandera_cancelar.load(std::memory_order_relaxed)) {
            if (!sigterm_enviado) {
                ::kill(pid, SIGTERM);
                sigterm_enviado = true;
                instante_sigterm = std::chrono::steady_clock::now();
            } else if (std::chrono::steady_clock::now() - instante_sigterm >
                       std::chrono::seconds(2)) {
                ::kill(pid, SIGKILL);
            }
        }

        pid_t w = ::waitpid(pid, &estado, WNOHANG);
        if (w == pid) {
            if (tuberia_abierta) {
                vaciar_tuberia();
            }
            break;
        }
        if (w < 0 && errno != EINTR) {
            ::close(tuberia[0]);
            error_salida = std::string("waitpid() fallo: ") + std::strerror(errno);
            return false;
        }
    }

    ::close(tuberia[0]);
    if (al_registrar && !bufer_linea.empty()) {
        al_registrar("  [" + argumentos[0] + "] " + bufer_linea);
    }

    if (bandera_cancelar.load(std::memory_order_relaxed)) {
        error_salida = "Operacion cancelada por el usuario durante " + argumentos[0] + ".";
        return false;
    }

    if (WIFEXITED(estado)) {
        codigo_salida = WEXITSTATUS(estado);
        if (codigo_salida == 0) {
            return true;
        }
        if (codigo_salida == 127) {
            error_salida = "No se encontro el binario requerido '" + argumentos[0] +
                           "' en el sistema.";
        } else {
            error_salida = argumentos[0] + " termino con codigo de error " +
                           std::to_string(codigo_salida) + ".";
            if (!salida_capturada.empty()) {
                std::string cola = salida_capturada.size() > 300
                                       ? salida_capturada.substr(salida_capturada.size() - 300)
                                       : salida_capturada;
                error_salida += " Detalle: " + cola;
            }
        }
        return false;
    }

    error_salida = argumentos[0] + " termino inesperadamente por senal.";
    return false;
}

// Montaje temporal gestionado por RAII: desmonta y elimina el directorio al destruirse.
class MontajeSeguro {
public:
    MontajeSeguro() = default;
    ~MontajeSeguro() { desmontar_silencioso(); }

    MontajeSeguro(const MontajeSeguro&) = delete;
    MontajeSeguro& operator=(const MontajeSeguro&) = delete;

    [[nodiscard]] const std::string& ruta() const noexcept { return dir_montaje_; }
    [[nodiscard]] bool esta_montado() const noexcept { return montado_; }

    bool montar_particion(const std::string& ruta_dispositivo,
                          TipoSistemaArchivos fs,
                          bool solo_lectura,
                          const std::atomic<bool>& bandera_cancelar,
                          std::string& error_salida,
                          const CallbackLog& al_registrar = nullptr) {
        desmontar_silencioso();

        char plantilla[] = "/tmp/rufus2-mnt-XXXXXX";
        if (::mkdtemp(plantilla) == nullptr) {
            error_salida = std::string("No se pudo crear directorio temporal de montaje: ") +
                           std::strerror(errno);
            return false;
        }
        dir_montaje_ = plantilla;

        const unsigned long banderas = solo_lectura ? static_cast<unsigned long>(MS_RDONLY) : 0UL;

        if (fs == TipoSistemaArchivos::Fat32) {
            const char* opciones = solo_lectura ? "iocharset=utf8" : "iocharset=utf8,shortname=mixed";
            if (::mount(ruta_dispositivo.c_str(), dir_montaje_.c_str(), "vfat", banderas, opciones) != 0) {
                int err = errno;
                // Reintentar sin iocharset si el kernel no dispone de nls_utf8.
                if (::mount(ruta_dispositivo.c_str(), dir_montaje_.c_str(), "vfat", banderas, nullptr) != 0) {
                    error_salida = "No se pudo montar particion FAT32 " + ruta_dispositivo + ": " +
                                   std::strerror(err);
                    limpiar_directorio();
                    return false;
                }
            }
            montado_ = true;
            return true;
        }

        // NTFS: intenta primero el driver nativo ntfs3 del kernel y si falla usa ntfs-3g FUSE.
        if (::mount(ruta_dispositivo.c_str(), dir_montaje_.c_str(), "ntfs3", banderas, nullptr) == 0) {
            montado_ = true;
            return true;
        }

        if (al_registrar) {
            al_registrar("Driver ntfs3 del kernel no disponible para " + ruta_dispositivo +
                         "; montando con ntfs-3g...");
        }
        std::vector<std::string> cmd = {"ntfs-3g"};
        if (solo_lectura) {
            cmd.push_back("-o");
            cmd.push_back("ro");
        }
        cmd.push_back(ruta_dispositivo);
        cmd.push_back(dir_montaje_);

        int rc = -1;
        std::string salida;
        if (!ejecutar_subproceso_cancelable(cmd, bandera_cancelar, rc, salida, error_salida, al_registrar)) {
            limpiar_directorio();
            return false;
        }
        montado_ = true;
        return true;
    }

    bool sincronizar_y_desmontar(std::string& error_salida) {
        if (!montado_) {
            limpiar_directorio();
            return true;
        }
        // Vaciar caches del sistema de archivos antes de desmontar.
        int fd_dir = ::open(dir_montaje_.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (fd_dir >= 0) {
            (void)::syncfs(fd_dir);
            ::close(fd_dir);
        }

        int ultimo_err = 0;
        for (int intento = 0; intento < 5; ++intento) {
            if (::umount2(dir_montaje_.c_str(), 0) == 0) {
                montado_ = false;
                limpiar_directorio();
                return true;
            }
            ultimo_err = errno;
            if (ultimo_err == EINVAL || ultimo_err == ENOENT) {
                montado_ = false;
                limpiar_directorio();
                return true;
            }
            if (ultimo_err == EBUSY && intento < 4) {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                continue;
            }
            break;
        }

        error_salida = "No se pudo desmontar " + dir_montaje_ + ": " + std::strerror(ultimo_err);
        return false;
    }

    void desmontar_silencioso() noexcept {
        if (montado_) {
            for (int i = 0; i < 3; ++i) {
                if (::umount2(dir_montaje_.c_str(), 0) == 0 || errno == EINVAL || errno == ENOENT) {
                    montado_ = false;
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        }
        limpiar_directorio();
    }

private:
    void limpiar_directorio() noexcept {
        if (!dir_montaje_.empty() && !montado_) {
            (void)::rmdir(dir_montaje_.c_str());
            dir_montaje_.clear();
        }
    }

    std::string dir_montaje_;
    bool montado_ = false;
};

} // namespace rufus::detalle
