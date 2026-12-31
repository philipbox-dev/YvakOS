#!/bin/bash
# Собрать приложение Ывак Connect для Android и положить его в образ системы.
# Нужны Android SDK (connect/local.properties) и ключ подписи из ~/.android/yvak-release.properties.
set -e
cd "$(dirname "$0")/../connect"
./gradlew -q testDebugUnitTest assembleRelease
cp -f app/build/outputs/apk/release/app-release.apk ../kernel/assets/connect.apk
ls -l ../kernel/assets/connect.apk
