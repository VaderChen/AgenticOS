"""從與系統同版的 GNU Unifont 補充字集擷取終端符號，保留原始點陣。"""
from pathlib import Path
import gzip
import hashlib
import sys

source = Path(sys.argv[1]).read_bytes()
if hashlib.sha256(source).hexdigest() != 'cb7ac49fb0e5d23fafad38c3b14cd084d07e120a8d14e5998988be8be0be37c0':
    sys.exit("Unifont 補充字集校驗失敗")
print("""/* GNU Unifont 16.0.04，版權屬 GNU Unifont 作者與貢獻者。
https://unifoundry.com/pub/unifont/unifont-16.0.04/font-builds/unifont_upper-16.0.04.hex.gz
由 scripts/terminal-symbols.py 產生，以下點陣適用 SIL Open Font License 1.1。""")
print(Path('assets/fonts/noto/notosans-OFL.txt').read_text().split('\n', 2)[-1])
print("*/\nstatic const unsigned char terminal_symbols[0xb00][32]={")
for line in gzip.decompress(source).decode().splitlines():
    code, data = line.split(':')
    cp = int(code, 16)
    if 0x1f000 <= cp <= 0x1faff and len(data) == 64:
        values = ','.join(f'0x{v:02x}' for v in bytes.fromhex(data))
        print(f'[0x{cp-0x1f000:03x}]={{{values}}},')
print("};")
