"""同時檢查硬體驅動、Android 輸出與實際畫面，未觀察到硬體即失敗。"""
import argparse
from pathlib import Path
import re
import subprocess


def require(test, message):
    if not test:
        raise ValueError(message)


def pixels(path, graphics_only=False, landscape=None):
    frame = subprocess.check_output(['ffmpeg', '-loglevel', 'error', '-i', path, '-frames:v', '1',
                                   '-f', 'image2pipe', '-vcodec', 'ppm', '-'])
    magic, dimensions, maximum, rgb = frame.split(b'\n', 3)
    w, h = map(int, dimensions.split())
    require(magic == b'P6' and maximum == b'255' and len(rgb) == w*h*3, '截圖格式錯誤')
    colors = [(255, 128, 0), (0, 64, 128), (255, 0, 255), (0, 255, 255), (0, 255, 0)]
    # 每隔七個像素取樣。容許 YUV 到 RGB 的色彩轉換及桌面縮放誤差。
    samples = [tuple(rgb[i:i+3]) for i in range(0, len(rgb), 21)]
    for r, g, b in (colors[:2] if graphics_only else colors):
        count = sum(abs(x-r)+abs(y-g)+abs(z-b)<40 for x, y, z in samples)
        require(count >= 90, f'{path.name} 缺少顏色 {(r,g,b)}')
    if landscape is not None:
        # 以測試圖中橘色三角形的實際寬高辨識方向，排除桌面零星同色像素。
        points = [i*7 for i,(r,g,b) in enumerate(samples) if 255-r+abs(g-128)+b < 35]
        require(len(points)>=90, '缺少可判斷方向的測試圖')
        def span(values):
            v = sorted(values)
            trim = len(v)//50
            return v[-1-trim] - v[trim]
        dx, dy = span(i%w for i in points), span(i//w for i in points)
        # GLES 測試區佔上半部，還原整個內容區的比例。
        require(dx>0 and dy>0 and (dx>2*dy) == landscape, f'{path.name} 的桌面畫面方向不符')


def check(folder, software=False, es=3, android16=False, graphics_only=False):
    require(not graphics_only or android16, '純繪圖驗證僅用於 Android 16')
    mac = (folder/'window-1.log').exists()
    if android16:
        require(not software and not (mac and graphics_only), 'Android 16 Mac 測試需要完整加速元件')
    if mac:
        require(not software, '軟體備援檢查限獨立 QEMU')
        log = hardware = (folder/'window-1.log').read_text(errors='replace')
        images = [folder/f'desktop-{i}.png' for i in (2, 3, 4)]
        require(log.count('surface=540x960') >= 2 and 'surface=960x540' in log, '沒有完成方向切換')
    else:
        log = (folder/'console.log').read_text(errors='replace')
        images = [folder/'app01.png']
        if software:
            require('SwiftShader Device' in log and 'AOS_VIDEO=' not in log and 'AOS_GLES=' not in log,
                    '沒有停用硬體通道')
            hardware = ''
        else:
            hardware = (folder/'hardware.log').read_text(errors='replace')
            require('AOSProbe: renderer=ANGLE (Apple, ANGLE Metal Renderer:' in log, '客體並未選到 Metal')
        require('pixel=0,128,255 error=0' in log and 'pixel=255,128,0 error=0' in log, '紋理讀回錯誤')
        for codec in (() if graphics_only else ('avc','hevc')):
            require(f'codec=c2.android.{codec}.decoder frames=12' in log, '客體解碼不完整')
    if android16:
        require('BOOT=1 CPU=arm64-v8a' in log and 'ANDROID_SDK=36 HAL=running' in log,
                'Android 16 未完成開機或音訊服務尚未啟動')
        require('AOS_SKIP_ELF32=' in log and 'MEDIA=restarting' not in log,
                '不相容的 32 位元服務未停用')
        require(not re.search(r'am_crash|FATAL EXCEPTION|am_anr|QEMU 逾時', log),
                '系統出現程序異常')
        if not graphics_only:
            require('HAL=running MEDIA=running' in log and 'AOS_SWCODEC_MOUNT=1' in log and
                    'media.player: [android.media.IMediaPlayerService]' in log and
                    'media.resource_manager: [android.media.IResourceManagerService]' in log,
                    '缺少 Android 16 媒體服務')
            before = re.search(r'^MEDIA_BOOT_PID=(\d+)$', log, re.M)
            after = re.search(r'^MEDIA_FINAL_PID=(\d+)$', log, re.M)
            require(before and after and before[1] == after[1], '媒體服務未啟動或途中重啟')
    require(re.search(r'QEMU_EXIT[ =]0\b', log), 'QEMU 沒有正常結束')
    require(not re.search(r'Fatal signal|Abort message|AOS_WINDOW_FAIL|rejected=|AOSProbe: decode ', log+hardware), '程序失敗')
    if software:
        pixels(images[0])
        print(folder.name, '通過 SwiftShader、軟體解碼、截圖與關機檢查')
        return
    require('ANGLE Metal Renderer: Apple' in hardware, '缺少 Metal')
    require(hardware.count(f'lane=gles es={es} ')>=len(images), '未建立指定版本的繪圖環境')
    if es==3:
        require('AOS_GL native=OpenGL ES 3.' in hardware, '缺少原生 GLES 3')
    require(sum(int(n)>=8 for n in re.findall(r'AOS_GL swaps=(\d+) lane=gles', hardware)) >= len(images), '實際顯示幀數不足')
    system=re.search(r'AOS_SYSTEMUI_PID=(\d+)',log)
    require(system,'缺少 SystemUI PID')
    # 同一個通道會重新分配給另一個程序，只採計當時的擁有者。
    owners = {}
    system_swap = False
    for line in hardware.splitlines():
        opened = re.search(r'lane=(ui\d+) es=\d+ pid=(\d+)\b', line)
        if opened:
            owners[opened[1]] = opened[2]
        swap = re.search(r'first_swap=1 lane=(ui\d+)\b', line)
        if swap and owners.get(swap[1]) == system[1]:
            system_swap = True
    require(system_swap, 'SystemUI 未經 Metal 提交畫格')
    if graphics_only:
        pixels(images[0], graphics_only=True)
        print(folder.name, '通過 Android 16 開機、Metal、SystemUI、紋理、截圖與關機檢查，未測影音')
        return
    for codec in ('AVC', 'HEVC'):
        prefix = f'AOS_VT codec={codec} '
        require(hardware.count(prefix+'hw=1') >= len(images) and hardware.count(prefix+'decoded=12') >= len(images),
                f'{codec} 缺少硬體解碼證據')
    for index,image in enumerate(images):
        pixels(image, landscape=(index == 1) if mac else None)
    print(folder.name, '通過 Metal 紋理、AVC、HEVC、截圖與關機檢查')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder', type=Path, nargs='+')
    parser.add_argument('--software', action='store_true', help='驗證關閉加速器後的備援路徑')
    parser.add_argument('--es',type=int,choices=(2,3),default=3)
    parser.add_argument('--android16', action='store_true', help='驗證 Android 16 的開機狀態與硬體工作階段')
    parser.add_argument('--graphics-only', action='store_true', help='搭配無影音的 Android 16 測試 APK')
    args = parser.parse_args()
    for item in args.folder:
        check(item, args.software, args.es, args.android16, args.graphics_only)
