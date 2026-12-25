#!/bin/sh
# Stand-in for the ubus command in the tests of src/data_ubus.c (DEVUI_UBUS):
# answers `ubus -S -t N call <object> <method> [args]` from canned replies and
# appends "object method args" to $MOCK_LOG.  An unknown object fails with
# status 4, as ubus does.  A file $MOCK_STATE.nocell takes the modem service away.
# A file $MOCK_STATE.device switches Wi-Fi to what the U60 Pro itself answers:
# fixtures/network.wireless.status.device.json is `ubus call network.wireless
# status` of the device (netifd over the qcacld driver, one 2.4 GHz access point,
# "mode" twice in the interface's config, name and key replaced), with no station.
# A file $MOCK_STATE.ownwifi puts the device's own wireless service on the bus
# (u60pro.wifi): fixtures/u60pro.wifi.status.device.json is its status on the
# device (one radio on 6 GHz at 320 MHz, the other off; name and key replaced);
# with $MOCK_STATE.ownwifi2 as well it answers with two radios (5 GHz + 6 GHz).
# A file $MOCK_STATE.pbblocked makes the hardware service report reverse charging
# as blocked (off, and refused: the reason comes with it); $MOCK_STATE.onbattery
# takes the charger away.  $MOCK_STATE.nota: the updater does not answer (the call times out).
# $MOCK_STATE.markfail: a count of sms.mark_read controls that answer {"ok":false}.
while [ $# -gt 0 ] && [ "$1" != call ]; do shift; done
[ "$1" = call ] || exit 1
obj=$2; method=$3; args=$4
[ -n "$MOCK_LOG" ] && printf '%s %s %s\n' "$obj" "$method" "$args" >> "$MOCK_LOG"
# $MOCK_STATE.era: an older system answers instead (tests/mock_ubus_old.sh)
[ -n "$MOCK_STATE" ] && [ -s "$MOCK_STATE.era" ] && ERA=$(cat "$MOCK_STATE.era") exec sh "$(dirname "$0")/mock_ubus_old.sh" "$obj" "$method" "$args"
n=0
if [ -n "$MOCK_STATE" ]; then
	n=$(cat "$MOCK_STATE" 2>/dev/null || echo 0)
fi
case "$obj $method" in
"u60pro.clients guest_get")
	# the guest network's service (sdx75-clients): $MOCK_STATE.guest is its answer; without the file it is not there
	[ -n "$MOCK_STATE" ] && [ -s "$MOCK_STATE.guest" ] || exit 4
	cat "$MOCK_STATE.guest";;
"topflow status")
	# the TOPFLOW device layer (tf-hw status): two external modules, aggregation over both, the fan; the light
	# sensor as the last "topflow als" left it ($MOCK_STATE.alsoff: switched off, no lux)
	[ -n "$MOCK_TOPFLOW" ] || exit 4
	# $MOCK_STATE.tfplan: 4G2 has a plan (its uplink is the default route)
	if [ -n "$MOCK_STATE" ] && [ -e "$MOCK_STATE.tfplan" ]; then
		echo '{"model":"MU5252","modules":[{"id":1,"label":"4G2","mode":"data","present":true,"interface":"zte_mwan3","up":true,"ipv4":"10.1.1.2","at":"{\"sim\":\"READY\",\"card\":1}"}],"usage":{"m1":{"interface":"zte_mwan3","card":1,"cards":{"0":{"rx":1,"tx":1,"limit":0,"reset_day":1},"1":{"rx":8589934592,"tx":1073741824,"limit":10737418240,"warn_pct":80,"reset_day":5,"warn_reached":true}}}}}'
		exit 0
	fi
	if [ -n "$MOCK_STATE" ] && [ -e "$MOCK_STATE.alsoff" ]; then als='"als":{"present":true,"enabled":false}'; else als='"als":{"present":true,"enabled":true,"lux":120}'; fi
	# $MOCK_STATE.stock: the stock aggregation backend (tf-stockagg: no plugin, ZTE's quota, paths without RTT / loss);
	# $MOCK_STATE.none: no backend at all
	agg='"agg":{"enabled":true,"plugin":true,' lat=
	if [ -n "$MOCK_STATE" ] && [ -e "$MOCK_STATE.stock" ]; then
		agg='"agg":{"enabled":true,"plugin":false,"backend":"stock","state_detail":{"state":"online"},"quota":{"today_bytes":209223575,"residual_bytes":51975796045,"at":1},'
		lat='s/"rtt_ms":[0-9.]*,"loss_pct":[0-9.]*/"rtt_ms":null,"loss_pct":null/g'
	elif [ -n "$MOCK_STATE" ] && [ -e "$MOCK_STATE.none" ]; then
		agg='"agg":{"enabled":true,"plugin":true,"backend":"none","quota":null,'
	fi
	sed -e "s/\"als\":{\"present\":true,\"enabled\":true,\"lux\":120}/$als/" -e "s/\"agg\":{\"enabled\":true,\"plugin\":true,/$agg/" -e "${lat:-s/^//}" <<'EOF'
{"model":"MU5252","modules":[{"id":1,"name":"V3E1","label":"4G2","power":true,"mode":"data","present":true,"usb":"19d2:0581 DEMO Mobile Boardband","netdev":true,"interface":"zte_mwan3","up":true,"ipv4":"10.107.192.140","gateway":"10.107.192.137","uptime":300,"at":"{ \"port\": \"ttyUSB4\", \"sim\": \"READY\", \"cfun\": 1, \"reg\": \"home\", \"plmn\": \"45412\", \"operator\": \"CMHK\", \"rat\": \"LTE\", \"rsrp_dbm\": -97, \"rsrq_db\": -11.5, \"bands\": \"3,8\", \"card\": 0, \"time\": 1795370839 }","temp_c":61},{"id":2,"name":"V3E2","label":"4G1","power":true,"mode":"sms","present":true,"usb":"19d2:1716 DEMO Mobile Boardband","netdev":true,"interface":"zte_mwan4","up":false,"ipv4":"","gateway":"","uptime":0,"card_switching":1}],"eth":{"role":"lan","carrier":false,"speed":0},"fan":{"mode":"manual","present":true,"pwm":255,"level":3,"max_level":3,"zone":"sys-therm-4","temp_mc":44262,"zone_enabled":false},"liquid":{"present":true,"mode":"auto","level":1,"max":2},"als":{"present":true,"enabled":true,"lux":120},"temps":[{"name":"sys-therm-1","mc":38500},{"name":"cpuss-0","mc":47100}],"backlight":{"brightness":180,"max":255},"agg":{"enabled":true,"plugin":true,"running":true,"paths":[{"id":3,"addr":"10.107.192.140","dev":"V3E1net0","online":true,"rtt_ms":35,"loss_pct":0.33,"rx_bps":0,"tx_bps":0},{"id":5,"addr":"192.168.57.12","dev":"V3E2net0","online":false,"rtt_ms":37,"loss_pct":0.79,"rx_bps":171,"tx_bps":171},{"id":7,"addr":"192.0.2.9","dev":"eth0"}]},"tunnel":{"enabled":true,"up":true},"version":{"tag":"tf-f65","build":"tf-0123456789a","date":"2026-12-01"},"slot":{"running":"b","committed":"b","trial":0},"usage":{"time":1795370839,"m1":{"dev":"V3E1net0","interface":"zte_mwan3","card":0,"cards":{"0":{"rx":1073741824,"tx":104857600,"active":true},"1":{"rx":5,"tx":5,"active":false}}},"m2":{"dev":"V3E2net0","interface":"zte_mwan4","card":0,"cards":{"0":{"rx":0,"tx":0,"active":true},"1":{"rx":0,"tx":0,"active":false}}},"agg":{"rx":2147483648,"tx":1073741824,"paths":{"1":{"rx":0,"tx":0}}}}}
EOF
	;;
"topflow ota_status")
	[ -n "$MOCK_TOPFLOW" ] || exit 4
	echo '{"current":{"tag":"tf-f65","seq":65,"build":"tf-0123456789a"},"latest":{"tag":"tf-f66","seq":66,"build":"tf-x"},"available":true,"error":"","ab":true,"pending":false}'
	;;
"topflow card"|"topflow module"|"topflow ota_install"|"topflow ota_check")
	[ -n "$MOCK_TOPFLOW" ] || exit 4
	echo '{"ok":true}'
	;;
"topflow agg"|"topflow fan"|"topflow liquid"|"topflow als")
	[ -n "$MOCK_TOPFLOW" ] || exit 4
	if [ "$method" = als ] && [ -n "$MOCK_STATE" ]; then
		case "$args" in *false*) : > "$MOCK_STATE.alsoff" ;; *) rm -f "$MOCK_STATE.alsoff" ;; esac
	fi
	echo '{"ok":true}'
	;;
"u60pro.hw status")
	# $MOCK_STATE.hwjson: the whole answer
	if [ -n "$MOCK_STATE" ] && [ -s "$MOCK_STATE.hwjson" ]; then cat "$MOCK_STATE.hwjson"; exit 0; fi
	if [ -n "$MOCK_STATE" ] && [ -e "$MOCK_STATE.pbblocked" ]; then
		cat <<'EOF'
{"model":"MU5250","battery":{"available":true,"present":true,"capacity":62,"status":"Charging","health":"Good","temp_c":31.2,"voltage_mv":3912,"current_ma":412,"power_mw":1612},"charger":{"available":true,"online":true,"type":"USB_PD","voltage_mv":8900,"current_ma":1850,"power_mw":16465},"charge":{"mode":"normal","stop":80,"start":70,"policy_available":true,"policy":0,"paused":false,"holding":false},"powerbank":{"available":true,"enabled":false,"present":false,"busy":false,"blocked":true,"reason":"对方在供电且不支持 PD","error":null},"screen":{"available":true,"on":true,"brightness":70,"timeout":60},"thermal":{"soc_c":41.2,"zones":[{"type":"cpuss-0","temp_c":41.2}]}}
EOF
		exit 0
	fi
	# $MOCK_STATE.wifiwaking: Wi-Fi is coming back from the idle sleep
	if [ -n "$MOCK_STATE" ] && [ -e "$MOCK_STATE.wifiwaking" ]; then
		echo '{"model":"MU5250","battery":{"available":true,"present":true,"capacity":62,"status":"Discharging"},"charger":{"available":true,"online":false},"power":{"wifi_idle":10,"wifi_asleep":false,"wifi_sleep":{"state":"waking","minutes":10,"tries":1}}}'
		exit 0
	fi
	if [ -n "$MOCK_STATE" ] && [ -e "$MOCK_STATE.onbattery" ]; then
		echo '{"model":"MU5250","battery":{"available":true,"present":true,"capacity":62,"status":"Discharging"},"charger":{"available":true,"online":false},"powerbank":{"available":true,"enabled":false}}'
		exit 0
	fi
	cat <<'EOF'
{"model":"MU5250","battery":{"available":true,"present":true,"capacity":62,"status":"Charging","health":"Good","temp_c":31.2,"voltage_mv":3912,"current_ma":412,"power_mw":1612},"charger":{"available":true,"online":true,"type":"USB_PD","voltage_mv":8900,"current_ma":1850,"power_mw":16465},"charge":{"mode":"normal","stop":80,"start":70,"policy_available":true,"policy":0,"paused":false,"holding":false},"powerbank":{"available":true,"enabled":false},"screen":{"available":true,"on":true,"brightness":70,"timeout":60},"thermal":{"soc_c":41.2,"zones":[{"type":"cpuss-0","temp_c":41.2}]}}
EOF
	;;
"u60pro.hw factory_reset")
	# only ever answered here, nothing is run: $MOCK_STATE.frcode holds the code of a refusal, "silent" for no answer
	c=; [ -n "$MOCK_STATE" ] && [ -s "$MOCK_STATE.frcode" ] && c=$(cat "$MOCK_STATE.frcode")
	[ "$c" = silent ] && exit 7
	[ -n "$c" ] && { echo "{\"ok\":false,\"code\":\"$c\",\"state\":\"x\",\"error\":\"refused\"}"; exit 0; }
	echo '{"ok":true}';;
"u60pro.hw reload") echo '{"ok":true}';;
"u60pro.hw powerbank") echo '{"ok":true,"powerbank":{"available":true,"enabled":true}}';;
"u60pro.usb status")
	echo '{"mode":"rndis","host":"windows","win":"rndis","other":"ecm","configured":"rndis","modes":["ncm","rndis","ecm"],"accel":["rndis","ecm"],"ipa":true,"netdev":"rndis0","usb0":"up","speed":"super-speed","udc":"configured","switching":false,"dir":"in","uplink":{"device":"eth0","up":true,"ipv4":"192.168.8.100"}}';;
"u60pro.usb set") echo '{"ok":true}';;
"u60pro.ota status")
	[ -n "$MOCK_STATE" ] && [ -e "$MOCK_STATE.nota" ] && exit 7
	if [ -n "$MOCK_STATE" ] && [ -e "$MOCK_STATE.otawipe" ]; then
		echo '{"running_slot":"a","seq":104,"version":"mu5250-openwrt-release-2026-12-04","update_channel":"dev","running_channel":"stable","dev_eligible":true,"state":"available","available":{"seq":3,"build":"u60-6a12d0e0001","version":"mu5250-openwrt-dev-2026-12-05","channel":"dev","kernel":"6.12","wipe_config":true,"kind":"full","size":33554432}}'
		exit 0
	fi
	echo '{"running_slot":"a","running_build":"u60-11c27563567","seq":40,"version":"mu5250-openwrt-2026-11-12","mode":"auto","window":"3-5","state":"available","checked":1794463953,"available":{"seq":41,"build":"u60-7a1c93e55d0","version":"mu5250-openwrt-2026-11-13","date":"2026-11-13","kind":"delta","size":8388608,"notes":"notes"}}';;
"u60pro.ota update"|"u60pro.ota check") echo '{"ok":true}';;
"u60pro.ota apply") echo '{"ok":false,"error":"nothing installed waits for a reboot"}';;
"u60pro.slot status")
	echo '{"slot":"a","from_slot":true,"build":"u60-12e2d215245","version":"mu5250-openwrt-2026-11-12","slot_build":"u60-12e2d215245","trial":false,"trial_slot":"a","committed_slot":"a","failed_attempts":0,"max_attempts":7,"autocommit":false}';;
"system board")
	echo '{"kernel":"5.15.185-perf","hostname":"U60Pro","model":"ZTE U60 Pro (MU5250)","release":{"distribution":"OpenWrt","version":"25.12.6","description":"OpenWrt 25.12.6 r33311"}}';;
"system info")
	echo '{"localtime":1794293848,"uptime":93784,"load":[12000,9000,7000],"memory":{"total":1700000000,"free":900000000,"available":1190000000}}';;
"system reboot") echo '{}';;
"network.interface dump")
	if [ -n "$MOCK_STATE" ] && [ -e "$MOCK_STATE.tfplan" ]; then
		echo '{"interface":[{"interface":"wan","up":true,"proto":"qmi","l3_device":"rmnet_data0","metric":10,"route":[{"target":"0.0.0.0","mask":0}]},{"interface":"zte_mwan3","up":true,"proto":"dhcp","l3_device":"V3E1net0","metric":5,"route":[{"target":"0.0.0.0","mask":0}]}]}'
		exit 0
	fi
	cat <<'EOF'
{"interface":[{"interface":"loopback","up":true,"proto":"static","device":"lo","route":[]},{"interface":"lan","up":true,"proto":"static","device":"br-lan","metric":0,"ipv4-address":[{"address":"192.168.25.1","mask":24}],"route":[]},{"interface":"wan6","up":true,"proto":"dhcpv6","device":"rmnet_data0","metric":5,"route":[{"target":"::","mask":0}]},{"interface":"wan","up":true,"proto":"qmi","device":"wwan0","l3_device":"rmnet_data0","metric":10,"ipv4-address":[{"address":"10.87.21.164","mask":29}],"route":[{"target":"0.0.0.0","mask":0,"nexthop":"10.87.21.165"}],"data":{"up":false}}]}
EOF
	;;
"network.interface.wwan status")
	# TOPFLOW's built-in modem ("5G") on its interface wwan
	[ -n "$MOCK_TOPFLOW" ] || exit 4
	echo '{"up":true,"proto":"qmi","device":"wwan0","l3_device":"rmnet_data0","ipv4-address":[{"address":"10.124.146.251","mask":29}]}';;
"network.device status")
	[ -n "$MOCK_STATE" ] && echo $((n + 1)) > "$MOCK_STATE"
	echo "{\"up\":true,\"statistics\":{\"rx_bytes\":$((5000000000 + n * 3000000)),\"tx_bytes\":$((600000000 + n * 400000))}}";;
"network.wireless status")
	if [ -n "$MOCK_STATE" ] && [ -e "$MOCK_STATE.device" ]; then
		cat "$(dirname "$0")/fixtures/network.wireless.status.device.json"
		exit 0
	fi
	cat <<'EOF'
{"radio0":{"up":false,"disabled":false,"config":{"band":"2g","channel":"6"},"interfaces":[{"section":"default_radio0","ifname":"wlan0","config":{"mode":"ap","ssid":"U60Pro","encryption":"psk2","key":"key-2g"}}]},"radio1":{"up":true,"disabled":false,"config":{"band":"5g","channel":"36"},"interfaces":[{"section":"sta","ifname":"wlan1-sta","config":{"mode":"sta","ssid":"upstream"}},{"section":"default_radio1","ifname":"wlan1","config":{"mode":"ap","ssid":"U60Pro \"5G\"","encryption":"sae-mixed","key":"key-5g"}}]}}
EOF
	;;
"network.wireless up"|"network.wireless down") echo '{}';;
"iwinfo assoclist")
	[ -n "$MOCK_STATE" ] && [ -e "$MOCK_STATE.device" ] && { echo '{"results":[]}'; exit 0; }
	echo '{"results":[{"mac":"02:11:22:33:44:55","signal":-48},{"mac":"02:11:22:33:44:56","signal":-61}]}';;
"u60pro.wifi status")
	[ -n "$MOCK_STATE" ] && [ -e "$MOCK_STATE.ownwifi" ] || exit 4
	# $MOCK_STATE.wifijson: the whole answer
	if [ -s "$MOCK_STATE.wifijson" ]; then cat "$MOCK_STATE.wifijson"
	elif [ -e "$MOCK_STATE.ownwifi2" ]; then
		cat "$(dirname "$0")/fixtures/u60pro.wifi.status.dual.json"
	else
		cat "$(dirname "$0")/fixtures/u60pro.wifi.status.device.json"
	fi
	;;
"u60pro.wifi set"|"u60pro.wifi radio")
	[ -n "$MOCK_STATE" ] && [ -e "$MOCK_STATE.ownwifi" ] || exit 4
	case "$args" in
	*nfc*) [ -e "$MOCK_STATE.nfcfail" ] && echo '{"ok":false,"error":"tag write failed"}' || echo '{"ok":true}';;
	*radio9*) echo '{"ok":false,"error":"no such radio"}';;
	*) echo '{"ok":true}';;
	esac
	;;
"u60pro.cell status")
	[ -n "$MOCK_STATE" ] && [ -e "$MOCK_STATE.nocell" ] && exit 4
	# $MOCK_STATE.cellfix names a fixture: the status as the modem service answers it
	[ -n "$MOCK_STATE" ] && [ -s "$MOCK_STATE.cellfix" ] && { cat "$(cat "$MOCK_STATE.cellfix")"; exit 0; }
	printf '%s\n' '{"connected":true,"net_select":"nr","net_modes":["auto","nr","lte"],"net_rats":"sa","net_rats_all":["3g","4g","sa","nsa"],"operator":"China Mobile","mcc":460,"mnc":0,"rat":"5G","mode":"SA","bars":4,"band":"n78","imei":"860000000000000","qci":9,"sim":{"state":"pin","pin_enabled":true,"pin_retries":3,"puk_retries":10,"iccid":"89860000000000000000"},"usage":{"rx":18734212096,"tx":1288490188,"since":"2026-11-01","reset_day":1,"today_rx":734003200,"today_tx":52428800,"today_date":"2026-11-20"},"lte_bands":"1,3,8","lte_bands_all":"1,3,5,8,28,41","sa_bands":"1,28,41,78","nsa_bands":"41,78","sms_unread":1,"sms":[{"id":100003,"number":"10086","date":"2026-11-12 23:18:05","text":"余额 12.50","unread":true},{"id":200001,"number":"+85212345678","date":1794463953,"text":"hello\r\n----r\r\n\ud83d\ude00\b\f\"q\"\\\/\ud83d\u4f60","unread":false}],"ambr_dl":3000,"ambr_ul":200,"nr":{"band":"n78","rsrp":-88,"rsrq":-11,"rssi":-60,"sinr":17.5000000000000036,"pci":428,"cell_id":123456789,"arfcn":627264,"bw":"100MHz"},"lte":{"band":"B3","rsrp":-93,"rsrq":-9,"rssi":-65,"sinr":12.0,"bw":"20MHz","pci":57,"arfcn":1300,"neighbors":[{"pci":301,"band":"B3","earfcn":1300,"rsrp":-101,"rsrq":-14,"rssi":-72},{"pci":88,"band":"B8","earfcn":3725,"rsrp":-108,"rsrq":-17,"rssi":-80}]}}';;
"u60pro.cell control")
	# $MOCK_STATE.modefail: the modem refuses the network mode
	case "$args" in *network.set_mode*) [ -n "$MOCK_STATE" ] && [ -e "$MOCK_STATE.modefail" ] && { echo '{"ok":false,"error":"mode-set: refused"}'; exit 0; };; esac
	# $MOCK_STATE.markfail holds how many sms.mark_read calls still fail ({"ok": false})
	case "$args" in
	*sms.mark_read*)
		f="$MOCK_STATE.markfail"
		if [ -n "$MOCK_STATE" ] && [ -s "$f" ] && [ "$(cat "$f")" -gt 0 ]; then
			echo $(($(cat "$f") - 1)) > "$f"
			echo '{"ok":false,"error":"modem busy"}'
			exit 0
		fi
		echo '{"ok":true}'; exit 0;;
	esac
	echo '{"ok":true,"result":{"mode":"sa"}}';;
*) exit 4;;
esac
