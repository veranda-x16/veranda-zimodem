# vpic on a PC (host/vpic.c and the firmware's zimodem/src/vpic)
#   make           host/vpic
#   make test      host/test_vpic.py: the decoders against Pillow's, the replies' form
L       := ../zimodem/src/vpic
SRC     := vpic.c $(L)/vpic.c $(L)/vp_gif.c $(L)/vp_jpeg.c $(L)/vp_png.c $(L)/vp_bmp.c $(L)/miniz/miniz_tinfl.c
CFLAGS  ?= -std=c99 -O2 -Wall -Wextra -Wno-unused-function
OUT     ?= .

all: $(OUT)/vpic

$(OUT)/vpic: $(SRC) $(L)/vpic.h $(L)/vp_int.h $(L)/vpic_modem.h
	$(CC) $(CFLAGS) -o $@ $(SRC)

test: $(OUT)/vpic
	python3 -I -B test_vpic.py $(OUT)/vpic

clean:
	rm -f $(OUT)/vpic

.PHONY: all test clean
