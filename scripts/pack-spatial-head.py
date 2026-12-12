#!/usr/bin/env python3
"""轉換 Lee Perry-Smith 的公開頭部掃描，供空間音訊 WebView 使用。"""

import argparse
import hashlib
import json
from pathlib import Path
import struct
import zlib

import numpy as np


SHA256 = "402b8a8ac9f03232e6d64b5962929703a069daf99d3c49ac8eb0e48bedc9c576"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    glb = args.source.read_bytes()
    if hashlib.sha256(glb).hexdigest() != SHA256:
        parser.error("LeePerrySmith.glb 的 SHA-256 不符")
    json_length = struct.unpack_from("<I", glb, 12)[0]
    model = json.loads(glb[20:20+json_length])
    binary = glb[28+json_length:]

    def accessor(index, dtype, width):
        info = model["accessors"][index]
        view = model["bufferViews"][info["bufferView"]]
        offset = view.get("byteOffset", 0) + info.get("byteOffset", 0)
        return np.frombuffer(binary, dtype, info["count"] * width, offset).reshape(-1, width)

    primitive = model["meshes"][0]["primitives"][0]
    raw_positions = accessor(primitive["attributes"]["POSITION"], "<f4", 3)
    raw_normals = accessor(primitive["attributes"]["NORMAL"], "<f4", 3)
    triangles = accessor(primitive["indices"], "<u2", 1).reshape(-1, 3)

    # 保留眼鼻與下顎輪廓，將同格的頂點合併後重算頂點平均位置及法向量。
    cells, inverse, count = np.unique(np.rint(raw_positions / .13).astype(np.int32),
                                      axis=0, return_inverse=True, return_counts=True)
    positions = np.zeros(cells.shape, dtype=np.float64)
    normals = np.zeros_like(positions)
    np.add.at(positions, inverse, raw_positions)
    np.add.at(normals, inverse, raw_normals)
    positions *= .156 / count[:, None]
    normals /= np.maximum(1e-8, np.linalg.norm(normals, axis=1))[:, None]
    faces = inverse[triangles]
    faces = faces[(faces[:, 0] != faces[:, 1]) & (faces[:, 1] != faces[:, 2]) & (faces[:, 0] != faces[:, 2])]

    key = np.maximum(0., (normals * [-.45, .58, .68]).sum(axis=1))
    fill = np.maximum(0., (normals * [.65, .28, -.70]).sum(axis=1))
    shade = (.51 + .48 * key + .15 * fill)[:, None]
    color = np.clip(shade * np.array([.72, .79, .85]), 0, 1)
    vertices = np.hstack((positions, color))[faces]
    data = np.rint(vertices * 16384).astype("<i2").tobytes()
    args.output.write_bytes(zlib.compress(data, 9))
    print(f"保留 {len(faces)} 個三角形，原始頂點資料 {len(data)} 位元組。")


if __name__ == "__main__":
    main()
