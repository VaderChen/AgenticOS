"""在 Apple ARM64 相容層比較海水水族箱的畫面與每幀繪圖成本。"""
from pathlib import Path
import os, sys, tempfile, time, subprocess, sysconfig, statistics
app=Path(__file__).resolve().parents[1]
root=app.parent
os.environ["LIBUNICORN_PATH"]=str(app/".build/unicorn-tci-mac")
sys.path[:0]=[str(app/"Userland"),str(app/".build/Arm64Userland")]
from linuxarm64 import LinuxProcess, ram_view
assert ram_view is not None

with tempfile.TemporaryDirectory() as scratch:
    base=Path(scratch)
    # 只匯出正式圖形模組的同步回呼，不啟動視窗。
    code=(app/"Native/iPadGraphics.m").read_text()
    callback=code[code.index("static bool disjoint("):code.index("// 有索引的列")]
    source=base/"reef.c"
    source.write_text('#include <Python.h>\n#include <stdbool.h>\n'+callback+'''
static struct PyModuleDef module={PyModuleDef_HEAD_INIT,"reef",NULL,-1,NULL};
PyMODINIT_FUNC PyInit_reef(void){
  PyObject *m=PyModule_Create(&module);
  PyModule_AddObject(m,"draw",PyCFunction_New(&aquarium_method,NULL));
  return m;
}
''')
    subprocess.run(["clang","-O2","-shared","-undefined","dynamic_lookup","-I",sysconfig.get_path("include"),
                    "-I",app/"Native",source,"-lz","-o",base/"reef.so"],check=True)
    sys.path.insert(0,scratch)
    import reef
    assert not reef.draw(2,0,1,bytearray(4),bytearray(),b"",b"")
    assets=base/"reef.S"
    assets.write_text('.section .rodata\n.global reef_rgb,reef_rgb_end,reef_fish\nreef_rgb: .incbin "assets/reef.rgb.z"\nreef_rgb_end:\nreef_fish: .incbin "assets/reef-fish.rgb"\n')
    zlib=root/"build/zlib-ARM64"
    elf=base/"test"
    subprocess.run(["zig","cc","-target","aarch64-linux-musl","-static","-O2","-I",zlib,
                    Path(__file__).resolve().with_suffix(".c"),assets,zlib/"libz.a","-o",elf],cwd=root,check=True)
    def run(native,count):
        profile=base/f"{native}-{count}"
        fs=profile/"root"
        (fs/"dev").mkdir(parents=True)
        (fs/"tmp").mkdir()
        reader,writer=os.pipe()
        samples=[]
        def draw(*args):
            start=time.perf_counter()
            assert reef.draw(*args)
            samples.append((time.perf_counter()-start)*1000)
            return True
        try:
            with (profile/"log").open("w+") as log, (profile/"pixels").open("w+b") as output:
                guest=LinuxProcess(fs,profile,width=64,height=64,control=reader,wire=output.fileno(),diagnostics=log)
                if native: guest.graphics_callbacks=(None,)*10+(draw,)
                try:
                    guest.load(elf,["/test",str(count)],["LANG=C"],"/test")
                    start=time.perf_counter()
                    status=guest.run()
                    elapsed=time.perf_counter()-start
                    log.seek(0)
                    assert status==0,(status,log.read()[-400:])
                    output.seek(0)
                    data=output.read()
                    assert len(data)==3*1280*720*4,len(data)
                    if native: assert len(samples)==count+2,len(samples)
                    if native and count>3:
                        print("原生穩態中位數 %.2f ms，P95 %.2f ms"%(statistics.median(samples[1:count]),sorted(samples[1:count])[int(.95*(count-1))]))
                    print("原生" if native else "解譯",count,"幀及兩次切換共 %.3f 秒"%elapsed,flush=True)
                    return data
                finally: guest.shutdown()
        finally:
            os.close(reader)
            os.close(writer)
    new=run(True,90)
    assert run(True,3)==new
    old=run(False,3)
    delta=sum(a!=b for a,b in zip(new,old))/len(new)
    print("跨數學函式庫像素位元組差異 %.5f%%"%(delta*100))
    assert delta<.001
