#!/bin/bash
# End-to-end test of the protocol 8 handshake, the pairing and the SMS plugin,
# on the phone, without touching the installed application nor sending an SMS.
#
#   dbus-run-session -- dev/sms-test/run.sh <extracted RPM root> <work dir> <number>
#
# The application found in the extracted RPM runs as a daemon with its own
# configuration, on the private session bus; fake_peer.py plays the other
# device and stub_telepathy.py records the message that would have been sent.
ROOT=$1 WORK=$2 NUMBER=$3
T=$(dirname "$(readlink -f "$0")")
PEER_ID=fa4efa4efa4efa4efa4efa4efa4efa4e
rm -rf "$WORK"; mkdir -p "$WORK/config/harbour-sailfishconnect"
printf '[General]\nname=sms-test\n' > "$WORK/config/harbour-sailfishconnect/config"
export XDG_CONFIG_HOME=$WORK/config XDG_CACHE_HOME=$WORK/cache XDG_DATA_HOME=$WORK/data
# Made-up contacts: the real ones can only be read by the installed helper
python3 "$T/make_contacts.py" "$WORK/contacts.db"
export SAILFISHCONNECT_CONTACTS_DB=$WORK/contacts.db
export SAILFISHCONNECT_CONTACTS_HELPER=$ROOT/usr/libexec/harbour-sailfishconnect/sailfishconnect-contacts-helper
python3 "$T/stub_telepathy.py" "$WORK/sent.log" & STUB=$!
"$ROOT/usr/bin/harbour-sailfishconnect" --daemon > "$WORK/app.log" 2>&1 & APP=$!
sleep 7
ID=$(openssl x509 -in "$XDG_CONFIG_HOME/harbour-sailfishconnect/certificate.pem" -noout -subject | sed 's/.*CN *= *\([^,]*\).*/\1/')
python3 "$T/fake_peer.py" "$WORK" "$ID" "$NUMBER" > "$WORK/peer.log" 2>&1 & PEER=$!
sleep 4
DEVICE="--dest=org.kde.kdeconnect /modules/kdeconnect/devices/$PEER_ID org.kde.kdeconnect.device"
echo "== verification key"; dbus-send --session --print-reply $DEVICE.verificationKey 2>&1 | tail -1
dbus-send --session --print-reply $DEVICE.acceptPairing > /dev/null 2>&1
wait $PEER
echo "== peer"; cat "$WORK/peer.log"
echo "== message handed to Telepathy"; cat "$WORK/sent.log" 2>/dev/null || echo "(none)"
kill $APP $STUB 2>/dev/null; sleep 1; kill -9 $APP 2>/dev/null
echo "== application warnings"; grep '^\[[WCF]\]' "$WORK/app.log" | head
