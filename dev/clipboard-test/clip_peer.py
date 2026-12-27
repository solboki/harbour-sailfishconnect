# Minimal KDE Connect protocol 8 peer for the clipboard test: connects to a
# Sailfish Connect instance on this machine, optionally pairs, then prints the
# length and a fingerprint of every clipboard text received during <seconds>.
# With <trigger file> and <text>, it also sends that text as its own clipboard
# as soon as the trigger file exists.
import hashlib, json, os, socket, ssl, subprocess, sys, time
work, target_id, pair, seconds = sys.argv[1], sys.argv[2], sys.argv[3] == 'pair', float(sys.argv[4])
trigger, send_text = (sys.argv[5], sys.argv[6]) if len(sys.argv) > 6 else (None, None)
my_id = 'fa4e' * 8
key, crt = work + '/peer.key', work + '/peer.crt'
if not os.path.exists(crt):
    subprocess.check_call(['openssl', 'req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:prime256v1', '-nodes',
                           '-keyout', key, '-out', crt, '-days', '30', '-subj', '/O=KDE/OU=KDE Connect/CN=' + my_id],
                          stderr=subprocess.DEVNULL)
def packet(kind, body):
    return (json.dumps({'id': int(time.time() * 1000), 'type': kind, 'body': body}) + '\n').encode()
identity = {'deviceId': my_id, 'deviceName': 'faux-pair', 'deviceType': 'desktop', 'protocolVersion': 8,
            'incomingCapabilities': ['kdeconnect.clipboard', 'kdeconnect.clipboard.connect'],
            'outgoingCapabilities': ['kdeconnect.clipboard', 'kdeconnect.clipboard.connect']}
ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
ctx.load_cert_chain(crt, key)
tls = None
for port in range(1717, 1726):
    try:
        raw = socket.create_connection(('127.0.0.1', port), timeout=3)
    except OSError:
        continue
    raw.sendall(packet('kdeconnect.identity', dict(identity, targetDeviceId=target_id, targetProtocolVersion=8)))
    try:
        tls = ctx.wrap_socket(raw, server_side=True)  # The device that receives the connection is the TLS client
        break
    except (ssl.SSLError, OSError) as e:
        print('port', port, 'refused:', e)
if tls is None:
    sys.exit('no connection')
tls.settimeout(20)
tls.sendall(packet('kdeconnect.identity', identity))
buffer = b''
def read(timeout=20):
    # One packet per line; None when nothing came within the timeout
    global buffer
    tls.settimeout(timeout)
    while b'\n' not in buffer:
        try:
            chunk = tls.recv(65536)
        except (socket.timeout, ssl.SSLWantReadError):
            return None
        if not chunk:
            sys.exit('connection closed')
        buffer += chunk
    line, buffer = buffer.split(b'\n', 1)
    return json.loads(line)
while read()['type'] != 'kdeconnect.identity':
    pass
if pair:
    tls.sendall(packet('kdeconnect.pair', {'pair': True, 'timestamp': int(time.time())}))
    while True:
        p = read()
        if p['type'] == 'kdeconnect.pair':
            print('pair answer:', p['body'].get('pair'))
            break
start = time.time()
print('listening')
sys.stdout.flush()
while time.time() - start < seconds:
    if trigger is not None and os.path.exists(trigger):
        tls.sendall(packet('kdeconnect.clipboard', {'content': send_text}))
        print('%4.1f sent own clipboard' % (time.time() - start))
        trigger = None
    p = read(0.5)
    if p is None:
        continue
    if p['type'].startswith('kdeconnect.clipboard'):
        text = p['body'].get('content', '')
        print('%4.1f received %s length=%d sha=%s' % (time.time() - start, p['type'], len(text),
              hashlib.sha256(text.encode()).hexdigest()[:8]))
    sys.stdout.flush()
