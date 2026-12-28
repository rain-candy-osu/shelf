ifeq ($(strip $(DEVKITPRO)),)
$(error DEVKITPRO is not set)
endif
include $(DEVKITPRO)/libnx/switch_rules

APP_VERSION := 0.43
ARCH     := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
CXXFLAGS := -O2 -Wall -std=gnu++20 -fno-exceptions -fno-rtti $(ARCH) -D__SWITCH__ -I$(LIBNX)/include -Ilibhaze/include -I$(PORTLIBS)/include -DVERSION='"$(APP_VERSION)"'
LDFLAGS  := -specs=$(DEVKITPRO)/libnx/switch.specs $(ARCH)
LD       := $(CXX)
LIBPATHS := -L$(PORTLIBS)/lib -L$(LIBNX)/lib
LIBS     := -lcurl -lmbedtls -lmbedx509 -lmbedcrypto -lturbojpeg -lpng16 -larchive -lbz2 -llzma -llz4 -lzstd -lexpat -lz -lnx
OFILES   := main.o hbl/data.o $(patsubst %.cpp,%.o,$(wildcard libhaze/source/*.cpp))
DEPSDIR  := .

APP_TITLE   := Shelf
APP_AUTHOR  := Shelf contributors
NROFLAGS    := --icon=icon.jpg --nacp=shelf.nacp

all: shelf.nro
shelf.nro: shelf.elf shelf.nacp icon.jpg
shelf.nacp: Makefile
shelf.elf: $(OFILES)
$(filter libhaze/%,$(OFILES)): $(wildcard libhaze/include/haze/*.hpp)
main.o: Makefile paths.hpp apps.hpp usb.hpp saves.hpp copy.hpp install.hpp pfs0.hpp records.hpp tickets.hpp ncz.hpp fileops.hpp usbinstall.hpp nspstream.hpp verify.hpp config.hpp lang.hpp languages.hpp configui.hpp ftp.hpp http.hpp ftpui.hpp titledb.hpp tools.hpp move.hpp usbsaves.hpp job.hpp archive.hpp dbi.hpp viewer.hpp text.hpp titles.hpp stream.hpp backend.hpp net.hpp dump.hpp sources.hpp gamecard.hpp online.hpp mtpgames.hpp nca.hpp forwarder.hpp ttf.hpp snake.hpp egg.hpp update.hpp

# The loader inside every forwarder.
hbl/%.o: CFLAGS := -O2 -Wall -ffunction-sections -march=armv8-a -mtune=cortex-a57 -mtp=soft -fPIE -D__SWITCH__ -I$(LIBNX)/include -DVERSION='"2.4.5-shelf"'
hbl/%.o: ASFLAGS := -march=armv8-a -fPIE
hbl/hbl.elf: hbl/main.o hbl/trampoline.o
	$(CC) -specs=$(DEVKITPRO)/libnx/switch.specs -march=armv8-a -mtune=cortex-a57 -mtp=soft -fPIE -Wl,-wrap,exit $^ -L$(LIBNX)/lib -lnx -o $@
hbl/hbl.npdm: hbl/hbl.json
	npdmtool $< $@
hbl/data.o: hbl/hbl.nso hbl/hbl.npdm

test:
	g++ -std=c++17 test.cpp -o test_paths -lzstd -larchive -lcurl -lcrypto && ./test_paths && python3 test_backend.py && python3 test_net.py
	g++ -std=c++17 -pthread ftp_host.cpp -o ftp_host && python3 test_ftp.py && python3 test_http.py

clean:
	rm -f hbl/*.o hbl/*.d hbl/*.elf hbl/*.nso hbl/*.npdm libhaze/source/*.o libhaze/source/*.d *.o *.d *.elf *.nro *.nacp test_paths
