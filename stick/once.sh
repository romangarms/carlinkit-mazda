#!/bin/sh
# Stick-activated SSH + log capture. Everything lives in RAM or on the USB stick.
# Exits non-zero so the updater aborts before copying anything to flash.
U=/mnt/UPAN
L=$U/ssh.txt
echo 1 > /sys/class/gpio/gpio2/value 2>/dev/null   # red LED off = working
# settings.txt on the stick (docs/stick.md): "setting NAME on" succeeds if NAME is on, or missing and the default is on.
# The same function is in tools/desk.sh.
setting() { v=`tr -d '\r' < $U/settings.txt 2>/dev/null | tr 'A-Z' 'a-z' | sed -n "s/^[[:blank:]]*$1[[:blank:]]*=[[:blank:]]*\([a-z0-9]*\).*/\1/p" | tail -n 1`
  case "$v" in on|yes|1|true) return 0;; off|no|0|false) return 1;; esac; [ "$2" = on ]; }

# ---- A. Copy the test tools into RAM first (the car test below is time-critical at power-up) ----
for f in hu mitm desk.sh test.h264 encbench gauge doom ds1test; do
  [ -f $U/tools/$f ] && cp $U/tools/$f /tmp/$f && chmod 755 /tmp/$f
done

# ---- B. Car test: if the stick carries car_test.txt, run the in-car video test by itself ----
# Only useful when the stick is already in the dongle at power-up. It never restarts anything.
# A counter on the stick stops it after three unfinished runs in a row (no boot loops).
if [ -f $U/car_test.txt ] && [ -x /tmp/desk.sh ]; then
  c=`cat $U/car_attempts 2>/dev/null`; [ -n "$c" ] || c=0
  if [ $c -ge 3 ]; then
    echo "`date`: three car tests in a row did not finish - skipped. Delete car_attempts to re-arm." >> $U/car_skipped.txt
  else
    echo $((c+1)) > $U/car_attempts; sync; CAR=1
    # car mode keeps the stick read-only between desk.sh logsync's once-a-minute copies, so the reset borrows a moment
    (/tmp/desk.sh car > /dev/null 2>&1; sleep 45; /tmp/desk.sh onstick sh -c "echo 0 > $U/car_attempts") > /dev/null 2>&1 &
  fi
fi

# ---- B2. Encoder benchmark: if the stick carries bench.txt, time software H.264 encoding ----
# Takes about a minute, starting 20 s after the stick is read. The red LED is off while it runs.
# Results are appended to bench_result.txt; bench.txt is renamed so it runs once.
if [ -f $U/bench.txt ] && [ -f $U/tools/encbench ]; then
  cp $U/tools/encbench /tmp/encbench && chmod 755 /tmp/encbench
  (sleep 20; echo 1 > /sys/class/gpio/gpio2/value
   echo "== `date` uptime `cut -d' ' -f1 /proc/uptime` carplay session: `ls /tmp/RiddleBoxData/PHONE_DEVICE_TYPE 2>/dev/null | wc -l`" >> $U/bench_result.txt
   /tmp/encbench -o $U/bench.h264 >> $U/bench_result.txt 2>&1
   mv $U/bench.txt $U/bench_done.txt; sync
   echo 0 > /sys/class/gpio/gpio2/value) > /dev/null 2>&1 &
fi

# ---- B3. OBD test: if the stick carries obd_test.txt, talk to a Tactrix OpenPort 2.0 on the same hub ----
# Starts 40 s after the stick is read, keeps asking for up to 10 minutes until the engine computer
# answers, then polls for 30 s. Appends to obd_result.txt. Read-only OBD-II requests.
# Skipped while the live gauge is in use (it owns the adapter); gauge = off in settings.txt turns the gauge off.
if [ -f $U/obd_test.txt ] && [ -f $U/tools/optest ] && { [ ! -f $U/tools/gauge ] || ! setting gauge on; }; then
  cp $U/tools/optest /tmp/optest && chmod 755 /tmp/optest
  (sleep 40; echo "== `date` uptime `cut -d' ' -f1 /proc/uptime`" >> $U/obd_result.txt
   /tmp/optest -t 30 >> $U/obd_result.txt 2>&1; sync) > /dev/null 2>&1 &
fi

# ---- C. Keep CarPlay alive ----
# The aborted "update" leaves a marker in RAM. While it exists the dongle's phone-link
# launcher quits (at power-up it quits about a second after starting) and nothing starts
# it again, so the phone never links. Clear the marker once the updater has given up,
# and start the launcher again if it has quit.
(
  export PATH=/tmp/bin:$PATH LD_LIBRARY_PATH=/tmp/lib:/lib:/usr/lib
  i=0
  while [ $i -lt 90 ]; do
    sleep 1; i=$((i+1))
    [ "`cat /tmp/update_status 2>/dev/null`" = 3 ] && rm -f /tmp/update_status /tmp/update_progress
    if [ ! -e /tmp/update_status ] && [ -e /tmp/.CarPlay_daemon_started ] && ! ps | grep -q "[p]hone_link_deamon.sh CarPlay"; then
      rm -f /tmp/.CarPlay_daemon_started
      /script/phone_link_deamon.sh CarPlay start > /dev/console 2>&1 &
      echo "`cut -d' ' -f1 /proc/uptime`: phone-link launcher restarted" >> $U/linkfix.txt 2>/dev/null   # fails while read-only (car mode)
    fi
  done
) > /dev/null 2>&1 &

# Everything below is slow, so it runs in the background and the updater is released at once.
(
# ssh.txt and the start-up snapshot are written under desk.sh logsync's lock: car mode keeps the stick read-only
# outside its once-a-minute copies, and must not switch it while these files are open.
mkdir /tmp/stick.lock 2>/dev/null; LOCKED=$?
# ---- 1. SSH server (key-only, no passwords) ----
# Always made ready, started only if ssh = on in settings.txt; the SETTINGS screen can start or stop it later.
{
  echo "== start"; id
  mkdir -p /tmp/bin /tmp/root/.ssh
  cp $U/ssh/dropbear /tmp/bin/dropbear && chmod 755 /tmp/bin/dropbear
  # strip Windows line endings / BOMs / UTF-16 padding from the key file
  tr -d '\r\000\357\273\277\376\377' < $U/authorized_keys > /tmp/root/.ssh/authorized_keys
  chown -R 0:0 /tmp/root
  chmod 700 /tmp/root /tmp/root/.ssh; chmod 600 /tmp/root/.ssh/authorized_keys
  echo "keys: `grep -c '^ssh-\|^ecdsa-' /tmp/root/.ssh/authorized_keys` (`awk '{print $1}' /tmp/root/.ssh/authorized_keys | tr '\n' ' '`)"
  # point root's home at RAM without touching /etc on flash
  if ! grep -q ':/tmp/root:' /etc/passwd; then
    sed 's#:/root:#:/tmp/root:#' /etc/passwd > /tmp/passwd.ssh && mount -o bind /tmp/passwd.ssh /etc/passwd
    echo "passwd bind rc=$?"
  fi
  mount | grep -q devpts || { mkdir -p /dev/pts; mount -t devpts devpts /dev/pts; }
  if ! setting ssh on; then
    echo "RESULT: ssh is off in settings.txt"
  elif ! netstat -lnt | grep -q ':22 '; then
    /tmp/bin/dropbear -s -p 22 -r /etc/dropbear/dropbear_rsa_host_key -P /tmp/dropbear.pid
    echo "dropbear rc=$?"
    sleep 2
  fi
  if ! setting ssh on; then :
  elif netstat -lnt | grep -q ':22 '; then
    echo "RESULT: ssh listening on port 22"
  else
    echo "RESULT: ssh FAILED, starting telnet on port 23 as fallback"
    netstat -lnt | grep -q ':23 ' || telnetd -l /bin/sh -p 23
  fi
  netstat -lnt
} > $L 2>&1
sync

# ---- 2. Log capture: snapshot now, then keep following while the stick stays in ----
n=1; while [ -e $U/logs/$n ]; do n=$((n+1)); done
D=$U/logs/$n
mkdir -p $D
{
  cat /etc/software_version; echo; uptime; date
  dmesg > $D/dmesg.txt
  cp /tmp/ttyLog $D/ttyLog_at_insert.txt
  cp -r /tmp/RiddleBoxData $D/ 2>&1
  cp /tmp/.riddle.conf $D/riddle.conf 2>&1
  for f in screen_resolution screen_size screen_fps screen_dpi primary_input input_features iphone_work_mode wifi_status wifi_connection_list; do
    echo "$f: `cat /tmp/$f 2>/dev/null`"
  done
  ps; lsmod; ls -la /tmp /tmp/bin /tmp/lib /var/run
  echo "== usb devices (vendor:product, class, driver bound)"
  for d in /sys/bus/usb/devices/*; do
    [ -f $d/idVendor ] && echo "${d##*/}: `cat $d/idVendor`:`cat $d/idProduct` class=`cat $d/bDeviceClass` speed=`cat $d/speed` `cat $d/manufacturer 2>/dev/null` / `cat $d/product 2>/dev/null`"
    [ -f $d/bInterfaceClass ] && echo "${d##*/}:   interface class=`cat $d/bInterfaceClass` sub=`cat $d/bInterfaceSubClass` proto=`cat $d/bInterfaceProtocol` endpoints=`cat $d/bNumEndpoints` driver=`readlink $d/driver 2>/dev/null | sed 's#.*/##'`"
  done
} > $D/info.txt 2>&1
sync
[ $LOCKED = 0 ] && rmdir /tmp/stick.lock
# Desk use only (no car_test.txt): it syncs every 2 s, and a write cut short by the power going damages the stick's
# FAT. In car mode desk.sh logsync appends /tmp/ttyLog to logs/carN.log.ttylog once a minute instead.
# Paused while /tmp/quiet exists.
[ -n "$CAR" ] || (
  T=
  while [ -d $D ] && mount | grep -q " $U "; do
    if [ -e /tmp/quiet ]; then [ -n "$T" ] && { kill $T; T=; sync; }
    elif [ -z "$T" ] && touch $D/ttyLog_live.txt 2>/dev/null; then tail -n 0 -f /tmp/ttyLog >> $D/ttyLog_live.txt 2>/dev/null & T=$!
    fi
    sleep 2; [ -n "$T" ] && sync
  done
  [ -n "$T" ] && kill $T
) > /dev/null 2>&1 &

# ---- 3. Unpack the protected programs (needs this dongle's own hardware key) ----
# Works on copies in RAM; results go to the stick. Runs once: skipped if already done.
if [ -e $U/tools/upx ] && [ ! -e $U/unpacked/DONE ]; then
  mkdir -p /tmp/unp $U/unpacked
  cp $U/tools/upx /tmp/unp/upx && chmod 755 /tmp/unp/upx
  {
    ls -l /dev/hwaes
    for f in /usr/sbin/* /etc/boa/cgi-bin/*; do
      [ -f $f ] && [ ! -L $f ] || continue
      b=`basename $f`
      cp $f /tmp/unp/$b
      if /tmp/unp/upx -d /tmp/unp/$b > /tmp/unp/out.txt 2>&1; then
        cp /tmp/unp/$b $U/unpacked/$b && echo "OK   $b `wc -c < $f` -> `wc -c < /tmp/unp/$b`"
      else
        echo "skip $b: `tail -n 1 /tmp/unp/out.txt`"
      fi
      rm -f /tmp/unp/$b
    done
  } > $U/unpacked/unpack.txt 2>&1
  rm -rf /tmp/unp
  echo done > $U/unpacked/DONE
  sync
fi

echo 0 > /sys/class/gpio/gpio2/value 2>/dev/null   # red LED back on = finished
) > /dev/null 2>&1 &
exit 1
