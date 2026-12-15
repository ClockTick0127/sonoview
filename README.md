# SonoView v1.0

Windows용 C++17 초음파 영상 뷰어입니다. Qt Widgets에서 PNG, JPEG와 비압축 단일 프레임, 부호 없는 8비트 `MONOCHROME2` DICOM을 엽니다. 콘솔과 Qt 화면은 DICOM 로더와 거리 계산을 공유합니다.

구현 현황과 검증 결과는 [개발 진행 기록](docs/PROGRESS.md)에 정리합니다.

## Windows x64에서 시작하기

1. [v1.0 릴리스](https://github.com/ClockTick0127/sonoview/releases/tag/v1.0)에서 `SonoView-v1.0-win-x64.zip`을 받아 전체를 압축 해제합니다. DLL과 하위 폴더는 실행 파일과 함께 둡니다.
2. `sonoview.exe`를 실행하고 **Ctrl+O**로 `demo/grid.dcm`을 엽니다. [시연 안내](docs/DEMO.md)에서 필터와 측정 예시를 볼 수 있습니다.
3. 왼쪽 버튼으로 두 점을 차례대로 클릭합니다. **Measurements**에서 결과를 확인하고 **Export CSV** 또는 **Ctrl+S**로 저장합니다.

![합성 DICOM에서 두 거리를 측정한 SonoView 화면](docs/viewer.png)

RGB, 다중 프레임, 16비트 및 압축 픽셀 DICOM은 지원하지 않습니다. 테스트 및 학습용 뷰어이며 임상 진단용으로 검증되지 않았습니다.

### 측정 목록과 CSV

- 두 점에 공통으로 적용할 보정이 없거나 적용 가능한 영역의 배율이 서로 다르면 px로 표시합니다.
- **Esc**는 현재 선과 선택점을 지웁니다. 다른 파일을 열거나 원본을 복원해도 기존 행은 유지됩니다. **Clear list**로 목록만 비울 수 있습니다. 창을 닫으면 목록이 사라지므로 먼저 내보내세요.
- CSV는 UTF-8 BOM, 쉼표 구분, 소수점 이하 세 자리입니다. `Image`는 이번 실행 중 파일을 성공적으로 연 순번과 파일명입니다. `X1,Y1,X2,Y2`는 원본 왼쪽 위가 (0, 0)인 픽셀 좌표입니다. `Distance,Unit`은 표시한 거리와 단위입니다.
- 공유 전 파일명에 식별 정보가 있는지 확인하세요. 경로나 DICOM 환자 태그는 내보내지 않습니다.

## 소스에서 빌드

이 폴더를 Antigravity IDE로 연 뒤 통합 터미널에서 x64 개발 환경을 시작합니다. 이 PC의 Visual Studio 2022 Build Tools와 vcpkg는 `E:\SonoViewTools`에 있습니다. 다른 환경에서는 설치 경로를 바꿉니다.

```powershell
cmd.exe /k E:\SonoViewTools\VS2022\Common7\Tools\VsDevCmd.bat -arch=x64 -host_arch=x64
```

이어서 같은 터미널의 개발자 명령 프롬프트에서 실행합니다.

```bat
cl
cmake --version
set VCPKG_ROOT=E:\SonoViewTools\vcpkg
cmake --preset x64 -DSONOVIEW_BUILD_VIEWER=OFF
cmake --build --preset x64-release
```

Visual Studio Installer의 **C++를 사용한 데스크톱 개발** 워크로드에서 **MSVC x64/x86**, **Windows SDK**, **Windows용 C++ CMake 도구**를 설치합니다. DCMTK 3.7.1은 CMake가 vcpkg manifest에서 가져옵니다. [Microsoft 설치 안내](https://learn.microsoft.com/cpp/build/vscpp-step-0-installation)

## 신장 DICOM 검증

원본은 `data\us-kidney-cmb-crc-series.zip`입니다. 아래 파일은 같은 ZIP에서 추출한 흑백 및 RGB 샘플입니다.

```bat
build\x64\Release\sonoview-check.exe E:\SonoViewTools\fixtures\kidney-gray.dcm
build\x64\Release\sonoview-check.exe E:\SonoViewTools\fixtures\kidney-rgb.dcm
build\x64\Release\sonoview-check.exe E:\SonoViewTools\fixtures\kidney-gray.dcm 100 200 110 210
build\x64\Release\sonoview-check.exe E:\SonoViewTools\fixtures\kidney-gray.dcm 1 200 11 210
```

| 입력 | 확인 결과 |
| --- | --- |
| 흑백 | `1552 x 970`, `MONOCHROME2`, 8비트, 1프레임, 픽셀 1,505,440개 |
| RGB | `Unsupported DICOM format` 및 종료 코드 3 |
| 두 점 모두 보정 영역 안 | `2.873 mm` |
| 한 점이 보정 영역 밖 | `14.142 px` |

좌표는 원본 영상 왼쪽 위를 `(0, 0)`으로 셉니다. DICOM의 `Sequence of Ultrasound Regions`에서 각 축의 픽셀 간격과 단위를 읽습니다. 두 점이 같은 유효 2D 보정 영역에 있을 때 cm/px를 mm/px로 바꿔 거리를 계산합니다. [DICOM US Region Calibration Module](https://dicom.nema.org/medical/dicom/2022a/output/chtml/part03/sect_C.8.5.5.html)

## Qt 화면

같은 개발자 명령 프롬프트에서 Qt 6 MSVC x64 경로를 지정합니다.

```bat
set QT_ROOT=E:\SonoViewTools\Qt\6.8.3\msvc2022_64
cmake --preset x64 -DSONOVIEW_BUILD_VIEWER=ON -DBUILD_TESTING=ON -DCMAKE_PREFIX_PATH="%QT_ROOT%"
cmake --build --preset x64-release
set PATH=%QT_ROOT%\bin;%PATH%
build\x64\Release\sonoview.exe E:\SonoViewTools\fixtures\kidney-gray.dcm
```

- **Open image** 또는 Ctrl+O로 PNG, JPEG(`.jpg`, `.jpeg`)와 DICOM을 엽니다. PNG와 JPEG는 파일 내용으로 형식을 확인합니다. 확장자가 없거나 다른 확장자가 붙은 파일은 **All files**에서 선택할 수 있습니다.
- PNG와 JPEG의 거리는 px로 표시합니다. JPEG의 EXIF 방향 정보는 화면에 적용합니다.
- **Brightness**와 **Contrast** 슬라이더로 밝기와 명암을 조절합니다. **Restore original**을 누르면 두 슬라이더가 0으로 돌아가고 처음 열었을 때처럼 표시됩니다. 확대 상태와 측정점은 유지됩니다.
- 마우스 휠로 포인터가 가리키는 위치를 확대·축소합니다.
- 마우스 오른쪽 또는 가운데 버튼을 누른 채 드래그하면 영상을 이동합니다. **Fit image** 또는 F를 누르면 영상이 창에 맞춰집니다.
- 왼쪽 버튼으로 두 점을 선택하면 상태 표시줄에 원본 좌표와 거리가 나옵니다. JPEG는 화면에서 선택한 위치를 방향 보정 전 원본 픽셀 좌표로 표시합니다. 세 번째 클릭으로 새 측정을 시작하고, Esc로 측정을 지웁니다.

Qt 화면의 클릭 테스트에서도 `(100, 200) → (110, 210)`에서 `2.873 mm`, `(1, 200) → (11, 210)`에서 `14.142 px`를 확인했습니다.

## 영상 필터

**Filter**에서 Gaussian, Median (C++), Median (OpenCV), Bilateral을 선택합니다. **Kernel size**는 3 × 3 또는 5 × 5이며, Bilateral에서는 **Color sigma**로 밝기나 색 차이가 큰 주변 픽셀을 얼마나 반영할지 조절합니다. 뷰어를 구성할 때 vcpkg가 OpenCV를 설치합니다. [OpenCV 필터 문서](https://docs.opencv.org/4.x/d4/d86/group__imgproc__filter.html)

필터는 처음 읽은 영상부터 계산하며 밝기·명암을 그 결과에 적용합니다. **Show original**을 누르면 현재 설정을 둔 채 원본과 처리 결과를 번갈아 볼 수 있습니다. **Restore original**을 누르면 필터와 밝기·명암 설정을 초기화합니다. 측정점과 확대·이동 상태는 유지됩니다.

## Qt 회귀 테스트

Qt Release 빌드를 마친 뒤 개발자 명령 프롬프트에서 실행합니다.

```bat
ctest --test-dir build/x64 -C Release --output-on-failure
```

CTest는 Qt 오프스크린에서 이미지 열기, JPEG의 EXIF 방향 8가지, 확대·이동 후 거리, 밝기·명암 조절과 원본 복원, 세 필터의 결과와 두 Median 구현의 픽셀 일치, 필터 적용 후 원본 비교와 거리 유지를 확인합니다. PNG, JPEG와 DICOM 테스트 파일은 실행할 때 임시 폴더에 생성합니다.

## 검증 및 패키징

`ctest --test-dir build/x64 -C Release --repeat until-fail:5 --output-on-failure`로 테스트를 반복합니다. 추가 검사는 `SONOVIEW_CASES`에 절대 경로를 지정하고 `sonoview-viewer-tests.exe dicomSeries`로 실행합니다. 지원 파일 30개 이상(`0-*.dcm`)과 미지원 파일(`3-*.dcm`)을 구분해 준비합니다.

PowerShell에서 Release 빌드, Qt, vcpkg 설치 폴더, x64 CRT 경로와 새 출력 폴더를 지정합니다. 스크립트는 합성 DICOM과 예시 CSV를 생성하고 DLL과 함께 압축합니다.

```powershell
.\scripts\package.ps1 -Bin build\x64\Release -Qt $env:QT_ROOT -Vcpkg build\x64\vcpkg_installed\x64-windows -Crt "$env:VCToolsRedistDir\x64\Microsoft.VC143.CRT" -Output build\dist
```

압축을 푼 폴더를 지정해 `.\scripts\smoke.ps1 -Package build\dist\SonoView-v1.0-win-x64`를 실행하면 합성 DICOM과 패키지 런타임 경로를 확인합니다. `-Cases`에 별도 검증 폴더를 지정하면 지원 파일도 검사합니다. 2026-12-15에 개발 도구가 없는 Windows Sandbox의 Windows 11 Enterprise x64에서 배포 실행 파일의 단독 실행을 확인했습니다. 합성 DICOM과 PNG 열기, 필터와 원본 복원, 거리 측정, CSV 내보내기, 정상 종료를 검사했으며 3회 모두 통과했습니다.
