@echo off
rem Builds the folder to upload to Cloudflare Pages: site\ (page, headers, version.json, the APK). Run after build-release.cmd.
setlocal
set "ROOT=%~dp0"
set "NAME=1.2"
set "CODE=4"
set "NOTES=Pointer ball skins that unlock with play time, controllers that show your presses, a setup guide with a controls map, a movable settings panel, and dropdown lists that work."
set "APK=%ROOT%build-release\PokeBonkVR-%NAME%.apk"
if not exist "%APK%" (echo Build first: build-release.cmd & exit /b 1)
if exist "%ROOT%site" rmdir /s /q "%ROOT%site"
mkdir "%ROOT%site"
copy /y "%ROOT%site-src\_headers" "%ROOT%site\" >nul
powershell -NoProfile -Command "$a='%APK%'; $h=(Get-FileHash $a -Algorithm SHA256).Hash.ToLower(); $n='%NAME%'; (Get-Content '%ROOT%site-src\index.html' -Raw).Replace('__VERSION__',$n) | Set-Content '%ROOT%site\index.html' -Encoding utf8; Copy-Item $a '%ROOT%site\'; $j=[ordered]@{versionCode=%CODE%;versionName=$n;apk=('PokeBonkVR-'+$n+'.apk');sha256=$h;notes='%NOTES%'} | ConvertTo-Json; [IO.File]::WriteAllText('%ROOT%site\version.json',$j,(New-Object Text.UTF8Encoding $false))"
echo SITE-OK %ROOT%site

