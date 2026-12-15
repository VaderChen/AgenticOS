"""檢查 Word、簡報的統計含草稿、跨頁且不寫入原檔。"""
import json
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory
from office_slide_shapes_smoke import office

binary = sys.argv[1]
with TemporaryDirectory() as folder:
    for kind, first in [("docx","body/1"),("pptx","slide/1/1/1")]:
        path = Path(folder) / ("統計."+kind)
        edits = [dict(part=1,id=first,before="",text="中文 It's")]
        office(binary,"save",kind,path,request=dict(edits=edits,append=["Test 2"]))
        original = path.read_bytes()
        part = 2 if kind=="pptx" else 1
        request = dict(statistics=True,part=part)
        result = office(binary,"read",path,request=request)
        assert result["statistics"] == dict(words=5,characters=13,nonspace=11,paragraphs=2), result
        assert result["part_statistics"]["words"] == (2 if part==2 else 5)
        request.update(revision=result["revision"],append=["早安 😀"])
        args = dict(path=str(path),request=json.dumps(request))
        calls = [dict(id=1,method="initialize",params=dict(protocolVersion="2025-11-25")),
                 dict(method="notifications/initialized"),
                 dict(id=2,method="tools/call",params=dict(name="office_read",arguments=args))]
        raw = "".join(json.dumps(dict(jsonrpc="2.0",**c))+"\n" for c in calls)
        reply = subprocess.check_output([binary,"--mcp","--allow","office_read"],input=raw,text=True,timeout=60)
        response = json.loads(reply.splitlines()[-1])["result"]
        assert not response["isError"],response
        stats = response["structuredContent"]["statistics"]
        assert stats==dict(words=7,characters=17,nonspace=14,paragraphs=3),stats
        assert original==path.read_bytes()
        print(kind,"字數統計與 MCP 草稿通過")
