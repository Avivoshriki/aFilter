# Aviv Filter (AU, macOS)

## התקנה חד-פעמית
1. להתקין Xcode מה-App Store ולפתוח אותו פעם אחת.
2. להתקין CMake (למשל: `brew install cmake`).

## בנייה (מתוך התיקייה הזו, ב-Terminal)
    cmake -B build -G Xcode
    cmake --build build --config Release

בבנייה הראשונה JUCE יורד מהאינטרנט. הפלאגין מועתק אוטומטית אל
`~/Library/Audio/Plug-Ins/Components`.

## בדיקה
    auval -v aufx Flt1 Avsh

## Ableton Live
Settings > Plug-Ins: להפעיל Audio Units וללחוץ Rescan.

## Windows (VST3)
בענן: להעלות את תוכן התיקייה (כולל `.github`) ל-repository ב-GitHub, ואז Actions > Build Plugin > להוריד את ה-Artifact.

במחשב Windows: להתקין Visual Studio (עם Desktop development with C++) ו-CMake, ולהריץ:

    cmake -B build
    cmake --build build --config Release

התקנה: להעתיק את `Aviv Filter.vst3` אל `C:\Program Files\Common Files\VST3` ולבצע Rescan.
