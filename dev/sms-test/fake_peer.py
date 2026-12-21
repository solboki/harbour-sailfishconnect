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
            'incomingCapabilities': ['kdeconnect.sms.messages', 'kdeconnect.sms.attachment_file',
                                     'kdeconnect.contacts.response_uids_timestamps', 'kdeconnect.contacts.response_vcards'],
            'outgoingCapabilities': ['kdeconnect.sms.request', 'kdeconnect.sms.request_conversations', 'kdeconnect.sms.request_conversation',
                                     'kdeconnect.sms.request_attachment',
                                     'kdeconnect.contacts.request_all_uids_timestamps', 'kdeconnect.contacts.request_vcards_by_uid']}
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
def read_packet(kind):
    while True:
        p = json.loads(f.readline())
        if p['type'] == kind:
            return p
        print('  (other packet: %s)' % p['type'])
def read(kind):
    return read_packet(kind)['body']
def download(p):
    # The payload waits on a port of the sender, behind TLS with the same certificates
    client = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    client.check_hostname = False
    client.verify_mode = ssl.CERT_NONE
    client.load_cert_chain(crt, key)
    data = b''
    with client.wrap_socket(socket.create_connection(('127.0.0.1', p['payloadTransferInfo']['port']), timeout=10)) as s:
        while len(data) < p['payloadSize']:
            chunk = s.recv(65536)
            if not chunk:
                break
            data += chunk
    return data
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
# MMS attachments: look for a message that has some, then fetch the first file
found = None
for m in msgs:
    tls.sendall(packet('kdeconnect.sms.request_conversation', {'threadID': m['thread_id'], 'rangeStartTimestamp': -1, 'numberToRequest': -1}))
    with_files = [x for x in read('kdeconnect.sms.messages')['messages'] if x.get('attachments')]
    if with_files:
        found = with_files[0]['attachments'][0]
        break
if found:
    print('attachment: mime', found['mime_type'], ', keys', sorted(found.keys()), ', thumbnail is JPEG =',
          __import__('base64').b64decode(found['encoded_thumbnail'])[:3] == b'\xff\xd8\xff', ', thumbnail bytes', len(found['encoded_thumbnail']) * 3 // 4)
    tls.sendall(packet('kdeconnect.sms.request_attachment', {'part_id': found['part_id'], 'unique_identifier': found['unique_identifier']}))
    p = read_packet('kdeconnect.sms.attachment_file')
    data = download(p)
    print('  file: name matches =', p['body']['filename'] == found['unique_identifier'], ', announced', p['payloadSize'], 'received', len(data), ', starts like a picture =', data[:3] == b'\xff\xd8\xff' or data[:4] == b'\x89PNG')
else:
    print('attachment: no MMS with a file in the history')
# Contacts
tls.sendall(packet('kdeconnect.contacts.request_all_uids_timestamps', {}))
uids = read('kdeconnect.contacts.response_uids_timestamps')
print('contacts:', len(uids['uids']), 'uids, each with a timestamp =', all(u in uids for u in uids['uids']))
tls.sendall(packet('kdeconnect.contacts.request_vcards_by_uid', {'uids': uids['uids'][:2]}))
cards = read('kdeconnect.contacts.response_vcards')
for u in cards['uids']:
    print('  vcard:', cards[u].replace('\n', ' | '))
tls.sendall(packet('kdeconnect.sms.request', {'version': 2, 'addresses': [{'address': send_to}], 'messageBody': 'Essai Sailfish Connect éà'}))
time.sleep(3)
tls.sendall(packet('kdeconnect.pair', {'pair': False}))
time.sleep(0.5)
