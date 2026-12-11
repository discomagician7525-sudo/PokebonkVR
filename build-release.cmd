@echo off
rem Builds the APK (no Gradle: javac + d8 + NDK + aapt2). Nothing about the build PC is put inside it.
rem Needs (see README.md): a JDK, the Android SDK (build-tools 36.0.0, platform android-36) and NDK 27.2.12479018.
rem Set ANDROID_HOME to the SDK folder (or edit the line below). Run from anywhere.
rem Signing: keys\release.jks + keys\release-pass.txt if present, otherwise the standard Android debug key
rem (fine for trying it out; make your own key for anything you hand out, see README.md).
setlocal
set "ROOT=%~dp0"
if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"
set "OUT=%ROOT%\build-release"
set "SDK=%ANDROID_HOME%"
if "%SDK%"=="" set "SDK=%ANDROID_SDK_ROOT%"
if "%SDK%"=="" set "SDK=D:\Android\Sdk"
set "BT=%SDK%\build-tools\36.0.0"
set "ANDROID_JAR=%SDK%\platforms\android-36\android.jar"
set "NDK=%SDK%\ndk\27.2.12479018"
set "APK=%OUT%\PokeBonkVR-1.1.1.apk"
set "JAVAC=javac"
set "JAR=jar"
if not "%JAVA_HOME%"=="" (
  set "JAVAC=%JAVA_HOME%\bin\javac"
  set "JAR=%JAVA_HOME%\bin\jar"
)
if not exist "%BT%\aapt2.exe" ( echo Android build-tools 36.0.0 not found under %SDK% & exit /b 1 )
if not exist "%ANDROID_JAR%" ( echo Android platform android-36 not found under %SDK% & exit /b 1 )
if not exist "%NDK%\toolchains" ( echo Android NDK 27.2.12479018 not found under %SDK% & exit /b 1 )

if exist "%OUT%" rmdir /s /q "%OUT%"
mkdir "%OUT%\classes" "%OUT%\stage\assets" || exit /b 1

rem --- Java sources -> classes.dex
dir /s /b "%ROOT%\src\android\java\*.java" > "%OUT%\sources.txt"
"%JAVAC%" -nowarn --release 11 -classpath "%ANDROID_JAR%" -d "%OUT%\classes" @"%OUT%\sources.txt" || exit /b 1
"%JAR%" cf "%OUT%\classes.jar" -C "%OUT%\classes" . || exit /b 1
call "%BT%\d8.bat" --release --min-api 32 --lib "%ANDROID_JAR%" --output "%OUT%\stage" "%OUT%\classes.jar" || exit /b 1

rem --- native side: OpenXR renderer (arm64, built with the NDK)
set "TC=%NDK%\toolchains\llvm\prebuilt\windows-x86_64"
mkdir "%OUT%\stage\lib\arm64-v8a" || exit /b 1
set "XR=%ROOT%\vendor\openxr\unpacked"
"%TC%\bin\clang.exe" --target=aarch64-linux-android32 --sysroot="%TC%\sysroot" -shared -fPIC -O2 -Wall -Wno-unused-function -Wno-unused-variable -Wl,-z,max-page-size=16384 -Wl,--build-id=none -I"%XR%\prefab\modules\headers\include" -o "%OUT%\stage\lib\arm64-v8a\libpokebonkxr.so" "%ROOT%\src\native\xr.c" -L"%XR%\jni\arm64-v8a" -lopenxr_loader -lEGL -lGLESv3 -landroid -llog -ldl -lm || exit /b 1
copy /y "%XR%\jni\arm64-v8a\libopenxr_loader.so" "%OUT%\stage\lib\arm64-v8a\" >nul || exit /b 1
"%TC%\bin\llvm-strip.exe" --strip-unneeded "%OUT%\stage\lib\arm64-v8a\libpokebonkxr.so" || exit /b 1

rem --- assets and the icon
copy /y "%ROOT%\src\android\assets\shim.js" "%OUT%\stage\assets\" >nul || exit /b 1
xcopy /y /i /q "%ROOT%\src\android\assets\ctl" "%OUT%\stage\assets\ctl\" >nul || exit /b 1
"%BT%\aapt2.exe" compile --dir "%ROOT%\src\android\res" -o "%OUT%\res.zip" || exit /b 1

rem --- package, align, sign
"%BT%\aapt2.exe" link -o "%OUT%\unaligned.apk" -I "%ANDROID_JAR%" --manifest "%ROOT%\src\android\AndroidManifest.xml" -R "%OUT%\res.zip" || exit /b 1
"%JAR%" -u -M -f "%OUT%\unaligned.apk" -C "%OUT%\stage" . || exit /b 1
"%BT%\zipalign.exe" -f -p 4 "%OUT%\unaligned.apk" "%OUT%\aligned.apk" || exit /b 1
if exist "%ROOT%\keys\release.jks" goto sign_release
echo No keys\release.jks: signing with the Android debug key.
if not exist "%USERPROFILE%\.android\debug.keystore" "%JAVA_HOME%\bin\keytool" -genkeypair -keystore "%USERPROFILE%\.android\debug.keystore" -storepass android -keypass android -alias androiddebugkey -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=Android Debug,O=Android,C=US" || exit /b 1
call "%BT%\apksigner.bat" sign --ks "%USERPROFILE%\.android\debug.keystore" --ks-pass pass:android --out "%APK%" "%OUT%\aligned.apk" || exit /b 1
goto verify
:sign_release
set /p KSPASS=<"%ROOT%\keys\release-pass.txt"
call "%BT%\apksigner.bat" sign --ks "%ROOT%\keys\release.jks" --ks-pass pass:%KSPASS% --key-pass pass:%KSPASS% --ks-key-alias pokebonkvr --out "%APK%" "%OUT%\aligned.apk" || exit /b 1
:verify
call "%BT%\apksigner.bat" verify "%APK%" || exit /b 1
echo APK-OK %APK%
exit /b 0

