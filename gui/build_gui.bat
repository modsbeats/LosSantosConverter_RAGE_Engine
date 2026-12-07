@echo off
rem Builds the graphical interface. Run from "x64 Native Tools Command Prompt for VS" in this folder.
rc /nologo app.rc
cl /nologo /std:c++17 /O2 /EHsc /MT /DUNICODE /D_UNICODE /I..\src GTAConverterGUI.cpp app.res /Fe:GTAConverterGUI.exe /link /SUBSYSTEM:WINDOWS comctl32.lib shell32.lib ole32.lib comdlg32.lib user32.lib gdi32.lib
echo.
echo Copy GTAConverterGUI.exe next to GTAConverter.exe (and LzxEncoderHelper.exe / xcompress.dll).
