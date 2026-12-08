#!/bin/bash
# Build tools/airmirror.c (AirPlay screen-mirroring receiver) for the dongle: one static ARM program.
# It links UxPlay's lib/ (GPL-3.0), libplist, OpenSSL's libcrypto and Apple's Bonjour client stub, all fetched here.
#   tools/build_airmirror.sh        -> build/airmirror   (copy to prebuilt/ and to tools/ on the stick)
# Needs git, make, perl and python3 with `pip install ziglang`. OpenSSL takes a few minutes the first time.
set -e
cd "$(dirname "$0")/.."; ROOT=$PWD; B=$ROOT/build/ap; mkdir -p $B/obj; cd $B
printf '#!/bin/sh\nexec python3 -m ziglang cc -target arm-linux-musleabihf -mcpu=cortex_a7 "$@"\n' > zcc
printf '#!/bin/sh\nexec python3 -m ziglang ar "$@"\n' > zar
printf '#!/bin/sh\nexec python3 -m ziglang ranlib "$@"\n' > zranlib
chmod +x zcc zar zranlib

[ -d UxPlay ] || git clone -q --depth 1 https://github.com/FDH2/UxPlay.git
[ -d libplist ] || git clone -q --depth 1 https://github.com/libimobiledevice/libplist.git
# an old mDNSResponder: its client stub builds on plain Linux, and the wire protocol to the dongle's mdnsd has not changed
[ -d mDNSResponder ] || git clone -q --depth 1 -b mDNSResponder-878.270.2 https://github.com/apple-oss-distributions/mDNSResponder.git
[ -d openssl ] || git clone -q --depth 1 -b openssl-3.0.15 https://github.com/openssl/openssl.git

if [ ! -f openssl/libcrypto.a ]; then (cd openssl
  CC=$B/zcc AR=$B/zar RANLIB=$B/zranlib ./Configure linux-armv4 no-asm no-shared no-tests no-engine no-dso no-comp no-ui-console \
    no-module no-legacy no-ssl3 no-tls1 no-dtls no-srtp no-cms no-ts no-ocsp no-ct no-srp no-idea no-camellia no-seed no-aria \
    no-sm2 no-sm3 no-sm4 no-whirlpool no-rc2 no-rc4 no-rc5 no-md4 no-mdc2 no-bf no-cast no-des -Os > /dev/null
  make -j4 build_generated libcrypto.a > /dev/null); fi

CF="-O2 -DSTANDALONE -DTARGET_POSIX -D_LINUX -D_REENTRANT -D_LARGEFILE64_SOURCE -D_FILE_OFFSET_BITS=64 -DNOHOLD -DPLIST_210 -DPLIST_230 -w"
INC="-IUxPlay/lib -IUxPlay/lib/playfair -IUxPlay/lib/fairplay_v2 -IUxPlay/lib/llhttp -Ilibplist/include -Iopenssl/include -ImDNSResponder/mDNSShared"
for f in libplist/src/*.c libplist/libcnary/node.c libplist/libcnary/node_list.c; do
  ./zcc $CF -DHAVE_STRNDUP -DHAVE_GMTIME_R -DHAVE_LOCALTIME_R -DHAVE_TIMEGM -DHAVE_TM_TM_GMTOFF -DHAVE_STRPTIME -DPACKAGE_VERSION='"2.6.0"' -DLIBPLIST_STATIC \
    -Ilibplist/include -Ilibplist/src -Ilibplist/libcnary/include -c $f -o obj/pl_$(basename $f .c).o; done
for f in UxPlay/lib/*.c UxPlay/lib/playfair/*.c UxPlay/lib/fairplay_v2/*.c UxPlay/lib/llhttp/*.c UxPlay/lib/dns_sd/dns_sd.c; do
  ./zcc $CF $INC -c $f -o obj/ux_$(basename $f .c).o; done
for f in dnssd_clientstub dnssd_ipc dnssd_clientlib; do
  ./zcc -O2 -w -D_GNU_SOURCE -DNOT_HAVE_SA_LEN -DUSES_NETLINK -DHAVE_LINUX -DTARGET_OS_LINUX -DHAVE_IPV6=0 -DMDNS_UDS_SERVERPATH='"/var/run/mdnsd"' \
    -ImDNSResponder/mDNSShared -c mDNSResponder/mDNSShared/$f.c -o obj/md_$f.o; done
./zcc -O2 -Wall $INC -c $ROOT/tools/airmirror.c -o obj/airmirror.o
./zcc -static -s -o $ROOT/build/airmirror obj/airmirror.o obj/ux_*.o obj/pl_*.o obj/md_*.o openssl/libcrypto.a -lm -lpthread
ls -l $ROOT/build/airmirror
