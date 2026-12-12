#!/bin/sh
# 從上游固定版本編譯實驗用 CUDA 生圖核心，保留原始碼原貌。
set -eu
mkdir -p "$1"
cd "$1"
sha=ae410010d8eec6157e40fc097fb0c8194c828f21da46466521b3e0cdcf845cf8
if [ ! -f strata.tar.gz ]; then
    curl -qfsSL --proto '=https' https://codeload.github.com/Niko1221/Strata/tar.gz/refs/tags/v0.2.29 -o strata.tar.gz
fi
echo "$sha  strata.tar.gz" | shasum -a 256 -c -
tar xzf strata.tar.gz
cd Strata-0.2.29
python3 terminal/tools/image/sdcpp_noise/apply.py --prepare ../noise
python3 - <<'PY'
from pathlib import Path
s = Path('engine/src/image/qi21_image_main.cpp').read_text()
key = 'else if (a == "--prompt"'
assert s.count(key) == 1
Path('../main.cpp').write_text('#include <fstream>\n' + s.replace(key, '''else if (a == "--prompt-file" && (v = next())) {
            std::ifstream in(v, std::ios::binary);
            if (!in) return usage();
            char buf[65537];
            in.read(buf, sizeof(buf));
            if (!in.eof() || in.bad()) return usage();
            prompt.assign(buf, in.gcount());
            have_prompt = true;
        }
        ''' + key))
PY
docker run --rm --platform linux/amd64 --network none -v "$PWD/..:/out" -w /out/Strata-0.2.29/engine nvidia/cuda:12.6.3-devel-ubuntu22.04 \
    nvcc -O3 -std=c++17 -arch=sm_89 -Iinclude -Isrc/image/te -Isrc/image/vae -I../terminal/tools/image/sdcpp_noise -I/out/noise \
    -Xcompiler -ffp-contract=off /out/main.cpp src/image/pipeline/qi21_glue.cpp \
    src/image/te/qwen2_tok.cpp src/image/te/qwen3vl_te.cu src/image/te/te_dequant.cu src/image/te/te_dequant_host.cpp \
    src/image/dit/qi21_dit.cu src/image/dit/qi21_kernels.cu src/image/dit/dit_gemm.cu src/image/dit/qi21_rope.cpp \
    src/image/vae/wan_vae.cu src/image/vae/qi21_pixels.cpp src/image/noise/qi21_noise.cpp \
    src/image/sample/qi21_sampler.cpp src/image/png/png_write.cpp -lcublas -o /out/strata-image
