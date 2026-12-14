@echo off
setlocal
if "%~1"=="" exit /b 1
set "root=%~f1"
set "sdk=%root%\vs-sdk"
if exist "%sdk%\ready-v1" exit /b 0
set "work=%root%\build-vs\sdk-%RANDOM%-%RANDOM%"
mkdir "%work%" "%work%\sdk\include" "%work%\sdk\bin" || goto :failed

echo Downloading Crawler libraries for Windows x64 ^(first build only^)...
call :fetch "https://api.nuget.org/v3-flatcontainer/boost/1.87.0/boost.1.87.0.nupkg" boost.zip b1ac363eab8223e8331e6bacb0d6bfaa40fa81a3d4a77878fd69db9608112d78 || goto :failed
call :fetch "https://curl.se/windows/dl-8.24.0_1/curl-8.24.0_1-win64-mingw.zip" curl.zip 12ebcfb9d525207a0857bebbaa06e7d5864cce0c862ea8b26aaa58ee70698d4a || goto :failed
set "mirror=https://repo.msys2.org/mingw/ucrt64/mingw-w64-ucrt-x86_64"
call :fetch "%mirror%-libxml2-2.15.3-3-any.pkg.tar.zst" xml.tar.zst 19ad04399d6d35255f0db41c09cb858b08bc9cc98aa03ced6eaef56188d933d8 || goto :failed
call :fetch "%mirror%-libiconv-1.19.1-1-any.pkg.tar.zst" iconv.tar.zst 8a45dc317a285a036bddd79e01505d67b79e44ff49fc3f6e7177a5ea98d098cf || goto :failed
call :fetch "%mirror%-zlib-1.4-3-any.pkg.tar.zst" zlib.tar.zst 6fdf77245cf360cb487e5494178092fc6108fdc6271f8c058af84cf679be9356 || goto :failed

tar.exe -xf "%work%\boost.zip" -C "%work%" || goto :failed
move "%work%\lib\native\include\boost" "%work%\sdk\include\boost" >nul || goto :failed
tar.exe -xf "%work%\curl.zip" -C "%work%" || goto :failed
set "curlRoot=%work%\curl-8.24.0_1-win64-mingw"
move "%curlRoot%\include\curl" "%work%\sdk\include\curl" >nul || goto :failed
copy /y "%curlRoot%\bin\libcurl-x64.dll" "%work%\sdk\bin\" >nul || goto :failed
for %%A in (xml iconv zlib) do (
    tar.exe -xf "%work%\%%A.tar.zst" -C "%work%" || goto :failed
)
move "%work%\ucrt64\include\libxml2" "%work%\sdk\include\libxml2" >nul || goto :failed
copy /y "%work%\ucrt64\include\iconv.h" "%work%\sdk\include\" >nul || goto :failed
for %%D in (libxml2-16.dll libiconv-2.dll zlib1.dll) do (
    copy /y "%work%\ucrt64\bin\%%D" "%work%\sdk\bin\" >nul || goto :failed
)
echo ready>"%work%\sdk\ready-v1"
if exist "%sdk%\ready-v1" goto :finished
move "%work%\sdk" "%sdk%" >nul || goto :failed

:finished
rmdir /s /q "%work%"
exit /b 0

:fetch
set "LAB2_DOWNLOAD=%work%\%~2"
set "LAB2_SHA256=%~3"
curl.exe -fLsS --retry 2 --connect-timeout 25 --max-time 300 -o "%LAB2_DOWNLOAD%" "%~1" || exit /b 1
powershell.exe -NoProfile -NonInteractive -Command "if ((Get-FileHash -LiteralPath $env:LAB2_DOWNLOAD -Algorithm SHA256).Hash -ne $env:LAB2_SHA256) { exit 1 }"
if errorlevel 1 (
    echo SHA256 verification failed for %~2
    exit /b 1
)
exit /b 0

:failed
echo Crawler dependency setup failed. Use the complete Visual Studio ZIP with the vs-sdk folder, or check the download error above.
if defined work if exist "%work%" rmdir /s /q "%work%"
exit /b 1
