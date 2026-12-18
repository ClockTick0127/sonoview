# SonoView v1.0 배포본 검증

## 반복 실행

[공개 배포 ZIP](https://github.com/ClockTick0127/sonoview/releases/tag/v1.0), Visual Studio 2022 x64 C++ 빌드 도구, Qt 6.8.3 MSVC x64 키트가 필요합니다. 저장소 루트의 PowerShell에서 실행합니다. 아래 예시는 VSINSTALLDIR과 QT_ROOT가 각각 Visual Studio 설치 폴더와 Qt 키트 폴더를 가리키는 환경을 사용합니다.

~~~powershell
.\verification\v1.0\run.ps1 -Zip .\build\v1.0\SonoView-v1.0-win-x64.zip -VS $env:VSINSTALLDIR -Qt $env:QT_ROOT -Mode full -Seconds 600
python .\verification\v1.0\summarize.py
~~~

검사 스크립트는 공개 ZIP과 EXE의 SHA-256을 확인하고 임시 폴더에 별도의 검사 플러그인을 빌드합니다. 오프스크린 Qt 플랫폼에서 합성 영상만 사용합니다. 개발 도구가 없는 환경은 [데스크톱 검사](../desktop/README.md)로 따로 확인합니다.

| 모드 | 한 회에 확인하는 내용 |
| --- | --- |
| full | DICOM 열기, 필터 네 종류와 픽셀 복원, 거리 두 건, CSV 전체 바이트, PNG 전환 후 측정 유지, 목록 비우기 |
| pixels | 한 영상에 필터 네 종류 적용과 원본 복원 |
| filters | 한 영상에서 필터와 복원, 측정, 목록 비우기 |
| dialogs | 파일 열기와 저장 대화상자 조작만 반복 |
| confirm | 목록 삭제 확인창만 반복 |

검사 결과는 이 폴더 아래 results에 저장됩니다. 실행별 cycles.csv에는 작업을 한 회 마친 시점의 메모리와 핸들 수를, process.csv에는 약 1초 간격의 표본을 기록합니다. 정상 종료 시 status.txt에 PASS를 남깁니다. Python 3 집계 스크립트는 정상 종료 기록과 표본을 대조한 뒤 results/results.json에 통계를 작성합니다. 작업 중 생성되는 결과는 Git에서 제외합니다.

## 빌드 비교

[비교 기록](hashes.json)은 태그 a6d6114의 MSVC x64 Release 빌드 두 쌍에 대한 결과입니다. 보관된 2026-12-14 빌드와 해당 태그로 다시 빌드한 파일이 모두 있어야 같은 검사를 실행할 수 있습니다.

~~~powershell
python .\verification\v1.0\compare.py . $archivedNinjaBuild $rebuiltNinjaExe $rebuiltVsExe
~~~

첫 인수인 저장소에는 build/v1.0의 공개 ZIP과 build/x64/Release의 개발 EXE가 있어야 합니다. 두 번째 인수는 sonoview.exe와 release 하위 폴더의 공개 ZIP이 있는 보관용 Ninja 빌드 폴더입니다. 나머지 두 인수는 같은 태그를 Ninja와 Visual Studio 17 2022로 각각 재빌드한 EXE 경로입니다.

스크립트는 같은 생성기 안에서 실행 코드 영역과 전체 파일을 비교합니다. 타임스탬프 두 곳과 익명 네임스페이스 식별자 11곳을 메모리에서만 정규화합니다. 이 검사는 해당 빌드의 레이아웃에 한정됩니다. 배포 파일 자체를 확인할 때는 공개 ZIP의 원래 SHA-256을 사용합니다.
