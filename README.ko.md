![AgenticOS 로고](assets/agenticos-mark.svg)

# AgenticOS &nbsp; [![Open Web Version](assets/open-web-version.svg)](https://vaderchen.github.io/AgenticOS/ko/)

[繁體中文](README.md) · [English](README.en.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

AgenticOS는 홈 화면에서 AI 비서와 대화할 수 있는 Linux 운영 체제입니다. 마이크를 눌러 질문하거나 데스크톱으로 전환해 키보드와 마우스로 대화를 이어 가고, 시스템을 점검하고, 앱을 개발할 수 있습니다. x64와 ARM64 버전은 같은 네이티브 데스크톱과 Rust 서비스를 사용합니다.

**[설치 ISO 다운로드](https://github.com/VaderChen/AgenticOS/releases/latest)** · [빠른 설치](#빠른-설치) · [온라인 업데이트](#온라인-업데이트) · [데스크톱과 앱](#데스크톱과-앱) · [Apple 앱](#apple-app) · [기술 설명서(중국어 번체)](TECHNICAL.md)

## 설치 미디어 선택

| 기기 | 설치 방법 | 크기 |
| --- | --- | ---: |
| Intel 또는 AMD x64 UEFI PC, x64 가상 머신 | [x64 표준 ISO](https://backup.mars-cloud.com/apps/agenticos/stable/installer/X64/standard/AgenticOS-X64-standard.iso) | 367.3 MiB |
| ARM64 UEFI 가상 머신 | [ARM64 표준 ISO](https://backup.mars-cloud.com/apps/agenticos/stable/installer/ARM64/standard/AgenticOS-ARM64-standard.iso) | 389.6 MiB |
| Lenovo Tab P10(루트 권한 필요, 참고용) | [태블릿 설치, USB 복구 및 OTA](ota/README.md) | 보드 패키지에 따라 다름 |
| Apple Silicon Mac(macOS 14 이상) | [Apple 앱 프로토타입(Xcode로 빌드)](#apple-app) | 빌드에 따라 다름 |
| iPad(iPadOS 17 이상) | [Apple 앱 프로토타입(Xcode로 서명 및 실기기 설치)](#apple-app) | 빌드에 따라 다름 |

두 ISO 모두 해당 아키텍처의 UEFI 가상 머신에서 부팅하여 그래픽 설치 마법사를 확인했습니다. P10은 전용 커널과 부팅 이미지를 사용해 내장 eMMC에서 부팅합니다.

## 온라인 업데이트

왼쪽 위 시스템 메뉴에서 소프트웨어 업데이트를 열어 업데이트를 확인할 수 있습니다. 서명된 목록에는 최근 OTA 버전 5개와 각 버전의 설치 미디어 및 패키지가 표시됩니다. [서명된 버전 목록](https://backup.mars-cloud.com/apps/agenticos/versions.json)

데스크톱과 Rust 서비스는 에이전트 도구의 진행률 표시, 긴 대화 이어가기, 첫 부팅 시 로컬 AI 설정을 지원합니다. 종료하거나 다시 시작하는 동안에는 대기 창이 표시됩니다.

x64와 ARM64는 Linux LTS 커널을 사용합니다. Chrome과 WebView는 샌드박스 요건을 충족하는 시스템에서 네이티브로 실행할 수 있습니다. Chrome 창의 크기를 조절하면 웹 페이지가 표시 영역에 맞춰 다시 배치됩니다. P10은 현재 보드 전용 커널과 호환 모드를 사용합니다. [세 플랫폼의 브라우저 검증 및 성능](TECHNICAL.md#webview-與-chrome-三平台實測)

로컬 모델을 시작한 뒤 로컬 AI → 외부 API에서 LAN 연결을 허용할 수 있습니다. 외부 접속은 기본적으로 꺼져 있습니다. OpenAI 호환 클라이언트에는 화면에 표시된 주소와 별도의 API 키를 입력합니다. [로컬 AI 외부 API](TECHNICAL.md#本地-ai-對外-api)

## 빠른 설치

네트워크 연결과 **12 GiB 이상의 빈 디스크**를 준비합니다. 가상 머신에서는 해당 아키텍처의 ISO를 광학 드라이브에 연결하고 설치용 빈 가상 디스크를 별도로 만듭니다.

1. UEFI 모드로 부팅한 후 로컬 관리자 계정의 사용자 이름과 암호를 설정합니다. 이 계정으로 데스크톱 잠금을 해제하고 SSH에 로그인합니다.
2. 계정을 저장한 후 OpenAI, Claude 또는 사용자 지정 Responses API를 선택합니다. API 키를 입력한 다음 기본 모델을 선택합니다. 이 단계를 건너뛰려면 ‘나중에 설정’을 선택하세요. 설치 후 ‘시스템 설정 → 연결 → AI 공급자’에서 설정할 수 있습니다.
3. GCC, G++, Rust, Cargo 설치 여부를 선택합니다. 대상 디스크를 확인하고 쓰기를 시작합니다. 개발 도구는 나중에 ‘시스템 설정 → 시스템 → 개발 도구’에서도 설치할 수 있습니다.
4. 설치 미디어를 제거하고 시스템 디스크에서 다시 부팅합니다. 이후에는 왼쪽 위 시스템 메뉴에서 소프트웨어 업데이트를 엽니다. 변경 사항을 확인하고 승인하면 다운로드 및 설치 진행률이 표시됩니다.

Agent를 로컬에서 실행하려면 설치 중 온라인 공급자 설정을 건너뛰고 첫 부팅 시 ‘로컬 AI’ 창에서 모델을 선택하세요. ‘시스템 설정 → 연결 → AI 공급자 → 로컬 AI’에서도 열 수 있습니다. Qwen3, Qwen4-35B-A3B, Inkling 2 Mini를 지원합니다. Inkling 모델 가중치에는 약 16.4 GiB의 저장 공간이 필요하며 권장 RAM은 24 GiB입니다. 설정 창에서 다운로드와 검증 진행률을 확인할 수 있으며, 모델이 준비되면 활성화됩니다. [모델 설정 및 테스트 결과](TECHNICAL.md#linux-安裝媒體與套件來源)

## 데스크톱과 앱

| 작업 | 시작 방법 |
| --- | --- |
| 데스크톱 사용하기 | 왼쪽 상단 시스템 메뉴에서 기존 데스크톱를 선택합니다. 바탕 화면 아이콘이나 Dock에서 도구를 열 수 있습니다. 빈 곳을 오른쪽 클릭하고 ‘배경 화면 변경’을 선택합니다. |
| 음성으로 질문하기 | 대화 모드에서 오른쪽 아래의 마이크를 누릅니다. 기본 화면은 ‘빛의 리본 자막’이며 설정 아이콘에서 바꿀 수 있습니다. 부팅 시 마이크는 꺼져 있습니다. 임시 대화는 30분간 보관됩니다. 어시스턴트 모드의 기록에는 저장된 대화가 표시됩니다. |
| 대화 이어 가기 | 왼쪽 위 시스템 메뉴에서 어시스턴트 모드를 선택합니다. 대화 기록을 열고 Markdown이나 수식을 읽거나 다른 창을 열 수 있습니다. |
| 기기 상태 확인 | 네트워크 아이콘을 눌러 Wi-Fi 또는 유선 연결 정보를 확인합니다. 시스템 메뉴에서 활동 모니터를 열면 PID별 CPU, 메모리, I/O 활동을 볼 수 있습니다. |
| 텍스트 복사 및 붙여넣기 | 시스템 입력란을 오른쪽 클릭하거나 Ctrl+C, Ctrl+V를 사용합니다. 화면 키보드는 상태 표시줄의 키보드 아이콘으로 전환합니다. 클립보드 기록에서 자주 쓰는 텍스트를 고정하거나 고정하지 않은 항목을 지울 수 있습니다. VirtualBox에서는 장치 메뉴에서 공유 클립보드를 켭니다. |
| 파일 찾기 및 Git 변경 사항 확인 | 파일 목록에서 F3을 누르면 이름의 앞부분으로 파일을 찾고, F8을 누르면 확인란으로 여러 항목을 선택할 수 있습니다. Git 상태에서 커밋 기록을 열고 커밋을 선택하면 변경된 파일을 볼 수 있습니다. |
| 파일 조건으로 텍스트 검색 | 파일 관리자에서 Ctrl+Shift+F를 누르고 검색어와 `ext:log depth:2` 같은 선택 조건을 입력합니다. 일치하는 줄을 미리 보거나 검색을 저장할 수 있으며, 터미널에서는 `--files search-content`를 사용할 수 있습니다. |
| 다운로드한 파일 검증 | 파일에서 `SHA256SUMS` 또는 `.sha256` 파일의 정보 보기를 열고 ‘SHA-256 목록 검증’을 선택합니다. 터미널에서는 `agenticos --files verify-sha256 SHA256SUMS`를 실행합니다. |
| 물리 키보드 입력 조정 | ‘시스템 설정 → 언어 및 입력’에서 느린 키, 바운스 키, 고정 키를 설정할 수 있습니다. |
| 에이전트의 공유 메모리 검색 | 시스템 설정에서 시스템 → 전역 메모리를 열고 검색 아이콘을 눌러 키 이름이나 내용을 검색합니다. |
| 에이전트에 필요한 자격 증명 입력 | 에이전트가 이름과 연결 정보를 미리 채우고 자격 증명 보관함을 엽니다. 비밀번호나 키는 기기에서 직접 입력합니다. |
| 앱 만들기 | 데스크톱에서 ‘할 일 목록 앱을 만들어 줘’라고 요청하세요. ‘앱’에서 실행하거나 제거할 수 있고 기존 `.aosapp` 파일도 가져올 수 있습니다. [계산기](apps/calculator.aosapp) · [3D 뷰어](apps/solid.aosapp) |

## Apple App

AgenticOS Apple 앱은 macOS 14 이상이 설치된 Apple Silicon Mac과 iPadOS 17 이상이 설치된 iPad용 개발 프로토타입입니다. 앱 안에서 독립적인 ARM64 Linux 데스크톱 환경을 설치하고 실행한 뒤 키보드와 마우스, 터치 또는 음성으로 조작할 수 있습니다. OpenAI 호환 Responses API에 연결하거나 llama.cpp로 GGUF 모델을 기기에서 직접 실행할 수 있습니다. [빌드 방법, 실제 iPad 설치 및 지원 기능](apple-app/README.ko.md)

## 시스템 구조

Linux는 하드웨어와 프로세스를 관리합니다. C로 작성한 네이티브 데스크톱은 창, 터치 입력, 그래픽을 처리하고 Rust 서비스는 대화, AI 공급자, 앱 및 시스템 도구를 관리합니다. 앱에서는 네이티브 컨트롤, WebView 또는 Vulkan 뷰를 사용할 수 있습니다. 업데이트 시 기기 아키텍처와 보드에 맞는 서명된 APK를 선택해 데스크톱과 도구를 갱신합니다. [구조, 빌드 및 검증](TECHNICAL.md) · [서명된 버전 목록](https://backup.mars-cloud.com/apps/agenticos/versions.json) · [타사 라이선스](assets/NOTICE.txt)
