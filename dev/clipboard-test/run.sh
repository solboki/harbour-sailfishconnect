#!/bin/bash
# End-to-end test of the automatic clipboard sending, on the phone, without
# touching the installed application nor the real clipboard of the session
# peers.
#
#   dbus-run-session -- dev/clipboard-test/run.sh <extracted RPM root> <work dir>
#
# The application found in the extracted RPM runs as a daemon with its own
# configuration, on the private session bus; clip_peer.py plays the other
# device and the script plays the home screen patch. Only lengths and
# fingerprints are printed.
ROOT=$1 WORK=$2
T=$(dirname "$(readlink -f "$0")")
PEER_ID=fa4efa4efa4efa4efa4efa4efa4efa4e
CONF=$WORK/config/harbour-sailfishconnect
rm -rf "$WORK"; mkdir -p "$CONF"
printf '[General]\nname=clipboard-test\n' > "$CONF/config"
export XDG_CONFIG_HOME=$WORK/config XDG_CACHE_HOME=$WORK/cache XDG_DATA_HOME=$WORK/data
copied() {
    dbus-send --session --print-reply --dest=org.harbour.SailfishConnect /org/harbour/SailfishConnect/UI \
        org.harbour.SailfishConnect.UI.clipboardTextCopied "string:$1" > /dev/null 2>> "$WORK/dbus.log"
}
sha() { printf '%s' "$1" | sha256sum | cut -c1-8; }
start_app() {
    "$ROOT/usr/bin/harbour-sailfishconnect" --daemon >> "$WORK/app.log" 2>&1 & APP=$!
    sleep 7
    ID=$(openssl x509 -in "$CONF/certificate.pem" -noout -subject | sed 's/.*CN *= *\([^,]*\).*/\1/')
}
stop_app() { kill $APP 2>/dev/null; sleep 2; kill -9 $APP 2>/dev/null; }
ACCENTS='Texte accentué : éàüç €, 日本語'
LONG=$(head -c 30000 /dev/zero | tr '\0' 'x')é
FROM_PEER='texte venu du pair'
LAST='dernier texte'

echo "== switch off (default): nothing must be received"
start_app
python3 "$T/clip_peer.py" "$WORK" "$ID" pair 12 > "$WORK/peer-off.log" 2>&1 & PEER=$!
sleep 4
dbus-send --session --print-reply --dest=org.kde.kdeconnect "/modules/kdeconnect/devices/$PEER_ID" \
    org.kde.kdeconnect.device.acceptPairing > /dev/null 2>&1
sleep 3
copied "$ACCENTS"
wait $PEER; cat "$WORK/peer-off.log"
stop_app

echo "== switch on"
CONFFILE=$CONF/harbour-sailfishconnect.conf
printf '[UI]\nautoSendClipboard=true\n' >> "$CONFFILE"
start_app
python3 "$T/clip_peer.py" "$WORK" "$ID" nopair 40 "$WORK/send-now" "$FROM_PEER" > "$WORK/peer-on.log" 2>&1 & PEER=$!
sleep 4
copied "$ACCENTS"; sleep 3      # expected
copied "$ACCENTS"; sleep 3      # same text again: ignored
copied "$LONG"; sleep 5         # expected
copied ""; sleep 3              # empty: ignored
touch "$WORK/send-now"; sleep 4 # the peer sends its own text
copied "$FROM_PEER"; sleep 3    # echo of the text just received: ignored
copied "$LAST"                  # expected
wait $PEER; cat "$WORK/peer-on.log"
echo "expected, in this order: length=${#ACCENTS} sha=$(sha "$ACCENTS"), length=${#LONG} sha=$(sha "$LONG"), length=${#LAST} sha=$(sha "$LAST")"
stop_app
echo "== D-Bus errors"; cat "$WORK/dbus.log" 2>/dev/null | head -5
echo "== application warnings"; grep '^\[[WCF]\]' "$WORK/app.log" | sort | uniq -c | head
