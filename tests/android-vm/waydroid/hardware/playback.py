"""在隔離的測試目錄附加播放檢查，保留正式 initrd。"""
import argparse
import gzip
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--full-hd', action='store_true', help='用空白資料測試 1080p60，需配合 --size 1920x1080 分析')
parser.add_argument('--pause-window', action='store_true', help='視窗取樣後暫停十五秒，等待控制列動畫結束再檢查更新率')
parser.add_argument('source', type=Path)
parser.add_argument('target', type=Path)
args = parser.parse_args()
source, target = args.source, args.target
if source.resolve() == target.resolve():
    raise ValueError('測試映像不可覆寫來源')
probe = (here/'playback').read_text()
if args.full_hd:
    probe = (here/'playback-hd').read_text()+'\n'+probe
batch = (here.parent/'packages-probe').read_text()
window = (here.parents[3]/'linux/waydroid/window-session').read_text()
batch = batch.replace('    echo "LAUNCH=$key"', '''    echo "LAUNCH=$key"
    if [ "$package" = com.google.android.youtube ]; then deny_notifications; fi''')
batch = batch.replace('    if [ "$size" -ge 30000000 ]; then', '''    if [ "$package" = com.google.android.youtube ]; then
        playback 0
    elif [ "$size" -ge 30000000 ]; then''')
watch = '''
(
    pending=1
    for attempt in $(seq 1 100); do
        if [ "$pending" = 1 ] && a 'pm path com.google.android.youtube' |grep -q '^package:'; then
            deny_notifications
            pending=0
        fi
        display=$(a 'dumpsys activity activities | grep -E "Display #[0-9]+|topResumedActivity=" |head -20' |
            awk '/Display #/ { split($2,a,"#"); id=a[2]+0 } /(topResumedActivity=|ActivityRecord).*com.google.android.youtube/ && id>0 {print id; exit}')
        # Activity 恢復時啟動畫面仍可能遮住內容。等應用圖層出現並完成切換才送出連結。
        if [ -n "$display" ] && a 'dumpsys SurfaceFlinger --list' |
            awk -v app=com.google.android.youtube '
                index($0, "Splash Screen " app) { splash=1 }
                index($0, app "/") && !/ActivityRecord|InputSink/ { content=1 }
                END { exit !(content && !splash) }'; then
            echo "PLAY_WINDOW_READY=$display"
            playback "$display"
            exit 0
        fi
        sleep 1
    done
    echo PLAY_NO_WINDOW
) </dev/null &
'''
window = window.replace('AOS_FRAME_LIB=', 'AOS_FRAME_TIMING=1 AOS_FRAME_LIB=')
window = window.replace('echo "AOS_PORT=$port"', 'echo "AOS_PORT=$port"\n'+watch)
with tempfile.TemporaryDirectory() as tmp:
    for name, text in [('packages-probe',batch),('window-session',window)]:
        f = Path(tmp)/name
        script = probe+'\n'+text
        if name=='window-session' and args.pause_window:
            if script.count('    echo PLAY_DONE')!=1:
                raise ValueError('找不到唯一的播放結束標記')
            script = script.replace('    echo PLAY_DONE','''    echo PLAY_PAUSE_BEGIN
    a 'cmd media_session dispatch pause' || :
    sleep 15
    a 'dumpsys media_session |grep "state=PlaybackState" |head -2 |cut -c1-100
       echo "AOS_PAUSED_REFRESH=$(settings get system min_refresh_rate)"' || :
    echo PLAY_DONE''')
        f.write_text(script)
        subprocess.run(['sh','-n',f],check=True)
    data=subprocess.run(['cpio','-o','-H','newc','-R','0:0'],input=b'packages-probe\nwindow-session\n',
                        cwd=tmp,stdout=subprocess.PIPE,check=True).stdout
    target.write_bytes(source.read_bytes()+gzip.compress(data,mtime=0))
