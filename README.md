# Rufus 2.0 — Preparador de Memorias USB Booteables (Linux / C++20 + FTXUI)

Aplicación de consola (**TUI estilo Rufus**) desarrollada en **C++20** con **FTXUI** para preparar memorias USB arrancables en Linux a partir de imágenes `.iso`, `.img` y `.raw` usando llamadas al sistema reales (`open`, `read`, `write`, `pread`, `pwrite`, `ioctl`, `fsync`, `sync_file_range`, `mount`, `umount2`).

---

## Características principales

- **Interfaz TUI estilo Rufus en una sola pantalla (FTXUI):**
  - **Dispositivo USB:** lista seleccionable con `/dev/sdX`, capacidad real, modelo, fabricante, serie, estado de montaje y botón `[Refrescar]`.
  - **Imagen OS:** ruta editable y explorador interactivo (`.iso`, `.img`, `.raw`) mostrando tamaño total, archivo individual más grande, etiquetas `[UEFI]`, `[BIOS]`, `[HIBRIDA]`, `[ALPINE]` y alerta roja `[> 4 GiB!]`.
  - **Configuración:** modo **Preparación desde ISO** vs. **Escritura en bruto (Raw)** (deshabilita visualmente particionado/formato en modo Raw), esquema **GPT/MBR** y arranque **UEFI/BIOS** como ejes independientes, sistema de archivos **FAT32** (formateador propio en C++) y **NTFS** (`mkfs.ntfs`), etiqueta, tamaño de clúster dinámico y formato **Rápido / Completo**.
  - **Validación en tiempo real** que bloquea combinaciones incompatibles explicando el motivo exacto antes de habilitar `[Iniciar]`.
  - **Modal de confirmación destructiva** que exige escribir exactamente **`BORRAR`**.
  - **Vista de ejecución en vivo (hilo secundario `std::thread`):** 7 etapas (`Desmontando`, `Particionando`, `Formateando`, `Copiando`, `Configurando arranque`, `Sincronizando`, `Verificando`), barra de progreso con `%` y `MiB/s`, log en vivo y botón `[Cancelar]` siempre responsivo (`std::atomic<bool>`).
  - **Pantalla de resultado final:** solo declara éxito si `fsync()` y la verificación pasaron; en fallo o cancelación advierte explícitamente que la USB quedó incompleta.
- **Seguridad estricta de destino:** verificación obligatoria de `root` (`geteuid() == 0`), exclusión absoluta de discos del sistema (`/`, `/boot`, `/home`, `/usr`, `/var`, `/etc`, `swap` y ancestros `slaves` LVM/dm-crypt/RAID), desmontaje limpio con `umount2()`, revalidación física pre/post apertura y apertura exclusiva `O_EXCL | O_NOFOLLOW`.
- **Parser y extractor propio ISO 9660 Nivel 3 (multi-extent):** soporta Rock Ridge, Joliet UTF-16BE, El Torito BIOS/UEFI y archivos `> 4 GiB` divididos en múltiples *extents* (sumando su tamaño real y extrayéndolos íntegros en NTFS).
- **Arranque real BIOS y UEFI (incluyendo estrategia dual ESP FAT32 + Datos NTFS):** soporta las 8 combinaciones `(MBR | GPT) × (BIOS | UEFI) × (FAT32 | NTFS)`.

---

## Dependencias (Ubuntu / Debian)

```sh
sudo apt update && sudo apt install -y \
  g++ cmake libftxui-dev ntfs-3g \
  grub-pc-bin grub-efi-amd64-bin grub2-common \
  xorriso qemu-system-x86 ovmf
```

---

## Compilación y pruebas unitarias

```sh
cmake -S . -B build
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Ejecutables generados en `build/`:
- `rufus2`: aplicación TUI principal.
- `rufus_sonda_dispositivos`: diagnóstico de solo lectura de discos detectados y rechazados.
- `rufus_sonda_imagenes`: inspector CLI de imágenes `.iso` (ISO 9660 Nivel 3), `.img` y `.raw`.

---

## Uso

### 1. Identificar tu memoria USB
```sh
cd "/home/Pabl000/SO2026C/Rufus 2.0"
lsblk -d -o NAME,SIZE,MODEL,TRAN,RM
```
> Identifica cuál es tu memoria USB (por ejemplo `/dev/sdb`). En los comandos de QEMU más abajo, **reemplaza `/dev/sdX` por tu dispositivo real** (nunca uses el disco de tu sistema).

### 2. Abrir la aplicación (`rufus2`)
```sh
# Ejecución real (requiere privilegios root):
sudo "/home/Pabl000/SO2026C/Rufus 2.0/build/rufus2"

# Opcional: precargar Alpine estándar (~245 MiB):
sudo "/home/Pabl000/SO2026C/Rufus 2.0/build/rufus2" --image "/home/Pabl000/SO2026C/Rufus 2.0/test_images/alpine-standard-3.21.3-x86_64.iso"

# Opcional: precargar la ISO de prueba > 4 GiB (~4.54 GiB):
sudo "/home/Pabl000/SO2026C/Rufus 2.0/build/rufus2" --image "/home/Pabl000/SO2026C/Rufus 2.0/test_images/alpine-trampa-4gb.iso"

# Vista previa de la interfaz sin privilegios root (bloquea [Iniciar]):
"/home/Pabl000/SO2026C/Rufus 2.0/build/rufus2" --readonly-ui
```

---

## Generación de imágenes de prueba y arranque en QEMU

### 1. Generar `alpine-trampa-4gb.iso` (~4.6 GiB, ISO 9660 Nivel 3)
```sh
chmod +x scripts/generar_iso_trampa.sh
./scripts/generar_iso_trampa.sh
```
Esto descarga **Alpine Linux Standard (`x86_64`)** en `test_images/` y genera `test_images/alpine-trampa-4gb.iso` con `/payload_grande.bin` (4400 MiB, multi-extent) y `/demo.apkovl.tar.gz` (`/etc/issue` y `/etc/motd` personalizados).

### 2. Preparar la USB antes de abrir QEMU
Asegúrate de que ninguna partición de la USB esté montada en el sistema anfitrión:
```sh
sudo umount /dev/sdX* 2>/dev/null || true
```

### 3. Probar arranque real de la USB en QEMU (UEFI y BIOS)

*(Si tu máquina o WSL no tiene aceleración KVM habilitada, quita `-enable-kvm` del comando).*

#### Opción A — Arranque **UEFI** (FAT32 o NTFS, GPT o MBR)
```sh
# Modo rápido (disco directo):
sudo qemu-system-x86_64 \
  -enable-kvm -m 1024 \
  -bios /usr/share/ovmf/OVMF.fd \
  -drive file=/dev/sdX,format=raw

# Simulando controlador USB 3.0 real:
sudo qemu-system-x86_64 \
  -enable-kvm -m 1024 \
  -bios /usr/share/ovmf/OVMF.fd \
  -device qemu-xhci \
  -drive id=usbdisk,file=/dev/sdX,format=raw,if=none \
  -device usb-storage,drive=usbdisk,bootindex=1
```

#### Opción B — Arranque **BIOS Legacy** (MBR o GPT + partición EF02)
```sh
# Modo rápido (disco directo):
sudo qemu-system-x86_64 \
  -enable-kvm -m 1024 \
  -drive file=/dev/sdX,format=raw

# Simulando dispositivo USB real:
sudo qemu-system-x86_64 \
  -enable-kvm -m 1024 \
  -device qemu-xhci \
  -drive id=usbdisk,file=/dev/sdX,format=raw,if=none \
  -device usb-storage,drive=usbdisk,bootindex=1
```

### 4. Dentro de Alpine al arrancar la máquina virtual
- En `localhost login:` escribe **`root`** y pulsa `Enter` (no tiene contraseña).
- Para apagar la máquina virtual de forma limpia desde Alpine:
  ```sh
  poweroff
  ```
