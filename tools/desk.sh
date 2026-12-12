#!/bin/sh
# Desk test harness for the Carlinkit dongle. Everything here lives in RAM; a power cycle undoes it.
#   desk.sh record [seconds]          stand-in head unit records what the hub sends (default 300 s)
#   desk.sh inject [seconds] [file]   same, but the phone's video is replaced by an H.264 file
#   desk.sh car [seconds] [file] [show]  in the car (stick in before power-up): test clip on the real screen for [show] s
#   desk.sh pausetest                desk only: does borrowing the screen pause the phone's video, and what does it buy?
#   desk.sh apply                     after settings.txt changed: start or stop the SSH server and the AirPlay receiver
#   desk.sh tidy                      remove duplicate CarPlay launcher loops
#   desk.sh logsync <stick car log>   (car mode starts it) logs and fuel totals to the stick once a minute; read-only between
#   desk.sh onstick <command...>      run a command with the stick writable for a moment (under logsync's lock)
#   desk.sh stop                      stop the test and give the socket back to the real fakeiOSDevice
#   desk.sh status
T=/tmp
# settings.txt on the stick (docs/stick.md): "setting NAME on" succeeds if NAME is on, or missing and the default is on
setting() { v=`tr -d '\r' < /mnt/UPAN/settings.txt 2>/dev/null | tr 'A-Z' 'a-z' | sed -n "s/^[[:blank:]]*$1[[:blank:]]*=[[:blank:]]*\([a-z0-9]*\).*/\1/p" | tail -n 1`
  case "$v" in on|yes|1|true) return 0;; off|no|0|false) return 1;; esac; [ "$2" = on ]; }
# AirPlay screen-mirroring receiver (tools/airmirror.c, docs/airplay.md), after $1 seconds: the phone sees "Mazda Mirror"
# under Screen Mirroring; picking it puts the phone's screen on the car's display until mirroring is stopped on the phone
# (or the hang-up button is held). 1040x720 is asked for because the Mazda shows the middle 1280x480 of whatever it gets
# and a landscape iPhone screen then arrives as 1040x478. The key lives on the stick and the port is fixed, so the phone
# sees the same receiver every boot; -e logs what the phone asks for until mirrored video flows. The MIRROR screen stops
# CarPlay first: iOS will not mirror during CarPlay.
start_mirror() {
  [ -f /mnt/UPAN/tools/airmirror ] || return 1
  cp /mnt/UPAN/tools/airmirror $T/airmirror && chmod 755 $T/airmirror
  CL=`cat $T/car.logpath 2>/dev/null`; ML=$T/airmirror.log; [ -d /mnt/UPAN/logs ] && [ -n "$CL" ] && ML=${CL%.log}.mirror.log
  [ -f $T/log/direct ] || { [ -d $T/log ] && ML=$T/log/mirror.log && CL=$T/log/car.log; }
  MK=$T/airmirror.pem; [ -d /mnt/UPAN/logs ] && MK=/mnt/UPAN/airmirror.pem
  # A stale binary that does not know a flag prints its usage and exits (logs/car54, car55): say so in the car log too
  (sleep $1; nohup nice -n 5 $T/airmirror -n "Mazda Mirror" -s ${MIRROR_SIZE:-1040x720} -S $T/mirror.sock -k $MK -p 39300 -e -t ${SECS:-0} >> $ML 2>&1 &
   sleep 5; pidof airmirror > /dev/null || { M="desk.sh: airmirror exited within 5 s of starting, so there is no AirPlay receiver; see $ML"; echo "$M" >> $ML; [ -n "$CL" ] && echo "$M" >> $CL; }) &
}
case "$1" in
record|inject)
  SECS=${2:-300}; VID=${3:-$T/test.h264}
  $0 stop quiet
  rm -f /tmp/update_status /tmp/update_progress $T/hu_video.h264
  FP=`pidof fakeiOSDevice`
  if [ -n "$FP" ]; then PP=`awk '{print $4}' /proc/$FP/stat`; kill -STOP $PP; echo $PP > $T/desk.stopped; kill $FP; sleep 0.4; fi
  wc -l < /tmp/ttyLog > $T/desk.l0
  if [ "$1" = inject ]; then
    (nohup $T/hu -F -F -p /var/run/phonemirror.real -t $SECS > $T/hu.log 2>&1 &)
    sleep 0.5
    (nohup $T/mitm -v $VID -a 60 -t $SECS > $T/mitm.log 2>&1 &)
  else
    (nohup $T/hu -F -F -t $SECS > $T/hu.log 2>&1 &)
  fi
  # stop the recording before the RAM disk fills
  (nohup sh -c 'while pidof hu >/dev/null; do s=`ls -l /tmp/hu_video.h264 2>/dev/null | awk "{print \\$5}"`; [ "${s:-0}" -gt 30000000 ] && killall hu mitm; sleep 2; done' >/dev/null 2>&1 &)
  # the hub normally keeps exactly one CarPlay launcher alive; only start one if there is none
  ps | grep -q "[p]hone_link_deamon.sh CarPlay" || (nohup /script/phone_link_deamon.sh CarPlay start > /dev/console 2>&1 &)
  sleep 5; $0 tidy; $0 status ;;
car)
  # In the car, WITHOUT restarting anything: the stick must be in the dongle when it powers up.
  # This waits for the car-facing program to create its socket, slips the pass-through in front of it
  # before the hub connects, shows the test clip for a while once CarPlay is on screen, then hands the
  # picture back to the phone. (Restarting the car-facing program while a car is attached reboots the dongle.)
  # SECS = 0: no time limit. When mitm stops, the hub loses its socket and the dongle reboots, so car mode must outlive
  # the drive (a 3600 s limit rebooted it at 11:01 on 2026-12-12, an hour after it powered up with the car off).
  SECS=${2:-0}; VID=${3:-$T/test.h264}; SHOW=${4:-0}
  # SHOW = seconds of automatic demo once CarPlay is up; 0 = none, the hang-up button toggles instead
  AFTER=150; [ "$SHOW" = 0 ] && { AFTER=999999999; SHOW=1; }
  L=$T/car.log; [ -d /mnt/UPAN/logs ] && { n=1; while [ -e /mnt/UPAN/logs/car$n.log ]; do n=$((n+1)); done; L=/mnt/UPAN/logs/car$n.log; }
  echo $L > $T/car.logpath
  # The programs log to RAM ($T/log) and logsync copies that to the stick: a file held open for writing would keep
  # the stick from going read-only while the engine is off, and Linux marks a FAT stick "not properly unmounted" from
  # mount until it is read-only or unmounted (Windows then offers to repair it). Straight to the stick, as before,
  # if this BusyBox's tail cannot start at a byte offset.
  GL=$T/gauge.log; [ -d /mnt/UPAN/logs ] && GL=${L%.log}.gauge.log
  mkdir -p $T/log; rm -f $T/log/direct; printf abc > $T/log/t
  if [ "$L" != $T/car.log ] && [ "`tail -c +2 $T/log/t 2>/dev/null`" = bc ]; then
    SL=$L; L=$T/log/car.log; GL=$T/log/gauge.log; : > $L; : > $GL; : > $T/log/mirror.log
    (nohup $0 logsync $SL > /dev/null 2>&1 &)
  else touch $T/log/direct; fi
  S=/var/run/phonemirror
  {
  echo "== car mode start `date` uptime=`cut -d' ' -f1 /proc/uptime` secs=$SECS show=$SHOW"
  ino0=`ls -i $S 2>/dev/null | awk '{print $1}'`
  if [ -n "$ino0" ] && [ -z "$FORCE" ]; then
    echo "the socket already exists, so the hub is already connected - not touching anything."
    echo "For the car test, plug the stick in BEFORE powering the dongle."
    sync; exit 1
  fi
  # mitm -W waits for the car-facing program's socket itself and takes its place the instant it appears. (A shell
  # loop polling for it lost the race with the hub about one boot in ten; nothing of ours worked until a replug.)
  # -N holds back the car's turn-by-turn claim (the "navigation quits" bug); nav_fix = off in settings.txt turns that off
  NF="-N"; setting nav_fix on || NF=""
  (nohup $T/mitm -W 120 -T $NF -L $T/gauge.sock -M $T/mirror.sock -R -l $S -u $S.real -v $VID -a $AFTER -d $SHOW -t $SECS >> $L 2>&1 &)
  # live gauge screen (tools/gauge.c): shown by the toggle in place of the clip. gauge = off in settings.txt disables it.
  # gauge reads settings.txt itself too (fuel_background) and rewrites it from its SETTINGS screen.
  if [ -x $T/gauge ] && setting gauge on; then
    NI=""; nice -n 10 true 2>/dev/null && NI="nice -n 10"
    TW=""; [ -f $T/log/direct ] || TW="-tw $T/log/trips.txt"          # fuel totals to RAM; logsync copies them
    (nohup $NI $T/gauge -s $T/gauge.sock ${GAUGE_FPS:+-f $GAUGE_FPS} $TW >> $GL 2>&1 &)   # frame rate: fps in settings.txt; GAUGE_FPS overrides
  fi
  # AirPlay receiver 25 s later, unless airplay = off in settings.txt
  setting airplay on && start_mirror 25
  i=0; while [ $i -lt 240 ] && ! grep -q "took the place\|nothing changed" $L; do usleep 500000; i=$((i+1)); done
  sleep 6
  grep -q "hub connected" $L && echo "RESULT: hub is connected through the pass-through" || echo "RESULT: hub has not connected through the pass-through yet (it may have connected directly first)"
  } >> $L 2>&1
  sync
  # the dongle's own log next to ours: logsync appends all of it once a minute. Only when logging straight to the
  # stick (no logsync): snapshots of it at 90 s and 4 minutes, not while /tmp/quiet exists.
  TL=`cat $T/car.logpath`.ttylog
  [ "$TL" = $T/car.log.ttylog ] || [ ! -f $T/log/direct ] || (nohup sh -c "k=0; while [ \$k -lt 40 ]; do sleep 6; k=\$((k+1)); [ \$k = 15 ] && [ ! -e /tmp/quiet ] && tail -n 6000 /tmp/ttyLog > $TL && sync; done; [ -e /tmp/quiet ] || { tail -n 9000 /tmp/ttyLog > $TL; sync; }" >/dev/null 2>&1 &)
  tail -n 4 $L ;;
logsync)
  # The stick is read-only nearly all the time: a write cut short by the power going (the car switched off, the
  # stick pulled) damages its FAT (docs/stick.md). Once a minute it is made writable for a moment: what the programs
  # added to their logs in RAM ($T/log) is appended, the dongle's own log (/tmp/ttyLog) likewise, the fuel totals
  # are copied if they changed, everything is synced, and the stick goes read-only again, which also marks it cleanly
  # unmounted. While /tmp/quiet exists (gauge: the engine stopped, or EJECT) one last copy is made at once, then
  # nothing until it goes; /tmp/stick_safe says that last copy is done and the stick is read-only. Anyone else who
  # must write (gauge's SETTINGS, once.sh) takes the same lock, /tmp/stick.lock, through "desk.sh onstick".
  U=/mnt/UPAN; SL=$2; B=${2%.log}; LK=/tmp/stick.lock; ro=0; held=0; last=-999; tried=-999; busy=0; o1=0; o2=0; o3=0; o4=0; o5=0
  rm -f /tmp/stick_safe
  up() { cut -d. -f1 /proc/uptime; }
  note() { echo "[logsync `date +%H:%M:%S`] $*" >> $T/log/car.log; }
  # append what $1 gained since offset $3 to $2; a RAM copy ($4 empty) starts over past 2 MB, /tmp/ttyLog is not ours
  cp1() { [ -f $1 ] || return 0; eval o=\$$3; [ `wc -c < $1` -lt $o ] && o=0
    tail -c +$((o+1)) $1 > $T/log/chunk; n=`wc -c < $T/log/chunk`
    [ $n -gt 0 ] && { cat $T/log/chunk >> $2 || return 1; }
    o=$((o+n)); [ -z "$4" ] && [ $o -gt 2000000 ] && { : > $1; o=0; }; eval $3=$o; }
  toro() { if mount -o remount,ro $U 2>/dev/null; then ro=1; busy=0; return 0; fi; ro=0
    [ $busy = 0 ] && { busy=1; note "the stick cannot go read-only; programs with files open on it:"
      for p in /proc/[0-9]*; do ls -l $p/fd 2>/dev/null | grep -q "$U" && note "  ${p#/proc/}: `tr '\0' ' ' < $p/cmdline`"; done; }
    return 1; }
  flush() { mkdir $LK 2>/dev/null || return 1; tried=`up`
    if mount -o remount,rw $U 2>/dev/null; then ro=0
      cp1 $T/log/car.log $SL o1 && cp1 $T/log/gauge.log $B.gauge.log o2 && cp1 $T/log/mirror.log $B.mirror.log o3 && cp1 $T/log/ds1.log $B.ds1.log o5 && cp1 /tmp/ttyLog $B.log.ttylog o4 keep
      [ -f $T/log/trips.txt ] && ! cmp -s $T/log/trips.txt $U/trips.txt && cp $T/log/trips.txt $U/trips.txt.new && mv $U/trips.txt.new $U/trips.txt
      sync
    fi
    toro; r=$?; rmdir $LK; return $r; }
  note "the stick is written once a minute, read-only in between"
  while mount | grep -q " $U "; do
    t=`up`
    [ -d $LK ] && [ -n "`find $LK -maxdepth 0 -mmin +3 2>/dev/null`" ] && { rmdir $LK; note "removed a lock older than 3 minutes"; }
    if [ -e /tmp/quiet ]; then
      [ $held = 0 ] && [ $((t-tried)) -ge 3 ] && { note "quiet: last copy now, then read-only until the engine runs (or EJECT is undone)"
        flush && { held=1; touch /tmp/stick_safe; }; }
    else
      [ $held = 1 ] && { held=0; rm -f /tmp/stick_safe; note "writes resume, once a minute"; }
      if [ $((t-last)) -ge 60 ]; then flush && last=$t || last=$((t-55))      # failed: again in 5 s
      elif [ $ro = 0 ] && [ $((t-tried)) -ge 5 ] && mkdir $LK 2>/dev/null; then tried=$t; toro; rmdir $LK; fi
    fi
    sleep 1
  done ;;
onstick)
  # desk.sh onstick <command...>: run it with the stick writable, under logsync's lock, then put the stick back as it
  # was (read-only in car mode) after a sync. Waits up to 10 s for the lock.
  shift; U=/mnt/UPAN; LK=/tmp/stick.lock; i=0
  while ! mkdir $LK 2>/dev/null; do i=$((i+1)); [ $i -gt 20 ] && { echo "onstick: the stick is busy"; exit 1; }; usleep 500000; done
  wasro=0; mount | grep " $U " | grep -q "[(,]ro[,)]" && { wasro=1; mount -o remount,rw $U; }
  "$@"; r=$?; sync
  [ $wasro = 1 ] && mount -o remount,ro $U
  rmdir $LK; exit $r ;;
pausetest)
  # DESK ONLY (it stops the car-facing program). Does "borrowing" the screen make the phone stop sending
  # video, and how much encoding speed does that buy? Connect the phone to CarPlay when it says so.
  O=$T/pausetest.txt; [ -d /mnt/UPAN/logs ] && O=/mnt/UPAN/pausetest.txt
  [ -x $T/encbench ] || { echo "no /tmp/encbench (is the stick in?)"; exit 1; }
  $0 record 400 > /dev/null 2>&1
  echo "Connect the phone to CarPlay now (waiting up to 3 minutes for its video)..."
  i=0; while [ $i -lt 180 ]; do [ -s $T/hu_video.h264 ] && break; sleep 1; i=$((i+1)); done
  [ -s $T/hu_video.h264 ] || { echo "no phone video arrived; stopping"; $0 stop quiet; exit 1; }
  echo "Video is arriving. Testing for about 50 seconds; leave the phone alone."; sleep 8
  sz() { ls -l $T/hu_video.h264 | awk '{print $5}'; }
  # ask the phone for a full picture twice a second, so "is it still sending?" has a clear answer
  phase() { a=`sz`; (j=0; while [ $j -lt 20 ]; do echo "8 0c000000" > $T/hu.cmd; usleep 500000; j=$((j+1)); done) &
            if [ -n "$2" ]; then e=`$T/encbench -q -s 5 | grep "fastest settings"`; else sleep 10; e=""; fi; wait; b=`sz`
            echo "$1: phone sent $(( (b-a)/1024 )) KB of video in ~10 s. $e"; }
  { echo "== pause test `date`"
    phase "1. phone video flowing " bench
    echo "16 03000000f4010000000000000000000000000000000000000000000000000000000000000000000000000000" > $T/hu.cmd; sleep 3
    phase "2. screen borrowed      " bench
    echo "16 04000000f4010000000000000000000000000000000000000000000000000000000000000000000000000000" > $T/hu.cmd; sleep 4
    phase "3. screen given back    "
    echo "-- stand-in log: mode messages"; grep "screen owner\|injected type\|changeModes" $T/hu.log | tail -12
  } 2>&1 | tee -a $O
  $0 stop quiet > /dev/null 2>&1; sync; echo "Done. Result saved to $O" ;;
apply)
  # The SETTINGS screen (gauge) runs this after rewriting settings.txt. The SSH server and the AirPlay receiver follow
  # the file at once; the other settings count from the next start. Stopping SSH leaves open sessions running.
  if setting ssh on; then
    if ! netstat -lnt | grep -q ':22 ' && [ -x /tmp/bin/dropbear ]; then
      /tmp/bin/dropbear -s -p 22 -r /etc/dropbear/dropbear_rsa_host_key -P /tmp/dropbear.pid && echo "apply: SSH server started"; fi
  elif [ -f /tmp/dropbear.pid ]; then kill `cat /tmp/dropbear.pid` 2>/dev/null; rm -f /tmp/dropbear.pid; echo "apply: SSH server stopped"; fi
  if setting airplay on; then pidof airmirror > /dev/null || { start_mirror 0 && echo "apply: AirPlay receiver started"; }
  elif pidof airmirror > /dev/null; then killall airmirror; echo "apply: AirPlay receiver stopped"; fi ;;
tidy)
  # The hub can leave old CarPlay launcher loops running after the head-unit side reconnects; several
  # at once fight over the phone. Keep the newest, stop the rest together with the helper each started.
  keep=`ps | grep '[p]hone_link_deamon.sh CarPlay' | awk '{print $1}' | sort -n | tail -n 1`
  n=0
  for l in `ps | grep '[p]hone_link_deamon.sh CarPlay' | awk '{print $1}'`; do
    [ "$l" = "$keep" ] && continue
    kill $l 2>/dev/null; n=$((n+1))
  done
  # if anything was removed (or helpers have piled up), restart the helpers; the surviving loop brings one back
  if [ $n -gt 0 ] || [ `pidof ARMiPhoneIAP2 | wc -w` -gt 1 ]; then killall ARMiPhoneIAP2 AppleCarPlay 2>/dev/null; sleep 2; fi
  echo "CarPlay launchers now: `ps | grep -c '[p]hone_link_deamon.sh CarPlay'`  helpers: `pidof ARMiPhoneIAP2 | wc -w`" ;;
stop)
  killall hu mitm gauge 2>/dev/null; sleep 1.5
  [ -S /var/run/phonemirror.real ] && [ ! -S /var/run/phonemirror ] && mv /var/run/phonemirror.real /var/run/phonemirror
  for p in `pidof ARMadb-driver`; do grep -q "State:.*T" /proc/$p/status 2>/dev/null && kill -CONT $p; done
  rm -f $T/desk.stopped /tmp/update_status
  [ "$2" = quiet ] || { sleep 8; $0 tidy; $0 status; } ;;
status)
  echo "stand-in: `pidof hu || echo no`   pass-through: `pidof mitm || echo no`   fakeiOSDevice: `pidof fakeiOSDevice || echo no`"
  echo "CarPlay launchers: `ps | grep -c '[p]hone_link_deamon.sh CarPlay'`   AppleCarPlay: `pidof AppleCarPlay || echo no`"
  ls -l $T/hu_video.h264 2>/dev/null | awk '{print "recording:", $5, "bytes"}'
  grep -v 'data\[' $T/hu.log 2>/dev/null | grep -i 'session\|owner\|changeModes\|VideoFrame #[1-3] \|done' | tail -n 6 | cut -c1-110
  [ -f $T/mitm.log ] && tail -n 3 $T/mitm.log | cut -c1-110
  CL=`cat $T/car.logpath 2>/dev/null`; [ -f $T/log/car.log ] && [ ! -f $T/log/direct ] && CL=$T/log/car.log
  [ -n "$CL" ] && tail -n 8 $CL | cut -c1-120 ;;
*) sed -n '2,11p' $0 ;;
esac
