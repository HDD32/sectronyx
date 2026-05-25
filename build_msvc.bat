@echo off
setlocal EnableExtensions

set "ZSTD_LIB=third_party\zstd\lib"
set "BLAKE3_C=third_party\BLAKE3\c"
set "OUT_EXE=sectronyx_sbix_v0_1.exe"

if not exist "%ZSTD_LIB%\zstd.h" goto missing_zstd
if not exist "%ZSTD_LIB%\common\zstd_common.c" goto missing_zstd
if not exist "%ZSTD_LIB%\compress\zstd_compress.c" goto missing_zstd
if not exist "%ZSTD_LIB%\decompress\zstd_decompress.c" goto missing_zstd
if not exist "%BLAKE3_C%\blake3.h" goto missing_blake3
if not exist "%BLAKE3_C%\blake3.c" goto missing_blake3
if not exist "%BLAKE3_C%\blake3_dispatch.c" goto missing_blake3
if not exist "%BLAKE3_C%\blake3_portable.c" goto missing_blake3
if not exist "%BLAKE3_C%\blake3_sse2.c" goto missing_blake3
if not exist "%BLAKE3_C%\blake3_sse41.c" goto missing_blake3
if not exist "%BLAKE3_C%\blake3_avx2.c" goto missing_blake3

echo [INFO] Baue Sectronyx SBIX v0.1

echo [INFO] Baue BLAKE3 AVX2 Objekt
cl /nologo /c /O2 /MT /DBLAKE3_NO_AVX512 /DBLAKE3_NO_NEON /I"%BLAKE3_C%" /Foblake3_avx2.obj /arch:AVX2 "%BLAKE3_C%\blake3_avx2.c"
if errorlevel 1 exit /b %ERRORLEVEL%

cl /EHsc /std:c++17 /W4 /MT /O2 /DUNICODE /D_UNICODE /DBLAKE3_NO_AVX512 /DBLAKE3_NO_NEON /I"%ZSTD_LIB%" /I"%ZSTD_LIB%\common" /I"%ZSTD_LIB%\compress" /I"%ZSTD_LIB%\decompress" /I"%BLAKE3_C%" /Fe:%OUT_EXE% ^
  sectronyx_sbix_v0_1.cpp sectronyx_app.cpp deploy_winre_iso.cpp ^
  "%ZSTD_LIB%\common\debug.c" ^
  "%ZSTD_LIB%\common\entropy_common.c" ^
  "%ZSTD_LIB%\common\error_private.c" ^
  "%ZSTD_LIB%\common\fse_decompress.c" ^
  "%ZSTD_LIB%\common\xxhash.c" ^
  "%ZSTD_LIB%\common\zstd_common.c" ^
  "%ZSTD_LIB%\compress\fse_compress.c" ^
  "%ZSTD_LIB%\compress\hist.c" ^
  "%ZSTD_LIB%\compress\huf_compress.c" ^
  "%ZSTD_LIB%\compress\zstd_compress.c" ^
  "%ZSTD_LIB%\compress\zstd_compress_literals.c" ^
  "%ZSTD_LIB%\compress\zstd_compress_sequences.c" ^
  "%ZSTD_LIB%\compress\zstd_compress_superblock.c" ^
  "%ZSTD_LIB%\compress\zstd_double_fast.c" ^
  "%ZSTD_LIB%\compress\zstd_fast.c" ^
  "%ZSTD_LIB%\compress\zstd_lazy.c" ^
  "%ZSTD_LIB%\compress\zstd_ldm.c" ^
  "%ZSTD_LIB%\compress\zstd_opt.c" ^
  "%ZSTD_LIB%\compress\zstd_preSplit.c" ^
  "%ZSTD_LIB%\decompress\huf_decompress.c" ^
  "%ZSTD_LIB%\decompress\zstd_ddict.c" ^
  "%ZSTD_LIB%\decompress\zstd_decompress.c" ^
  "%ZSTD_LIB%\decompress\zstd_decompress_block.c" ^
  "%BLAKE3_C%\blake3.c" ^
  "%BLAKE3_C%\blake3_dispatch.c" ^
  "%BLAKE3_C%\blake3_portable.c" ^
  "%BLAKE3_C%\blake3_sse2.c" ^
  "%BLAKE3_C%\blake3_sse41.c" ^
  blake3_avx2.obj ^
  advapi32.lib shell32.lib shlwapi.lib virtdisk.lib

exit /b %ERRORLEVEL%

:missing_zstd
echo [FEHLER] Zstandard-Quelle fehlt oder ist unvollstaendig.
echo Erwartet: third_party\zstd\lib\zstd.h plus common/compress/decompress.
exit /b 1

:missing_blake3
echo [FEHLER] BLAKE3-Quelle fehlt oder ist unvollstaendig.
echo Erwartet: third_party\BLAKE3\c\blake3.h, blake3.c, blake3_dispatch.c, blake3_portable.c plus SSE2/SSE41/AVX2 Quellen.
exit /b 1
