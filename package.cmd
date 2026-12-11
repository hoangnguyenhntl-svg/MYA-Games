@echo off
rem Package MYA Games (after "make Device-Release" and, for Java, j2me\build_midp.sh).
cd /d %~dp0
set QNX_TARGET=C:/bbndk/target_10_3_1_995/qnx6
set QNX_HOST=C:/bbndk/host_10_3_1_12/win32/x86
if exist C:\bbndk\jre set JAVA_HOME=C:\bbndk\jre
set PATH=%JAVA_HOME%\bin;C:\bbndk\host_10_3_1_12\win32\x86\usr\bin;%PATH%
if exist MYAGames.bar del MYAGames.bar
call blackberry-nativepackager -package MYAGames.bar -configuration Device-Release bar-descriptor.xml
exit 0
