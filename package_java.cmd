@echo off
rem Package MYA Java (after "make Device-Release OUT=Device-Java ..." and, for Java, j2me\build_midp.sh).
cd /d %~dp0
set QNX_TARGET=C:/bbndk/target_10_3_1_995/qnx6
set QNX_HOST=C:/bbndk/host_10_3_1_12/win32/x86
if exist C:\bbndk\jre set JAVA_HOME=C:\bbndk\jre
set PATH=%JAVA_HOME%\bin;C:\bbndk\host_10_3_1_12\win32\x86\usr\bin;%PATH%
if exist MYAJava.bar del MYAJava.bar
call blackberry-nativepackager -package MYAJava.bar -configuration Device-Release bar-descriptor-java.xml
exit 0
