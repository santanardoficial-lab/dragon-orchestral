cmake -B build -A x64 || pause
cmake --build build --config Release --target DOP_VST3 || pause
echo Copia build\DOP_artefacts\Release\VST3\*.vst3 a C:\Program Files\Common Files\VST3
pause
