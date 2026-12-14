#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Normal launchd/IOKit discovery gets the first opportunity to adopt the
# interface. Start a missing daemon or restart one that failed to adopt it.
# The CoreWLAN job starts only after the current PID has read the driver.
say() {
  /usr/bin/logger -t sm8750-airportd-kick "$*"
  echo "sm8750-airportd-kick: $(/bin/date +%T) $*" > /dev/console 2> /dev/null
  echo "sm8750-airportd-kick: $(/bin/date +%T) $*"
}
case " $(/usr/sbin/sysctl -n kern.bootargs) " in
  *" sm8750-wifi-native-boot=1 "*) ;;
  *) exit 0 ;;
esac
boot=$(/usr/sbin/sysctl -n kern.bootsessionuuid) || exit 1
[ -n "$boot" ] || exit 1
marker=/var/run/sm8750-airportd-kick
[ "$(/bin/cat "$marker" 2>/dev/null)" != "$boot" ] || exit 0
# the controller answers and its interface has a name (the BSD name on Sm8750Wifi80211's interface child)
bsd=""
i=0
while [ $i -lt 600 ]; do
  tree=$(/usr/sbin/ioreg -l -r -c Sm8750Wifi80211 -d 2 2> /dev/null)
  if echo "$tree" | /usr/bin/grep -q '"sm8750-wifi-apple80211-answering"'; then
    bsd=$(echo "$tree" | /usr/bin/sed -n 's/.*"BSD Name" = "\(en[0-9]*\)".*/\1/p' | /usr/bin/head -1)
    [ -n "$bsd" ] && break
  fi
  sleep 1
  i=$((i + 1))
done
[ -n "$bsd" ] || exit 0
case "$(/usr/sbin/sysctl -n machdep.sm8750_wifi_apple80211 2> /dev/null)" in
[1-9]*) ;;
*) exit 0 ;;
esac
[ "$(/usr/sbin/sysctl -n machdep.sm8750_wifi_native_boot 2>/dev/null)" = 1 ] || exit 0
airportd_pid() {
  /bin/launchctl print system/com.apple.airportd 2>/dev/null |
    /usr/bin/awk '$1 == "pid" && $2 == "=" && $3 ~ /^[1-9][0-9]*$/ { print $3; exit }'
}
wait_for_adoption() {
  n=0
  while [ "$n" -lt "$1" ]; do
    pid=$(airportd_pid)
    adopted=$(/usr/sbin/ioreg -l -r -c Sm8750Wifi80211 -d 1 2>/dev/null |
      /usr/bin/awk '$1 == "\"sm8750-wifi-airportd-adopted\"" && $2 == "=" { print $3; exit }')
    if [ -n "$pid" ] && [ "$pid" = "$adopted" ]; then
      return 0
    fi
    sleep 1
    n=$((n + 1))
  done
  return 1
}
say "Sm8750Wifi80211 answers and its interface is $bsd (after ${i} s)"
mode=observed
if ! wait_for_adoption 10; then
  pid=$(airportd_pid)
  if [ -n "$pid" ]; then
    mode=restarted
    say "Sm8750WifiAirportdKickV1 restart-needed pid=$pid"
    /bin/launchctl kickstart -k system/com.apple.airportd >/dev/null 2>&1 || exit 1
  else
    mode=started
    say "Sm8750WifiAirportdKickV1 start-needed"
    /bin/launchctl kickstart system/com.apple.airportd >/dev/null 2>&1 || exit 1
  fi
  if ! wait_for_adoption 30; then
    say "Sm8750WifiAirportdKickV1 adoption-timeout mode=$mode"
    exit 1
  fi
fi
receipt=$(/usr/bin/mktemp /var/run/sm8750-airportd-kick.XXXXXXXX) || exit 1
if ! printf '%s\n' "$boot" > "$receipt" || ! /bin/mv -f "$receipt" "$marker"; then
  /bin/rm -f "$receipt"
  exit 1
fi
say "Sm8750WifiAirportdKickV1 complete mode=$mode pid=$pid"
# On first provisioning, the staged job may still be getting registered.
# kickstart without -k will never interrupt an already running fallback.
i=0
while [ "$i" -lt 30 ]; do
  if /bin/launchctl kickstart system/org.erhai.sm8750-wifi-join >/dev/null 2>&1; then
    say "Sm8750WifiAirportdKickV1 helper=started"
    exit 0
  fi
  sleep 1
  i=$((i + 1))
done
say "Sm8750WifiAirportdKickV1 helper=unavailable"
exit 1
