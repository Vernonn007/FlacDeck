all:
	gcc -O2 -Wall -I../source/bearssl -Wno-stringop-truncation -Wno-format-truncation -Wno-unused-result -o host_test host_main.c \
	  ../source/lib.c ../source/player.c ../source/ui.c ../source/recap.c ../source/thumbs.c ../source/lyrics.c ../source/https.c ../source/sock.c ../source/bearssl/*.c ../source/jpg.c ../source/gfx.c ../source/impl.c ../source/font.c -lm
