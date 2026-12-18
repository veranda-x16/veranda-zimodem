#!/bin/bash
# Veranda Zimodem: Zimodem with AT+VPIC, AT+VCHIP, (1.1) AT+VTLS, (1.2) AT+VFILE and (VMP3) AT+VMP3, built for the TexElec "Serial &
# ESP32 Network Card" of the Commander X16 (an ESP32-WROOM-32U module), with
# Zimodem's own INCLUDE_CMDRX16 configuration (its UART on GPIO 32/33,
# RTS/CTS on 21/19, DCD 22, DSR 23, DTR 25, RI 18, the command/stream pin
# 26; 115,200 baud, RTS/CTS at first).
#
#   ./build.sh   -> dist/veranda-zimodem-<zimodem>-vpic<vpic>-vchip<vchip>-vtls<vtls>-vfile<vfile>-vmp3<vmp3>.bin          the app (at 0x10000)
#                   dist/veranda-zimodem-<zimodem>-vpic<vpic>-vchip<vchip>-vtls<vtls>-vfile<vfile>-vmp3<vmp3>-merged.bin   everything (at 0x0)
#                   dist/bootloader.bin (0x1000), partitions.bin (0x8000), boot_app0.bin (0xe000)
#                   dist/*.sha256
#
# Needs arduino-cli with the esp32 core 2.0.17 (the version Zimodem's README
# names) and esptool (with pyserial) on the PATH. The board: ESP32 Dev
# Module, 4 MB flash, QIO 80 MHz, 240 MHz, no PSRAM; the partitions
# zimodem/partitions.csv (Zimodem's own: two 1.25 MB app slots, its 4 KB
# eeprom, 1.4 MB SPIFFS at 0x291000, as its esp32_prod_bin). BUILD: the
# build folder (default build/).
set -e
cd "$(dirname "$0")"
FQBN=esp32:esp32:esp32:FlashSize=4M,PartitionScheme=default,FlashMode=qio,FlashFreq=80,CPUFreq=240,PSRAM=disabled,DebugLevel=none
BUILD=${BUILD:-build}
VER=$(sed -n 's/.*define ZIMODEM_VERSION "\(.*\)".*/\1/p' zimodem/zimodem.ino | tr -d '\r')
VP=$(sed -n 's/.*define VP_VERSION_S "\(.*\)".*/\1/p' zimodem/src/vpic/vpic.h)
VC=$(sed -n 's/.*define VC_VERSION_S "\(.*\)".*/\1/p' zimodem/src/vchip/vchip.h)
VT=$(sed -n 's/.*define VT_VERSION_S "\(.*\)".*/\1/p' zimodem/src/vtls/vtls.h)
VF=$(sed -n 's/.*define VF_VERSION_S "\(.*\)".*/\1/p' zimodem/src/vfile/vfile.h)
VM=$(sed -n 's/.*define VM_VERSION_S "\(.*\)".*/\1/p' zimodem/src/vmp3/vmp3.h)
NAME=veranda-zimodem-$VER-vpic$VP-vchip$VC-vtls$VT-vfile$VF-vmp3$VM
mkdir -p "$BUILD" dist
arduino-cli compile -b "$FQBN" --build-path "$BUILD" \
	--build-property "compiler.cpp.extra_flags=-DINCLUDE_CMDRX16=1" \
	--build-property "compiler.c.extra_flags=-DINCLUDE_CMDRX16=1" \
	zimodem 2>&1 | grep -i "sketch uses\|global variables\|error\|warning: unused\|zvpic\|vpic\|vchip\|vtls\|vfile\|vmp3" || true
# the tasks' stacks are deep enough (the PC tests cannot see it): else no dist
python3 tools/stackcheck.py "$(find ~/.arduino15/packages/esp32 -name xtensa-esp32-elf-objdump | head -1)" "$BUILD/zimodem.ino.elf"
BOOT=$(ls ~/.arduino15/packages/esp32/hardware/esp32/2.0.17/tools/partitions/boot_app0.bin)
cp "$BUILD/zimodem.ino.bin" "dist/$NAME.bin"
cp "$BUILD/zimodem.ino.bootloader.bin" dist/bootloader.bin
cp "$BUILD/zimodem.ino.partitions.bin" dist/partitions.bin
cp "$BOOT" dist/boot_app0.bin
esptool.py --chip esp32 merge_bin -o "dist/$NAME-merged.bin" --flash_mode qio --flash_freq 80m --flash_size 4MB \
	0x1000 dist/bootloader.bin 0x8000 dist/partitions.bin 0xe000 dist/boot_app0.bin 0x10000 "dist/$NAME.bin" >/dev/null
(cd dist && sha256sum "$NAME.bin" "$NAME-merged.bin" bootloader.bin partitions.bin boot_app0.bin > "$NAME.sha256")
python3 tools/parttable.py "dist/$NAME-merged.bin" | tail -2
ls -l dist/
