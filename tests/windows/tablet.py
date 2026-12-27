"""Plays the part of Artemis: pairs with a code and passphrase, lists the apps and launches the desktop.

Usage: tablet.py <address> <http port> <code> <passphrase> [tablet-stream.exe]. Prints a line of JSON.
"""
import datetime, hashlib, http.client, json, os, re, ssl, subprocess, sys, tempfile, time

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import padding, rsa
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
from cryptography.x509.oid import NameOID
from urllib.parse import urlencode

address, port, code, passphrase = sys.argv[1], int(sys.argv[2]), sys.argv[3], sys.argv[4]

key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "NVIDIA GameStream Client")])
now = datetime.datetime.now(datetime.timezone.utc)
cert = (x509.CertificateBuilder().subject_name(name).issuer_name(name).public_key(key.public_key())
        .serial_number(1).not_valid_before(now - datetime.timedelta(days=1))
        .not_valid_after(now + datetime.timedelta(days=365)).sign(key, hashes.SHA256()))
cert_pem = cert.public_bytes(serialization.Encoding.PEM)

folder = tempfile.mkdtemp()
with open(os.path.join(folder, "client.pem"), "wb") as f:
    f.write(cert_pem + key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                         serialization.NoEncryption()))
tls = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
tls.check_hostname = False
tls.verify_mode = ssl.CERT_NONE
tls.load_cert_chain(f.name)


def request(path, https=False, **arguments):
    arguments = {"uniqueid": "0123456789ABCDEF", **arguments}
    connection = (http.client.HTTPSConnection(address, port - 5, context=tls, timeout=60) if https
                  else http.client.HTTPConnection(address, port, timeout=60))
    connection.request("GET", f"/{path}?{urlencode(arguments)}")
    return connection.getresponse().read().decode("utf-8", "replace")


def value(xml, tag):
    match = re.search(f"<{tag}>(.*?)</{tag}>", xml, re.S)
    if not match:
        sys.exit(f"No <{tag}> in: {xml}")
    return match.group(1)


salt = os.urandom(16)
salt_hex = salt.hex().upper()
cipher = Cipher(algorithms.AES(hashlib.sha256(salt + code.encode()).digest()[:16]), modes.ECB())
encrypt = lambda data: (lambda e: e.update(data) + e.finalize())(cipher.encryptor())
decrypt = lambda data: (lambda d: d.update(data) + d.finalize())(cipher.decryptor())

answer = request("pair", devicename="CI tablet", updateState=1, phrase="getservercert", salt=salt_hex,
                 clientcert=cert_pem.hex(),
                 otpauth=hashlib.sha256((code + salt_hex + passphrase).encode()).hexdigest().upper())
server_cert = x509.load_pem_x509_certificate(bytes.fromhex(value(answer, "plaincert")))

challenge = os.urandom(16)
answer = request("pair", clientchallenge=encrypt(challenge).hex())
response = decrypt(bytes.fromhex(value(answer, "challengeresponse")))
server_hash, server_challenge = response[:32], response[32:48]

secret = os.urandom(16)
client_hash = hashlib.sha256(server_challenge + cert.signature + secret).digest()
answer = bytes.fromhex(value(request("pair", serverchallengeresp=encrypt(client_hash).hex()), "pairingsecret"))
server_secret, signature = answer[:16], answer[16:]
server_cert.public_key().verify(signature, server_secret, padding.PKCS1v15(), hashes.SHA256())
code_accepted = hashlib.sha256(challenge + server_cert.signature + server_secret).digest() == server_hash

signature = key.sign(secret, padding.PKCS1v15(), hashes.SHA256())
paired = value(request("pair", clientpairingsecret=(secret + signature).hex()), "paired") == "1"

info = request("serverinfo", https=True)
apps = request("applist", https=True)
titles = re.findall("<AppTitle>(.*?)</AppTitle>", apps)
desktop = re.search(r"<App>(?:(?!</App>).)*?<AppTitle>Desktop</AppTitle>.*?</App>", apps, re.S)

def stream():
    input_key = os.urandom(16).hex()
    launch = request("launch", https=True, appid=value(desktop.group(0), "ID"), mode="1280x720x60", sops=0,
                     rikey=input_key, rikeyid=1, corever=1, localAudioPlayMode=0, surroundAudioInfo=196610, gcmap=1)
    if "<gamesession>1</gamesession>" not in launch:
        return {"launched": False, "error": launch}
    if len(sys.argv) <= 5:
        return {"launched": True}
    log = open(os.path.join(os.path.dirname(sys.argv[5]), "tablet-stream.log"), "a")
    client = subprocess.run([sys.argv[5], address, value(info, "appversion"), value(info, "GfeVersion"),
                             value(launch, "sessionUrl0"), value(info, "ServerCodecModeSupport"), input_key, "1"],
                            stdout=subprocess.PIPE, stderr=log, text=True, timeout=120)
    result = json.loads(client.stdout) if client.stdout else {"exit_code": client.returncode}
    request("cancel", https=True)
    return {"launched": True, **result}


# Connect again after disconnecting, too
streams = []
for _ in range(3):
    try:
        streams.append(stream())
    except (OSError, SystemExit, ValueError, subprocess.TimeoutExpired) as error:
        streams.append({"launched": False, "error": repr(error)})
    time.sleep(3)

print(json.dumps({
    "code_accepted": code_accepted,
    "paired": paired and value(info, "PairStatus") == "1",
    "permissions": int(value(info, "Permission")),
    "apps": titles,
    "streams": streams,
}))
