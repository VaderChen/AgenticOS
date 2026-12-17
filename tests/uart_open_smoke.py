"""僅在隔離容器中建立桌面開啟介面的替身。"""
import json, os, socket, subprocess, sys

exe=sys.argv[1]
with socket.socket(socket.AF_UNIX) as listener:
    listener.bind("\0agenticos-open-v1-"+str(os.getuid()))
    listener.listen()
    listener.settimeout(5)
    for status in (0,4):
        with subprocess.Popen([exe,"--uart","open"],stdout=subprocess.PIPE,stderr=subprocess.PIPE) as proc:
            with listener.accept()[0] as conn:
                conn.settimeout(3)
                assert conn.makefile('rb').read()==b"@development.uart"
                conn.sendall(bytes([status]))
            out,err=proc.communicate(timeout=5)
            if status:
                assert proc.returncode and not out
            else:
                assert proc.returncode==0 and json.loads(out)=={"app":"development.uart","requested":True}
print("UART 開啟要求與桌面拒絕測試通過")
