#!/bin/bash
# Encrypt or decrypt a Carlinkit update image (U2W_AUTOKIT units).
#   imgtool.sh enc update.tar.gz U2W_AUTOKIT_Update.img
#   imgtool.sh dec U2W_AUTOKIT_Update.img update.tar.gz
# Format: tar.gz, AES-128-CBC, no padding, key = IV. Bytes past the last full 16-byte block are
# left unencrypted. Images are not signed. Other models use other keys (see docs/device.md).
set -e
KEY=${CARLINKIT_KEY:-CarPlay5KBP6ClJv}
K=$(printf '%s' "$KEY" | od -A n -t x1 | tr -d ' \n'); m=-d; [ "$1" = enc ] && m=-e
s=$(wc -c < "$2" | tr -d ' '); r=$((s%16)); t=$((s-r))
head -c $t "$2" | openssl enc $m -aes-128-cbc -nopad -K $K -iv $K > "$3"
[ $r -ne 0 ] && tail -c $r "$2" >> "$3"; true
