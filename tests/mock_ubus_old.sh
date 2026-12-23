#!/bin/sh
# The services of an older system, for tests/ui/old_backend_test.c (tests/mock_ubus.sh hands over when $MOCK_STATE.era is there).
# usage: ERA=<era> mock_ubus_old.sh <object> <method> [args]
#   seq29   dev SEQ 29: u60pro-hw r35, u60pro-cell r49, u60pro-base r13 - its methods and the fields of their answers (no
#           power.wifi_sleep, no /etc/u60pro/last-update.json); a method it has not got is logged as MISSING
#   bare    older still: no net_rats, no plan, no NFC, no reverse charging, no factory_reset, no USB service, no updater
#   none    none of the own services on the bus
obj=$1; method=$2; args=$3
missing() { echo "MISSING $obj $method $args" >> "$MOCK_LOG"; exit "$1"; }
case "$obj" in
system|network.*|iwinfo)
	case "$obj $method" in
	"system board") echo '{"kernel":"6.12.60","hostname":"U60Pro","model":"ZTE U60 Pro (MU5250)","release":{"distribution":"OpenWrt","version":"25.12.6","description":"OpenWrt 25.12.6"}}';;
	"system info") echo '{"localtime":1794293848,"uptime":93784,"load":[12000,9000,7000],"memory":{"total":1700000000,"free":900000000,"available":1190000000}}';;
	"network.interface dump") echo '{"interface":[{"interface":"lan","up":true,"proto":"static","device":"br-lan","ipv4-address":[{"address":"192.168.0.1","mask":24}],"route":[]}]}';;
	"network.device status") echo '{"up":true,"statistics":{"rx_bytes":5000000000,"tx_bytes":600000000}}';;
	"network.wireless status") echo '{}';;
	*) missing 4;;
	esac
	exit 0;;
esac
[ "$ERA" = none ] && exit 4
case "$ERA $obj $method" in
"seq29 u60pro.hw status")
	echo '{"model":"MU5250","now":1794293848,"uptime_s":93784,"charge_mode":false,"battery":{"available":true,"present":true,"capacity":62,"status":"Discharging","temp_c":31.2,"voltage_mv":3912,"current_ma":-412},"charger":{"available":true,"online":false},"charge":{"mode":"normal","stop":80,"start":70,"policy_available":true,"policy":0,"paused":false,"holding":false},"powerbank":{"available":true,"enabled":false,"present":false,"busy":false,"blocked":false,"reason":null,"error":null},"screen":{"available":true,"on":true,"brightness":70,"timeout":60},"keys":{"ready":true,"devices":[],"count":0,"log":[],"config":[]},"thermal":{"soc_c":41.2,"zones":[]},"reboot":{"enabled":false},"power":{"governor":"schedutil","governor_set":"","governors":[],"freq_khz":1800000,"rtb":null,"deep_idle":true,"deep_idle_set":true,"stock_tune":true,"stock_tune_on":false,"wifi_idle":0,"wifi_asleep":false}}';;
"bare u60pro.hw status")
	echo '{"model":"MU5250","battery":{"available":true,"present":true,"capacity":62,"status":"Discharging"},"charger":{"available":true,"online":false}}';;
"seq29 u60pro.hw factory_reset") echo '{"ok":false,"code":"confirm","error":"an update waits for its confirmation"}';;
"seq29 u60pro.hw "screen|"seq29 u60pro.hw "charging|"seq29 u60pro.hw "powerbank|"seq29 u60pro.hw "reload|"bare u60pro.hw reload") echo '{"ok":true}';;
"seq29 u60pro.usb status")
	echo '{"mode":"ncm","host":"windows","win":"ncm","other":"ncm","configured":"ncm","modes":["ncm","rndis","ecm"],"netdev":"usb0","usb0":"up","switching":false,"dir":"out"}';;
"seq29 u60pro.usb set") echo '{"ok":true}';;
"seq29 u60pro.ota status")
	echo '{"running_slot":"b","running_build":"u60-9fee2c981cb","seq":29,"version":"mu5250-openwrt-dev-2026-12-23","mode":"notify","state":"idle"}';;
"seq29 u60pro.ota "check|"seq29 u60pro.ota "update|"seq29 u60pro.ota "apply) echo '{"ok":true}';;
"seq29 u60pro.slot status") echo '{"slot":"b","from_slot":true,"build":"u60-9fee2c981cb","version":"mu5250-openwrt-dev-2026-12-23","trial":false}';;
"seq29 u60pro.wifi status")
	echo '{"enabled":true,"mode":"5g","modes":["2g+5g","5g","6g"],"untested":[],"country":"HK","countries":["HK"],"ssid":"Demo-WiFi","key":"example-pass","encryption":"sae-mixed","mlo":false,"latency_mode":"normal","nfc":true,"radios":[{"name":"radio0","disabled":false,"up":true,"ifname":"wlan0","band":"5g","width":160,"channel":36,"ssid":"Demo-WiFi","encryption":"sae-mixed","stations":2},{"name":"radio1","disabled":true,"up":false,"band":"6g"}],"repeater":{"available":true,"enabled":false,"state":"off","ssid":"Other-WiFi","hidden":true,"encryption":"psk2"},"mlo_active":false,"up":true}';;
"bare u60pro.wifi status")
	echo '{"enabled":true,"up":true,"mode":"5g","ssid":"Demo-WiFi","key":"example-pass","encryption":"psk2","radios":[{"name":"radio0","disabled":false,"up":true,"ifname":"wlan0","band":"5g","stations":0}]}';;
"seq29 u60pro.wifi set"|"seq29 u60pro.wifi radio"|"bare u60pro.wifi set"|"bare u60pro.wifi radio") echo '{"ok":true}';;
"seq29 u60pro.cell status")
	echo '{"connected":true,"registration":"registered","net_select":"nr","net_modes":["auto","nr","lte"],"net_rats":"sa","net_rats_all":["3g","4g","sa","nsa"],"airplane":false,"lte_bands":"1,3,8","sa_bands":"1,28,41,78","nsa_bands":"41,78","operator":"China Mobile","mcc":460,"mnc":0,"rat":"5G","mode":"SA","bars":4,"band":"n78","qci":9,"sim":{"state":"ready","pin_enabled":false},"usage":{"rx":18734212096,"tx":1288490188,"since":"2026-12-01","reset_day":1,"session_rx":1,"session_tx":1,"today_rx":734003200,"today_tx":52428800,"today_date":"2026-12-23","limit":0,"warn_pct":80,"action":"none","slot":1},"sms_unread":0,"sms":[],"nr":{"band":"n78","rsrp":-88,"rsrq":-11,"sinr":17.5,"pci":123,"arfcn":627264,"bw":"100MHz"}}';;
"bare u60pro.cell status")
	echo '{"connected":true,"net_select":"nr","operator":"China Mobile","rat":"5G","mode":"SA","bars":4,"band":"n78","nr":{"band":"n78","rsrp":-88,"pci":123}}';;
"seq29 u60pro.cell control"|"bare u60pro.cell control") echo '{"ok":true}';;
"seq29 u60pro.clients "*) exit 4;;   # not in SEQ 29
"seq29 "*) missing 3;;
"bare u60pro.clients "*|"bare u60pro.usb "*|"bare u60pro.ota "*|"bare u60pro.slot "*) exit 4;;
*) missing 3;;
esac
