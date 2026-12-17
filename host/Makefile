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

# (Veranda Zimodem 1.1) the firmware's TLS (zimodem/src/vtls) with the PC's
# mbedtls 3 (Arch: mbedtls3; elsewhere MBEDTLS_INC/MBEDTLS_LIB)
MBEDTLS_INC ?= /usr/include/mbedtls3
MBEDTLS_LIB ?= /usr/lib/mbedtls3
VTSRC   := vtls_test.c ../zimodem/src/vtls/vtls.c ../zimodem/src/vtls/vt_roots.c
VTFLAGS := -std=c99 -O2 -Wall -Wextra -DMBEDTLS_ALLOW_PRIVATE_ACCESS -I$(MBEDTLS_INC)

# (VFILE, firmware 1.2) the file sharing's core on a PC: its unit test and a
# stand-in for the card (the serial line on a TCP socket, a real web server)
VFSRC   := vfile.c ../zimodem/src/vfile/vfile.c
VFHDR   := ../zimodem/src/vfile/vfile.h ../zimodem/src/vfile/vf_page.h

# (VMP3) internet radio on a PC: the decoder (minimp3), the resampler, the IMA ADPCM, the session
VMSRC   := vmp3.c ../zimodem/src/vmp3/vmp3.c ../zimodem/src/vmp3/vm_mp3.c ../zimodem/src/vmp3/vm_proto.c
VMHDR   := ../zimodem/src/vmp3/vmp3.h ../zimodem/src/vmp3/vmp3_modem.h ../zimodem/src/vmp3/minimp3/minimp3.h

all: $(OUT)/vpic $(OUT)/vchip $(OUT)/vfile $(OUT)/vmp3 $(OUT)/vmlink.so

$(OUT)/vfile: $(VFSRC) $(VFHDR)
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE -o $@ $(VFSRC)

../zimodem/src/vfile/vf_page.h: ../zimodem/src/vfile/page.html vfpage.py
	python3 -I -B vfpage.py

test-vfile: $(OUT)/vfile
	python3 -I -B test_vfile.py $(OUT)/vfile

$(OUT)/vmp3: $(VMSRC) $(VMHDR)
	$(CC) $(CFLAGS) -o $@ $(VMSRC) -lm

# (VMP3 1.1) its fast link, the firmware's code as a library (ctypes)
VLSRC   := vmlink.c ../zimodem/src/vmp3/vmlink.c ../zimodem/src/vfile/vfile.c
$(OUT)/vmlink.so: $(VLSRC) ../zimodem/src/vmp3/vmlink.h $(VMHDR) $(VFHDR)
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE -shared -fPIC -o $@ $(VLSRC)

test-vmlink: $(OUT)/vmlink.so
	python3 -I -B test_vmlink.py $(abspath $(OUT))/vmlink.so

test-vmp3: $(OUT)/vmp3 test-vmlink
	python3 -I -B test_vmp3.py $(OUT)/vmp3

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

test: $(OUT)/vpic $(OUT)/vpic10 $(OUT)/vchip $(OUT)/vmp3
	VPIC10=$(OUT)/vpic10 python3 -I -B test_vpic.py $(OUT)/vpic
	python3 -I -B test_vchip.py $(OUT)/vchip
	$(MAKE) test-vmp3

$(OUT)/vtls_test: $(VTSRC) ../zimodem/src/vtls/vtls.h
	$(CC) $(VTFLAGS) -o $@ $(VTSRC) -L$(MBEDTLS_LIB) -Wl,-rpath,$(MBEDTLS_LIB) -lmbedtls -lmbedx509 -lmbedcrypto

# the offline part (and, with VTLS_NET=1, real servers: see test_vtls.py)
test-vtls: $(OUT)/vtls_test
	python3 -I -B test_vtls.py $(OUT)/vtls_test

test-vchip: $(OUT)/vchip
	python3 -I -B test_vchip.py $(OUT)/vchip

clean:
	rm -rf $(OUT)/vpic $(OUT)/vchip $(OUT)/vfile $(OUT)/vmp3 $(OUT)/vmlink.so $(OUT)/vpic10 $(OUT)/v10src $(OUT)/vtls_test

.PHONY: all test test-vchip test-vtls test-vfile test-vmp3 test-vmlink clean
