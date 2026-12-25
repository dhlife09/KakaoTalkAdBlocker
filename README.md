<p align="center">
  <img src="docs/icon.png" width="80" height="80" alt="">
</p>

<h1 align="center">KakaoTalkAdBlocker</h1>

<p align="center">
  적은 리소스로 Windows용 카카오톡의 하단 광고와 여백을 빠르게 숨깁니다.
</p>

<p align="center">
  <a href="#다운로드"><strong>다운로드</strong></a>
  · <a href="#사용법">사용법</a>
  · <a href="#업데이트와-제거">업데이트와 제거</a>
  · <a href="#빌드">빌드</a>
  · <a href="#라이선스">라이선스</a>
</p>

<p align="center">
  <a href="https://github.com/dhlife09/KakaoTalkAdBlocker">
    <img src="docs/demo.gif" width="384" alt="차단기 실행과 동시에 카카오톡 하단 광고와 여백이 사라지는 모습. 클릭하면 GitHub 저장소가 열립니다.">
  </a>
</p>

## 다운로드

[GitHub Releases](https://github.com/dhlife09/KakaoTalkAdBlocker/releases)의 **v0.5.10** 릴리스에서 **Assets** 목록을 펼치고 PC에 맞는 파일 하나를 내려받아 실행하세요.

| OS | 지원 | 실행 파일 |
| --- | :---: | --- |
| Windows 11 x64 | ✅ | `KakaoTalkAdBlocker-x64.exe` |
| Windows 11 ARM64 | ✅ | `KakaoTalkAdBlocker-arm64.exe` |
| Windows 10 x64 (1809 이상) | ✅ | `KakaoTalkAdBlocker-x64.exe` |

프로세서 종류는 Windows **설정 → 시스템 → 정보 → 시스템 종류**에서 확인할 수 있습니다.

## 사용법

처음 한 번만 실행해 두면 자동으로 `Windows 시작 시 실행` 옵션이 동작해서 Windows에 로그인할 때마다 자동으로 광고를 차단합니다.

| <img src="docs/icon.png" width="40" height="40" alt="노란 말풍선과 체크 표시"> | <img src="docs/paused.png" width="40" height="40" alt="연노란 말풍선과 일시 정지 표시"> |
| :---: | :---: |
| **광고 차단 중** | **일시 중지** |

작업 표시줄의 말풍선을 **더블클릭**하면 광고 차단을 켜고 끌 수 있습니다.

## 업데이트와 제거

**업데이트 알림**을 눌러 새 버전을 내려받아 실행하면 기존 설정은 그대로 유지되며, 자동 업데이트 됩니다.

제거하려면 트레이 아이콘을 우클릭하고 **프로그램 제거**를 선택한 다음, 다운로드 받은 `KakaoTalkAdBlocker` exe 파일을 삭제해주세요.

## 빌드

Visual Studio Build Tools에서 **C++를 사용한 데스크톱 개발**과 **Windows 11 SDK**를 설치합니다. ARM64 빌드에는 **MSVC C++ ARM64 빌드 도구**도 필요합니다.

저장소 폴더에서 다음 명령을 실행하면 두 아키텍처의 실행 파일이 `dist` 폴더에 생성됩니다.

```bat
.\build.cmd all
```

한 종류만 빌드하려면 `.\build.cmd x64` 또는 `.\build.cmd arm64`를 실행하세요.

## 라이선스

Copyright © 2026 dhlife09 · [GNU GPL v3.0](LICENSE) (`GPL-3.0-only`)
