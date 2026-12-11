@echo off
rem Package the MYA J2ME test app (after build_midp.sh has filled j2me\stage).
cd /d %~dp0
set QNX_TARGET=C:/bbndk/target_10_3_1_995/qnx6
set QNX_HOST=C:/bbndk/host_10_3_1_12/win32/x86
if exist C:\bbndk\jre set JAVA_HOME=C:\bbndk\jre
set PATH=%JAVA_HOME%\bin;C:\bbndk\host_10_3_1_12\win32\x86\usr\bin;%PATH%
if exist MYAJ2ME.bar del MYAJ2ME.bar
call blackberry-nativepackager -package MYAJ2ME.bar -configuration Device-Release bar-descriptor-midp.xml
