#include "rufus/core/ejecutor_tareas.hpp"

#include "rufus/core/cargador_arranque.hpp"
#include "rufus/core/descriptor_unico.hpp"
#include "rufus/core/escritor_bruto.hpp"
#include "rufus/core/extractor_iso.hpp"
#include "rufus/core/formateador.hpp"
#include "rufus/core/gestor_dispositivos.hpp"
#include "rufus/core/inspector_imagenes.hpp"
#include "rufus/core/particionador.hpp"
#include "rufus/core/validador.hpp"
#include "rufus/core/verificador_iso.hpp"
#include "utilidades_sistema.hpp"

#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace rufus {

namespace {

constexpr size_t kMaxLineasLog = 300;

std::vector<EstadoEtapaTarea> crear_etapas_iniciales() {
    return {
        {EtapaOperacion::Desmontando,          EstadoEtapa::Pendiente},
        {EtapaOperacion::Particionando,        EstadoEtapa::Pendiente},
        {EtapaOperacion::Formateando,          EstadoEtapa::Pendiente},
        {EtapaOperacion::Copiando,             EstadoEtapa::Pendiente},
        {EtapaOperacion::ConfigurandoArranque, EstadoEtapa::Pendiente},
        {EtapaOperacion::Sincronizando,        EstadoEtapa::Pendiente},
        {EtapaOperacion::Verificando,          EstadoEtapa::Pendiente},
    };
}

double calcular_progreso_total(const std::vector<EstadoEtapaTarea>& etapas,
                               EtapaOperacion etapa_activa,
                               double fraccion_etapa) {
    // Ponderacion de las 7 etapas (Copiando y Verificando concentran la mayor parte del tiempo).
    auto peso = [](EtapaOperacion e) -> double {
        switch (e) {
            case EtapaOperacion::Desmontando:          return 0.03;
            case EtapaOperacion::Particionando:        return 0.04;
            case EtapaOperacion::Formateando:          return 0.08;
            case EtapaOperacion::Copiando:             return 0.50;
            case EtapaOperacion::ConfigurandoArranque: return 0.05;
            case EtapaOperacion::Sincronizando:        return 0.05;
            case EtapaOperacion::Verificando:          return 0.25;
        }
        return 0.0;
    };

    double total = 0.0;
    for (const auto& st : etapas) {
        const double p = peso(st.etapa);
        if (st.estado == EstadoEtapa::Completada || st.estado == EstadoEtapa::Omitida) {
            total += p;
        } else if (st.etapa == etapa_activa && st.estado == EstadoEtapa::EnProgreso) {
            double acotado = fraccion_etapa < 0.0 ? 0.0 : (fraccion_etapa > 1.0 ? 1.0 : fraccion_etapa);
            total += p * acotado;
        }
    }
    return total > 1.0 ? 1.0 : total;
}

} // namespace

EjecutorTareas::~EjecutorTareas() {
    solicitar_cancelacion();
    esperar();
}

void EjecutorTareas::solicitar_cancelacion() noexcept {
    bandera_cancelar_.store(true, std::memory_order_relaxed);
    std::lock_guard<std::mutex> candado(mutex_);
    estado_.cancelacion_solicitada = true;
}

void EjecutorTareas::esperar() {
    if (hilo_trabajo_.joinable()) {
        hilo_trabajo_.join();
    }
}

InstantaneaTarea EjecutorTareas::instantanea() const {
    std::lock_guard<std::mutex> candado(mutex_);
    return estado_;
}

bool EjecutorTareas::iniciar(const DispositivoUsb& dispositivo,
                             const InfoImagen& imagen,
                             const ConfiguracionFormato& config,
                             std::function<void()> al_actualizar) {
    {
        std::lock_guard<std::mutex> candado(mutex_);
        if (estado_.en_ejecucion) {
            return false;
        }
    }
    esperar();

    bandera_cancelar_.store(false, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> candado(mutex_);
        estado_ = InstantaneaTarea{};
        estado_.en_ejecucion = true;
        estado_.etapas = crear_etapas_iniciales();
        estado_.detalle_actual = "Iniciando preparacion de " + dispositivo.ruta_dispositivo + "...";
    }
    if (al_actualizar) {
        al_actualizar();
    }

    hilo_trabajo_ = std::thread([this, dispositivo, imagen, config, al_actualizar]() {
        const auto inicio = std::chrono::steady_clock::now();

        auto notificar = [&]() {
            if (al_actualizar) {
                al_actualizar();
            }
        };

        auto registrar_log = [&](const std::string& linea) {
            {
                std::lock_guard<std::mutex> candado(mutex_);
                estado_.registros.push_back(linea);
                if (estado_.registros.size() > kMaxLineasLog) {
                    estado_.registros.erase(estado_.registros.begin());
                }
            }
            notificar();
        };

        auto fijar_etapa = [&](EtapaOperacion etapa, EstadoEtapa est, const std::string& detalle = "") {
            {
                std::lock_guard<std::mutex> candado(mutex_);
                for (auto& st : estado_.etapas) {
                    if (st.etapa == etapa) {
                        st.estado = est;
                        break;
                    }
                }
                if (!detalle.empty()) {
                    estado_.detalle_actual = detalle;
                }
                estado_.progreso_total = calcular_progreso_total(
                    estado_.etapas, etapa, est == EstadoEtapa::Completada ? 1.0 : 0.0);
            }
            notificar();
        };

        auto al_progresar = [&](const ActualizacionProgreso& act) {
            {
                std::lock_guard<std::mutex> candado(mutex_);
                for (auto& st : estado_.etapas) {
                    if (st.etapa == act.etapa) {
                        st.estado = act.estado;
                        break;
                    }
                }
                estado_.progreso_total =
                    calcular_progreso_total(estado_.etapas, act.etapa, act.progreso_etapa);
                estado_.velocidad_mibs = act.velocidad_mibs;
                if (!act.mensaje.empty()) {
                    estado_.detalle_actual = act.mensaje;
                }
            }
            notificar();
        };

        auto finalizar_tarea = [&](ResultadoEstado res_estado,
                                   bool sincronizado,
                                   bool verificado,
                                   const std::string& resumen,
                                   const std::string& detalle_error) {
            const double transcurrido =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - inicio).count();
            {
                std::lock_guard<std::mutex> candado(mutex_);
                estado_.en_ejecucion = false;
                estado_.finalizada = true;
                estado_.resultado.estado = res_estado;
                estado_.resultado.sincronizado = sincronizado;
                estado_.resultado.verificado = verificado;
                estado_.resultado.usb_incompleta =
                    !(res_estado == ResultadoEstado::Exito && sincronizado && verificado);
                estado_.resultado.segundos_transcurridos = transcurrido;
                estado_.resultado.resumen = resumen;
                estado_.resultado.detalle_error = detalle_error;
                if (res_estado == ResultadoEstado::Exito && sincronizado && verificado) {
                    estado_.progreso_total = 1.0;
                }
            }
            notificar();
        };

        EtapaOperacion etapa_activa = EtapaOperacion::Desmontando;
        bool sincronizado = false;
        bool verificado = false;
        std::string err;

        auto fallar_o_cancelar = [&](const std::string& mensaje) {
            const bool cancelado = bandera_cancelar_.load(std::memory_order_relaxed);
            fijar_etapa(etapa_activa, cancelado ? EstadoEtapa::Cancelada : EstadoEtapa::Fallida, mensaje);
            registrar_log(cancelado ? ("CANCELADO: " + mensaje) : ("ERROR: " + mensaje));
            finalizar_tarea(cancelado ? ResultadoEstado::Cancelado : ResultadoEstado::Fallido,
                            sincronizado,
                            verificado,
                            cancelado ? "Operacion cancelada por el usuario."
                                      : "La preparacion de la memoria USB fallo.",
                            mensaje);
        };

        // ---------------------------------------------------------------------
        // ETAPA 1: Desmontando + Revalidacion de seguridad
        // ---------------------------------------------------------------------
        etapa_activa = EtapaOperacion::Desmontando;
        fijar_etapa(etapa_activa, EstadoEtapa::EnProgreso, "Verificando y desmontando particiones...");
        registrar_log("Revalidando identidad fisica y desmontando " + dispositivo.ruta_dispositivo + "...");

        if (!GestorDispositivos::desmontar_dispositivo(dispositivo, err, registrar_log)) {
            fallar_o_cancelar(err);
            return;
        }
        if (bandera_cancelar_.load(std::memory_order_relaxed)) {
            fallar_o_cancelar("Cancelado tras desmontar.");
            return;
        }
        fijar_etapa(etapa_activa, EstadoEtapa::Completada, "Particiones desmontadas.");

        // =====================================================================
        // FLUJO A: ESCRITURA EN BRUTO (RAW)
        // =====================================================================
        if (config.modo == ModoEscritura::Bruto) {
            fijar_etapa(EtapaOperacion::Particionando, EstadoEtapa::Omitida);
            fijar_etapa(EtapaOperacion::Formateando, EstadoEtapa::Omitida);
            fijar_etapa(EtapaOperacion::ConfigurandoArranque, EstadoEtapa::Omitida);

            etapa_activa = EtapaOperacion::Copiando;
            fijar_etapa(etapa_activa, EstadoEtapa::EnProgreso,
                        "Abriendo imagen y dispositivo en exclusiva...");

            DescriptorUnico fd_imagen(::open(imagen.ruta.c_str(), O_RDONLY | O_CLOEXEC));
            if (!fd_imagen.es_valido()) {
                fallar_o_cancelar("No se pudo abrir la imagen origen: " +
                                  std::string(std::strerror(errno)));
                return;
            }

            DispositivoUsb disp_verificado;
            DescriptorUnico fd_disco =
                GestorDispositivos::abrir_exclusivo(dispositivo, disp_verificado, err);
            if (!fd_disco.es_valido()) {
                fallar_o_cancelar(err);
                return;
            }
            registrar_log("Dispositivo revalidado y abierto en modo exclusivo (O_EXCL): " +
                          disp_verificado.ruta_dispositivo);

            if (!EscritorBruto::escribir_imagen(fd_imagen.obtener(), fd_disco.obtener(),
                                                imagen.tamano_total_bytes, bandera_cancelar_,
                                                err, al_progresar, registrar_log)) {
                fallar_o_cancelar(err);
                return;
            }
            fijar_etapa(EtapaOperacion::Copiando, EstadoEtapa::Completada);
            fijar_etapa(EtapaOperacion::Sincronizando, EstadoEtapa::Completada,
                        "Caches sincronizadas (fsync).");
            sincronizado = true;

            etapa_activa = EtapaOperacion::Verificando;
            fijar_etapa(etapa_activa, EstadoEtapa::EnProgreso,
                        "Revalidando y verificando byte a byte...");
            if (!GestorDispositivos::validar_descriptor_abierto(fd_disco.obtener(), disp_verificado,
                                                                err, /*exigir_desmontado=*/true)) {
                fallar_o_cancelar(err);
                return;
            }
            if (!EscritorBruto::verificar_imagen(fd_imagen.obtener(), fd_disco.obtener(),
                                                 imagen.tamano_total_bytes, bandera_cancelar_,
                                                 err, al_progresar, registrar_log)) {
                fallar_o_cancelar(err);
                return;
            }
            verificado = true;
            fijar_etapa(EtapaOperacion::Verificando, EstadoEtapa::Completada,
                        "Verificacion completada.");

            if (fd_disco.cerrar_verificado() != 0) {
                verificado = false;
                fallar_o_cancelar("Error al cerrar el descriptor del dispositivo: " +
                                  std::string(std::strerror(errno)));
                return;
            }

            registrar_log("Preparacion en modo Raw completada y verificada correctamente.");
            finalizar_tarea(ResultadoEstado::Exito, sincronizado, verificado,
                            "Escritura en bruto de " + imagen.nombre_archivo + " en " +
                                disp_verificado.ruta_dispositivo + " completada y verificada.",
                            "");
            return;
        }

        // =====================================================================
        // FLUJO B: PREPARACION DESDE ISO
        // =====================================================================
        std::vector<EntradaArchivoIso> entradas_iso;
        const InfoImagen iso_actual = InspectorImagenes::inspeccionar(imagen.ruta, &entradas_iso);
        if (!iso_actual.es_valida() || iso_actual.tipo != TipoImagen::Iso9660) {
            fallar_o_cancelar("La imagen ISO ya no es valida: " + iso_actual.mensaje_error);
            return;
        }

        const uint64_t bytes_esp =
            (config.sistema_archivos == TipoSistemaArchivos::Ntfs)
                ? ValidadorConfiguracion::calcular_bytes_esp_ntfs(iso_actual)
                : 0ULL;

        // ---------------------------------------------------------------------
        // ETAPA 2: Particionando (MBR o GPT propio)
        // ---------------------------------------------------------------------
        etapa_activa = EtapaOperacion::Particionando;
        fijar_etapa(etapa_activa, EstadoEtapa::EnProgreso, "Creando tabla de particiones...");

        PlanParticion plan;
        if (!Particionador::construir_plan(dispositivo.tamano_bytes, config, bytes_esp, plan, err)) {
            fallar_o_cancelar(err);
            return;
        }

        DispositivoUsb disp_verificado;
        std::vector<std::string> rutas_part;
        {
            DescriptorUnico fd_disco =
                GestorDispositivos::abrir_exclusivo(dispositivo, disp_verificado, err);
            if (!fd_disco.es_valido()) {
                fallar_o_cancelar(err);
                return;
            }
            if (!Particionador::aplicar_plan(fd_disco.obtener(), disp_verificado.tamano_bytes,
                                             plan, bandera_cancelar_, err, registrar_log)) {
                fallar_o_cancelar(err);
                return;
            }
            registrar_log("Recargando tabla de particiones en el kernel (BLKRRPART)...");
            if (!GestorDispositivos::releer_tabla_particiones(
                    fd_disco.obtener(), disp_verificado.nombre, plan.particiones.size(),
                    rutas_part, err)) {
                fallar_o_cancelar(err);
                return;
            }
            if (fd_disco.cerrar_verificado() != 0) {
                fallar_o_cancelar("Error cerrando descriptor tras particionar: " +
                                  std::string(std::strerror(errno)));
                return;
            }
        }
        fijar_etapa(etapa_activa, EstadoEtapa::Completada, "Particiones creadas correctamente.");

        // ---------------------------------------------------------------------
        // ETAPA 3: Formateando (FAT32 propio y/o NTFS)
        // ---------------------------------------------------------------------
        etapa_activa = EtapaOperacion::Formateando;
        fijar_etapa(etapa_activa, EstadoEtapa::EnProgreso, "Formateando particiones...");

        std::string ruta_part_arranque;
        std::string ruta_part_datos;

        for (size_t i = 0; i < plan.particiones.size(); ++i) {
            if (bandera_cancelar_.load(std::memory_order_relaxed)) {
                fallar_o_cancelar("Operacion cancelada durante el formateo.");
                return;
            }
            const auto rol = plan.particiones[i].rol;
            const auto& rpart = rutas_part[i];

            if (rol == RolParticion::ArranqueBios) {
                registrar_log("Particion BIOS Boot (EF02) reservada en " + rpart + " (sin formato).");
                continue;
            }
            if (rol == RolParticion::SistemaEfi) {
                const bool es_esp_dual = (config.sistema_archivos == TipoSistemaArchivos::Ntfs);
                const std::string etiq = es_esp_dual ? "RUFUS_ESP" : config.etiqueta_volumen;
                const uint32_t clus = es_esp_dual ? 0U : config.tamano_cluster_bytes;
                if (!Formateador::formatear_fat32(rpart, etiq, clus, config.tipo_formato,
                                                  bandera_cancelar_, err, al_progresar, registrar_log)) {
                    fallar_o_cancelar(err);
                    return;
                }
                ruta_part_arranque = rpart;
                if (!es_esp_dual) {
                    ruta_part_datos = rpart;
                }
            } else if (rol == RolParticion::DatosFat32) {
                if (!Formateador::formatear_fat32(rpart, config.etiqueta_volumen,
                                                  config.tamano_cluster_bytes, config.tipo_formato,
                                                  bandera_cancelar_, err, al_progresar, registrar_log)) {
                    fallar_o_cancelar(err);
                    return;
                }
                ruta_part_arranque = rpart;
                ruta_part_datos = rpart;
            } else if (rol == RolParticion::DatosNtfs) {
                if (!Formateador::formatear_ntfs(rpart, config.etiqueta_volumen,
                                                 config.tamano_cluster_bytes, config.tipo_formato,
                                                 bandera_cancelar_, err, al_progresar, registrar_log)) {
                    fallar_o_cancelar(err);
                    return;
                }
                ruta_part_datos = rpart;
            }
        }
        fijar_etapa(etapa_activa, EstadoEtapa::Completada, "Formato aplicado.");

        // ---------------------------------------------------------------------
        // ETAPA 4: Copiando (Extraccion ISO 9660 Nivel 3 multi-extent)
        // ---------------------------------------------------------------------
        etapa_activa = EtapaOperacion::Copiando;
        fijar_etapa(etapa_activa, EstadoEtapa::EnProgreso, "Montando particion(es) y extrayendo ISO...");

        detalle::MontajeSeguro montaje_arranque;
        detalle::MontajeSeguro montaje_datos;

        if (!montaje_arranque.montar_particion(ruta_part_arranque, TipoSistemaArchivos::Fat32,
                                               /*solo_lectura=*/false, bandera_cancelar_,
                                               err, registrar_log)) {
            fallar_o_cancelar(err);
            return;
        }
        std::string dir_datos = montaje_arranque.ruta();
        if (ruta_part_datos != ruta_part_arranque) {
            if (!montaje_datos.montar_particion(ruta_part_datos, TipoSistemaArchivos::Ntfs,
                                                /*solo_lectura=*/false, bandera_cancelar_,
                                                err, registrar_log)) {
                fallar_o_cancelar(err);
                return;
            }
            dir_datos = montaje_datos.ruta();
        }

        if (!ExtractorIso::extraer_todo(iso_actual.ruta, entradas_iso, dir_datos,
                                        bandera_cancelar_, err, al_progresar, registrar_log)) {
            fallar_o_cancelar(err);
            return;
        }

        if (ruta_part_datos != ruta_part_arranque && iso_actual.es_diseno_alpine) {
            if (!ExtractorIso::extraer_subconjunto_arranque_alpine(
                    iso_actual.ruta, entradas_iso, montaje_arranque.ruta(),
                    bandera_cancelar_, err, registrar_log)) {
                fallar_o_cancelar(err);
                return;
            }
        }
        fijar_etapa(etapa_activa, EstadoEtapa::Completada, "Archivos extraidos.");

        // ---------------------------------------------------------------------
        // ETAPA 5: Configurando arranque (BIOS / UEFI / ESP+NTFS)
        // ---------------------------------------------------------------------
        etapa_activa = EtapaOperacion::ConfigurandoArranque;
        fijar_etapa(etapa_activa, EstadoEtapa::EnProgreso, "Instalando estructuras de arranque...");

        if (!CargadorArranque::instalar(disp_verificado.ruta_dispositivo, montaje_arranque.ruta(),
                                        dir_datos, iso_actual, config, bandera_cancelar_,
                                        err, registrar_log)) {
            fallar_o_cancelar(err);
            return;
        }
        fijar_etapa(etapa_activa, EstadoEtapa::Completada, "Arranque configurado.");

        // ---------------------------------------------------------------------
        // ETAPA 6: Sincronizando (syncfs + desmontaje limpio + fsync disco)
        // ---------------------------------------------------------------------
        etapa_activa = EtapaOperacion::Sincronizando;
        fijar_etapa(etapa_activa, EstadoEtapa::EnProgreso, "Sincronizando caches y desmontando...");
        registrar_log("Sincronizando volumenes y desmontando particiones temporales...");

        if (montaje_datos.esta_montado() && !montaje_datos.sincronizar_y_desmontar(err)) {
            fallar_o_cancelar(err);
            return;
        }
        if (montaje_arranque.esta_montado() && !montaje_arranque.sincronizar_y_desmontar(err)) {
            fallar_o_cancelar(err);
            return;
        }
        {
            DescriptorUnico fd_sync(
                ::open(disp_verificado.ruta_dispositivo.c_str(), O_RDWR | O_CLOEXEC | O_NOFOLLOW));
            if (!fd_sync.es_valido() || ::fsync(fd_sync.obtener()) != 0) {
                fallar_o_cancelar("fsync() final sobre el disco fallo: " +
                                  std::string(std::strerror(errno)));
                return;
            }
        }
        sincronizado = true;
        fijar_etapa(etapa_activa, EstadoEtapa::Completada, "Datos sincronizados.");

        // ---------------------------------------------------------------------
        // ETAPA 7: Verificando (3 capas: particiones, formato, arranque/archivos)
        // ---------------------------------------------------------------------
        etapa_activa = EtapaOperacion::Verificando;
        fijar_etapa(etapa_activa, EstadoEtapa::EnProgreso,
                    "Verificando particiones, formato y archivos...");

        if (!VerificadorIso::verificar_todo(disp_verificado, plan, rutas_part, iso_actual.ruta,
                                            entradas_iso, iso_actual, config, bandera_cancelar_,
                                            err, al_progresar, registrar_log)) {
            fallar_o_cancelar(err);
            return;
        }
        verificado = true;
        fijar_etapa(etapa_activa, EstadoEtapa::Completada, "Verificacion completa exitosa.");

        registrar_log("Preparacion desde ISO completada, sincronizada y verificada.");
        finalizar_tarea(ResultadoEstado::Exito, sincronizado, verificado,
                        "USB " + disp_verificado.ruta_dispositivo + " preparada con " +
                            iso_actual.nombre_archivo + " (" + a_texto(config.esquema_particion) +
                            " / " + a_texto(config.destino_arranque) + " / " +
                            a_texto(config.sistema_archivos) + ") y verificada al 100%.",
                        "");
    });

    return true;
}

} // namespace rufus
