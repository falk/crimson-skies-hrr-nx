#!/bin/sh
# PC test of the on-screen controls' logic (TouchModel); needs only a JDK (JAVA_HOME or javac on PATH)
set -e
T=$(cd "$(dirname "$0")" && pwd)
command -v cygpath >/dev/null 2>&1 && T=$(cygpath -m "$T")
O=$(mktemp -d)
command -v cygpath >/dev/null 2>&1 && O=$(cygpath -m "$O")
J=${JAVA_HOME:+$JAVA_HOME/bin/}
"${J}javac" -nowarn -d "$O" "$T/../java/org/csrecomp/crimsonskies/TouchModel.java" "$T/org/csrecomp/crimsonskies/TouchModelTest.java"
"${J}java" -cp "$O" org.csrecomp.crimsonskies.TouchModelTest
rm -rf "$O"
O=$(mktemp -d)
command -v cygpath >/dev/null 2>&1 && O=$(cygpath -m "$O")
"${J}javac" -nowarn -d "$O" "$T/../java/org/csrecomp/crimsonskies/SetupLogic.java" "$T/org/csrecomp/crimsonskies/SetupLogicTest.java"
"${J}java" -cp "$O" org.csrecomp.crimsonskies.SetupLogicTest
rm -rf "$O"
