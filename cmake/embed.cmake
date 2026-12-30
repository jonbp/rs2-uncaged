# cmake -DIN=file -DOUT=file.h -DNAME=symbol -P embed.cmake: a file as a C array
file(READ ${IN} hex HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," hex "${hex}")
file(WRITE ${OUT} "static const unsigned char ${NAME}[] = {${hex}};\n")
