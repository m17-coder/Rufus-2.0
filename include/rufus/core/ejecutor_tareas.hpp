#pragma once

#include "rufus/core/tipos.hpp"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace rufus {

struct EstadoEtapaTarea {
    EtapaOperacion etapa;
    EstadoEtapa estado = EstadoEtapa::Pendiente;
};

struct InstantaneaTarea {
    bool en_ejecucion = false;
    bool cancelacion_solicitada = false;
    double progreso_total = 0.0;
    double velocidad_mibs = 0.0;
    std::string detalle_actual;
    std::vector<EstadoEtapaTarea> etapas;
    std::vector<std::string> registros;
    bool finalizada = false;
    ResultadoOperacion resultado;
};

class EjecutorTareas {
public:
    EjecutorTareas() = default;
    ~EjecutorTareas();

    EjecutorTareas(const EjecutorTareas&) = delete;
    EjecutorTareas& operator=(const EjecutorTareas&) = delete;

    // Lanza la operacion en un hilo secundario (std::thread).
    // al_actualizar se invoca para despertar a FTXUI mediante PostEvent.
    bool iniciar(const DispositivoUsb& dispositivo,
                 const InfoImagen& imagen,
                 const ConfiguracionFormato& config,
                 std::function<void()> al_actualizar);

    void solicitar_cancelacion() noexcept;
    void esperar();

    [[nodiscard]] InstantaneaTarea instantanea() const;

private:
    mutable std::mutex mutex_;
    std::atomic<bool> bandera_cancelar_{false};
    std::thread hilo_trabajo_;
    InstantaneaTarea estado_;
};

} // namespace rufus
