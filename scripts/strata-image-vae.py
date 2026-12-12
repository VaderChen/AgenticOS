"""將站台既有 Comfy-Org Qwen-Image 2.1 VAE 標頭轉為 Strata 命名，張量內容不變。"""
import hashlib
import json
import shutil
import sys


def rename(key):
    pairs = [
        ("conv2.", "post_quant_conv."), ("conv1.", "quant_conv."),
        ("decoder.conv1.", "decoder.conv_in."), ("decoder.head.0.", "decoder.norm_out."),
        ("decoder.head.2.", "decoder.conv_out."), ("decoder.middle.0.", "decoder.mid_block.resnets.0."),
        ("decoder.middle.1.", "decoder.mid_block.attentions.0."),
        ("decoder.middle.2.", "decoder.mid_block.resnets.1."),
    ]
    for before, after in pairs:
        if key.startswith(before):
            key = after + key[len(before):]
            break
    if key.startswith("decoder.upsamples."):
        _, _, i, _, j, rest = key.split(".", 5)
        group = "upsampler" if j == "3" else "resnets." + j
        key = f"decoder.up_blocks.{i}.{group}.{rest}"
    if key.startswith("decoder."):
        for idx, name in enumerate(["norm1", "conv1", "norm2", "conv2"]):
            key = key.replace(f".residual.{(0, 2, 3, 6)[idx]}.", f".{name}.")
        key = key.replace(".shortcut.", ".conv_shortcut.")
    return key


def convert(src, dest):
    with open(src, "rb") as f:
        if hashlib.file_digest(f, "sha256").hexdigest() != "bb21f7473051e1ac368515dd3f2e15cd44d7a11748ee8823e1ddca3e4876b7c9":
            raise ValueError("VAE 版本不符")
        f.seek(0)
        old = json.loads(f.read(int.from_bytes(f.read(8), "little")))
        new = {}
        for k, v in old.items():
            key = rename(k)
            if key in new:
                raise ValueError("VAE 欄位重複")
            if key.endswith(".weight") and len(v["shape"]) == 5 and v["shape"][2] == 1:
                del v["shape"][2]
            new[key] = v
        data = json.dumps(new, separators=(",", ":")).encode()
        data += b" " * (-len(data) % 8)
        with open(dest, "xb") as out:
            out.write(len(data).to_bytes(8, "little"))
            out.write(data)
            shutil.copyfileobj(f, out, 1 << 20)


if __name__ == "__main__":
    convert(*sys.argv[1:])
