# fdk-aac

Декодер AAC от Fraunhofer, https://github.com/mstorsjo/fdk-aac.
Лицензия в файле `NOTICE`, это не GPL. Код чужой и не правился.

Взята только декодирующая половина: libAACdec, libFDK, libMpegTPDec,
libSBRdec, libPCMutils, libSYS, libArithCoding, libDRCdec, libSACdec.
Чтобы собралось без операционной системы, в `third_party/libc` добавлены
`frexpf`, `ldexpf` и заглушки файловых вызовов.
