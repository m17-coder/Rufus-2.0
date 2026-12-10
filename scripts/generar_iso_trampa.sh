#!/usr/bin/env bash
set -euo pipefail

# ==============================================================================
# Generador reproducible de alpine-trampa-4gb.iso (~4.6 GiB, ISO 9660 Nivel 3)
# Basado en Alpine Linux Standard x86_64:
#   - /payload_grande.bin (~4.4 GiB, multi-extent > 4 GiB para validar NTFS)
#   - /demo.apkovl.tar.gz (overlay Alpine con /etc/issue y /etc/motd propios)
# ==============================================================================

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
OUT_DIR="${REPO_DIR}/test_images"
ALPINE_VERSION="${ALPINE_VERSION:-3.21.3}"
ALPINE_BRANCH="${ALPINE_BRANCH:-v3.21}"
ALPINE_ISO="${1:-${OUT_DIR}/alpine-standard-${ALPINE_VERSION}-x86_64.iso}"
OUT_ISO="${2:-${OUT_DIR}/alpine-trampa-4gb.iso}"

if ! command -v xorriso >/dev/null 2>&1; then
    echo "Error: falta 'xorriso'. Instale con: sudo apt install -y xorriso" >&2
    exit 1
fi

mkdir -p "$OUT_DIR"

if [ ! -f "$ALPINE_ISO" ]; then
    echo "[1/4] Descargando Alpine Linux Standard ${ALPINE_VERSION} (x86_64)..."
    MIRRORS=(
        "https://mirrors.edge.kernel.org/alpine/${ALPINE_BRANCH}/releases/x86_64/alpine-standard-${ALPINE_VERSION}-x86_64.iso"
        "https://dl-cdn.alpinelinux.org/alpine/${ALPINE_BRANCH}/releases/x86_64/alpine-standard-${ALPINE_VERSION}-x86_64.iso"
    )
    DOWNLOADED=0
    for url in "${MIRRORS[@]}"; do
        echo "  Probando mirror: $url"
        if curl -4 -fL --connect-timeout 15 --retry 2 "$url" -o "${ALPINE_ISO}.part"; then
            mv "${ALPINE_ISO}.part" "$ALPINE_ISO"
            DOWNLOADED=1
            break
        fi
        rm -f "${ALPINE_ISO}.part"
    done
    if [ "$DOWNLOADED" -ne 1 ]; then
        echo "Error: no se pudo descargar Alpine Linux Standard." >&2
        exit 1
    fi
else
    echo "[1/4] Usando Alpine Linux base existente: $ALPINE_ISO"
fi

TMP_WORK="$(mktemp -d /tmp/rufus2-iso-gen-XXXXXX)"
trap 'rm -rf "$TMP_WORK"' EXIT

echo "[2/4] Construyendo overlay /demo.apkovl.tar.gz con /etc/issue y /etc/motd personalizados..."
mkdir -p "${TMP_WORK}/ovl/etc"
cat > "${TMP_WORK}/ovl/etc/issue" << 'EOF'

======================================================================
   RUFUS 2.0 (Linux / C++20) — ARRANQUE VERIFICADO EN ALPINE LINUX
   Imagen: alpine-trampa-4gb.iso (ISO 9660 Nivel 3 multi-extent)
======================================================================
Kernel \r on \m (\l)

EOF

cat > "${TMP_WORK}/ovl/etc/motd" << 'EOF'
Bienvenido a Alpine Linux preparado con Rufus 2.0.
Overlay demo.apkovl.tar.gz cargado correctamente!
EOF

tar -C "${TMP_WORK}/ovl" -czf "${TMP_WORK}/demo.apkovl.tar.gz" etc

echo "[3/4] Generando /payload_grande.bin (~4.4 GiB)..."
PAYLOAD="${TMP_WORK}/payload_grande.bin"
# Archivo de 4400 MiB (4,613,734,400 bytes > 4 GiB) con firma verificable al inicio y al final
truncate -s 4400M "$PAYLOAD"
printf 'RUFUS2-INICIO-PAYLOAD-4400MIB\n' | dd of="$PAYLOAD" bs=1 seek=0 conv=notrunc status=none
printf 'RUFUS2-FINAL-PAYLOAD-4400MIB\n' | dd of="$PAYLOAD" bs=1 seek=$((4400 * 1024 * 1024 - 64)) conv=notrunc status=none

echo "[4/4] Reempaquetando ${OUT_ISO} con xorriso (ISO 9660 Nivel 3 + boot replay)..."
rm -f "$OUT_ISO"
xorriso -indev "$ALPINE_ISO" -outdev "$OUT_ISO" \
    -compliance iso_9660_level=3 \
    -boot_image any replay \
    -map "$PAYLOAD" /payload_grande.bin \
    -map "${TMP_WORK}/demo.apkovl.tar.gz" /demo.apkovl.tar.gz

echo ""
echo "ISO generada correctamente: $OUT_ISO"
ls -lh "$OUT_ISO"

if [ -x "${REPO_DIR}/build/rufus_sonda_imagenes" ]; then
    echo ""
    echo "Verificando con rufus_sonda_imagenes:"
    "${REPO_DIR}/build/rufus_sonda_imagenes" "$OUT_ISO"
fi
