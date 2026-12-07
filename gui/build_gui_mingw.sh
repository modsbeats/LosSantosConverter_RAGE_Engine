#!/bin/sh
# Builds the GUI with MinGW-w64 (Linux/MSYS2)
M=${M:-x86_64-w64-mingw32}
$M-windres app.rc -O coff -o app_res.o && \
$M-g++ -std=c++17 -O2 -static -mwindows -municode -I../src GTAConverterGUI.cpp app_res.o -o GTAConverterGUI.exe -lcomctl32 -lshell32 -lole32 -lcomdlg32 -luuid
