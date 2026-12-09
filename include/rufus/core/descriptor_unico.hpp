#pragma once

#include <unistd.h>

namespace rufus {

// Envoltorio RAII para descriptores de archivo POSIX/Linux.
// Garantiza el cierre automatico al salir del ambito (exito, error o cancelacion).
class DescriptorUnico {
public:
    DescriptorUnico() noexcept = default;
    explicit DescriptorUnico(int fd) noexcept : fd_(fd) {}

    ~DescriptorUnico() noexcept {
        reiniciar();
    }

    DescriptorUnico(const DescriptorUnico&) = delete;
    DescriptorUnico& operator=(const DescriptorUnico&) = delete;

    DescriptorUnico(DescriptorUnico&& otro) noexcept : fd_(otro.fd_) {
        otro.fd_ = -1;
    }

    DescriptorUnico& operator=(DescriptorUnico&& otro) noexcept {
        if (this != &otro) {
            reiniciar();
            fd_ = otro.fd_;
            otro.fd_ = -1;
        }
        return *this;
    }

    [[nodiscard]] int obtener() const noexcept { return fd_; }
    [[nodiscard]] bool es_valido() const noexcept { return fd_ >= 0; }
    explicit operator bool() const noexcept { return es_valido(); }

    int liberar() noexcept {
        int anterior = fd_;
        fd_ = -1;
        return anterior;
    }

    int cerrar_verificado() noexcept {
        if (fd_ < 0) {
            return 0;
        }
        int fd = fd_;
        fd_ = -1;
        return ::close(fd);
    }

    void reiniciar(int nuevo_fd = -1) noexcept {
        if (fd_ >= 0) {
            (void)::close(fd_);
        }
        fd_ = nuevo_fd;
    }

private:
    int fd_ = -1;
};

} // namespace rufus
