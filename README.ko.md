![AgenticOS 로고](assets/agenticos-mark.svg)

# AgenticOS &nbsp; [![Open Web Version](assets/open-web-version.svg)](https://vaderchen.github.io/AgenticOS/ko/)

[繁體中文](README.md) · [English](README.en.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

AgenticOS는 홈 화면에서 AI 비서와 대화할 수 있는 Linux 운영 체제입니다. 마이크를 눌러 질문하거나 데스크톱으로 전환해 키보드와 마우스로 대화를 이어 가고, 시스템을 점검하고, 앱을 개발할 수 있습니다. x64와 ARM64 버전은 같은 네이티브 데스크톱과 Rust 서비스를 사용합니다.

**[설치 ISO 다운로드](https://github.com/VaderChen/AgenticOS/releases/latest)** · [빠른 설치](#빠른-설치) · [온라인 업데이트](#온라인-업데이트) · [데스크톱과 앱](#데스크톱과-앱) · [기술 설명서(중국어 번체)](TECHNICAL.md)

## 설치 미디어 선택

| 기기 | 설치 미디어 | 크기 |
| --- | --- | ---: |
| Intel 또는 AMD x64 UEFI PC, x64 가상 머신 | [x64 표준 ISO](https://backup.mars-cloud.com/apps/agenticos/releases/0.26.1203-build.1507/installer/X64/standard/AgenticOS-X64-standard.iso) | 358.3 MiB |
| ARM64 UEFI 가상 머신 | [ARM64 표준 ISO](https://backup.mars-cloud.com/apps/agenticos/releases/0.26.1203-build.1507/installer/ARM64/standard/AgenticOS-ARM64-standard.iso) | 381.4 MiB |
| Lenovo Tab P10(루트 권한 필요, 참고용) | [태블릿 설치, USB 복구 및 OTA](ota/README.md) | 보드 패키지에 따라 다름 |

표준 ISO 버전은 **0.26.1203 build 1507**입니다. 두 ISO 모두 해당 아키텍처의 UEFI 가상 머신에서 부팅하고 설치 마법사의 개발 도구 선택 화면까지 확인했습니다. P10은 전용 커널과 부팅 이미지를 사용해 내장 eMMC에서 부팅합니다. [설치 미디어 릴리스 정보](https://github.com/VaderChen/AgenticOS/releases/tag/v0.26.1203-build.1507)

## 온라인 업데이트

왼쪽 위 시스템 메뉴에서 소프트웨어 업데이트를 열면 **0.26.1204 build 0444**을 확인할 수 있습니다. Vulkan 합성기는 여러 개의 작은 영역을 한 번에 제출할 수 있으며, Chrome과 네이티브 앱 창은 콘텐츠로 가려진 배경을 그리지 않습니다. Chrome의 스크롤 프레임 디코딩이 빨라졌으며 Chrome과 WebView는 유휴 상태에서 디코딩 버퍼를 해제합니다. 백그라운드 계획은 중간 결과를 저장하고 실행 중인 모델 요청과 호스트 조회를 취소할 수 있습니다. `agenticos-monitor cpu-cgroup --json`으로 CPU 할당량과 스로틀링을 확인할 수 있습니다. `taskset`, `chrt`, `ionice`, `renice`도 사용할 수 있습니다. [서명된 버전 목록](https://backup.mars-cloud.com/apps/agenticos/versions.json)

데스크톱과 Rust 서비스는 에이전트 도구의 진행률 표시, 긴 대화 이어가기, 첫 부팅 시 로컬 AI 설정을 지원합니다. 종료하거나 다시 시작하는 동안에는 대기 창이 표시됩니다.

x64와 ARM64의 OTA 커널은 Linux **6.18.66 LTS**입니다. Chrome과 WebView는 샌드박스 요건을 충족하는 시스템에서 네이티브로 실행할 수 있습니다. P10은 현재 보드 전용 커널과 호환 모드를 사용합니다. [세 플랫폼의 브라우저 검증 및 성능](TECHNICAL.md#webview-與-chrome-三平台實測)

## 빠른 설치

네트워크 연결과 **12 GiB 이상의 빈 디스크**를 준비합니다. 가상 머신에서는 해당 아키텍처의 ISO를 광학 드라이브에 연결하고 설치용 빈 가상 디스크를 별도로 만듭니다.

1. UEFI 모드로 부팅한 후 로컬 관리자 계정의 사용자 이름과 암호를 설정합니다. 이 계정으로 데스크톱 잠금을 해제하고 SSH에 로그인합니다.
2. 계정을 저장한 후 OpenAI, Claude 또는 사용자 지정 Responses API를 선택합니다. API 키를 입력한 다음 기본 모델을 선택합니다. 이 단계를 건너뛰려면 ‘나중에 설정’을 선택하세요. 설치 후 ‘시스템 설정 → 연결 → AI 공급자’에서 설정할 수 있습니다.
3. GCC, G++, Rust, Cargo 설치 여부를 선택합니다. 대상 디스크를 확인하고 쓰기를 시작합니다. 개발 도구는 나중에 ‘시스템 설정 → 시스템 → 개발 도구’에서도 설치할 수 있습니다.
4. 설치 미디어를 제거하고 시스템 디스크에서 다시 부팅합니다. 이후에는 왼쪽 위 시스템 메뉴에서 소프트웨어 업데이트를 엽니다. 변경 사항을 확인하고 승인하면 다운로드 및 설치 진행률이 표시됩니다.

## 데스크톱과 앱

| 작업 | 시작 방법 |
| --- | --- |
| 음성으로 질문하기 | 대화 모드에서 오른쪽 아래 마이크를 누릅니다. 부팅 시 마이크는 꺼져 있습니다. 임시 대화는 30분간 보관되며 데스크톱 대화 기록에는 표시되지 않습니다. |
| 작업 이어 가기 | 왼쪽 위 시스템 메뉴에서 데스크톱 모드를 선택합니다. 대화 기록을 열고 Markdown이나 수식을 읽거나 다른 창을 열 수 있습니다. |
| 기기 상태 확인 | 네트워크 아이콘을 눌러 Wi-Fi 또는 유선 연결 정보를 확인합니다. 시스템 메뉴에서 활동 모니터를 열면 PID별 CPU, 메모리, I/O 활동을 볼 수 있습니다. |
| 앱 만들기 | 데스크톱에서 ‘할 일 목록 앱을 만들어 줘’라고 요청하세요. ‘앱’에서 실행하거나 제거할 수 있고 기존 `.aosapp` 파일도 가져올 수 있습니다. [계산기](apps/calculator.aosapp) · [3D 뷰어](apps/solid.aosapp) |

## 시스템 구조

Linux는 하드웨어와 프로세스를 관리합니다. C로 작성한 네이티브 데스크톱은 창, 터치 입력, 그래픽을 처리하고 Rust 서비스는 대화, AI 공급자, 앱 및 시스템 도구를 관리합니다. 앱에서는 네이티브 컨트롤, WebView 또는 Vulkan 뷰를 사용할 수 있습니다. 업데이트 시 기기 아키텍처와 보드에 맞는 서명된 APK를 선택해 데스크톱과 도구를 갱신합니다. [구조, 빌드 및 검증](TECHNICAL.md) · [서명된 버전 목록](https://backup.mars-cloud.com/apps/agenticos/versions.json) · [타사 라이선스](assets/NOTICE.txt)
