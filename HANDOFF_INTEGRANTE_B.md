# Handoff para Integrante B — Rufus 2.0 (~25 % del proyecto)

Este documento describe los archivos asignados exclusivamente a **Integrante B**,
sus contratos `.hpp` cerrados (en español) y cómo compilar y probar sin necesidad de
`sudo` ni de una memoria USB física.

## Reglas de trabajo en Git
1. Crea tu rama desde la rama base:
   ```sh
   git checkout -b feat/integrante-b
   ```
2. **Edita únicamente tus archivos asignados** (no modifiques los headers en
   `include/rufus/core/` ni los módulos de Integrante A).

## Archivos asignados a Integrante B

### Fase B1 — Motor de validación dinámica
- `src/core/validador.cpp` (contrato en `include/rufus/core/validador.hpp`, clase `ValidadorConfiguracion`)
- `tests/prueba_validador.cpp`

Requisitos a cubrir en `ValidadorConfiguracion`:
1. Verificar `es_root`, dispositivo seleccionable (`dispositivo->es_usb_seleccionable()`) e imagen válida (`imagen->es_valida()`).
2. En modo `ModoEscritura::Bruto`: permitir `.iso`, `.img` y `.raw`; verificar `imagen.tamano_total_bytes <= dispositivo.tamano_bytes`.
3. En modo `ModoEscritura::Iso`: exigir `TipoImagen::Iso9660`.
4. **Límite 4 GiB en FAT32:** si `imagen.tiene_archivo_mayor_4gib` es `true`, poner `fat32_permitido = false` y, si `config.sistema_archivos == TipoSistemaArchivos::Fat32`, bloquear explicando nombre y tamaño exactos del archivo que supera 4 GiB y sugiriendo NTFS.
5. **MBR/GPT y BIOS/UEFI independientes:** no imponer equivalencias automáticas; advertir o bloquear según compatibilidad detectada en `imagen.soporta_bios` / `imagen.soporta_uefi`.
6. **Tamaños de clúster válidos (`tamanos_cluster_validos`):** calcular según `TipoSistemaArchivos` y `bytes_particion` (respetando el mínimo de 65 525 clústeres de FAT32 y el máximo de 32 KiB en FAT32 / 64 KiB en NTFS).
7. **Etiqueta de volumen (`sanitizar_etiqueta_volumen`):** FAT32 hasta 11 caracteres ASCII mayúsculas sin caracteres ilegales FAT; NTFS hasta 32 caracteres.
8. **Capacidad en modo ISO:** incluir sobrecarga de FS + `calcular_bytes_esp_ntfs(imagen)` cuando `sistema_archivos == Ntfs` (512 MiB para ISOs Alpine, 64 MiB para otras ISOs).

### Fase B2 — 3 vistas secundarias en FTXUI
- `src/ui/explorador_archivos.cpp` (contrato en `include/rufus/ui/explorador_archivos.hpp`, función `crear_modal_explorador_archivos`):
  navegador de directorios con `std::filesystem`, subiendo con `..` y filtrando archivos `.iso`, `.img`, `.raw`.
- `src/ui/modal_confirmacion.cpp` (contrato en `include/rufus/ui/modal_confirmacion.hpp`, función `crear_modal_confirmacion`):
  modal destructivo con resumen completo (dispositivo, modelo, serie, capacidad, imagen y configuración), advertencia clara, campo de texto exigiendo exactamente `BORRAR` para habilitar `[Confirmar]`, y `[Cancelar]`.
- `src/ui/vista_resultado.cpp` (contrato en `include/rufus/ui/vista_resultado.hpp`, función `crear_vista_resultado`):
  pantalla final que solo muestra éxito si `estado == ResultadoEstado::Exito && sincronizado && verificado`; en error o cancelación detalla el motivo e indica explícitamente que la USB quedó incompleta.

### Fase B3 — Script de ISO > 4 GiB y documentación
- `scripts/build_test_iso.sh`: genera `alpine-trampa-4gb.iso` con `xorriso` (`-compliance iso_9660_level=3 -boot_image any replay`), `/payload_grande.bin` (~4.4 GB) y `/demo.apkovl.tar.gz` con `/etc/issue` y `/etc/motd` personalizados.
- `README.md`: requisitos, compilación, uso y comandos de arranque en QEMU BIOS/UEFI.

## Cómo compilar y probar tu parte
```sh
cmake -S "Rufus 2.0" -B "Rufus 2.0/build"
cmake --build "Rufus 2.0/build" -j
ctest --test-dir "Rufus 2.0/build" -R validador --output-on-failure

# Probar visualmente tus vistas FTXUI sin necesidad de sudo ni USB física:
./"Rufus 2.0/build/rufus2" --readonly-ui
```
