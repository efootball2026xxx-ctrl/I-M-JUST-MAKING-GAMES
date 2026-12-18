TARGET      := kawarcar3d
BUILD       := build
SOURCES     := source
INCLUDES    := include

TITLE       := KAWAR CAR3D
APPID       := KAWAR0001
CONTENTID   := UP0001-KAWAR0001_00-0000000000000000

CXXFLAGS    := -O3 -Wall -fno-exceptions -fno-rtti -I$(PSL1GHT)/ppu/include -I$(PS3DEV)/ppu/include
LDFLAGS     := -L$(PSL1GHT)/ppu/lib -L$(PS3DEV)/ppu/lib
LIBS        := -lrsx -lgcm_sys -lsysutil -lio -lrt -llv2 -lm

include $(PSL1GHT)/ppu_rules

.RECIPEPREFIX := >

CXX         := powerpc64-ps3-elf-g++
CPPFILES    := $(wildcard $(SOURCES)/*.cpp)
OFILES      := $(patsubst $(SOURCES)/%.cpp,$(BUILD)/%.o,$(CPPFILES))
GLBFILE     := $(wildcard assets/*.glb)

.PHONY: all clean pkg

all: $(TARGET).self

$(BUILD):
> mkdir -p $(BUILD)

$(SOURCES)/car_model.h: tools/glb2cpp.py $(GLBFILE)
> python3 tools/glb2cpp.py

$(BUILD)/main.o: $(SOURCES)/main.cpp $(SOURCES)/car_model.h | $(BUILD)
> $(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD)/%.o: $(SOURCES)/%.cpp | $(BUILD)
> $(CXX) $(CXXFLAGS) -c $< -o $@

$(TARGET).elf: $(OFILES)
> $(CXX) $(OFILES) $(LDFLAGS) $(LIBS) -o $@
> @if command -v sprxlinker >/dev/null 2>&1; then sprxlinker $@; fi

$(TARGET).self: $(TARGET).elf
> @if [ -n "$(FSELF)" ]; then $(FSELF) $< $@; \
> elif command -v make_self >/dev/null 2>&1; then make_self $< $@; \
> elif command -v fself.py >/dev/null 2>&1; then fself.py $< $@; \
> elif command -v fself >/dev/null 2>&1; then fself $< $@; \
> else echo "Tools in PS3DEV/bin:"; ls -la $(PS3DEV)/bin; exit 1; fi

pkg: $(TARGET).elf
> mkdir -p $(BUILD)/pkg/USRDIR
> @if command -v make_self_npdrm >/dev/null 2>&1; then \
>   make_self_npdrm $(TARGET).elf $(BUILD)/pkg/USRDIR/EBOOT.BIN $(CONTENTID); \
> elif [ -n "$(NPDRM)" ]; then \
>   $(NPDRM) $(TARGET).elf $(BUILD)/pkg/USRDIR/EBOOT.BIN $(CONTENTID); \
> elif command -v fself.py >/dev/null 2>&1; then \
>   fself.py -n $(TARGET).elf $(BUILD)/pkg/USRDIR/EBOOT.BIN; \
> else \
>   make $(TARGET).self && cp $(TARGET).self $(BUILD)/pkg/USRDIR/EBOOT.BIN; \
> fi
> @SFO_XML=$$(find $(PS3DEV) -name "sfo.xml" 2>/dev/null | head -n 1); \
> if [ -n "$$SFO_XML" ]; then \
>   sed -e "s/PSL1GHT/$(TITLE)/g" -e "s/PS3000001/$(APPID)/g" "$$SFO_XML" > $(BUILD)/sfo.xml; \
> else \
>   printf '<?xml version="1.0" encoding="utf-8" standalone="yes"?>\n<sfo>\n  <value name="APP_VER" type="string" max_len="8">01.00</value>\n  <value name="ATTRIBUTE" type="integer">32</value>\n  <value name="BOOTABLE" type="integer">1</value>\n  <value name="CATEGORY" type="string" max_len="4">HG</value>\n  <value name="LICENSE" type="string" max_len="512">Homebrew</value>\n  <value name="PARENTAL_LEVEL" type="integer">1</value>\n  <value name="PS3_SYSTEM_VER" type="string" max_len="8">03.4000</value>\n  <value name="RESOLUTION" type="integer">63</value>\n  <value name="SOUND_FORMAT" type="integer">279</value>\n  <value name="TITLE" type="string" max_len="128">$(TITLE)</value>\n  <value name="TITLE_ID" type="string" max_len="12">$(APPID)</value>\n  <value name="VERSION" type="string" max_len="8">01.00</value>\n</sfo>\n' > $(BUILD)/sfo.xml; \
> fi
> @if [ -n "$(SFO)" ]; then $(SFO) -f $(BUILD)/sfo.xml $(BUILD)/pkg/PARAM.SFO; \
> elif command -v sfo.py >/dev/null 2>&1; then sfo.py -f $(BUILD)/sfo.xml $(BUILD)/pkg/PARAM.SFO; \
> else echo "No SFO tool! Tools:"; ls -la $(PS3DEV)/bin; exit 1; fi
> @if [ -n "$(PKG)" ]; then $(PKG) --contentid $(CONTENTID) $(BUILD)/pkg/ $(TARGET).pkg; \
> elif command -v pkg.py >/dev/null 2>&1; then pkg.py --contentid $(CONTENTID) $(BUILD)/pkg/ $(TARGET).pkg; \
> else echo "No PKG tool! Tools:"; ls -la $(PS3DEV)/bin; exit 1; fi

clean:
> rm -rf $(BUILD) $(SOURCES)/car_model.h $(TARGET).elf $(TARGET).self $(TARGET).pkg
