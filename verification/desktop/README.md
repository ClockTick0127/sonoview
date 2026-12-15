# SonoView v1.0 Windows 데스크톱 검증

Windows x64에서 v1.0 배포본의 단독 실행, DICOM과 PNG 열기, 필터, 원본 복원, 거리 측정, CSV 내보내기, 창 닫기를 확인합니다. 자동 검사는 같은 절차를 세 번 실행합니다.

## 검사 폴더 준비

1. 이 폴더를 복사합니다. 공개 v1.0 배포 ZIP 또는 검증 결과를 반영한 로컬 ZIP을 SonoView-v1.0-win-x64.zip이라는 이름으로 복사본의 input 폴더에 둡니다.
2. 저장소 루트의 scripts/smoke.ps1을 복사본의 input 폴더에 복사합니다.
3. 개발 PC에서 Visual Studio 2022 x64와 Qt 6.8.3 MSVC x64 키트로 driver-source를 Release 빌드합니다. 생성된 sonoviewcheck.dll을 복사본의 input/automation/generic 폴더에 둡니다.

저장소 루트에서 다음 명령으로 플러그인을 빌드할 수 있습니다. QT_ROOT는 Qt MSVC x64 키트 경로입니다.

~~~powershell
cmake -S .\verification\desktop\driver-source -B .\build\desktop-check -G "Visual Studio 17 2022" -A x64 "-DCMAKE_PREFIX_PATH=$env:QT_ROOT"
cmake --build .\build\desktop-check --config Release
~~~

## 검사 실행

준비한 복사본을 개발 도구가 없는 Windows x64 PC 또는 Windows Sandbox로 옮긴 뒤 **데스크톱검사.cmd**를 실행합니다. 설치나 인터넷 연결은 필요하지 않습니다.

results의 새 check 폴더에서 status.txt, report.txt와 각 회차의 CSV 및 캡처를 확인합니다. 데스크톱검사.cmd는 통과 시 0을 반환하고, 실패 시 PowerShell 검사 종료 코드를 반환합니다.
