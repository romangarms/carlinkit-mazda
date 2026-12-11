#!/bin/bash
# Build the stick's "update" image from stick/once.sh. The image holds nothing but tmp/once.sh;
# once.sh exits non-zero, so the dongle's updater aborts before copying anything to flash.
# Needs: bash, tar, openssl, python3. Output: build/U2W_AUTOKIT_Update.img
set -e
cd "$(dirname "$0")/.."; mkdir -p build
${PYTHON:-python3} - <<'PY'
import tarfile, io, gzip
data = open('stick/once.sh', 'rb').read().replace(b'\r\n', b'\n')
buf = io.BytesIO()
with gzip.GzipFile(fileobj=buf, mode='wb', mtime=0) as gz:
    with tarfile.open(fileobj=gz, mode='w', format=tarfile.USTAR_FORMAT) as t:
        for name, typ in (('./', tarfile.DIRTYPE), ('./tmp/', tarfile.DIRTYPE)):
            i = tarfile.TarInfo(name); i.type = typ; i.mode = 0o755; t.addfile(i)
        i = tarfile.TarInfo('./tmp/once.sh'); i.size = len(data); i.mode = 0o755; t.addfile(i, io.BytesIO(data))
open('build/update.tar.gz', 'wb').write(buf.getvalue())
PY
bash stick/imgtool.sh enc build/update.tar.gz build/U2W_AUTOKIT_Update.img
rm build/update.tar.gz
ls -l build/U2W_AUTOKIT_Update.img
