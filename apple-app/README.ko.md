# AgenticOS Apple 앱 프로토타입

[繁體中文](README.md) · [English](README.en.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

macOS 앱과 iPadOS 앱은 부팅 메뉴, 환경 관리자, ARM64 Linux 사용자 공간 호환 계층을 공유합니다. 두 앱 모두 배포 패키지에 포함된 `agenticos-desktop` ELF 실행 파일을 직접 시작합니다. macOS에서는 설치할 때 APK를 검증하고 압축을 풉니다. iPadOS에서는 빌드할 때 서명된 APK에서 데이터를 추출하고, 환경을 설치할 때 데이터와 ELF의 SHA-256을 확인합니다.

## 주요 기능

- **AgenticOS ARM64 설치**를 선택하면 여러 환경을 만들고 각각 부팅할 수 있습니다. 각 환경의 `linux-root`, AgenticFS 데이터 볼륨, 대화 기록은 Application Support의 `AgenticOS/Environments/<UUID>` 아래에 저장됩니다. **전원 → 지금 종료**를 선택하면 Linux 세션을 닫고 환경 선택 메뉴로 돌아갑니다. 환경을 삭제할 때는 확인 대화상자가 표시됩니다.
- Unicorn이 게스트 CPU 명령을 실행합니다. ELF 로더, Linux 시스템 호출 변환, 파일 경로 격리, `fbdev` 및 `evdev` 장치는 프로젝트에서 구현합니다. macOS와 iPadOS는 그래픽 작업자 ABI를 통해 데스크톱 합성, 대화 화면의 빛 띠, 삼각형 장면을 Metal로 보냅니다. 호환 계층은 `fbdev` 화면을 표시하도록 Metal과 픽셀 메모리를 공유합니다. AppKit은 키보드와 마우스 입력을 전달하고 UIKit은 터치 입력을 전달합니다. [Unicorn API](https://github.com/unicorn-engine/unicorn/blob/master/include/unicorn/unicorn.h) · [iOS에 Python 내장하기](https://docs.python.org/3.14/using/ios.html)
- 테스트 범위에는 데스크톱 창, 대화 화면의 빛 띠, 콘솔 키보드·마우스 입력, 데이터 볼륨이 포함됩니다. Linux는 rtnetlink와 sysfs를 통해 유선 인터페이스 `eth0`을 찾습니다. Apple 네트워크 스택이 IPv4·IPv6의 TCP·UDP 소켓을 처리하고 DNS 및 조회 가능한 경로 정보를 제공합니다. 실제 Wi-Fi 및 유선 연결은 iPadOS가 관리합니다.
- 데스크톱의 마이크 버튼과 도구 막대의 **음성 대화**는 기기 마이크를 사용합니다. iPadOS 26 및 macOS 26 이상에서는 처음 사용할 때 선택한 언어의 음성 리소스를 다운로드하면 이후 오프라인으로 인식할 수 있습니다. **답변 읽어주기**는 시스템 오디오 출력을 사용합니다. 범용 Linux 오디오 장치, 서비스 관리, 자식 프로세스, 전체 `agenticos --linux-desktop` 서비스는 개발 중입니다.
- **모델 설정 → 로컬 AI**에서 기기 메모리에 맞는 GGUF 모델을 다운로드할 수 있습니다. 앱은 파일 크기와 SHA-256을 확인한 뒤 내장 llama.cpp로 추론합니다. Metal 지원 기기에서는 GPU를 사용합니다. 같은 기기의 환경들은 모델 가중치를 공유하며 대화 기록은 각 환경에 저장합니다. 지원되는 모델은 같은 대화의 후속 질문에서 입력 앞부분이 일치하면 이미 처리한 토큰을 다시 사용합니다. 대화를 바꾸면 새 추론 컨텍스트를 만들고 앱이 백그라운드로 전환되면 캐시를 해제합니다.
- 모델 설정에서 OpenAI 호환 `/v1/responses` API를 사용할 수 있습니다. 원격 연결은 HTTPS를 사용하며 Mac에서 실행하는 로컬 서버에는 `http://127.0.0.1`로 연결할 수 있습니다. API 키는 실행 중인 프로세스의 메모리에만 보관합니다.
- 모델이 `linux_uname`을 호출하면 Swift 런타임이 설치된 정적 ARM64 ELF를 로드합니다. 도구에 필요한 A64 명령과 Linux ABI의 `uname`, `write`, `exit`를 처리하고 결과를 모델에 반환합니다. [Arm ELF ABI](https://github.com/ARM-software/abi-aa/blob/main/aaelf64/aaelf64.rst) · [Linux 시스템 호출 규약](https://man7.org/linux/man-pages/man2/syscall.2.html)

## macOS에서 빌드 및 실행

Xcode, Zig, ARM64 릴리스 APK와 서명 검증용 공개 키를 준비합니다. 첫 빌드에서 Xcode가 지정된 버전의 llama.cpp XCFramework를 받아 해시를 검증합니다. 체크아웃 후 데스크톱 리소스가 없으면 저장소 루트에서 `scripts/prepare-source-assets.sh`을 실행한 뒤 `cargo run --locked --release --bin image-build -- --resources`를 실행합니다. 아래 명령은 `apple-app/`에서 실행합니다.

```sh
sh Scripts/prepare-arm64-userland.sh
xcodebuild -project AgenticOS.xcodeproj -scheme AgenticOS -configuration Debug \
  -destination 'platform=macOS,arch=arm64' -derivedDataPath .build/mac-arm64 \
  ARCHS=arm64 CODE_SIGN_IDENTITY=- build
open .build/mac-arm64/Build/Products/Debug/AgenticOS.app
```

준비 스크립트는 `VERSION`이 가리키는 OTA ARM64 릴리스 디렉터리와 `build/host/installer/trust/package.rsa.pub`를 사용합니다. 저장소와 신뢰 경로는 `AGENTICOS_ARM64_REPOSITORY` 및 `AGENTICOS_APK_TRUST`로 변경할 수 있습니다. 스크립트는 Unicorn을 준비하고 Meson, Ninja, OpenSSL, zstd로 `apk-tools`를 빌드합니다. macOS 앱은 빌드에 사용한 Xcode의 Python3 프레임워크를 연결하고 내장 사용자 공간 런타임을 같은 프로세스에서 불러옵니다. Zig가 별도 경로에 있으면 Xcode에서 `AGENTICOS_ZIG`를 설정합니다.

환경 설치 후 목록에서 **시작**을 누릅니다. Linux 데스크톱에서 `F9`를 누르면 AgenticOS 콘솔이 열립니다. 최소 배포 대상은 iPadOS 17과 macOS 14입니다.

## 실제 iPad에서 실행

`apple-app/`에서 `sh Scripts/prepare-ipad-userland.sh`를 실행합니다. 스크립트가 지정된 버전의 내장 Python, AArch64 전용 Unicorn 인터프리터, 검증된 ARM64 Linux 데이터를 준비합니다. iPad용 엔진은 링크 시 ThinLTO를 사용해 컴파일러가 인터프리터와 네이티브 함수 간의 호출을 소스 파일 경계를 넘어 최적화할 수 있도록 합니다. 개발자 모드를 켠 등록 기기를 사용하고 아래의 DEVICE_ID와 TEAM_ID를 실제 기기 ID와 개발 팀 ID로 바꿉니다. 새 릴리스를 준비할 때 스크립트는 이전에 검증한 데스크톱 ELF를 로컬 빌드 캐시에 보관합니다. 앱은 실행 파일의 SHA-256에 맞는 가속 정보를 선택하므로 기존 환경에서도 설치된 데스크톱 버전을 계속 사용할 수 있습니다.

```sh
xcodebuild -project AgenticOS.xcodeproj -scheme AgenticOS -configuration Debug \
  -destination 'platform=iOS,id=DEVICE_ID' -derivedDataPath .build/ipad-arm64 \
  DEVELOPMENT_TEAM=TEAM_ID -allowProvisioningUpdates build
```

Xcode에서 iPad를 선택한 다음 **Run**을 눌러 앱을 설치하고 열 수도 있습니다. ARM64 환경을 설치하고 시작하면 데스크톱이 전체 화면으로 열립니다. 다섯 손가락을 화면에 대고 오므리면 도구 막대가 나타나고, **전체 화면**을 누르면 다시 숨겨집니다. 이 동작으로 홈 화면이 열리면 **설정 → 멀티태스킹 및 제스처**에서 네 손가락 및 다섯 손가락 앱 전환을 끕니다. 앱 창의 크기는 iPadOS 멀티태스킹 설정을 따릅니다. [iPad 제스처 설정](https://support.apple.com/guide/ipad/change-multitasking-gestures-settings-ipad-ipad2q9j404h2/ipados)

로컬 모델 다운로드가 끝나면 현재 데스크톱 대화에서 사용할 수 있습니다. 모델을 바꾸려면 **모델 설정**에서 다른 설치된 모델을 고르거나 Responses API 설정을 저장합니다. 모델은 앱 도구 막대에서 설치합니다. 배포판에 포함된 Alpine 설치 프로그램은 APK와 OpenRC에 의존하므로 모델 다운로드와 추론은 앱에서 처리합니다.

처음 사용할 때 마이크 접근을 허용하고 음성 리소스 다운로드가 끝날 때까지 기다립니다. 녹음 중에는 인식한 텍스트가 실시간으로 표시됩니다. 말을 시작한 뒤 3초 동안 말이 없으면 녹음이 자동으로 끝납니다. 마이크를 다시 누르면 즉시 끝낼 수 있습니다. **음성 대화**는 인식한 텍스트를 선택한 모델로 전송합니다. 전체 화면 대화에는 질문에 이어 답변이 표시되고 답변이 음성으로 재생됩니다. 데스크톱 텍스트 입력란의 받아쓰기는 편집할 수 있도록 인식 결과를 입력란에 넣습니다. [Apple 기기 내 음성 리소스](https://developer.apple.com/documentation/speech/assetinventory)

**콘솔**은 Linux에 `F9`를 보내고, **키보드**는 iPad 키보드로 데스크톱에 입력할 수 있게 합니다. Xcode 실기기 테스트 `AgenticOSUITests/iPadDesktopUITests/testInstallTouchAndRestoreDesktop`는 `/ipad-resume.txt`를 작성하고 게스트 전원 메뉴로 종료합니다. OS 메뉴가 나타나는지 확인하고 앱을 다시 열어 파일을 읽습니다.

## 화면 표시 및 성능 진단

macOS와 iPadOS는 데스크톱을 시작할 때 표시 영역을 물리 픽셀로 환산하고, 같은 크기를 프레임버퍼와 마우스·터치 좌표 변환에 사용합니다. ARM64 및 x64 PC는 Linux 프레임버퍼가 보고한 디스플레이 모드를 사용합니다. 세 경로 모두 동일한 논리 배율 규칙을 적용해 조작 요소의 크기를 유지합니다. 실행 중 창 크기를 바꾸면 현재 화면이 비율에 맞게 조정되며 다음 부팅 때 Linux가 새 프레임버퍼 모드를 읽습니다. iPad에서는 창이 표시된 화면의 `nativeScale`로 Linux 프레임버퍼, 부팅 애니메이션, Metal 출력 크기를 정합니다. 디스플레이 공간을 넓히는 모드에서도 전체 화면 데스크톱은 패널의 기본 해상도로 그립니다.

iPad 앱은 `CADisplayLink`가 보고한 화면 주사율을 `fbdev`에 전달합니다. 대화 화면의 빛 띠를 30 Hz로 갱신하는 릴리스에서는 호환 계층이 ELF와 스케줄링 명령을 확인한 뒤 다음 프레임을 화면 주기에 맞춥니다. 픽셀 쓰기 함수도 일치하면 Apple CPU가 빛 띠의 픽셀을 직접 기록합니다. 두 최적화는 서명된 앱에서 제공하며 설치된 Linux ELF는 원본을 유지합니다.

iPad의 Metal 경로와 PC의 Vulkan 경로는 빛 띠의 밝은 선을 패널 픽셀 단위로 샘플링하고 서브픽셀 혼합으로 대각선과 곡선의 계단 현상을 줄입니다. Linux 마스크 버퍼 용량이 충분하면 Apple CPU가 마스크를 재구성하며 창에 가려진 영역을 보존합니다. `native_orb_mask`은 마스크 재구성 시간을, `ipad_native_orb_blit`의 `ribbon_frames`는 픽셀 단위로 그린 프레임 수를 기록합니다. iPad의 Metal 셰이더는 같은 논리 열의 픽셀끼리 빛 띠의 위상과 색상을 공유하고 패널 픽셀마다 두 개의 서브픽셀 샘플을 혼합합니다.

전체 데스크톱을 다시 그릴 때 릴리스 명령과 메모리 범위 검사를 통과한 빛 띠 마스크는 Apple CPU가 행 단위로 채웁니다. `native_bulk_memory operation=glow_fill`에서 처리 횟수와 바이트 수를 확인할 수 있습니다. `TEST_RUNNER_AGENTICOS_INTERPRETED_GLOW_FILL=1`를 설정하면 이 최적화를 끄고 동일한 해상도와 재생 시간에서 프레임 간격을 비교할 수 있습니다. 컴파일러가 생성한 벡터 루프의 명령이 일치하면 Apple CPU가 여러 행을 한 번에 채웁니다. `vector_rows_0` 등의 카운터가 호출 횟수와 바이트 수를 기록합니다. `TEST_RUNNER_AGENTICOS_INTERPRETED_RECTANGLE=1`을 설정하면 사각형과 벡터 행 채우기 가속을 함께 끌 수 있습니다.

릴리스의 `memcpy` 및 `memset` 명령이 일치하고 메모리 권한과 범위가 맞으면 Apple CPU가 대량 연산을 처리합니다. `desktop.log`의 `native_bulk_memory`에 호출 횟수와 바이트 수가 기록됩니다. 입력 대기 중에는 터치나 키 입력이 데스크톱을 깨우며 Linux의 대기 기한을 따릅니다. iPad에서 Linux는 Metal 공유 메모리에 직접 씁니다. fbdev가 화면을 전환할 때마다 GPU가 픽셀을 비교해 사용 가능한 표시 버퍼를 갱신합니다. 같은 화면은 다시 표시하지 않습니다. Metal 스냅샷을 사용할 수 없으면 CPU가 처리합니다. 데스크톱 성능 측정을 켜면 `ipad_frame_snapshot`에 GPU 스냅샷 횟수, 전송 경과 시간, 호출 스레드의 CPU 시간이 기록됩니다. `ipad_frame_transfer`의 `bytes`는 CPU가 복사한 바이트 수입니다. Linux 그래픽 작업 프로세스는 공유 Metal 버퍼를 매핑하고 마지막 매핑 구간을 해제할 때까지 그리기 요청에 재사용합니다. `ipad_metal_transfer`는 할당 횟수, 공유 버퍼 사용 횟수와 임시 바인딩 횟수를 기록합니다.

Linux가 클리핑과 안티앨리어싱 데이터 갱신을 마친 뒤 명령과 메모리 범위가 일치하면 Apple CPU가 사각형 영역을 여러 픽셀 행 단위로 채웁니다. `native_bulk_memory operation=rectangle_fill`은 처리 범위를 기록합니다. `TEST_RUNNER_AGENTICOS_INTERPRETED_RECTANGLE=1`를 설정하고 같은 드래그 테스트를 실행하면 이 최적화의 효과를 비교할 수 있습니다.

명령을 확인한 뒤 단일 픽셀·4분면 안티앨리어싱 혼합과 상태 표시줄 채우기를 Apple CPU에서 수행합니다. Linux는 클리핑, 레이어 색상 샘플링, 에지 인덱스 할당을 담당합니다. `native_bulk_memory`에 `coverage_pixel`, `coverage_quadrants`, `status_fill` 횟수가 기록됩니다. `TEST_RUNNER_AGENTICOS_INTERPRETED_DESKTOP_BLEND=1`를 설정하면 세 경로를 끄고 드래그 테스트를 비교할 수 있습니다.

ARM64에서는 NEON이 네 분면의 피복률과 색상 채널을 병렬로 계산하며 기존 정수 반올림을 유지합니다. 앱의 `LinuxUserland/OrbBlitter.json`을 [분면 테스트](Scripts/coverage-quadrants-smoke.py)에 전달하면 배포판 ARM64 명령의 결과와 픽셀별로 비교할 수 있습니다.

글꼴을 그릴 때 Linux 데스크톱의 클리핑과 색상 채널 순서를 유지합니다. 명령과 메모리 검사를 통과한 행은 NEON이 한 번에 8픽셀씩 혼합합니다. 아래 레이어의 색이 필요한 행은 기존 데스크톱 경로를 사용합니다. `TEST_RUNNER_AGENTICOS_INTERPRETED_GLYPH_ROW=1`로 드래그 테스트를 다시 실행해 비교할 수 있습니다. `desktop.log`의 `operation=glyph_row` 및 `operation=bold_glyph_row`에 처리한 행 수와 바이트 수가 기록됩니다. 굵은 획이 겹치면 Apple CPU가 게스트와 같은 순서로 두 번 혼합하고 각 단계의 반올림을 유지합니다. 가장자리 타일 갱신이나 이미지 레이어 조회가 필요한 행은 게스트가 처리합니다.

캐시에 없는 글리프의 윤곽선이 릴리스 명령과 메모리 검사를 통과하면 Apple CPU가 래스터화합니다. 글리프 분석과 캐시는 계속 Linux가 담당합니다. `desktop.log`의 `operation=font_raster`에 실행 횟수가 기록됩니다. `AGENTICOS_INTERPRETED_FONT_RASTER=1`로 기존 경로와 비교할 수 있습니다.

번들 TrueType 글꼴의 게스트 글리프 인덱스, 윤곽선, 복합 글리프 구성 요소를 대조한 뒤 Apple CPU에서 윤곽선 해석과 래스터화를 수행합니다. 실행 횟수는 `operation=font_bitmap`에 기록됩니다. `AGENTICOS_INTERPRETED_FONT_BITMAP=1`로 래스터화만 가속했을 때와 비교할 수 있습니다.

Apple CPU가 아이콘 획의 Linux 8 × 8 커버리지 마스크를 갱신하고 둥근 모서리와 아이콘의 가장자리 타일을 조회합니다. 타일 할당과 갱신은 Linux가 처리합니다. `desktop.log`의 `operation=icon_stroke`와 `operation=edge_slot`에서 실행 횟수를 확인할 수 있습니다. `AGENTICOS_INTERPRETED_ICON_STROKE=1` 및 `AGENTICOS_INTERPRETED_EDGE_SLOT=1`로 기존 경로와 비교할 수 있습니다.

명령이 일치하고 기존 타일과 기록 공간이 충분하면 Apple CPU가 기본 픽셀과 네 사분면을 한 번에 혼합합니다. 할당은 Linux가 처리합니다. `desktop.log`의 `operation=coverage_tail`에 실행 횟수가 기록됩니다. `AGENTICOS_INTERPRETED_COVERAGE_TAIL=1`로 통합 경로를 끌 수 있습니다.

이미 할당한 안티앨리어싱 에지 데이터를 지울 때는 메모리 권한과 범위를 확인한 블록을 Apple CPU가 일괄 처리할 수 있습니다. `desktop.log`의 `operation=edge_clear`를 확인하고 `TEST_RUNNER_AGENTICOS_INTERPRETED_EDGE_CLEAR=1`로 인터프리터 경로와 비교합니다.

명령과 메모리 배치가 일치하고 외부 레이어를 사용하지 않으면 Apple CPU가 데스크톱의 변경 영역을 찾을 수 있습니다. 크기, 형식 또는 레이어가 바뀔 때는 Linux가 프레임 메모리를 관리합니다. `native_damage`은 비교 횟수와 소요 시간을 기록합니다. `testDesktopWindowDragging`는 실기기에서 창을 끌고 화면을 캡처합니다. `TEST_RUNNER_AGENTICOS_INTERPRETED_DAMAGE=1`로 인터프리터 경로를 선택할 수 있습니다. 드래그 프레임 간격에는 Linux의 다시 그리기, 변경 영역 비교, 터치 처리가 포함됩니다. `present_ms`와 `ipad_drawable_presented`를 비교하면 처리 시간과 실제 표시 시점을 구분할 수 있습니다. `TEST_RUNNER_AGENTICOS_DRAG_REPETITIONS=10`을 설정하면 한 번의 실기기 테스트에서 창을 열 번 왕복해 드래그합니다.

`testConversationFramePacing`은 대화 모드로 전환하고 빛 띠를 캡처합니다. 종료 후 해당 환경의 `desktop.log`에서 `ipad_drawable_presented`의 실제 표시 시각과 Metal 합성 통계를 확인할 수 있습니다. `TEST_RUNNER_AGENTICOS_PACING_SECONDS=65`로 측정을 65초로 연장하거나 `TEST_RUNNER_AGENTICOS_SOFTWARE_GRAPHICS=1`로 소프트웨어 합성 기준을 측정합니다. Linux 그래픽 진단은 작업자를 `renderer=vulkan`으로 표시합니다. 실제 백엔드는 `Apple Metal` 장치 이름과 `ipad_metal_composition`에서 확인합니다.

iPad의 64비트 TCI 인터프리터는 연속된 레지스터로 네이티브 함수에 인수를 전달하며 호출 후에도 필요한 레지스터 값을 유지합니다. 연속된 상수 로드 뒤에 함수 호출이나 메모리 쓰기가 오면 인터프리터가 이 명령들을 함께 처리합니다. 변환 시 모든 인수가 정해져 있으면 인터프리터가 바이트코드에 인수를 정렬해 저장하고 Apple CPU가 직접 읽습니다. 블록 단위로 명령 수를 차감하며 시간 할당량이 끝난 게스트 명령에서 실행을 재개합니다. Linux 시스템 호출은 호출 번호와 인수 6개를 한 번에 읽습니다. 그래픽 콜백도 각자의 레지스터 버퍼를 재사용합니다. macOS에서 검증할 때는 Unicorn 바인딩을 설치한 Python을 사용하고 `LIBUNICORN_PATH`를 같은 소스로 빌드한 macOS ARM64 TCI 라이브러리 디렉터리로 지정합니다. 테스트는 SIMD 테이블 조회, 뺄셈 콜백, 시간 분할 전후의 연산 결과와 메모리 오류 후 재개 위치를 확인합니다. [네이티브 함수 호출 테스트](Scripts/tci-call-smoke.py)

ARM64 인터프리터는 현재 매핑과 권한을 확인한 뒤 쓰기 가능한 일반 데이터 페이지에 직접 씁니다. 페이지 경계를 넘는 쓰기, 읽기 전용 또는 실행 가능한 매핑, 스냅샷 및 감시 중인 쓰기는 전체 메모리 처리 경로를 사용합니다. [데이터 페이지 테스트](Scripts/tci-ram-smoke.py)

iPad의 그리기 콜백은 현재 ARM64 범용 레지스터를 직접 읽습니다. 네이티브 메모리 연산은 실행 상태를 복원한 뒤에도 접근할 때마다 SCTLR_EL1의 주소 변환 및 정렬 설정을 확인합니다.

64비트 인터프리터는 조건 선택, 부호 있는 비트 필드와 부호 없는 비트 필드 추출, 반전된 피연산자와의 AND 및 OR를 각각 하나의 내부 명령으로 Apple CPU에서 실행합니다. Apple ARM64 릴리스 빌드는 읽기 전용 점프 테이블에서 명령 처리기를 선택하고 32비트 및 64비트 레지스터 값이 0인지 직접 검사합니다. [ARM64 연산 테스트](Scripts/tci-alu-smoke.py)

플래그를 설정하는 ARM64의 즉시값 및 시프트 레지스터 덧셈과 뺄셈은 한 인터프리터 명령으로 결과와 NZCV를 갱신합니다. 인접한 CPU 상태 연산도 함께 처리하며 분기, 단일 단계 실행, 타임 슬라이스의 명령 위치를 유지합니다.

일반 RAM의 한 페이지 안에서 정렬된 ARM64 범용 레지스터 쌍은 Apple CPU가 인터프리터 명령 하나로 읽고 씁니다. 장치 메모리, 페이지 경계를 넘는 접근 및 스냅샷에는 기존 메모리 처리 경로를 사용합니다. 한 페이지에서 주소가 연속으로 증가하거나 감소하면 최대 여덟 쌍이 메모리 검사를 한 번만 수행합니다. [레지스터 쌍 테스트](Scripts/tci-pair-smoke.py)

Apple TCI 인터프리터는 인스턴스마다 바이트코드용 주소 공간을 기본 64 MiB 예약합니다. 예약이 실패하면 기본 크기를 줄여 재시도하며, 그래도 실패하면 메모리 부족 오류를 반환합니다. [다중 인스턴스 테스트](Scripts/tci-buffer-smoke.py)

## Linux 그래픽 API와 Metal

ARM64 glibc 게스트는 Linux Vulkan 로더로 Mesa Venus를 불러옵니다. 앱은 같은 프로세스에서 명령을 해석하고 MoltenVK를 통해 Metal에 제출합니다. EGL은 오프스크린 pbuffer를 만들고 Mesa Zink는 데스크톱 OpenGL을 Vulkan으로 변환합니다. 호스트에서 접근할 수 있는 버퍼는 공유 메모리를 사용합니다. 데스크톱 합성기는 기존 Metal 파이프라인을 사용합니다.

준비 과정에 CMake, Ninja, Zig, `pkg-config`와 `venv`를 지원하는 Python 3가 필요합니다. 기존 환경에서는 `apple-app`에서 `sh Scripts/prepare-mesa-metal.sh macosx` 또는 `sh Scripts/prepare-mesa-metal.sh iphoneos`를 실행합니다. 각 Linux 환경은 처음 사용할 때 검증된 라이브러리를 설치합니다.

ARM64 Linux glibc 개발 환경에서 `Guest/mesa-smoke.c`를 `-lEGL -lGL -lvulkan`과 링크합니다. Mac에서는 `python3 Scripts/mesa-smoke.py /path/to/AgenticOS.app /path/to/mesa-smoke`를 실행합니다. iPad에서는 ELF를 앱 컨테이너의 `tmp/agenticos-mesa-smoke.elf`에 복사하고 `TEST_RUNNER_AGENTICOS_MESA_SMOKE=1`로 `testDesktopWindowDragging`을 실행합니다. `desktop.log`에서 GPU 이름과 읽기 결과, `mesa_smoke status=0`을 확인할 수 있습니다.

EGL pbuffer, 데스크톱 OpenGL과 Vulkan의 오프스크린 렌더링, `VK_KHR_display` 및 `VK_KHR_swapchain`을 이용한 Vulkan 전체 화면 표시를 검증했습니다. ARM64 Linux glibc 도구 체인과 `-lvulkan`으로 [표시 테스트](Guest/vulkan-display-smoke.c)를 빌드할 수 있습니다. iPad에서는 FIFO가 화면 주사 주기에 맞춰 동작하며 Metal의 실제 표시를 확인한 뒤 각 프레임을 해제합니다. `--burst`는 연속해서 내용이 같은 프레임을 포함해 120개 프레임을 제출합니다. `AGENTICOS_PROFILE_DESKTOP=1`을 설정하면 `desktop.log`의 `ipad_drawable_presented`에 실제 표시 시각이 기록됩니다. X11, Wayland와 musl용 Mesa의 화면 표시는 검증 범위에 포함되지 않습니다. 이 구성에서 Zink는 논리 연산, 사용자 지정 테두리 색상과 깊이 클리핑 제어가 지원되지 않는다고 보고합니다.

## macOS 스모크 테스트

격리된 테스트 디렉터리에서 두 ARM64 AgenticOS 환경의 APK를 검증하고 설치한 뒤 원본 데스크톱 ELF의 SHA-256을 확인합니다. AppKit을 통해 키를 입력하고 Linux 콘솔의 실행 버튼을 눌러 두 환경의 같은 경로에 다른 데이터를 씁니다. 앱을 닫고 각 환경을 다시 열어 데이터가 유지되는지, 부팅 메뉴로 돌아갈 수 있는지 확인합니다. JSON 결과와 화면 캡처는 `.build/native-smoke/`에 저장됩니다.

```sh
python3 Scripts/native-desktop-smoke.py \
  --app .build/mac-arm64/Build/Products/Debug/AgenticOS.app
```

대화 스모크 테스트에서는 모델이 Linux 도구를 호출하고 게스트 출력을 바탕으로 답변합니다. 앱을 다시 열어 메시지 내용과 순서, ID를 확인합니다.

```sh
python3 Scripts/smoke.py \
  --app .build/mac-arm64/Build/Products/Debug/AgenticOS.app \
  --base-url http://127.0.0.1:8080/v1 --model qwen3-local
```

Responses API와 도구 호출을 지원하는 서비스를 사용합니다. 인증이 필요하면 환경 변수 `AGENTICOS_SMOKE_KEY`에 키를 설정합니다. 로컬 검증에서는 앱 외부에서 llama.cpp 서버와 Qwen3 0.6B를 실행했습니다. [llama.cpp 서버 문서](https://github.com/ggml-org/llama.cpp/tree/master/tools/server) · [Qwen3 0.6B](https://huggingface.co/Qwen/Qwen3-0.6B-GGUF)

## macOS UI 테스트

창에서 모델 설정을 입력하고 메시지를 보낸 뒤 창을 다시 열어 도구 출력과 답변을 확인합니다. 테스트 전용 번들 ID와 데이터 디렉터리를 사용합니다. API 키 없이 요청을 받는 로컬 Responses API 서비스가 필요합니다.

```sh
TEST_RUNNER_AGENTICOS_UI_TEST_BASE_URL=http://127.0.0.1:8080/v1 \
TEST_RUNNER_AGENTICOS_UI_TEST_MODEL=qwen3-local \
xcodebuild -project AgenticOS.xcodeproj -scheme AgenticOS -configuration Debug \
  -destination 'platform=macOS,arch=arm64' -derivedDataPath .build/mac-ui \
  -parallel-testing-enabled NO ARCHS=arm64 CODE_SIGN_IDENTITY=- \
  AGENTICOS_APP_BUNDLE_IDENTIFIER=dev.agenticos.apple.uitesthost test
```
