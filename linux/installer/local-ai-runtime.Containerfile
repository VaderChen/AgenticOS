FROM alpine:3.24.4 AS build
RUN apk add --no-cache build-base ccache cmake linux-headers samurai vulkan-headers vulkan-loader-dev shaderc spirv-headers spirv-tools-dev
COPY llama.tar.gz /src/llama.tar.gz
ARG TARGETARCH
ARG JOBS=6
RUN --mount=type=cache,id=llama-ccache-${TARGETARCH},target=/root/.cache/ccache \
    mkdir -p /src/llama /out && tar -xzf /src/llama.tar.gz -C /src/llama --strip-components=1 && \
    cmake -S /src/llama -B /src/build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache \
      -DBUILD_SHARED_LIBS=OFF -DGGML_VULKAN=ON -DGGML_NATIVE=OFF -DGGML_OPENMP=OFF \
      -DGGML_AVX=OFF -DGGML_AVX2=OFF -DGGML_AVX512=OFF -DGGML_FMA=OFF -DGGML_F16C=OFF -DGGML_BMI2=OFF \
      -DCMAKE_EXE_LINKER_FLAGS='-static-libstdc++ -static-libgcc' \
      -DLLAMA_OPENSSL=OFF -DLLAMA_SUBPROCESS=OFF -DLLAMA_BUILD_TESTS=OFF -DLLAMA_BUILD_EXAMPLES=OFF \
      -DLLAMA_BUILD_IS_DEV=OFF -DLLAMA_BUILD_NUMBER=12977 -DLLAMA_BUILD_COMMIT=1579b025 \
      -DLLAMA_BUILD_UI=OFF -DLLAMA_USE_PREBUILT_UI=OFF -DLLAMA_BUILD_SERVER=ON && \
    cmake --build /src/build --target llama-server -j "$JOBS" && \
    install -m 755 /src/build/bin/llama-server /out/llama-server && \
    strip /out/llama-server && install -m 644 /src/llama/LICENSE /out/LICENSE && \
    /out/llama-server --version
FROM scratch AS portable
COPY --from=build /out/ /

FROM build AS optimized
ARG TARGETARCH
ARG JOBS=6
RUN --mount=type=cache,id=llama-ccache-${TARGETARCH},target=/root/.cache/ccache \
    test "$TARGETARCH" = amd64 && \
    cmake -S /src/llama -B /src/build \
      -DGGML_AVX=ON -DGGML_AVX2=ON -DGGML_FMA=ON -DGGML_F16C=ON -DGGML_BMI2=ON && \
    cmake --build /src/build --target llama-server -j "$JOBS" && \
    install -m 755 /src/build/bin/llama-server /out/llama-server && strip /out/llama-server
FROM scratch AS avx2
COPY --from=optimized /out/ /
