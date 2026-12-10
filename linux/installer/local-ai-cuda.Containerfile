FROM ubuntu:24.04@sha256:b7521181b30c566b297c6b60a0a59124213353c05552c67c76285ffef2866486 AS pack
RUN apt-get update && apt-get install -y --no-install-recommends libgomp1 && rm -rf /var/lib/apt/lists/*
COPY llama-b12977-bin-ubuntu-cuda-13.5-x64.tar.gz cudart-llama-b12977-bin-ubuntu-cuda-13.5-x64.tar.gz local-ai-cuda-run /src/
RUN set -eu; \
    mkdir -p /src/engine /src/cuda /out/lib /out/licenses; \
    tar -xzf /src/llama-b12977-bin-ubuntu-cuda-13.5-x64.tar.gz -C /src/engine --strip-components=1; \
    tar -xzf /src/cudart-llama-b12977-bin-ubuntu-cuda-13.5-x64.tar.gz -C /src/cuda --strip-components=1; \
    cd /src/engine; \
    cp -a libggml-cpu-*.so libggml-cuda.so /out/; \
    cp -a libggml.so.* libggml-base.so.* libllama.so.* libllama-common.so.* libmtmd.so.* libllama-server-impl.so /out/lib/; \
    install -m 755 llama-server /out/llama-server; \
    install -m 644 LICENSE /out/LICENSE; \
    install -m 644 /src/cuda/libcudart.so.13 /src/cuda/libcublas.so.13 /src/cuda/libcublasLt.so.13 /out/lib/; \
    install -m 644 /usr/lib/x86_64-linux-gnu/libutil.so.1 /out/lib/libutil.so.1; \
    install -m 755 /src/local-ai-cuda-run /out/run; \
    install -m 755 /lib64/ld-linux-x86-64.so.2 /out/loader; \
    for pkg in libc6 libgcc-s1 libgomp1 libssl3t64 libstdc++6; do \
        install -m 644 "/usr/share/doc/$pkg/copyright" "/out/licenses/$pkg"; \
    done
# 驅動介面由主機提供。只允許 libcuda.so.1 在打包時尚未解析。
RUN set -eu; \
    LD_LIBRARY_PATH=/out/lib ldd /out/llama-server /out/libggml-*.so > /tmp/required; \
    awk '$2=="=>" && $3=="not" && $1!="libcuda.so.1" {print; missing=1} END {exit missing}' /tmp/required; \
    awk '$2=="=>" && $3 ~ /^\/lib\// {print $1,$3}' /tmp/required | sort -u > /tmp/bundled; \
    while read -r name library; do install -m 644 "$library" "/out/lib/$name"; done < /tmp/bundled; \
    ln -s ../loader /out/lib/ld-linux-x86-64.so.2; \
    if [ -e /out/lib/libcuda.so.1 ]; then exit 1; fi; \
    /out/run --version 2>&1 | tee /tmp/version; \
    grep -F '1579b025' /tmp/version; \
    /out/run --help > /tmp/help; \
    for flag in --load-mode --lazy-mode --no-op-offload --fit-target --no-ui --list-devices; do \
        grep -Fq -- "$flag" /tmp/help || exit 1; \
    done
FROM scratch AS cuda
COPY --from=pack /out/ /
