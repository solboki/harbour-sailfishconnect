# Minimal KDE Connect protocol 8 peer: connects to a Sailfish Connect instance
# on this machine, pairs with it and exercises the SMS plugin.
import json, socket, ssl, subprocess, sys, time, os
work, target_id, send_to = sys.argv[1], sys.argv[2], sys.argv[3]
my_id = 'fa4e' * 8
key, crt = work + '/peer.key', work + '/peer.crt'
if not os.path.exists(crt):
    subprocess.check_call(['openssl', 'req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:prime256v1', '-nodes',
                           '-keyout', key, '-out', crt, '-days', '30', '-subj', '/O=KDE/OU=KDE Connect/CN=' + my_id],
                          stderr=subprocess.DEVNULL)
def packet(kind, body):
    return (json.dumps({'id': int(time.time() * 1000), 'type': kind, 'body': body}) + '\n').encode()
identity = {'deviceId': my_id, 'deviceName': 'faux-pair', 'deviceType': 'desktop', 'protocolVersion': 8,
            'incomingCapabilities': ['kdeconnect.sms.messages'],
            'outgoingCapabilities': ['kdeconnect.sms.request', 'kdeconnect.sms.request_conversations', 'kdeconnect.sms.request_conversation']}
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
        print('TLS', tls.version(), 'port', port)
        break
    except (ssl.SSLError, OSError) as e:
        print('port', port, 'refused:', e)
if tls is None:
    sys.exit('no connection')
tls.settimeout(20)
tls.sendall(packet('kdeconnect.identity', identity))
f = tls.makefile('rb')
def read(kind):
    while True:
        p = json.loads(f.readline())
        if p['type'] == kind:
            return p['body']
        print('  (other packet: %s)' % p['type'])
them = read('kdeconnect.identity')
print('identity over TLS: id ok =', them['deviceId'] == target_id, 'protocol', them['protocolVersion'], 'sms offered =', 'kdeconnect.sms.messages' in them['outgoingCapabilities'])
tls.sendall(packet('kdeconnect.pair', {'pair': True, 'timestamp': int(time.time())}))
print('pair answer:', read('kdeconnect.pair'))
tls.sendall(packet('kdeconnect.sms.request_conversations', {}))
conv = read('kdeconnect.sms.messages')
msgs = conv['messages']
print('conversations: version', conv['version'], 'count', len(msgs), 'keys', sorted(msgs[0].keys()) if msgs else None)
print('  threads distinct =', len({m['thread_id'] for m in msgs}) == len(msgs), '; dates in ms =', all(m['date'] > 10**12 for m in msgs),
      '; types', sorted({m['type'] for m in msgs}), '; every message has an address =', all(m['addresses'] and m['addresses'][0]['address'] for m in msgs))
thread = msgs[0]['thread_id']
tls.sendall(packet('kdeconnect.sms.request_conversation', {'threadID': thread, 'rangeStartTimestamp': -1, 'numberToRequest': -1}))
one = read('kdeconnect.sms.messages')['messages']
print('newest conversation:', len(one), 'messages, all of that thread =', all(m['thread_id'] == thread for m in one),
      ', newest first =', all(a['date'] >= b['date'] for a, b in zip(one, one[1:])))
tls.sendall(packet('kdeconnect.sms.request_conversation', {'threadID': thread, 'rangeStartTimestamp': one[0]['date'], 'numberToRequest': 3}))
older = read('kdeconnect.sms.messages')['messages']
print('before the newest, limit 3:', len(older), 'messages, all older =', all(m['date'] < one[0]['date'] for m in older))
tls.sendall(packet('kdeconnect.sms.request', {'version': 2, 'addresses': [{'address': send_to}], 'messageBody': 'Essai Sailfish Connect éà'}))
time.sleep(3)
tls.sendall(packet('kdeconnect.pair', {'pair': False}))
time.sleep(0.5)
