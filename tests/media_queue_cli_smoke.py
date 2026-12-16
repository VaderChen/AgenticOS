"""以實際桌面 socket 驗證播放佇列。只替換解碼端，使用暫存檔。"""
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile

cli, desktop = sys.argv[1:]


def invoke(*args, ok=True):
    p = subprocess.run([cli, "--media-queue", *args], capture_output=True, timeout=10)
    assert (p.returncode == 0) == ok, (args, p.stderr)
    return p.stdout


def check(current, names):
    assert json.loads(invoke("--json")) == {"current": current, "items": names}


def raw(payload):
    with socket.socket(socket.AF_UNIX) as peer:
        peer.settimeout(5)
        peer.connect(f"\0agenticos-open-v1-{os.getuid()}")
        peer.sendall(payload)
        peer.shutdown(socket.SHUT_WR)
        return peer.recv(4096)


with tempfile.TemporaryDirectory() as tmp:
    os.environ["HOME"] = tmp
    def fullscreen(mode):
        return json.loads(invoke("fullscreen", "set", mode, "--json"))

    assert fullscreen("on") == {"outcome": "not_dispatched"}
    invoke("fullscreen", "set", "toggle", "--json", ok=False)
    def set_visual(mode, colors):
        return json.loads(invoke("visual", "set", mode, colors, "--json"))

    assert set_visual("cover", "on") == {"outcome": "not_dispatched"}
    assert json.loads(invoke("speed","1.5","--json")) == {"outcome":"not_dispatched"}
    def seek(ms):
        return json.loads(invoke("seek-ms", str(ms), "--json"))

    assert seek(43000) == {"outcome":"not_dispatched"}
    assert json.loads(invoke("seek-percent","50","--json")) == {"outcome":"not_dispatched"}
    for value in ("101","-1","50.1"):
        invoke("seek-percent",value,"--json",ok=False)
    # 桌面收到完整要求後斷線，CLI 不可把結果當成拒絕或成功。
    with socket.socket(socket.AF_UNIX) as server:
        server.bind(f"\0agenticos-open-v1-{os.getuid()}")
        server.settimeout(5)
        server.listen()
        with subprocess.Popen([cli, "--media-queue", "visual", "set", "cover", "on", "--json"],
                              stdout=subprocess.PIPE) as client:
            peer, _ = server.accept()
            with peer, peer.makefile("rb") as stream:
                peer.settimeout(5)
                assert stream.read() == b"m@W3+"
            assert json.loads(client.communicate(timeout=5)[0]) == {"outcome": "outcome_unknown"}
            assert client.returncode == 0
        for reply, outcome in [
            (b"", "outcome_unknown"),
            (bytes([0, 1]), "outcome_unknown"),
            (bytes([0, 1, 0]), "outcome_unknown"),
            (bytes([0, 1, 1, 0]), "outcome_unknown"),
            (bytes([4]), "rejected"),
            (bytes([12]), "rejected"),
        ]:
            with subprocess.Popen([cli, "--media-queue", "fullscreen", "set", "on", "--json"],
                                  stdout=subprocess.PIPE) as client:
                peer, _ = server.accept()
                with peer, peer.makefile("rb") as stream:
                    peer.settimeout(5)
                    assert stream.read() == b"m@F1"
                    peer.sendall(reply)
                assert json.loads(client.communicate(timeout=5)[0]) == {"outcome": outcome}
                assert client.returncode == 0
        token = bytes(range(8))
        ack = bytes([0,1])+token
        for replies, expected in [
            ([b""], {"outcome":"outcome_unknown"}),
            ([bytes([0,1])], {"outcome":"outcome_unknown"}),
            ([bytes([8])], {"outcome":"rejected"}),
            ([ack, b""], {"outcome":"accepted"}),
            ([ack, bytes([8])], {"outcome":"accepted"}),
            ([ack, bytes([0,1,0,150]), bytes([0,1,2,100]), bytes([0,1,2,150])], {"outcome":"observed","speed":1.5}),
        ]:
            with subprocess.Popen([cli, "--media-queue", "speed", "1.5", "--json"],
                                  stdout=subprocess.PIPE) as client:
                for i, reply in enumerate(replies):
                    peer, _ = server.accept()
                    with peer, peer.makefile("rb") as stream:
                        peer.settimeout(5)
                        assert stream.read() == (b"m@I"+token if i else b"m@TR"+bytes([150]))
                        peer.sendall(reply)
                assert json.loads(client.communicate(timeout=5)[0]) == expected
                assert client.returncode == 0
        def position(state, ms):
            return bytes([0,1,state])+ms.to_bytes(4,"little")
        for replies, expected in [
            ([bytes([9])], {"outcome":"rejected"}),
            ([b""], {"outcome":"outcome_unknown"}),
            ([ack, position(3,42000), bytes([8])], {"outcome":"accepted"}),
            ([ack, position(0,0), position(2,43091)], {"outcome":"position","state":"playing","position_ms":43091}),
            ([ack, position(3,43000)], {"outcome":"position","state":"paused","position_ms":43000}),
        ]:
            with subprocess.Popen([cli,"--media-queue","seek-ms","43000","--json"],stdout=subprocess.PIPE) as client:
                for i, reply in enumerate(replies):
                    peer, _ = server.accept()
                    with peer, peer.makefile("rb") as stream:
                        peer.settimeout(5)
                        assert stream.read() == (b"m@B"+token if i else b"m@Tj43000")
                        peer.sendall(reply)
                assert json.loads(client.communicate(timeout=5)[0]) == expected
                assert client.returncode == 0
        percent_ack = ack + (216001).to_bytes(4,"little")
        for replies, expected in [
            ([ack], {"outcome":"outcome_unknown"}),
            ([ack + bytes(4)], {"outcome":"outcome_unknown"}),
            ([bytes([4])], {"outcome":"rejected"}),
            ([percent_ack,position(3,43000),bytes([8])], {"outcome":"accepted"}),
            ([percent_ack,position(0,0),position(3,108000)],
             {"outcome":"position","position_ms":108000,"duration_ms":216001,"state":"paused"}),
        ]:
            with subprocess.Popen([cli,"--media-queue","seek-percent","50","--json"],stdout=subprocess.PIPE) as client:
                for i, reply in enumerate(replies):
                    peer, _ = server.accept()
                    with peer, peer.makefile("rb") as stream:
                        peer.settimeout(5)
                        assert stream.read() == (b"m@B"+token if i else b"m@TP50")
                        peer.sendall(reply)
                assert json.loads(client.communicate(timeout=5)[0]) == expected
                assert client.returncode == 0
    searches = {
        "media_seek_percent": ["跳到一半","seek by percentage","再生位置を割合で指定","재생 위치 백분율"],
        "media_seek": ["跳轉播放位置", "seek playback", "再生位置を変更", "재생 위치 이동"],
        "media_set_volume": ["調整播放器音量", "mute playback", "プレーヤーの音量を変更", "플레이어 음량 조절"],
        "desktop_media_volume": ["查詢播放器音量", "player volume", "プレーヤーの音量", "플레이어 음량"],
        "media_set_fullscreen": ["進入全螢幕播放", "exit fullscreen playback", "全画面再生を開始", "전체 화면 재생 종료"],
        "media_set_playback": ["暫停播放", "resume playback", "再生を一時停止", "재생 재개"],
        "media_set_speed": ["設定播放倍速", "set playback speed", "再生速度を変更", "재생 속도 변경"],
        "media_set_modes": ["開啟隨機播放", "關閉重複播放", "enable shuffle", "repeat this song", "シャッフル再生を有効にする", "반복 재생 설정"],
        "media_set_visual": ["切換音樂視覺模式", "set music visualizer", "音楽表示を変更", "음악 시각화 변경"],
        "desktop_media_visual": ["音訊視覺設定", "audio visualization", "音楽ビジュアライザー", "음악 시각화"],
        "desktop_media_subtitles": ["影片字幕清單", "available subtitles", "字幕一覧", "자막 목록"],
        "desktop_media_tracks": ["影片音軌清單", "available audio tracks", "音声トラック一覧", "오디오 트랙 목록"],
        "desktop_media_queue": ["播放列表", "media queue", "再生キュー", "재생 목록"],
        "desktop_media_audio": ["音軌聲道", "media sample rate", "再生音声のチャンネル", "오디오 채널"],
        "desktop_media_shuffle": ["隨機播放", "shuffle order", "シャッフル再生", "무작위 재생"],
        "desktop_media_repeat": ["單曲重複", "repeat mode", "リピート再生", "반복 재생"],
        "desktop_media_fullscreen": ["播放器全螢幕", "media fullscreen", "全画面再生", "전체 화면 재생"],
        "desktop_media_speed": ["播放倍速", "playback speed", "再生速度", "재생 속도"],
        "desktop_media_status": ["播放進度", "playback position", "再生位置", "재생 진행률"],
    }
    for name, queries in searches.items():
        for query in queries:
            data = subprocess.check_output([cli, "--find-tools", query, "--limit", "1", "--json"])
            tool = json.loads(data)["matches"][0]["tool"]
            assert tool["name"] == name, (query, tool)
            if name == "media_seek_percent":
                assert tool["parameters"]["required"] == ["percent"]
            elif name == "media_seek":
                assert tool["parameters"]["required"] == ["position_ms"]
            elif name == "media_set_playback":
                assert tool["parameters"]["required"] == ["action"]
                assert set(tool["parameters"]["properties"]["action"]["enum"]) == {"pause","resume"}
            elif name == "media_set_volume":
                assert tool["parameters"]["required"] == ["volume"]
            elif name == "media_set_fullscreen":
                assert tool["parameters"]["required"] == ["fullscreen"]
                assert set(tool["parameters"]["properties"]["fullscreen"]["enum"]) == {"on", "off"}
            elif name == "media_set_speed":
                assert tool["parameters"]["required"] == ["speed"]
                assert set(tool["parameters"]["properties"]["speed"]["enum"]) == {
                    "0.5","0.75","1","1.25","1.5","1.75","2"}
            elif name == "media_set_modes":
                assert set(tool["parameters"]["required"]) == {"shuffle","repeat"}
                assert set(tool["parameters"]["properties"]["shuffle"]["enum"]) == {"keep","on","off"}
                assert set(tool["parameters"]["properties"]["repeat"]["enum"]) == {"keep","off","all","one"}
            elif name == "media_set_visual":
                assert set(tool["parameters"]["required"]) == {"visual", "colors"}
            else:
                assert not tool["parameters"]["required"]
    def mcp(tool, **arguments):
        requests = [
            dict(id=1, method="initialize", params={"protocolVersion":"2025-11-25"}),
            dict(method="notifications/initialized", params={}),
            dict(id=2, method="tools/call", params=dict(name=tool, arguments=arguments))
        ]
        data="".join(json.dumps(dict(jsonrpc="2.0", **req))+"\n" for req in requests)
        lines=subprocess.check_output([cli, "--mcp"], input=data, text=True, timeout=15)
        return json.loads(lines.splitlines()[-1])["result"]

    for mode in ["locked", "mac", "failed", "audio", "serve"]:
        with subprocess.Popen([desktop, mode], stdout=subprocess.PIPE) as process:
            try:
                assert process.stdout.readline().strip() == b"ready"
                def set_modes(shuffle, repeat):
                    return json.loads(invoke("modes", "set", shuffle, repeat, "--json"))
                if mode == "audio":
                    assert json.loads(invoke("volume", "--json")) == dict(volume=100, muted=False)
                    assert json.loads(invoke("volume", "37", "--json")) == dict(volume=37, muted=False)
                    for value, expected in [("mute",0),("mute",0),("unmute",37),("unmute",37),("0",0),("100",100)]:
                        result = mcp("media_set_volume", volume=value)
                        assert result.get("structuredContent") == dict(desktop_acknowledged=True,volume=expected,muted=expected==0), result
                        assert mcp("desktop_media_volume")["structuredContent"] == dict(volume=expected,muted=expected==0)
                    for invalid in ("101", "-1", "01", "toggle"):
                        invoke("volume", invalid, ok=False)
                        assert mcp("media_set_volume", volume=invalid)["isError"]
                    assert raw(b"m@U\x00") == raw(b"m@U\xff") == b"\x04"
                elif mode == "mac":
                    assert mcp("desktop_media_volume")["structuredContent"] == dict(volume=62,muted=False)
                    for value, expected in [("mute",0),("unmute",62),("25",25)]:
                        assert mcp("media_set_volume",volume=value)["structuredContent"]["volume"] == expected
                        assert json.loads(invoke("volume","--json")) == dict(volume=expected,muted=expected==0)
                else:
                    invoke("volume", "--json", ok=False)
                    assert mcp("media_set_volume", volume="mute")["isError"]
                if mode == "failed":
                    expected=dict(state="failed",media="audio",seekable=False,position_ms=43000,duration_ms=216000)
                    assert json.loads(invoke("status","--json")) == expected
                    assert mcp("desktop_media_status")["structuredContent"] == expected
                    assert seek(1000) == {"outcome":"rejected"}
                    assert mcp("media_seek_percent",percent="50")["isError"]
                    continue
                if mode == "mac":
                    initial=mcp("desktop_media_status")["structuredContent"]
                    assert initial["position_ms"]==1000 and initial["seekable"], initial
                    assert mcp("media_seek", position_ms="-1")["isError"]
                    assert mcp("media_seek", position_ms="216001")["isError"]
                    invoke("seek-time", "0:60", "--json", ok=False)
                    assert mcp("media_seek", position_ms="0:60")["isError"]
                    reached=mcp("media_seek", position_ms="0:43.000")
                    assert reached.get("structuredContent")==dict(desktop_acknowledged=True,
                        observed=True,position_ms=43000,state="paused"), reached
                    assert mcp("desktop_media_status")["structuredContent"]["position_ms"]==43000
                    for value in ("101","-1","50.1","050"):
                        assert mcp("media_seek_percent",percent=value)["isError"]
                    for value, target in [("50",108000),("0",0)]:
                        result=mcp("media_seek_percent",percent=value)
                        assert result.get("structuredContent")==dict(desktop_acknowledged=True,
                            observed=True,position_ms=target,duration_ms=216000,state="paused"),result
                    assert mcp("media_seek_percent",percent="100")["isError"]
                    assert mcp("desktop_media_status")["structuredContent"]["state"]=="ended"
                    continue
                if mode == "locked":
                    assert mcp("media_seek_percent",percent="50")["isError"]
                    assert mcp("media_seek", position_ms="43000")["isError"]
                    assert seek(0) == {"outcome":"rejected"}
                    assert set_modes("on", "one") == {"outcome":"rejected"}
                    assert set_visual("cover", "on") == {"outcome": "rejected"}
                    invoke("visual", "set", "both", "off", ok=False)
                    invoke("visual", "--json", ok=False)
                    invoke("visual", "cover", ok=False)
                    invoke("visual", "colors", "on", ok=False)
                    invoke("--json", ok=False)
                    invoke("shuffle", "on", ok=False)
                    invoke("shuffle", "--json", ok=False)
                    invoke("repeat", "all", ok=False)
                    invoke("repeat", "--json", ok=False)
                    assert fullscreen("off") == {"outcome": "rejected"}
                    invoke("fullscreen", "--json", ok=False)
                    invoke("fullscreen", "off", ok=False)
                    invoke("show", ok=False)
                    invoke("audio", "--json", ok=False)
                    invoke("subtitles", "--json", ok=False)
                    invoke("subtitle", "off", ok=False)
                    invoke("subtitle", "1", ok=False)
                    invoke("tracks", "--json", ok=False)
                    invoke("track", "1", ok=False)
                    for action in ("pause","resume"):
                        assert json.loads(invoke(action,"--json")) == {"outcome":"rejected"}
                    invoke("speed", "--json", ok=False)
                    invoke("speed", "1.5", ok=False)
                    assert json.loads(invoke("speed","1.5","--json")) == {"outcome":"rejected"}
                    invoke("status", "--json", ok=False)
                    for action in ("pause", "resume", "toggle"):
                        invoke(action, ok=False)
                    invoke("seek-ms", "0", ok=False)
                    invoke("skip-ms", "-5000", ok=False)
                    invoke("seek-percent", "50", ok=False)
                    continue
                assert fullscreen("off") == {"outcome":"acknowledged", "fullscreen":False}
                assert raw(b"m@F2") == bytes([4])
                assert raw(b"m@F01") == bytes([4])
                assert json.loads(invoke("fullscreen", "--json")) == {"fullscreen": False}
                invoke("fullscreen", "toggle", ok=False)
                assert json.loads(invoke("speed", "--json")) == {"speed": None}
                invoke("speed", "1.25", ok=False)
                def visual():
                    return json.loads(invoke("visual", "--json"))
                if mode == "audio":
                    assert visual() == {"visual": "both", "colors": False}
                    for style, cycle, expected, active in [
                        ("waveform", "on", "waveform", True),
                        ("keep", "off", "waveform", False),
                        ("cover", "keep", "cover", False),
                    ]:
                        assert set_visual(style, cycle) == {
                            "outcome": "acknowledged", "visual": expected, "colors": active}
                        assert visual() == {"visual": expected, "colors": active}
                    invoke("visual", "set", "keep", "keep", ok=False)
                    for msg in (b"m@W", b"m@W0", b"m@W0!", b"m@W4+", b"m@W==", b"m@W0+x"):
                        assert raw(msg) == b"\4", msg
                    assert visual() == {"visual": "cover", "colors": False}
                    invoke("visual", "colors", "on")
                    for style in ("spectrum", "waveform", "both", "cover", "cover"):
                        invoke("visual", style)
                        assert visual() == {"visual": style, "colors": True}
                    assert "封面".encode() in invoke("visual")
                else:
                    # 重啟桌面後，尚未開啟播放器就能讀取偏好。
                    assert visual() == {"visual": "cover", "colors": True}
                    invoke("visual", "colors", "off")
                    invoke("visual", "invalid", ok=False)
                    invoke("visual", "colors", "toggle", ok=False)
                    for msg in (b"m@V4", b"m@V01", b"m@V\0"):
                        assert raw(msg) == b"\4"
                    assert visual() == {"visual": "cover", "colors": False}
                assert json.loads(invoke("tracks", "--json")) == {"current": None, "tracks": []}
                assert json.loads(invoke("subtitles", "--json")) == {"current": None, "tracks": []}
                invoke("subtitle", "off", ok=False)
                for n in ["0", "1", "33", "-1"]:
                    invoke("subtitle", n, ok=False)
                    invoke("track", n, ok=False)
                audio = json.loads(invoke("audio", "--json"))
                status = json.loads(invoke("status", "--json"))
                if mode == "audio":
                    assert status == {"state": "playing", "media": "audio", "position_ms": 1234,
                                      "duration_ms": 4000, "seekable": True}, status
                    assert b"0:00:01 / 0:00:04" in invoke("status")
                    invoke("pause")
                    invoke("resume")
                    invoke("toggle")
                    invoke("seek-ms", "0")
                    invoke("seek-ms", "4000")
                    assert seek(4001) == {"outcome":"rejected"}
                    assert seek(1234) == {"outcome":"accepted"}
                    for value in ("+1000", "-1000", "250"):
                        invoke("skip-ms", value)
                    for value in ("0", "-4294967296", "4294967296", "++1"):
                        invoke("skip-ms", value, ok=False)
                    for value in ("0", "33", "100"):
                        invoke("seek-percent", value)
                    for value in ("-1", "101", "2.5"):
                        invoke("seek-percent", value, ok=False)
                    for msg in (b"m@P101", b"m@P", b"m@J1", b"m@J-0", b"m@J+", b"m@J+4294967296"):
                        assert raw(msg) != b"\0", msg
                    for ms in ["4001", "-1", "4294967296", "bad"]:
                        invoke("seek-ms", ms, ok=False)
                    for msg in [b"m@j", b"m@j1x", b"m@j4294967296", b"m@t1", b"m@h1", b"m@g1"]:
                        assert raw(msg) != b"\0"
                    assert audio == {"source": "player", "route": "hrtf_device",
                                     "channels": 2, "sample_rate_hz": 96000}, audio
                    assert b"96000 Hz" in invoke("audio")
                    continue
                assert status["state"] == "idle" and status["position_ms"] is None
                for action in ("pause", "resume", "toggle"):
                    invoke(action, ok=False)
                assert audio == dict.fromkeys(("source", "route", "channels", "sample_rate_hz"))
                check(None, [])
                invoke("show")
                names = ["開場 A.flac", "第二段.mkv", "tab\tline\n.mp3"]
                for name in names:
                    path = Path(tmp, name)
                    path.write_bytes(b"\0")
                    invoke("append", path)
                check(1, names)
                def shuffle():
                    return json.loads(invoke("shuffle", "--json"))
                assert shuffle() == {"shuffle":False, "order":[1,2,3]}
                assert set_modes("on","one") == {"outcome":"acknowledged","shuffle":True,"repeat":"one"}
                first = shuffle()
                assert first["shuffle"] and first["order"][0] == 1
                assert set_modes("keep","all") == {"outcome":"acknowledged","shuffle":True,"repeat":"all"}
                assert shuffle() == first
                for msg in (b"m@M0x", b"m@Mx0", b"m@M==", b"m@M0", b"m@M001", b"m@d=", b"m@f="):
                    assert raw(msg) != b"\0"
                invoke("modes","set","keep","keep",ok=False)
                assert shuffle() == first and json.loads(invoke("repeat","--json")) == {"repeat":"all"}
                assert set_modes("off","keep") == {"outcome":"acknowledged","shuffle":False,"repeat":"all"}
                invoke("modes","set","keep","off")
                check(1,names)
                invoke("shuffle", "on")
                order = shuffle()["order"]
                assert order[0]==1 and sorted(order)==[1,2,3]
                invoke("shuffle", "on")
                assert shuffle() == {"shuffle":True, "order":order}
                invoke("previous", ok=False)
                invoke("next")
                check(order[1], names)
                invoke("append", path)
                extended = shuffle()["order"]
                assert extended[:2]==order[:2] and sorted(extended)==[1,2,3,4]
                invoke("remove", "4")
                assert shuffle()["order"]==order
                invoke("previous")
                check(1, names)
                invoke("shuffle", "bad", ok=False)
                for msg in [b"m@f2",b"m@f01",b"m@fx"]:
                    assert raw(msg) != b"\0"
                assert "隨機播放".encode() in invoke("shuffle")
                invoke("shuffle", "off")
                assert shuffle() == {"shuffle":False, "order":[1,2,3]}
                assert json.loads(invoke("repeat", "--json")) == {"repeat":"off"}
                for mode_name in ["one", "all"]:
                    invoke("repeat", mode_name)
                    assert json.loads(invoke("repeat", "--json")) == {"repeat":mode_name}
                invoke("previous")
                check(3, names)
                invoke("next")
                check(1, names)
                invoke("repeat", "invalid", ok=False)
                for msg in (b"m@d3", b"m@d00", b"m@d-"):
                    assert raw(msg) != b"\0"
                assert "全部重複".encode() in invoke("repeat")
                invoke("repeat", "off")
                assert b"tab\tline" not in invoke()
                status = json.loads(invoke("status", "--json"))
                assert status["state"] == "external" and status["position_ms"] is None
                invoke("seek-ms", "0", ok=False)
                invoke("move", "1", "3")
                check(3, [names[1], names[2], names[0]])
                invoke("next", ok=False)
                invoke("previous")
                invoke("remove", "1")
                check(1, [names[2], names[0]])
                invoke("next")
                invoke("play", "1")
                invoke("remove", "1")
                check(1, [names[0]])
                invoke("move", "0", "1", ok=False)
                invoke("move", "1", "2", ok=False)
                invoke("append", "/etc/passwd", ok=False)
                for data in [b"m@r\0", b"m@p\xff", b"m@cX", b"m@a/a\0b", b"m@m\1"]:
                    assert raw(data) != b"\0"
                check(1, [names[0]])
                invoke("clear")
                check(None, [])
                invoke("keep-current", ok=False)
                assert all(Path(tmp, name).exists() for name in names)
                invoke("shuffle", "on")
                assert shuffle() == {"shuffle":True, "order":[]}
                for i in range(64):
                    assert raw(b"m@a/tmp/" + b"x"*250 + b".flac") == b"\0"
                invoke("append", path, ok=False)
                check(1, ["x"*250+".flac"]*64)
                assert sorted(shuffle()["order"])==list(range(1,65))
                assert raw(b"m@Kx") != b"\0"
                invoke("keep-current")
                invoke("keep-current")
                check(1, ["x"*250+".flac"])
                assert shuffle() == {"shuffle":True, "order":[1]}
                invoke("append", path)
                check(1, ["x"*250+".flac", Path(path).name])
            finally:
                process.terminate()
print("播放佇列 CLI、MCP 跳轉、四語工具搜尋、鎖定拒絕、重排、格式與容量邊界通過")
