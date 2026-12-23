"""由主程式放入一次性 LibreOffice 設定檔，在同一程序批次讀取 UNO 節點。"""


def run_job():
    import importlib.util
    from zipimport import zipimporter
    import json
    import uno
    from pathlib import Path

    # 所有路徑都相對於受控的私人設定檔。工作描述由 Rust 輸入驗證與主程序建立。
    stage = Path(uno.fileUrlToSystemPath(__file__)).resolve().parents[4]
    spec = zipimporter(str(stage / "office.pyz")).find_spec("agentic_office_engine")
    engine = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(engine)
    kind, command, request = json.loads((stage / "job.json").read_text(encoding="utf-8"))
    try:
        reply = engine.process_document(XSCRIPTCONTEXT.getDesktop(), stage, kind, command, request)
    except ValueError as error:
        reply = {"error": str(error)}
    return json.dumps(reply, ensure_ascii=False)


g_exportedScripts = (run_job,)
