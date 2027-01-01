#!/proc/boot/ksh
# Starts BB10 on the runtime with BlackBerry's own programs. Hardware services are left out. "boot.sh STEP..." runs only those steps.
export SYSNAME=nto TERM=ansi HOME=/var PATH=/proc/boot:/base/bin:/base/sbin:/base/usr/bin:/base/usr/sbin LD_LIBRARY_PATH=/gpu:/proc/boot:/base/lib:/base/usr/lib:/base/lib/dll:/base/usr/lib/qt4/lib LIBC_STRINGS=krait MALLOC_ARENA_SIZE=16384
export BASEFS=/base TMPDIR=/var/tmp LOGDIR=/var/log STDIO_DEFAULT_BUFSIZE=8192 LIBIMG_CFGFILE=/etc/system/config/img.conf LOCFILE=/usr/share/locale/locale.file PYTHONHOME=/usr:/usr QT_LIB_PATH=/base/usr/lib/qt4/lib QT_PLUGIN_PATH=/base/usr/lib/qt4/plugins QML_IMPORT_PATH=/base/usr/lib/qt4/imports
W=${SCREEN_W:-1440} H=${SCREEN_H:-1440}
log() { print "[boot] $SECONDS s: $1"; }
step_logging() { slogger2 -U 26:25 -g 37 & slogger -U 25:25 -s2048k & pipe -U 36:36; qon -d mq -U 415:415 & waitfor /dev/slog2/info 5; waitfor /dev/slog 5; }
step_pps() {
  # Settings are written to storage after 3 s, not the phone's 5 minutes: here the app can be stopped at any moment.
  [ -d /var/run/pps ] || mkdir -p /var/run/pps
  pps -U 339:86 -C -l 2 -t 3000 -T 60000 -p /var/pps -D /var/run/pps -A /base/etc/pps.conf 2>/dev/null; waitfor /pps 30
}
step_screen() { screen -U 311:311,25,113,435,312 >/dev/null & waitfor /dev/screen 10; }
step_power() { mkdir -p /pps/system/quip_public; echo quip_is_enabled::false >> /pps/system/quip_public/status; powerman -U 0 /proc/boot/windermere.pm & waitfor /dev/power/mgr 5; }
# perimeter_mgr needs the phone's encryption hardware. This is what it reports for a phone with no password and no work space.
step_perimeter() { P=/pps/system/perimeter/settings/1000-personal; mkdir -p $P; print "perimeter_pw_creation::0\nperimeter_corporate_liable::0" >> $P/settings; touch $P/policy      # the launcher asks for it; were it missing, bslauncher would get the question while waiting for the launcher
  sleep 1000000000 0<>"/pps/services/authentication/control?server" & }
step_input() { LD_PRELOAD=/gpu/libbb-input.so sleep 1000000000 & }
step_authman() { authman -U 505; waitfor /dev/authman 10; }
# Text input: the service that knows languages and spelling, and the framework that apps connect to. keyboard-imf, an older interface, is only for touch-only phones.
# They have to run before the launcher, which loads Search in advance.
step_text() {
  # Text input waits until BlackBerry's installer has verified the language's package: until then the touch keyboard says
  # "Loading Language" and a phone with keys ignores them. No installer runs here, so its answer is given for it.
  # Requests are saved with their answers, and one answered in an earlier start would never be answered again: remove them first.
  rm -f /pps/system/installer/upd/current/*_imfVerifyRequest
  # Languages saved before they were verified stay that way at every later start, and no key is ever accepted: begin those anew.
  O=/pps/services/input/options; [ -e $O ] && case "$(<$O)" in *verification_status::success*) ;; *) rm -f $O;; esac
  { while :; do for r in /pps/system/installer/upd/current/*_imfVerifyRequest; do [ -e "$r" ] && case "$(<$r)" in *result::*) ;; *action::verify*) print 'result::success' >> "$r";; esac; done; sleep 2; done & }
  export MALLOC_ARENA_CACHE_MAXSZ=2000000; mkdir -p /accounts/1000/_startup_data/sys/input; MALLOC_ARENA_SIZE=131072 input_service -U 215:215,1005,1205 >/dev/null 2>&1 & waitfor /dev/inputsys 5
  imfwk -U 115:115 >/dev/null 2>&1 & waitfor /dev/input 5
  # A phone's set-up chooses the first language. With none, Tutorials crashes.
  { n=0; while [ $((n += 1)) -lt 40 ]; do case "$(cat /pps/services/input/options)" in *'active_lang_layouts:json:[{'*) break;; *active_lang_layouts:json:*) print 'languages.active_lang_layouts:json:[{"locales":["en_US"],"layout_id":"QWERTY","layout_text":"QWERTY"}]' >> /pps/services/input/options; break;; esac; sleep 1; done; } &
}
# "Share" menus and notifications.
step_apps() { on -d -u 417:417,200,1000,1001,1200,1201 menu-service; }
# Contacts, calendar and messages: BlackBerry's PIM service, which runs on Python 3.2. The first start creates the built-in accounts.
step_pim() {
  export PIM_CONFIGURATION=default PIM_THROTTLE_START_PERIOD=300 PIM_MUTEX_LOCK=TRUE PYTHON_FORCE_PYC_PRIORITY_LOAD=1 PYTHONPATH=/base/usr/lib/pim.zip:/base/usr/lib/pim.zip/pim/dependencies:/base/usr/lib:/base/usr/lib/pim/dependencies
  A=/accounts/1000 I=/accounts/1000/_startup_data/sysdata/pim/init U=202:200,320,555,1000,1001,1002,1006,1007,1008,1200,1201,1202,1206,1207,1208,750,751,441,400
  waitfor /pps/services/alarm/control 20; waitfor /pps/services/certmgr_server/control 20
  if [ ! -e $I-complete ]; then
    mkdir -p $A/_startup_data/pimdata/{notebooks,bbm,events/sys.pim.calendar-settings,messages,contacts/sys.pim.contacts-settings,contacts/sys.pim.contacts} $A/_startup_data/sysdata/pim/{analytics,db}
    for n in 1 2 3 4 5 6 8 13 17 18 19 22 31 77 99 199 200 201; do mkdir -p $A/_startup_data/sysdata/pim/storage/$n/ssl; done
    for s in pimdata sysdata/pim; do for d in _startup_data _operational_data _queue_data; do [ -L $A/$s/$d ] || ln -s $A/$d/$s $A/$s/$d; chown -Rh 202:200 $A/$d/$s; done; done
    on -p 9 -u$U python3.2 -W ignore:XX_SERVICE_pim -m pim.services.piminit -o Base Phone > $I-inprogress 2>&1 && mv $I-inprogress $I-complete
    print "restoreID:$(date -t)" > $A/pimdata/_startup_data/init-restore; print "migrated:$(date -t)" > $A/pimdata/_startup_data/init-migrated; chown 202:200 $A/pimdata/_startup_data/init-*; chown -Rh 202:200 /pps/services/pim
  fi
  on -p 12 -u$U -e LD_PRELOAD=/base/usr/lib/pim/dependencies/pim_preload.so python3.2 -W ignore:XX_SERVICE_pim -m pim.services.pimmain > /dev/slog2/stdout/pimcore 2> /dev/slog2/stderr/pimcore &
}
# Starts BlackBerry's background services (phone, places, search, accessibility...) when an app first asks for one.
step_ondemand() {
  waitfor /pps/services/launcher/control 20; mkdir -p /var/log/bslauncher
  touch /pps/services/search/settings; chown 386:50 /pps/services/search/settings      # made by bslauncher it would be root's, and the search service could not open it
  # The system's own services may start (0x7d), those inside app packages (0x02) not: BBM would wait for its core for ever, and consumer BBM closed in 2019.
  # wireless_manager is registered for two objects but only ever offers the second. Settings would wait for the first for ever.
  sed 's|"(p664)/pps/services/wireless_manager/control",||' /etc/bslauncher.cfg > /var/etc/bslauncher.cfg
  on -d -p 12 /base/usr/sbin/bslauncher -o 0x7d -d /services -c /var/etc/bslauncher.cfg -l /var/log/bslauncher/log.txt
  # While registering it makes these objects root's, and the services themselves could no longer open them. Back to the owners in pps.conf.
  { waitfor /sys/csm/search/default 10; sleep 1; cd /pps/services; chown 385:385 wireless_manager/control rum/vpnac/control; chown 330:330 geolocation/geomonitor/control; chown 221:221 miracast/control; chown 235:236 credmgr.entr/control; chown 235:235 credmgr/control; } >/dev/null 2>&1 &
}
# Services behind the home screen: settings, clock and alarms, then certificates, which Settings and the mail service wait for.
step_core() {
  mkdir -p /pps/system/nvram; [ -n "$TOUCH" ] && ID=0x8700240a || ID=0x87002c0a      # Z10 (STL100-2) or Passport: BB10 looks up its keys by this
  print "HardwareID::$ID\nPIN::00000000\nECID::0\nBSN::0" >> /pps/system/nvram/deviceinfo
  [ -n "$PHONE_TZ" ] && { print "_CS_TIMEZONE::$PHONE_TZ" >> /pps/services/confstr/_CS_TIMEZONE; print "tzDatabaseId::$PHONE_TZ" >> /pps/system/settings; }
  coreServices2 -U30:0,22,31,88,100,335,361,368,1000,1001,1002,1200,750,751 -S31:32 -M32:32 & waitfor /pps/services/deviceproperties 10
  if [ -n "$TOUCH" ]; then P=kingna M=Z10 N=STL100-2; else P=windermere M=Passport N=SQW100-1; fi
  { cat /base/etc/system/deviceproperties/$P.public; print "screen_res::${W}x${H}\ndefaultTheme::white\ndu::12\nwlan_standard::wifi\nmodelname::$M\nmodelfullname::BlackBerry $M\nmodelnumber::$N\nmodelfamily::$M\nhardwareid::$ID"; } >> /pps/services/deviceproperties      # without a theme every Cascades program crashes
}
step_certs() {
  /base/usr/sbin/certmgr_pps & waitfor /pps/services/certmgr/control 10; authctl defapp 110 110 sys.service.certmgr sys sys 0 access_smart_card access_ema
  certmgr_server -U 110:110,1002,1007,1008,1202,1207,1208 >/dev/null 2>&1 & waitfor /pps/services/certmgr_server/control 10
}
step_launcher() {
  C=/pps/system/navigator/config; WP=/usr/share/wallpaper/${H}x${W}
  # The Passport takes swipes from the strip under the display from its touch keyboard. Here they are ordinary touches, so switch that strip on.
  K=keyboardtouch_phone_hi_res; [ -n "$TOUCH" ] && K=fulltouch_phone      # the Z10's own; "hi_res" full touch is the 1080x1920 Z30's
  { grep -v input_bezel /base/usr/hmi/sys.navigator/config/device_${K}.conf; print "input_bezel_bottom_enabled=1"; } > /var/etc/homescreen.conf
  print "device_width::$W\ndevice_height::$H\nrotation_enabled::false\nlock_rotation::1\nautorun::0\nfadeout_timer::0\ntutorials_done_binary_code:n:63\ndefault_wallpaper::$WP/BB_Pattern_Dark.png\ndefault_work_wallpaper::$WP/BB_Pattern_Work.png" >> $C
  qon -d -p 12 launcher -U 89:0,1000,1004,1006,1007,1008,1100,1104,1106,1107,1108,1200,1204,1206,1207,1208,750,751 -m 970 -t 10 -p / -v -b sys.navigator
  print "launcher:c:ready" >> /pps/services/pim/main_start      # the PIM service waits for this
  # Apps sideloaded from the phone: the app leaves the two list entries BB10's installer would write. Each is entered once
  # per start, and again if the app is installed again.
  { seen=; while :; do for r in /var/sideload/*.reg; do [ -e "$r" ] || continue; { read -r A; read -r B; } < "$r"; case "$seen" in *"|$A|"*) continue;; esac; seen="$seen|$A|"; print -r -- "$A" >> /pps/system/installer/registeredapps/applications; print -r -- "$B" >> /pps/system/navigator/applications/applications; done; sleep 2; done & }
  # Without keys under the display, apps ask this older service to bring up the on-screen keyboard. It needs the navigator's objects first.
  # The suggested words BB10 floats over the keys start switched off. Only once, so that what is chosen in Settings afterwards stays.
  M=/var/suggestions-set; [ -e $M ] || { { waitfor /pps/system/keyboard/status 120; sleep 8; print 'portraitMode::off\nlandscapeMode::off' >> /pps/system/keyboard/status && : > $M; } & }
  [ -n "$TOUCH" ] && { { waitfor /pps/services/navigator/state 60; sleep 2; LD_PRELOAD=/gpu/libnohid.so keyboard-imf >/dev/null 2>&1; } & }
}
for s in ${*:-logging pps power perimeter screen input authman core text certs launcher ondemand pim apps}; do log $s; step_$s; done
log done
