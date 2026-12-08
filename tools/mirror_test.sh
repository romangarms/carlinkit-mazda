#!/bin/sh
# Mirroring test 2: with CarPlay up, stop the phone side, then have the pass-through act as "a phone just connected"
# and send a clip that carries its own SPS/PPS: first 1280x480, then 1040x480. Then put CarPlay back.
# Usage: mt2.sh [seconds per clip] [anything = start now instead of waiting for CarPlay to come up]
# Started from the MIRROR TEST screen (tools/screens.c) or by hand over SSH. Lives on the stick as mt2.sh.
# Desk: shows how the car-facing program reacts (its log). Parked car: shows what the Mazda does with it.
export PATH=/tmp/bin:/sbin:/usr/sbin:/bin:/usr/bin LD_LIBRARY_PATH=/tmp/lib:/lib:/usr/lib
U=/mnt/UPAN; n=1; while [ -e $U/logs/mirror$n.log ]; do n=$((n+1)); done; L=$U/logs/mirror$n.log
SHOW=${1:-10}
say(){ echo "[`cut -d' ' -f1 /proc/uptime` `date +%H:%M:%S`] $*" >> $L; sync; }   # sync every line: the dongle may reboot mid-test
cmd(){ echo "$*" > /tmp/mitm.cmd; i=0; while [ -e /tmp/mitm.cmd ] && [ $i -lt 20 ]; do usleep 100000; i=$((i+1)); done; [ -e /tmp/mitm.cmd ] && say "pass-through did not take: $*"; }
fake(){ # $1 = clip, $2 = width
  say "== fake connect, clip $1 as ${2}x480 for $SHOW s"
  cmd "send 2 0300000001000000"; cmd "send 3 07000000"; sleep 1; cmd send10; cmd "send 3 08000000"; usleep 300000
  cmd "clip $1 $2 480 30 $SHOW"; sleep $((SHOW+1))
  say "== fake unplug"; cmd "send 4"; sleep 4; }
say "== mirror test 2 start (show $SHOW s each)"
pidof mitm >/dev/null || { say "RESULT: the pass-through is not running - nothing done"; sync; exit; }
C=`cat /tmp/car.logpath`
i=0; [ -n "$2" ] && i=200; while [ $i -lt 150 ]; do [ -n "`pidof AppleCarPlay`" ] && grep -q "hub->HU type 0x03 len 4: 08000000" $C && break; sleep 2; i=$((i+1)); done
[ $i = 150 ] && { say "RESULT: CarPlay never started - nothing done"; sync; exit; }
[ -n "$2" ] || sleep 15; T=`wc -l < /tmp/ttyLog`; say "CarPlay is up; fakeiOSDevice=`pidof fakeiOSDevice`"
say "== stopping the phone side"; /script/phone_link_deamon.sh CarPlay stop >> $L 2>&1; sleep 5
cmd "hold 1"
fake $U/mirror_1280.h264 1280
fake $U/mirror_1040.h264 1040
cmd "hold 0"
say "fakeiOSDevice now=`pidof fakeiOSDevice || echo GONE`"
say "-- car-facing program's log during the test:"
sed -n "$((T+1)),\$p" /tmp/ttyLog | grep -a 'On_Phase\|VideoSource\|SPSPPS\|spspps\|VideoConfig\|Keyframe\|screen session\|ScreenSetup\|WTF\|ModePolicy\|Modes changed\|modesChanged\|Screen set\|decoder busy\|Frame Cache\|Send Open\|error\|fail' | grep -av iph_ctrl | awk '/WTF\?/{w++; if(w>3)next} {print}' | head -n 140 | cut -c1-200 >> $L
say "-- pass-through:"; grep -a "puppet" $C | tail -n 40 | cut -c1-160 >> $L
say "== starting the phone side again (tap the dongle on the phone to reconnect CarPlay)"
ps | grep -q '[p]hone_link_deamon.sh CarPlay' || (nohup /script/phone_link_deamon.sh CarPlay start > /dev/null 2>&1 &)
say "== done"; sync
