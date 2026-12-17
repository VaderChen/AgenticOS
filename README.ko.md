![AgenticOS 로고](assets/agenticos-mark.svg)

# AgenticOS &nbsp; [![Open Web Version](assets/open-web-version.svg)](https://vaderchen.github.io/AgenticOS/ko/)

[繁體中文](README.md) · [English](README.en.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

AgenticOS 자체 코드는 [MIT 라이선스](LICENSE)를 따릅니다. [외부 구성 요소](assets/NOTICE.txt)에는 각각의 라이선스가 적용됩니다.

AgenticOS는 홈 화면에서 AI 비서와 대화할 수 있는 Linux 운영 체제입니다. 마이크를 눌러 질문하거나 데스크톱으로 전환해 키보드와 마우스로 대화를 이어 가고, 시스템을 점검하고, 앱을 개발할 수 있습니다. x64와 ARM64 버전은 같은 네이티브 데스크톱과 Rust 서비스를 사용합니다.

**[설치 ISO 다운로드](#설치-미디어-선택)** · [빠른 설치](#빠른-설치) · [온라인 업데이트](#온라인-업데이트) · [데스크톱과 앱](https://vaderchen.github.io/AgenticOS/ko/desktop.html) · [Apple 앱](#apple-app) · [기술 설명서(중국어 번체)](TECHNICAL.md)

## OTA 0.26.1217 build 1747 · 웹 검색과 파일 다운로드

“Python 공식 튜토리얼을 찾아서 출처도 알려 줘”라고 요청해 보세요. Google에서 먼저 검색하고 쓸 만한 결과가 없으면 Yahoo! JAPAN으로 전환해 출처를 표시합니다. 검색어에 개인 정보를 넣지 마세요. 검색어로 사용한 언어와 관계없이 시스템 언어 설정을 따릅니다.

공개 HTTPS 링크와 함께 “이 PDF를 설명서.pdf로 저장해 줘”라고 요청하세요. 최대 256 MiB의 파일을 홈 폴더의 `Downloads/AgenticOS`에 저장합니다. 기존 파일을 덮어쓰거나 자동으로 실행하지 않습니다. “네트워크 도구 목록을 보여 줘”라고 요청하면 진단 도구를 확인할 수 있습니다.

## OTA 0.26.1217 build 1631 · 생활 계산과 PDF 확대 및 축소

비용 분담, 단가 비교, 백분율, 주행 비용, 가전제품 전력 사용량, 레시피 환산 사이를 이동해도 입력값이 유지됩니다. PDF 리더에서 너비 맞춤, 페이지 맞춤, 25%~800% 고정 배율을 선택할 수 있습니다. 파일 관리자에서 `Ctrl+Shift+0`을 누르면 직전에 사용한 탭으로 돌아갑니다.

## 설치 미디어 선택

| 기기 | 설치 방법 | 크기 |
| --- | --- | ---: |
| Intel 또는 AMD x64 UEFI PC, x64 가상 머신 | [x64 표준 ISO](https://github.com/VaderChen/AgenticOS/releases/download/v0.26.1216-build.1741/AgenticOS-X64-standard.iso) | 846.3 MiB |
| ARM64 UEFI 가상 머신 | [ARM64 표준 ISO](https://github.com/VaderChen/AgenticOS/releases/download/v0.26.1216-build.1741/AgenticOS-ARM64-standard.iso) | 851.7 MiB |
| Lenovo Tab P10(루트 권한 필요, 참고용) | [태블릿 설치, USB 복구 및 OTA](ota/README.md) | 보드 패키지에 따라 다름 |
| Apple Silicon Mac(macOS 14 이상) | [Apple 앱 프로토타입(Xcode로 빌드)](#apple-app) | 빌드에 따라 다름 |
| iPad(iPadOS 17 이상) | [Apple 앱 프로토타입(Xcode로 서명 및 실기기 설치)](#apple-app) | 빌드에 따라 다름 |

두 ISO 모두 해당 아키텍처의 UEFI 가상 머신에서 부팅하여 그래픽 설치 마법사를 확인했습니다. P10은 전용 커널과 부팅 이미지를 사용해 내장 eMMC에서 부팅합니다.

## 빠른 설치

**12 GiB 이상의 설치 공간**을 준비합니다. 기본 시스템은 오프라인으로 설치할 수 있습니다. 추가 패키지는 부팅 후 네트워크에 연결되면 설치됩니다. 가상 머신에서는 해당 아키텍처의 ISO를 광학 드라이브에 연결하고 설치용 빈 가상 디스크를 별도로 만듭니다.

1. UEFI 모드로 부팅한 후 로컬 관리자 계정의 사용자 이름과 암호를 설정합니다. 이 계정으로 데스크톱 잠금을 해제하고 SSH에 로그인합니다.
2. 계정을 저장한 후 OpenAI, Claude 또는 사용자 지정 Responses API를 선택합니다. API 키를 입력한 다음 기본 모델을 선택합니다. 이 단계를 건너뛰려면 ‘나중에 설정’을 선택하세요. 설치 후 ‘시스템 설정 → 연결 → AI 공급자’에서 설정할 수 있습니다.
3. GCC, G++, Rust, Cargo 설치 여부를 선택합니다. 디스크를 지울 경우 확인 창에서 대상을 확인하고 ‘지금 설치’를 선택합니다. 개발 도구는 나중에 ‘시스템 설정 → 시스템 → 개발 도구’에서도 설치할 수 있습니다.
4. 설치가 끝나면 설치 미디어를 제거합니다. 기본 설정에서는 시스템이 자동으로 다시 시작합니다. 첫 부팅 때 네트워크 연결이 없으면 Wi-Fi 설정이 열립니다.

Agent를 로컬에서 실행하려면 설치 중 온라인 공급자 설정을 건너뛰고 첫 부팅 시 ‘로컬 AI’ 창에서 모델을 선택하세요. ‘시스템 설정 → 연결 → AI 공급자 → 로컬 AI’에서도 열 수 있습니다. Qwen3, Qwen4-35B-A3B, Inkling 2 Mini를 지원합니다. Inkling 모델 가중치에는 약 16.4 GiB의 저장 공간이 필요하며 권장 RAM은 24 GiB입니다. 설정 창에서 다운로드와 검증 진행률을 확인할 수 있으며, 모델이 준비되면 활성화됩니다. [모델 설정 및 테스트 결과](TECHNICAL.md#linux-安裝媒體與套件來源)

Qwen4와 Inkling은 기기에서 추론하고 답변합니다. Qwen-Image 또는 Z-Image Turbo로 이미지를 만들 수 있습니다. Strata와 고속 이미지 생성은 선택 사항이며 고속 모드에서는 이미지 세부 묘사가 달라질 수 있습니다. [플랫폼별 생성 속도와 대기 시간](docs/local-ai/2026-12-12/matched-overview.md)을 확인하세요.

## Apple App

AgenticOS Apple 앱은 macOS 14 이상이 설치된 Apple Silicon Mac과 iPadOS 17 이상이 설치된 iPad용 개발 프로토타입입니다. 앱 안에서 독립적인 ARM64 Linux 데스크톱 환경을 설치하고 실행한 뒤 키보드와 마우스, 터치 또는 음성으로 조작할 수 있습니다. OpenAI 호환 Responses API에 연결하거나 llama.cpp로 GGUF 모델을 기기에서 직접 실행할 수 있습니다. [빌드 방법, 실제 iPad 설치 및 지원 기능](apple-app/README.ko.md)

## 시스템 구조

Linux는 하드웨어와 프로세스를 관리합니다. C로 작성한 네이티브 데스크톱은 창, 터치 입력, 그래픽을 처리하고 Rust 서비스는 대화, AI 공급자, 앱 및 시스템 도구를 관리합니다. 앱에서는 네이티브 컨트롤, WebView 또는 Vulkan 뷰를 사용할 수 있습니다. 업데이트 시 기기 아키텍처와 보드에 맞는 서명된 APK를 선택해 데스크톱과 도구를 갱신합니다. [구조, 빌드 및 검증](TECHNICAL.md) · [서명된 버전 목록](https://backup.mars-cloud.com/apps/agenticos/versions.json) · [타사 라이선스](assets/NOTICE.txt)

## 온라인 업데이트

왼쪽 위 시스템 메뉴에서 소프트웨어 업데이트를 열어 업데이트를 확인할 수 있습니다. 서명된 목록에는 최근 OTA 버전 5개와 각 버전의 설치 미디어 및 패키지가 표시됩니다. [서명된 버전 목록](https://backup.mars-cloud.com/apps/agenticos/versions.json)

**0.26.1216 build 1741 · ISO / OTA · 데스크톱 Agent, 터미널 및 Office**

계정, API 키, 로컬 모델을 전환할 수 있습니다. Office에서 터미널을 통해 변환 도구를 설치할 수 있습니다. SVG는 이미지 뷰어에서, PDF는 전용 리더에서 열립니다. 여행 경비 계산기도 추가했습니다.

내장 터미널에서 공유 계정 `agenticos`로 일반 `sudo` 명령을 실행하면 기본 실행 대상은 root입니다. 기존 암호 인증과 권한 규칙은 유지됩니다. `sudo id -u` 결과가 `0`인지 확인하세요.

**0.26.1215 build 1740 · OTA · Agent 대화 및 이미지 편집**

데스크톱에서 설치된 모델을 선택하고 추론 강도를 조절하거나 첨부 파일을 붙여 넣을 수 있습니다. 사이드바 메뉴에서 대화 이름을 바꾸거나 삭제할 수 있습니다.

이미지 생성 모드에서 크기를 선택하세요. 이미지를 편집할 때 전송 버튼 옆에서 얼굴과 자세 유지 옵션을 각각 켤 수 있습니다. 다음 이미지에는 모델과 크기만 유지되며 시드와 얼굴 선택 영역은 초기화됩니다.

ARM64 및 x64는 소프트웨어 업데이트에서 설치 후 다시 시작하세요. 표준 ISO는 build 0612를 유지합니다.

**0.26.1215 build 1202 · OTA · YourDesk 원격 제어와 스프레드시트 예측**

YourDesk에 기본 암호와 상시 공유를 설정할 수 있습니다. Mac에서 연결하면 기본적으로 ⌘C가 Ctrl+C로 동작합니다. 두 기기가 지원하는 형식에 따라 HEVC, H.264, JPEG 순으로 사용합니다.

[YourDesk 오픈 소스 프로젝트(GitHub)](https://github.com/VaderChen/YourDesk)

[다운로드 페이지](https://github.com/VaderChen/YourDesk/releases/latest)에서 Windows용(x64 또는 ARM64, 압축 해제 후 실행)이나 macOS용(Apple Silicon, DMG로 설치) YourDesk를 받아 AgenticOS와 서로 연결할 수 있습니다. 제어할 기기에서 기본 암호를 설정하고 상시 공유를 켠 다음 다른 기기에 해당 기기의 ID와 암호를 입력하세요.

스프레드시트에서 선형 추세로 빈 셀을 채우고 슬라이드 범위를 지정해 발표할 수 있습니다. 근무 시간표, 더치페이, 근무일 계산과 두 가지 수족관 화면 보호기를 추가했습니다. `agenticos --plan-status --watch`로 Agent 계획을 추적하고 로컬 MCP로 앱별 도구를 검색할 수 있습니다.

ARM64와 x64는 소프트웨어 업데이트에서 설치하고 다시 시작하세요. YourDesk 연결 엔진은 기기에 맞게 별도로 업데이트하세요. 표준 ISO는 build 0612를 유지합니다.

**0.26.1214 build 1729 · OTA · 로컬 모델과 웹 대화**

AI 공급자에서 로컬 대화와 이미지 생성 모델을 따로 관리합니다. 표준과 고해상도에서 각각 7가지 화면 비율을 선택할 수 있습니다. 웹 대화 서비스가 설치된 x64 장치에서는 로컬 영역에서 HTTP와 HTTPS를 따로 켜고 자동 시작 및 실행 상태를 확인할 수 있습니다. HTTP는 암호화되지 않으므로 HTTPS를 권장합니다.

활동 모니터에서 활성 및 비활성 메모리를 비교합니다. Agent 계획에서 엄격한 상한과 하한을 지정하고 로컬 MCP의 `chat_web_status`로 웹 대화 상태를 조회할 수 있습니다. JSON 레코드 순서 뒤집기와 표의 대소문자 변환 및 공백 정리도 지원합니다.

ARM64와 x64에서 소프트웨어 업데이트로 설치한 후 다시 시작하세요. 표준 ISO는 build 0612를 유지합니다. 웹 대화 서비스는 별도로 설치하세요.

**0.26.1214 build 1057 · OTA · 가상 데스크톱과 일정 및 표 대조**

Super + Tab으로 최대 8개의 데스크톱을 관리하세요. 빠른 검색에서 F6으로 앱을 선택하고 Shift + Enter를 누르면 새 백그라운드 데스크톱에서 앱을 함께 실행하거나 열린 창을 옮길 수 있습니다.

캘린더의 빈 시간 검색, 두 표의 불일치 행과 출처 확인, 창 이동을 로컬 MCP로도 실행할 수 있습니다. Linux는 CPU 제한 빈도에 따라 병렬 작업 수를 조정합니다.

ARM64와 x64에서 소프트웨어 업데이트를 설치한 뒤 다시 시작하세요. 표준 ISO는 build 0612를 유지합니다. 축소 시 안티앨리어싱을 사용하려면 Apple 앱을 다시 빌드하세요.

**0.26.1213 build 0958 · OTA · 데스크톱 도구와 로컬 MCP**

글자 수, 타임스탬프 변환, 단위 변환 앱을 추가했습니다. 표 도구에서 CSV 데이터를 필터링하고 그룹별 합계를 구할 수 있습니다. JSON 도구는 키 정렬과 JSONL 변환을 지원합니다. SVN, diff, patch도 추가했습니다.

`agenticos --local-tool --list`로 사용 가능한 도구를 확인하세요. `agenticos --mcp`를 실행하면 신뢰하는 에이전트가 CLI, 잠금 해제된 데스크톱 및 커널 도구를 호출할 수 있습니다. [로컬 도구 안내](apps/local-tools/README.md)

Apple 앱의 Metal 렌더링 소스도 업데이트했습니다. ARM64 및 x64에서는 소프트웨어 업데이트를 설치한 후 다시 시작하세요. 표준 ISO는 build 0612를 유지합니다.

**0.26.1212 build 2113 · OTA**

Agentic Office에서 페이지 범위를 지정해 PDF로 내보낼 수 있습니다. 세계 시계에서 특정 시각의 도시별 시간을 비교하고, 스톱워치 구간 기록을 CSV로 내보내거나 타이머를 처음부터 다시 시작할 수 있습니다.

활동 모니터에서 상태별로 프로세스를 필터링할 수 있습니다. Git 변경 내용 화면에서는 앞뒤 줄 수를 조정하고, 페이지를 넘어 변경 지점으로 이동하거나 여러 줄을 복사할 수 있습니다. CLI와 로컬 에이전트에서도 프로세스 상태와 변경 통계를 조회할 수 있습니다.

소프트웨어 업데이트에서 설치한 뒤 다시 시작하세요. ARM64와 x86‑64를 지원하며 표준 ISO는 빌드 0612를 유지합니다.

**0.26.1212 build 1729 · Agentic Office**

‘응용 프로그램 → 생산성 → Agentic Office’에서 Word 문서(DOCX), Excel 통합 문서(XLSX), PowerPoint 프레젠테이션(PPTX)을 열 수 있습니다. 원래 형식으로 저장하거나 ‘파일 → PDF로 내보내기’를 선택하세요. 저장하지 않은 편집 내용도 PDF에 반영되며 원본과 실행 취소 기록이 유지됩니다. 기존 PDF는 덮어쓰지 않습니다.

문서와 슬라이드에서 16가지 형광펜 색상을 사용할 수 있습니다. 스프레드시트는 수식, 이름이 지정된 범위와 여러 시트를 지원합니다. 레이아웃이 복잡하거나 글꼴이 없으면 PDF가 Microsoft Office와 다르게 보일 수 있습니다.

Linux 데스크톱용 OTA 업데이트입니다. 설치 ISO는 빌드 0612를 유지합니다. 설치 후 소프트웨어 업데이트를 실행하고 다시 시작하세요. 문서 엔진이나 Calc가 없으면 인터넷에 연결한 뒤 터미널에서 다음 명령을 실행하세요.

```sh
sudo -u root /sbin/apk --repository https://dl-cdn.alpinelinux.org/alpine/v3.24/main --repository https://dl-cdn.alpinelinux.org/alpine/v3.24/community --wait 30 add python3 libreoffice-writer libreoffice-impress libreoffice-calc poppler-utils
```

**0.26.1211 build 1846** · Linux 데스크톱은 Vulkan에서 MP4 프레임을 직접 사용해 배경 화면 미리 보기와 흐림 효과를 그립니다. RTX 디코딩은 저전력이 기본이며 자동 부스트도 선택할 수 있습니다.

**0.26.1211 build 1807** · 앱별로 창의 위치, 크기 및 타일 배치를 저장합니다. 볼륨 슬라이더 옆에서 음소거할 수 있습니다. 알림 센터는 알림을 시간별로 묶고 읽지 않은 알림 필터, 지우기 및 방해 금지를 지원합니다. 활동 모니터에서 메모리 사용량, 구성 및 스왑을 확인할 수 있습니다.

데스크톱과 Rust 서비스는 에이전트 도구의 진행률 표시, 긴 대화 이어가기, 첫 부팅 시 로컬 AI 설정을 지원합니다. 종료하거나 다시 시작하는 동안에는 대기 창이 표시됩니다.

x64와 ARM64는 Linux LTS 커널을 사용합니다. Chrome과 WebView는 샌드박스 요건을 충족하는 시스템에서 네이티브로 실행할 수 있습니다. Chrome 창의 크기를 조절하면 웹 페이지가 표시 영역에 맞춰 다시 배치됩니다. P10은 현재 보드 전용 커널과 호환 모드를 사용합니다. [세 플랫폼의 브라우저 검증 및 성능](TECHNICAL.md#webview-與-chrome-三平台實測)

로컬 모델을 시작한 뒤 로컬 AI → 외부 API에서 LAN 연결을 허용할 수 있습니다. 외부 접속은 기본적으로 꺼져 있습니다. OpenAI 호환 클라이언트에는 화면에 표시된 주소와 별도의 API 키를 입력합니다. [로컬 AI 외부 API](TECHNICAL.md#本地-ai-對外-api)
