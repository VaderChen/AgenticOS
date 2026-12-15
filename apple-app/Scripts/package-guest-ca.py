"""只封裝建置系統的公開 PEM 憑證，不讀取使用者鑰匙圈。"""
from pathlib import Path
import re
import ssl
import sys

source = Path("/etc/ssl/cert.pem").read_bytes()
certs = re.findall(rb"-----BEGIN CERTIFICATE-----\s+[A-Za-z0-9+/=\s]+-----END CERTIFICATE-----", source)
bundle = b"\n".join(certs) + b"\n"
context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
context.load_verify_locations(cadata=bundle.decode("ascii"))
if not context.cert_store_stats()["x509_ca"] or len(certs) != source.count(b"-----BEGIN CERTIFICATE-----"):
    raise ValueError("客體公開憑證集合不完整")
Path(sys.argv[1]).write_bytes(bundle)
