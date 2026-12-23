"""在隔離的 Mac Debug 副本量測 Full HD 檔案視窗。需已準備好一個測試桌面。"""
import argparse
import ctypes
import json
import os
from pathlib import Path
from statistics import median
import struct
import subprocess
import sys
import time
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2]/'tests/android-vm/waydroid'))
from measure import Usage, usage


def title_position(image):
    """從兩道橫跨檔案視窗的邊線辨識標題列，避開桌布、小工具與 Dock。"""
    with tempfile.TemporaryDirectory(dir=image.parent) as directory:
        bmp = Path(directory)/'panel.bmp'
        subprocess.run(['sips','-s','format','bmp',image,'--out',bmp],
                       stdout=subprocess.DEVNULL, check=True)
        data = bmp.read_bytes()
    offset, _, w, h, _, depth, compression = struct.unpack_from('<IIiiHHI',data,10)
    if data[:2]!=b'BM' or w!=1920 or abs(h)!=1080 or depth not in (24,32) or compression:
        raise ValueError('桌面截圖格式不支援')
    step = depth//8
    stride = (w*step+3)&~3
    edges = {}
    # 取樣上半部。檔案視窗標題高 36 像素，邊框與陰影容許數個像素的誤差。
    for y in range(48,abs(h)//2):
        row = offset+(y if h<0 else h-1-y)*stride
        prev = row+(-stride if h<0 else stride)
        xs = [x for x in range(0,w,8)
              if any(abs(data[row+x*step+c]-data[prev+x*step+c])>=12 for c in range(3))]
        if len(xs)<w//16:
            continue
        edges[y] = xs
        for top in range(y-38,y-32):
            if top in edges:
                center = round(median(edges[top]))
                return center, top+18
    raise ValueError('無法從桌面辨識檔案視窗的標題列')


def run(launcher, folder, *, theme=None, environments=None):
    folder.mkdir(mode=0o700)
    source = environments or launcher.parents[1]/'build/waydroid-apps/user/Library/Application Support/AgenticOS/Environments'
    subprocess.run(['cp','-cR',source,folder/'Environments'], check=True)
    env = dict(os.environ, AGENTICOS_NATIVE_SMOKE_ROOT=str(folder), AGENTICOS_VIDEO_TRACE='1',
               AGENTICOS_NATIVE_SMOKE_PHASE='waydroid-a', AGENTICOS_WAYDROID_FHD='1')
    if environments:
        # 也可直接測試 Xcode 的執行檔，所有狀態留在此次副本。
        (folder/'user').mkdir()
        env['CFFIXED_USER_HOME'] = str(folder/'user')
    if theme:
        profiles = list((folder/'Environments').glob('*/linux-root'))
        if len(profiles)!=1:
            raise ValueError('測試主題需要一份獨立的 Linux 桌面環境')
        state = profiles[0]/'home/agenticos/.local/state/agenticos'
        if not state.resolve().is_relative_to(folder/'Environments'):
            raise ValueError('主題設定必須留在測試副本內')
        state.mkdir(parents=True,exist_ok=True)
        config = state/'theme'
        config.unlink(missing_ok=True)
        config.write_text(f'v1\t{theme}\t{theme}\t7\n',encoding='utf-8')
        config.chmod(0o600)
    timer = (ctypes.c_uint32*2)()
    if ctypes.CDLL(None).mach_timebase_info(ctypes.byref(timer)) or not timer[1]:
        raise RuntimeError('讀取主機計時單位失敗')
    scale = timer[0]/timer[1]/1e9
    log = folder/'app.log'
    with log.open('wb') as output:
        app = subprocess.Popen([launcher],env=env,stdout=output,stderr=subprocess.STDOUT)

    def wait_for(test, limit=5):
        end = time.monotonic()+limit
        while not test():
            if app.poll() is not None or time.monotonic()>end:
                raise RuntimeError('桌面已關閉或逾時')
            time.sleep(.015)

    def send(text):
        cmd = folder/'input'
        wait_for(lambda: not cmd.exists())
        temp = folder/'new'
        temp.write_text(text)
        temp.rename(cmd)
        wait_for(lambda: not cmd.exists())

    def capture(index):
        image = folder/f'desktop-{index}.png'
        send(str(index))
        wait_for(image.exists)
        if struct.unpack('>II',image.read_bytes()[16:24]) != (1920,1080):
            raise ValueError('桌面尺寸並非 Full HD')
        return title_position(image)

    def measure(label, duration, done=None):
        rows = []
        until = time.monotonic()+duration
        while True:
            v = Usage()
            if usage(app.pid,2,ctypes.byref(v)):
                raise RuntimeError('無法讀取程序記帳')
            rows.append([time.monotonic(), sum(v.before_rss[:2])*scale, v.footprint/2**20, v.rss/2**20])
            if rows[-1][0]>=until or (done and done.exists()):
                break
            time.sleep(.1)
        (folder/f'{label}.json').write_text(json.dumps(rows))
        if len(rows)<25:
            raise ValueError('程序取樣不足')
        rows = rows[10:-4]
        return dict(cpu_percent=round(100*(rows[-1][1]-rows[0][1])/(rows[-1][0]-rows[0][0]),1),
                    footprint_mib=round(median(v[2] for v in rows),1))

    try:
        wait_for(lambda: 'AOS_PANEL' in log.read_text(errors='replace'),60)
        time.sleep(4)
        result = {'idle':measure('idle',7)}
        # 鍵盤選取首個桌面捷徑，各主題的捷徑位置不同。
        send('key 125')
        send('key 36')
        time.sleep(2)
        x,y = capture(1)
        time.sleep(1)
        send(f'motion {x} {y}')
        path = folder/'motion.json'
        result['drag'] = measure('drag',13,path)
        points = json.loads(path.read_text())
        time.sleep(1)
        end_x,end_y = capture(2)
        # 原生手勢最後停在右方 280、下方 26 像素。陰影與標題文字會使中心估算略有偏差。
        if abs(end_x-x-280)>80 or abs(end_y-y-26)>3:
            raise ValueError(f'視窗未隨手勢移至終點，標題列從 {(x,y)} 到 {(end_x,end_y)}')
        result.update(title_start=[x,y],title_end=[end_x,end_y],theme=theme)
        result['rest'] = measure('rest',6)
        send('end')
        if app.wait(timeout=16) or not json.loads((folder/'waydroid-a.json').read_text())['success']:
            raise RuntimeError('桌面測試未正常結束')
    finally:
        if app.poll() is None:
            app.terminate()
            app.wait(timeout=10)
    frames = [p for p in points if 1.25e9 <= p['time']-points[0]['time'] <= 10e9]
    if len(frames)<35 or any(p['sample']['gpu_failures'] for p in points):
        raise ValueError('呈現失敗或計數不完整')
    first,last = frames[0],frames[-1]
    elapsed = (last['time']-first['time'])/1e9
    result.update(events=points[-1]['events'],
                  presented_fps=round((last['sample']['presented']-first['sample']['presented'])/elapsed,2),
                  max_gap_ms=round(max(v['sample']['longest_ms'] for v in frames),2))
    (folder/'result.json').write_text(json.dumps(result,indent=2)+'\n')
    print(json.dumps(result))
    if result['events'] < 590 or result['presented_fps'] < 55:
        raise RuntimeError('連續拖曳未達 55 FPS，請檢查視窗位置及主機負載')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('launcher',type=Path,help='測試版 Waydroid.command 的位置')
    parser.add_argument('folder',type=Path,help='尚未建立的測試目錄')
    parser.add_argument('--theme',choices=['classic','workbench','studio','midnight'],help='只在測試副本切換主題')
    parser.add_argument('--environments',type=Path,help='指定要複製的桌面環境目錄')
    args = parser.parse_args()
    run(args.launcher.resolve(),args.folder.resolve(),theme=args.theme,
        environments=args.environments.resolve(strict=True) if args.environments else None)
