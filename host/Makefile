# vpic on a PC (host/vpic.c and the firmware's zimodem/src/vpic)
#   make           host/vpic
#   make test      (and make test-vchip: host/test_vchip.py, VCHIP: the C conversion byte
#                  for byte vchipmodel.py's, ZIPs by Range from vchipserve.py)
#                  host/test_vpic.py: the decoders against Pillow's, the replies' form;
#                  (1.1) every 1.0 request byte for byte 1.0's build (vpic10, made
#                  from the 1.0 commit V10 by git archive) and the replies of form 2
#                  byte for byte vpicmodel.py's
L       := ../zimodem/src/vpic
SRC     := vpic.c $(L)/vpic.c $(L)/vp_gif.c $(L)/vp_jpeg.c $(L)/vp_png.c $(L)/vp_bmp.c $(L)/miniz/miniz_tinfl.c
CFLAGS  ?= -std=c99 -O2 -Wall -Wextra -Wno-unused-function
OUT     ?= .
V10     ?= 894a45e

VCSRC   := vchip.c ../zimodem/src/vchip/vchip.c $(L)/miniz/miniz_tinfl.c
VCHDR   := ../zimodem/src/vchip/vchip.h ../zimodem/src/vchip/vchip_modem.h

all: $(OUT)/vpic $(OUT)/vchip

# (VCHIP) the chip music conversion on a PC: Veranda's gate radio's stand-in and the tests
$(OUT)/vchip: $(VCSRC) $(VCHDR)
	$(CC) $(CFLAGS) -o $@ $(VCSRC)

$(OUT)/vpic: $(SRC) $(L)/vpic.h $(L)/vp_int.h $(L)/vpic_modem.h
	$(CC) $(CFLAGS) -o $@ $(SRC)

# (1.1's test) VPIC 1.0 as it was
$(OUT)/vpic10:
	rm -rf $(OUT)/v10src
	mkdir -p $(OUT)/v10src
	git -C .. archive $(V10) host/vpic.c zimodem/src/vpic | tar -x -C $(OUT)/v10src
	cd $(OUT)/v10src/host && $(CC) $(CFLAGS) -o $(abspath $(OUT))/vpic10 $(SRC)

test: $(OUT)/vpic $(OUT)/vpic10 $(OUT)/vchip
	VPIC10=$(OUT)/vpic10 python3 -I -B test_vpic.py $(OUT)/vpic
	python3 -I -B test_vchip.py $(OUT)/vchip

test-vchip: $(OUT)/vchip
	python3 -I -B test_vchip.py $(OUT)/vchip

clean:
	rm -rf $(OUT)/vpic $(OUT)/vchip $(OUT)/vpic10 $(OUT)/v10src

.PHONY: all test test-vchip clean
