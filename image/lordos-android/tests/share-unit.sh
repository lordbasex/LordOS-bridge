#!/bin/sh
# share-unit.sh — LordOSShare's host unit tests (the java_test_host module LordOSShareTests) without a Soong build, and
# a type check of the Android sources of LordOSShare and LordOSShareTarget against an SDK android.jar.
#   JAVA_HOME=<a JDK 17+>  JUNIT_CP=<junit-4.jar>:<hamcrest-core.jar>  [ANDROID_JAR=<prebuilts/sdk/36/system/android.jar>]
#   OUT=<scratch folder>  sh image/lordos-android/tests/share-unit.sh
# (A Lineage tree has all three: prebuilts/jdk/jdk21/linux-x86, prebuilts/devtools/tools/lib/{junit-4.12,hamcrest-core-1.3}.jar.)
set -eu
here=$(cd "$(dirname "$0")" && pwd)
app="$here/../device/lordos/lordos_android_x86_64/apps/LordOSShare"
: "${JAVA_HOME:?a JDK}" "${JUNIT_CP:?junit and hamcrest jars}" "${OUT:?a scratch folder}"
mkdir -p "$OUT/classes"
"$JAVA_HOME/bin/javac" -Xlint:all -Werror -d "$OUT/classes" -cp "$JUNIT_CP" \
    "$app/src/org/lordos/share/ShareRules.java" "$app/src/org/lordos/share/OutboxIndex.java" \
    "$app"/tests/src/org/lordos/share/*.java
"$JAVA_HOME/bin/java" -cp "$OUT/classes:$JUNIT_CP" org.junit.runner.JUnitCore org.lordos.share.ShareRulesTest
if [ -n "${ANDROID_JAR:-}" ]; then
    mkdir -p "$OUT/android"
    "$JAVA_HOME/bin/javac" -Xlint:all,-options -Werror --release 17 -d "$OUT/android" -cp "$ANDROID_JAR" \
        "$app"/src/org/lordos/share/*.java "$app"/src/org/lordos/share/target/*.java
    echo "share-unit: Android sources type-check against $(basename "$ANDROID_JAR")"
fi
